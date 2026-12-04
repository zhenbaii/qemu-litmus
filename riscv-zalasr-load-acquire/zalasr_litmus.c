/*
 * Tests whether Zalasr load-acquire-release (.aqrl) preserves Rule 6
 * (preceding accesses must complete before the .aqrl load):
 *   sb      : sw own=1; lw.aqrl other           (forbidden: 00)
 *   sb_stb  : 2 STB stores + sw own=1; lw.aqrl  (forbidden: 00)
 *   sb_byte : 2 STB stores + sb own=1; lb.aqrl  (forbidden: 00)
 *   mp      : W0: sw x; fence w,w; sw y
 *             W1: lw y; lw.aqrl x               (forbidden: 10)
 */
#define _GNU_SOURCE
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BATCH_SIZE   128u
#define LINE_STRIDE  64u
#define STRESS_BYTES (256u * 1024u)

enum {
    MODE_SB = 0,
    MODE_SB_STB = 1,
    MODE_SB_BYTE = 2,
    MODE_MP = 3,
};

/* ---------- Core RISC-V instruction primitives under test ---------- */

static inline __attribute__((always_inline)) uint32_t
do_sb_word(uint32_t *own, const uint32_t *other, int fence)
{
    uint32_t val;
    if (fence) {
        __asm__ volatile(
            "sw %[one], 0(%[own])\n\t"
            "fence rw, rw\n\t"
            ".insn r 0x2f, 2, 0x1b, %[val], %[other], x0\n\t"
            : [val] "=&r" (val)
            : [one] "r" (1u), [own] "r" (own), [other] "r" (other)
            : "memory");
    } else {
        __asm__ volatile(
            "sw %[one], 0(%[own])\n\t"
            ".insn r 0x2f, 2, 0x1b, %[val], %[other], x0\n\t"
            : [val] "=&r" (val)
            : [one] "r" (1u), [own] "r" (own), [other] "r" (other)
            : "memory");
    }
    return val;
}

static inline __attribute__((always_inline)) uint32_t
do_sb_stb_word(uint32_t *own, const uint32_t *other,
               uint32_t *stb0, uint32_t *stb1, int fence)
{
    uint32_t val;
    if (fence) {
        __asm__ volatile(
            "sw %[one], 0(%[stb0])\n\t"
            "sw %[one], 0(%[stb1])\n\t"
            "sw %[one], 0(%[own])\n\t"
            "fence rw, rw\n\t"
            ".insn r 0x2f, 2, 0x1b, %[val], %[other], x0\n\t"
            : [val] "=&r" (val)
            : [one] "r" (1u), [own] "r" (own), [other] "r" (other),
              [stb0] "r" (stb0), [stb1] "r" (stb1)
            : "memory");
    } else {
        __asm__ volatile(
            "sw %[one], 0(%[stb0])\n\t"
            "sw %[one], 0(%[stb1])\n\t"
            "sw %[one], 0(%[own])\n\t"
            ".insn r 0x2f, 2, 0x1b, %[val], %[other], x0\n\t"
            : [val] "=&r" (val)
            : [one] "r" (1u), [own] "r" (own), [other] "r" (other),
              [stb0] "r" (stb0), [stb1] "r" (stb1)
            : "memory");
    }
    return val;
}

static inline __attribute__((always_inline)) uint32_t
do_sb_byte(uint8_t *own, const uint8_t *other,
           uint32_t *stb0, uint32_t *stb1, int fence)
{
    uint32_t val;
    if (fence) {
        __asm__ volatile(
            "sw %[one], 0(%[stb0])\n\t"
            "sw %[one], 0(%[stb1])\n\t"
            "sb %[one], 0(%[own])\n\t"
            "fence rw, rw\n\t"
            ".insn r 0x2f, 0, 0x1b, %[val], %[other], x0\n\t"
            : [val] "=&r" (val)
            : [one] "r" (1u), [own] "r" (own), [other] "r" (other),
              [stb0] "r" (stb0), [stb1] "r" (stb1)
            : "memory");
    } else {
        __asm__ volatile(
            "sw %[one], 0(%[stb0])\n\t"
            "sw %[one], 0(%[stb1])\n\t"
            "sb %[one], 0(%[own])\n\t"
            ".insn r 0x2f, 0, 0x1b, %[val], %[other], x0\n\t"
            : [val] "=&r" (val)
            : [one] "r" (1u), [own] "r" (own), [other] "r" (other),
              [stb0] "r" (stb0), [stb1] "r" (stb1)
            : "memory");
    }
    return val;
}

static inline __attribute__((always_inline)) void
do_mp_write(uint32_t *x, uint32_t *y)
{
    __asm__ volatile(
        "sw %[one], 0(%[xp])\n\t"
        "fence w, w\n\t"
        "sw %[one], 0(%[yp])\n\t"
        :
        : [one] "r" (1u), [xp] "r" (x), [yp] "r" (y)
        : "memory");
}

static inline __attribute__((always_inline)) void
do_mp_read(const uint32_t *y, const uint32_t *x,
           uint32_t *vy, uint32_t *vx, int fence)
{
    uint32_t a, b;
    if (fence) {
        __asm__ volatile(
            "lw %[a], 0(%[yp])\n\t"
            "fence rw, rw\n\t"
            ".insn r 0x2f, 2, 0x1b, %[b], %[xp], x0\n\t"
            : [a] "=&r" (a), [b] "=&r" (b)
            : [yp] "r" (y), [xp] "r" (x)
            : "memory");
    } else {
        __asm__ volatile(
            "lw %[a], 0(%[yp])\n\t"
            ".insn r 0x2f, 2, 0x1b, %[b], %[xp], x0\n\t"
            : [a] "=&r" (a), [b] "=&r" (b)
            : [yp] "r" (y), [xp] "r" (x)
            : "memory");
    }
    *vy = a;
    *vx = b;
}

/* ---------- Tight batched loops (compile-time fence constant) ---------- */

__attribute__((noinline))
static void run_sb_batch_raw(uint8_t (*own)[LINE_STRIDE],
                             uint8_t (*other)[LINE_STRIDE],
                             const uint8_t *perm, uint32_t *out, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) {
        uint32_t idx = perm[i];
        out[i] = do_sb_word((uint32_t *)&own[idx][0],
                            (const uint32_t *)&other[idx][0], 0);
    }
}

__attribute__((noinline))
static void run_sb_batch_fenced(uint8_t (*own)[LINE_STRIDE],
                                uint8_t (*other)[LINE_STRIDE],
                                const uint8_t *perm, uint32_t *out, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) {
        uint32_t idx = perm[i];
        out[i] = do_sb_word((uint32_t *)&own[idx][0],
                            (const uint32_t *)&other[idx][0], 1);
    }
}

__attribute__((noinline))
static void run_sb_stb_batch_raw(uint8_t (*own)[LINE_STRIDE],
                                 uint8_t (*other)[LINE_STRIDE],
                                 const uint8_t *perm, uint32_t *out, uint32_t n,
                                 uint32_t *stb0, uint32_t *stb1)
{
    for (uint32_t i = 0; i < n; i++) {
        uint32_t idx = perm[i];
        out[i] = do_sb_stb_word((uint32_t *)&own[idx][0],
                                (const uint32_t *)&other[idx][0],
                                stb0, stb1, 0);
    }
}

__attribute__((noinline))
static void run_sb_stb_batch_fenced(uint8_t (*own)[LINE_STRIDE],
                                    uint8_t (*other)[LINE_STRIDE],
                                    const uint8_t *perm, uint32_t *out, uint32_t n,
                                    uint32_t *stb0, uint32_t *stb1)
{
    for (uint32_t i = 0; i < n; i++) {
        uint32_t idx = perm[i];
        out[i] = do_sb_stb_word((uint32_t *)&own[idx][0],
                                (const uint32_t *)&other[idx][0],
                                stb0, stb1, 1);
    }
}

__attribute__((noinline))
static void run_sb_byte_batch_raw(uint8_t (*own)[LINE_STRIDE],
                                  uint8_t (*other)[LINE_STRIDE],
                                  const uint8_t *perm, uint32_t *out, uint32_t n,
                                  uint32_t *stb0, uint32_t *stb1)
{
    for (uint32_t i = 0; i < n; i++) {
        uint32_t idx = perm[i];
        out[i] = do_sb_byte(&own[idx][0], &other[idx][0], stb0, stb1, 0);
    }
}

__attribute__((noinline))
static void run_sb_byte_batch_fenced(uint8_t (*own)[LINE_STRIDE],
                                     uint8_t (*other)[LINE_STRIDE],
                                     const uint8_t *perm, uint32_t *out, uint32_t n,
                                     uint32_t *stb0, uint32_t *stb1)
{
    for (uint32_t i = 0; i < n; i++) {
        uint32_t idx = perm[i];
        out[i] = do_sb_byte(&own[idx][0], &other[idx][0], stb0, stb1, 1);
    }
}

__attribute__((noinline))
static void run_mp_writer_batch(uint8_t (*x_base)[LINE_STRIDE],
                                uint8_t (*y_base)[LINE_STRIDE],
                                const uint8_t *perm, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) {
        uint32_t idx = perm[i];
        do_mp_write((uint32_t *)&x_base[idx][0],
                    (uint32_t *)&y_base[idx][0]);
    }
}

__attribute__((noinline))
static void run_mp_reader_batch_raw(uint8_t (*y_base)[LINE_STRIDE],
                                    uint8_t (*x_base)[LINE_STRIDE],
                                    const uint8_t *perm,
                                    uint32_t *out_y, uint32_t *out_x, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) {
        uint32_t idx = perm[i];
        do_mp_read((const uint32_t *)&y_base[idx][0],
                   (const uint32_t *)&x_base[idx][0],
                   &out_y[i], &out_x[i], 0);
    }
}

__attribute__((noinline))
static void run_mp_reader_batch_fenced(uint8_t (*y_base)[LINE_STRIDE],
                                       uint8_t (*x_base)[LINE_STRIDE],
                                       const uint8_t *perm,
                                       uint32_t *out_y, uint32_t *out_x, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) {
        uint32_t idx = perm[i];
        do_mp_read((const uint32_t *)&y_base[idx][0],
                   (const uint32_t *)&x_base[idx][0],
                   &out_y[i], &out_x[i], 1);
    }
}

/* ---------- Shared arena, synchronization, and harness ---------- */

struct arena_data {
    uint8_t x[BATCH_SIZE][LINE_STRIDE];
    uint8_t pad1[1024];
    uint8_t y[BATCH_SIZE][LINE_STRIDE];
    uint8_t pad2[1024];
    uint8_t stb_a[LINE_STRIDE];
    uint8_t pad_stb[1024];
    uint8_t stb_b[LINE_STRIDE];
    uint8_t pad_out[1024];
    uint32_t out0[BATCH_SIZE];
    uint8_t pad3[128];
    uint32_t out1[BATCH_SIZE];
    uint8_t pad4[128];
    uint32_t out1_b[BATCH_SIZE];
};

static _Alignas(4096) struct arena_data arena;

struct align_flag {
    uint32_t val;
    uint8_t pad[60];
};

static _Alignas(64) struct align_flag bar0;
static _Alignas(64) struct align_flag bar1;
static _Alignas(64) struct align_flag stress_ready[2];
static _Alignas(64) uint32_t stress_stop;

static _Alignas(64) uint8_t perm2[2 * BATCH_SIZE];
static _Alignas(4096) uint8_t stress_buf[2][STRESS_BYTES];

static uint32_t cpus[4], ncpus, iterations, num_batches, fenced, mode, stress;
static uint32_t num_stressors;

static uint32_t get_available_cpus(uint32_t *out_cpus, uint32_t max_cpus)
{
    cpu_set_t avail;
    uint32_t n = 0;
    CPU_ZERO(&avail);
    if (sched_getaffinity(0, sizeof(avail), &avail) != 0) {
        perror("sched_getaffinity");
        exit(2);
    }
    for (uint32_t cpu = 0; cpu < CPU_SETSIZE && n < max_cpus; cpu++) {
        if (CPU_ISSET(cpu, &avail)) {
            out_cpus[n++] = cpu;
        }
    }
    return n;
}

static void pin_to_cpu(uint32_t cpu)
{
    cpu_set_t set;
    CPU_ZERO(&set);
    CPU_SET(cpu, &set);
    if (sched_setaffinity(0, sizeof(set), &set) != 0) {
        perror("sched_setaffinity");
        exit(2);
    }
}

static uint32_t parse_u32(const char *s)
{
    char *end = NULL;
    unsigned long v;
    if (!s || s[0] < '0' || s[0] > '9') {
        fprintf(stderr, "ERROR: invalid numeric argument: %s\n", s ? s : "(null)");
        exit(2);
    }
    errno = 0;
    v = strtoul(s, &end, 10);
    if (errno || !end || *end != '\0' || v > 100000000UL) {
        fprintf(stderr, "ERROR: numeric argument out of range: %s\n", s);
        exit(2);
    }
    return (uint32_t)v;
}

static void init_perm(void)
{
    uint32_t state = 0x2468ace1u;
    for (uint32_t i = 0; i < BATCH_SIZE; i++) {
        perm2[i] = (uint8_t)i;
    }
    for (uint32_t i = BATCH_SIZE - 1; i > 0; i--) {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        uint32_t j = state % (i + 1u);
        uint8_t tmp = perm2[i];
        perm2[i] = perm2[j];
        perm2[j] = tmp;
    }
    for (uint32_t i = 0; i < BATCH_SIZE; i++) {
        perm2[BATCH_SIZE + i] = perm2[i];
    }
}

static inline void delay_cycles(uint32_t count)
{
    if (!count) {
        return;
    }
    __asm__ volatile(
        "1:\n\t"
        "addi %[c], %[c], -1\n\t"
        "bnez %[c], 1b\n\t"
        : [c] "+r" (count));
}

/* Monotonic >= rendezvous prevents ahead-thread overwrite across batches. */
static inline void sync_worker0(uint32_t seq)
{
    __atomic_store_n(&bar0.val, seq, __ATOMIC_RELEASE);
    while (__atomic_load_n(&bar1.val, __ATOMIC_ACQUIRE) < seq) {
        __asm__ volatile("" ::: "memory");
    }
}

static inline void sync_worker1(uint32_t seq)
{
    __atomic_store_n(&bar1.val, seq, __ATOMIC_RELEASE);
    while (__atomic_load_n(&bar0.val, __ATOMIC_ACQUIRE) < seq) {
        __asm__ volatile("" ::: "memory");
    }
}

static inline void prime_lines(uint8_t lines[BATCH_SIZE][LINE_STRIDE])
{
    for (uint32_t i = 0; i < BATCH_SIZE; i++) {
        __atomic_store_n((uint32_t *)&lines[i][0], 0u, __ATOMIC_RELAXED);
    }
}

static void *stressor_fn(void *arg)
{
    uint32_t sid = (uint32_t)(uintptr_t)arg;
    pin_to_cpu(cpus[2u + sid]);
    __atomic_store_n(&stress_ready[sid].val, 1u, __ATOMIC_RELEASE);

    uint32_t val = sid + 1u;
    uint8_t *buf = stress_buf[sid];
    while (!__atomic_load_n(&stress_stop, __ATOMIC_RELAXED)) {
        for (uint32_t off = 0; off < STRESS_BYTES; off += LINE_STRIDE) {
            __atomic_store_n((uint32_t *)(buf + off), val++, __ATOMIC_RELAXED);
            if ((off & 4095u) == 0 &&
                __atomic_load_n(&stress_stop, __ATOMIC_RELAXED)) {
                break;
            }
        }
    }
    return NULL;
}

static void *worker1_fn(void *arg)
{
    (void)arg;
    pin_to_cpu(cpus[1]);
    uint32_t *stb_b = (uint32_t *)&arena.stb_b[0];
    uint32_t *stb_a = (uint32_t *)&arena.stb_a[0];

    for (uint32_t b = 0; b < num_batches; b++) {
        uint32_t count = iterations - b * BATCH_SIZE;
        if (count > BATCH_SIZE) {
            count = BATCH_SIZE;
        }
        const uint8_t *perm = perm2 + (b & (BATCH_SIZE - 1u));

        /* Inverse priming: W1 owns x[] (HOT in W1, COLD in W0). */
        prime_lines(arena.x);
        sync_worker1(2u * b + 1u);

        if (b & 1u) {
            delay_cycles(((b >> 1) & 15u) * 2u);
        }

        if (mode == MODE_SB) {
            if (fenced) {
                run_sb_batch_fenced(arena.y, arena.x, perm, arena.out1, count);
            } else {
                run_sb_batch_raw(arena.y, arena.x, perm, arena.out1, count);
            }
        } else if (mode == MODE_SB_STB) {
            if (fenced) {
                run_sb_stb_batch_fenced(arena.y, arena.x, perm, arena.out1,
                                        count, stb_b, stb_a);
            } else {
                run_sb_stb_batch_raw(arena.y, arena.x, perm, arena.out1,
                                     count, stb_b, stb_a);
            }
        } else if (mode == MODE_SB_BYTE) {
            if (fenced) {
                run_sb_byte_batch_fenced(arena.y, arena.x, perm, arena.out1,
                                         count, stb_b, stb_a);
            } else {
                run_sb_byte_batch_raw(arena.y, arena.x, perm, arena.out1,
                                      count, stb_b, stb_a);
            }
        } else {
            if (fenced) {
                run_mp_reader_batch_fenced(arena.y, arena.x, perm,
                                           arena.out1, arena.out1_b, count);
            } else {
                run_mp_reader_batch_raw(arena.y, arena.x, perm,
                                        arena.out1, arena.out1_b, count);
            }
        }

        sync_worker1(2u * b + 2u);
    }
    return NULL;
}

int main(int argc, char **argv)
{
    pthread_t w1_thread;
    pthread_t stress_threads[2];

    if (argc != 4 && argc != 5) {
        fprintf(stderr,
                "usage: %s {sb|sb_stb|sb_byte|mp} {0|1} ITERATIONS [stress=0|1]\n",
                argc > 0 ? argv[0] : "zalasr_litmus");
        return 2;
    }

    if (strcmp(argv[1], "sb") == 0) {
        mode = MODE_SB;
    } else if (strcmp(argv[1], "sb_stb") == 0) {
        mode = MODE_SB_STB;
    } else if (strcmp(argv[1], "sb_byte") == 0) {
        mode = MODE_SB_BYTE;
    } else if (strcmp(argv[1], "mp") == 0) {
        mode = MODE_MP;
    } else {
        fprintf(stderr, "ERROR: unknown mode %s\n", argv[1]);
        return 2;
    }

    fenced = parse_u32(argv[2]);
    iterations = parse_u32(argv[3]);
    stress = (argc == 5) ? parse_u32(argv[4]) : 0u;
    if (fenced > 1u || stress > 1u || iterations == 0u) {
        fprintf(stderr, "ERROR: argument out of range\n");
        return 2;
    }

    ncpus = get_available_cpus(cpus, 4u);
    if (ncpus < 2u) {
        fprintf(stderr, "ERROR: allow at least 2 CPUs\n");
        return 2;
    }

    num_batches = (iterations + BATCH_SIZE - 1u) / BATCH_SIZE;
    init_perm();

    if (stress && ncpus >= 3u) {
        num_stressors = (ncpus >= 4u) ? 2u : 1u;
        for (uint32_t sid = 0; sid < num_stressors; sid++) {
            if (pthread_create(&stress_threads[sid], NULL, stressor_fn,
                               (void *)(uintptr_t)sid) != 0) {
                perror("pthread_create stressor");
                return 2;
            }
            while (!__atomic_load_n(&stress_ready[sid].val, __ATOMIC_ACQUIRE)) {
                __asm__ volatile("" ::: "memory");
            }
        }
    }

    if (pthread_create(&w1_thread, NULL, worker1_fn, NULL) != 0) {
        perror("pthread_create worker1");
        return 2;
    }
    pin_to_cpu(cpus[0]);

    uint32_t *stb_a = (uint32_t *)&arena.stb_a[0];
    uint32_t *stb_b = (uint32_t *)&arena.stb_b[0];
    uint32_t counts[4] = {0};

    for (uint32_t b = 0; b < num_batches; b++) {
        uint32_t count = iterations - b * BATCH_SIZE;
        if (count > BATCH_SIZE) {
            count = BATCH_SIZE;
        }
        const uint8_t *perm = perm2 + (b & (BATCH_SIZE - 1u));

        /* Inverse priming: W0 owns y[] (HOT in W0, COLD in W1). */
        prime_lines(arena.y);
        sync_worker0(2u * b + 1u);

        if (!(b & 1u)) {
            delay_cycles(((b >> 1) & 15u) * 2u);
        }

        if (mode == MODE_SB) {
            if (fenced) {
                run_sb_batch_fenced(arena.x, arena.y, perm, arena.out0, count);
            } else {
                run_sb_batch_raw(arena.x, arena.y, perm, arena.out0, count);
            }
        } else if (mode == MODE_SB_STB) {
            if (fenced) {
                run_sb_stb_batch_fenced(arena.x, arena.y, perm, arena.out0,
                                        count, stb_a, stb_b);
            } else {
                run_sb_stb_batch_raw(arena.x, arena.y, perm, arena.out0,
                                     count, stb_a, stb_b);
            }
        } else if (mode == MODE_SB_BYTE) {
            if (fenced) {
                run_sb_byte_batch_fenced(arena.x, arena.y, perm, arena.out0,
                                         count, stb_a, stb_b);
            } else {
                run_sb_byte_batch_raw(arena.x, arena.y, perm, arena.out0,
                                      count, stb_a, stb_b);
            }
        } else {
            run_mp_writer_batch(arena.x, arena.y, perm, count);
        }

        sync_worker0(2u * b + 2u);

        for (uint32_t k = 0; k < count; k++) {
            uint32_t a = (mode == MODE_MP) ? arena.out1[k] : arena.out0[k];
            uint32_t c = (mode == MODE_MP) ? arena.out1_b[k] : arena.out1[k];
            if (a > 1u || c > 1u) {
                fprintf(stderr, "ERROR: observation outside {0,1}: %u %u\n",
                        (unsigned int)a, (unsigned int)c);
                return 2;
            }
            counts[2u * a + c]++;
        }
    }

    pthread_join(w1_thread, NULL);
    if (num_stressors) {
        __atomic_store_n(&stress_stop, 1u, __ATOMIC_RELEASE);
        for (uint32_t sid = 0; sid < num_stressors; sid++) {
            pthread_join(stress_threads[sid], NULL);
        }
    }

    const char *kind = fenced ? "CTRL (+fence) " : "RAW (no fence)";
    const char *stress_str = num_stressors ? "on " : "off";
    const char *forb_name = (mode == MODE_MP) ? "10" : "00";
    uint32_t forb = counts[(mode == MODE_MP) ? 2u : 0u];
    double pct = (double)forb * 100.0 / (double)iterations;
    const char *verdict;
    if (fenced) {
        verdict = forb ? "==> UNEXPECTED (CHECK ENV!)" : "==> OK (ordered)";
    } else {
        verdict = forb ? "==> REORDERED (BUG HIT)" : "==> not observed";
    }

    printf("[%-7s | %s | stress=%s | N=%-7u] forbidden(%s)=%-6u (%5.2f%%) "
           "[00:%-6u 01:%-6u 10:%-6u 11:%-6u] %s\n",
           argv[1], kind, stress_str, (unsigned int)iterations,
           forb_name, (unsigned int)forb, pct,
           (unsigned int)counts[0], (unsigned int)counts[1],
           (unsigned int)counts[2], (unsigned int)counts[3],
           verdict);
    fflush(stdout);
    return 0;
}
