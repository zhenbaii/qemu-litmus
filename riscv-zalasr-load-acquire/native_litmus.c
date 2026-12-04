/*
 * Companion native host baseline for zalasr_litmus (matching log format).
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
    MODE_MP = 2,
};

#if defined(__aarch64__)
#define HOST_ARCH_NAME   "AArch64"
#define FENCE_RAW_LABEL  "RAW (no dmb)  "
#define FENCE_CTRL_LABEL "CTRL (+dmb)   "
#elif defined(__arm__)
#define HOST_ARCH_NAME   "ARMv7"
#define FENCE_RAW_LABEL  "RAW (no dmb)  "
#define FENCE_CTRL_LABEL "CTRL (+dmb)   "
#elif defined(__x86_64__)
#define HOST_ARCH_NAME   "x86_64"
#define FENCE_RAW_LABEL  "RAW (no fence)"
#define FENCE_CTRL_LABEL "CTRL (+mfence)"
#else
#error "Unsupported host architecture for native_litmus.c (supports aarch64, arm, x86_64)"
#endif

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
#if defined(__aarch64__)
    __asm__ volatile(
        "1:\n\t"
        "subs %w[cnt], %w[cnt], #1\n\t"
        "b.ne 1b\n\t"
        : [cnt] "+r" (count)
        :
        : "cc");
#elif defined(__arm__)
    __asm__ volatile(
        "1:\n\t"
        "subs %[cnt], %[cnt], #1\n\t"
        "bne 1b\n\t"
        : [cnt] "+r" (count)
        :
        : "cc");
#elif defined(__x86_64__)
    __asm__ volatile(
        "1:\n\t"
        "subl $1, %[cnt]\n\t"
        "jnz 1b\n\t"
        : [cnt] "+r" (count)
        :
        : "cc");
#endif
}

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

static uint32_t calc_bp(uint32_t part, uint32_t total)
{
    uint32_t rem = part;
    uint32_t bp = 0;
    for (int d = 0; d < 4; d++) {
        rem *= 10u;
        uint32_t digit = rem / total;
        rem %= total;
        bp = bp * 10u + digit;
    }
    return bp;
}

static inline __attribute__((always_inline)) uint32_t
do_sb_word(void *own, const void *other, int use_fence)
{
    uint32_t val;
#if defined(__aarch64__)
    if (use_fence) {
        __asm__ volatile(
            "str %w[one], [%[own]]\n\t"
            "dmb ish\n\t"
            "ldr %w[val], [%[other]]\n\t"
            : [val] "=&r" (val)
            : [one] "r" (1u), [own] "r" (own), [other] "r" (other)
            : "memory");
    } else {
        __asm__ volatile(
            "str %w[one], [%[own]]\n\t"
            "ldr %w[val], [%[other]]\n\t"
            : [val] "=&r" (val)
            : [one] "r" (1u), [own] "r" (own), [other] "r" (other)
            : "memory");
    }
#elif defined(__arm__)
    if (use_fence) {
        __asm__ volatile(
            "str %[one], [%[own]]\n\t"
            "dmb ish\n\t"
            "ldr %[val], [%[other]]\n\t"
            : [val] "=&r" (val)
            : [one] "r" (1u), [own] "r" (own), [other] "r" (other)
            : "memory");
    } else {
        __asm__ volatile(
            "str %[one], [%[own]]\n\t"
            "ldr %[val], [%[other]]\n\t"
            : [val] "=&r" (val)
            : [one] "r" (1u), [own] "r" (own), [other] "r" (other)
            : "memory");
    }
#elif defined(__x86_64__)
    if (use_fence) {
        __asm__ volatile(
            "movl %[one], (%[own])\n\t"
            "mfence\n\t"
            "movl (%[other]), %[val]\n\t"
            : [val] "=&r" (val)
            : [one] "r" (1u), [own] "r" (own), [other] "r" (other)
            : "memory");
    } else {
        __asm__ volatile(
            "movl %[one], (%[own])\n\t"
            "movl (%[other]), %[val]\n\t"
            : [val] "=&r" (val)
            : [one] "r" (1u), [own] "r" (own), [other] "r" (other)
            : "memory");
    }
#endif
    return val;
}

static inline __attribute__((always_inline)) uint32_t
do_sb_stb_word(void *own, const void *other, void *stb0, void *stb1, int use_fence)
{
    uint32_t val;
#if defined(__aarch64__)
    if (use_fence) {
        __asm__ volatile(
            "str %w[one], [%[stb0]]\n\t"
            "str %w[one], [%[stb1]]\n\t"
            "str %w[one], [%[own]]\n\t"
            "dmb ish\n\t"
            "ldr %w[val], [%[other]]\n\t"
            : [val] "=&r" (val)
            : [one] "r" (1u), [own] "r" (own), [other] "r" (other),
              [stb0] "r" (stb0), [stb1] "r" (stb1)
            : "memory");
    } else {
        __asm__ volatile(
            "str %w[one], [%[stb0]]\n\t"
            "str %w[one], [%[stb1]]\n\t"
            "str %w[one], [%[own]]\n\t"
            "ldr %w[val], [%[other]]\n\t"
            : [val] "=&r" (val)
            : [one] "r" (1u), [own] "r" (own), [other] "r" (other),
              [stb0] "r" (stb0), [stb1] "r" (stb1)
            : "memory");
    }
#elif defined(__arm__)
    if (use_fence) {
        __asm__ volatile(
            "str %[one], [%[stb0]]\n\t"
            "str %[one], [%[stb1]]\n\t"
            "str %[one], [%[own]]\n\t"
            "dmb ish\n\t"
            "ldr %[val], [%[other]]\n\t"
            : [val] "=&r" (val)
            : [one] "r" (1u), [own] "r" (own), [other] "r" (other),
              [stb0] "r" (stb0), [stb1] "r" (stb1)
            : "memory");
    } else {
        __asm__ volatile(
            "str %[one], [%[stb0]]\n\t"
            "str %[one], [%[stb1]]\n\t"
            "str %[one], [%[own]]\n\t"
            "ldr %[val], [%[other]]\n\t"
            : [val] "=&r" (val)
            : [one] "r" (1u), [own] "r" (own), [other] "r" (other),
              [stb0] "r" (stb0), [stb1] "r" (stb1)
            : "memory");
    }
#elif defined(__x86_64__)
    if (use_fence) {
        __asm__ volatile(
            "movl %[one], (%[stb0])\n\t"
            "movl %[one], (%[stb1])\n\t"
            "movl %[one], (%[own])\n\t"
            "mfence\n\t"
            "movl (%[other]), %[val]\n\t"
            : [val] "=&r" (val)
            : [one] "r" (1u), [own] "r" (own), [other] "r" (other),
              [stb0] "r" (stb0), [stb1] "r" (stb1)
            : "memory");
    } else {
        __asm__ volatile(
            "movl %[one], (%[stb0])\n\t"
            "movl %[one], (%[stb1])\n\t"
            "movl %[one], (%[own])\n\t"
            "movl (%[other]), %[val]\n\t"
            : [val] "=&r" (val)
            : [one] "r" (1u), [own] "r" (own), [other] "r" (other),
              [stb0] "r" (stb0), [stb1] "r" (stb1)
            : "memory");
    }
#endif
    return val;
}

static inline __attribute__((always_inline)) void
do_mp_write(void *x, void *y)
{
#if defined(__aarch64__)
    __asm__ volatile(
        "str %w[one], [%[xp]]\n\t"
        "dmb ishst\n\t"
        "str %w[one], [%[yp]]\n\t"
        :
        : [one] "r" (1u), [xp] "r" (x), [yp] "r" (y)
        : "memory");
#elif defined(__arm__)
    __asm__ volatile(
        "str %[one], [%[xp]]\n\t"
        "dmb ishst\n\t"
        "str %[one], [%[yp]]\n\t"
        :
        : [one] "r" (1u), [xp] "r" (x), [yp] "r" (y)
        : "memory");
#elif defined(__x86_64__)
    __asm__ volatile(
        "movl %[one], (%[xp])\n\t"
        "sfence\n\t"
        "movl %[one], (%[yp])\n\t"
        :
        : [one] "r" (1u), [xp] "r" (x), [yp] "r" (y)
        : "memory");
#endif
}

static inline __attribute__((always_inline)) void
do_mp_read(const void *y, const void *x, uint32_t *vy, uint32_t *vx, int use_fence)
{
    uint32_t a, b;
#if defined(__aarch64__)
    if (use_fence) {
        __asm__ volatile(
            "ldr %w[a], [%[yp]]\n\t"
            "dmb ish\n\t"
            "ldr %w[b], [%[xp]]\n\t"
            : [a] "=&r" (a), [b] "=&r" (b)
            : [yp] "r" (y), [xp] "r" (x)
            : "memory");
    } else {
        __asm__ volatile(
            "ldr %w[a], [%[yp]]\n\t"
            "ldr %w[b], [%[xp]]\n\t"
            : [a] "=&r" (a), [b] "=&r" (b)
            : [yp] "r" (y), [xp] "r" (x)
            : "memory");
    }
#elif defined(__arm__)
    if (use_fence) {
        __asm__ volatile(
            "ldr %[a], [%[yp]]\n\t"
            "dmb ish\n\t"
            "ldr %[b], [%[xp]]\n\t"
            : [a] "=&r" (a), [b] "=&r" (b)
            : [yp] "r" (y), [xp] "r" (x)
            : "memory");
    } else {
        __asm__ volatile(
            "ldr %[a], [%[yp]]\n\t"
            "ldr %[b], [%[xp]]\n\t"
            : [a] "=&r" (a), [b] "=&r" (b)
            : [yp] "r" (y), [xp] "r" (x)
            : "memory");
    }
#elif defined(__x86_64__)
    if (use_fence) {
        __asm__ volatile(
            "movl (%[yp]), %[a]\n\t"
            "mfence\n\t"
            "movl (%[xp]), %[b]\n\t"
            : [a] "=&r" (a), [b] "=&r" (b)
            : [yp] "r" (y), [xp] "r" (x)
            : "memory");
    } else {
        __asm__ volatile(
            "movl (%[yp]), %[a]\n\t"
            "movl (%[xp]), %[b]\n\t"
            : [a] "=&r" (a), [b] "=&r" (b)
            : [yp] "r" (y), [xp] "r" (x)
            : "memory");
    }
#endif
    *vy = a;
    *vx = b;
}

__attribute__((noinline))
static void sb_batch_raw(uint8_t (*own)[LINE_STRIDE], uint8_t (*other)[LINE_STRIDE],
                         const uint8_t *perm, uint32_t *out, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) {
        uint32_t idx = perm[i];
        out[i] = do_sb_word(&own[idx][0], &other[idx][0], 0);
    }
}

__attribute__((noinline))
static void sb_batch_fenced(uint8_t (*own)[LINE_STRIDE], uint8_t (*other)[LINE_STRIDE],
                            const uint8_t *perm, uint32_t *out, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) {
        uint32_t idx = perm[i];
        out[i] = do_sb_word(&own[idx][0], &other[idx][0], 1);
    }
}

__attribute__((noinline))
static void sb_stb_batch_raw(uint8_t (*own)[LINE_STRIDE], uint8_t (*other)[LINE_STRIDE],
                             const uint8_t *perm, uint32_t *out, uint32_t n,
                             void *stb0, void *stb1)
{
    for (uint32_t i = 0; i < n; i++) {
        uint32_t idx = perm[i];
        out[i] = do_sb_stb_word(&own[idx][0], &other[idx][0], stb0, stb1, 0);
    }
}

__attribute__((noinline))
static void sb_stb_batch_fenced(uint8_t (*own)[LINE_STRIDE], uint8_t (*other)[LINE_STRIDE],
                                const uint8_t *perm, uint32_t *out, uint32_t n,
                                void *stb0, void *stb1)
{
    for (uint32_t i = 0; i < n; i++) {
        uint32_t idx = perm[i];
        out[i] = do_sb_stb_word(&own[idx][0], &other[idx][0], stb0, stb1, 1);
    }
}

__attribute__((noinline))
static void mp_writer_batch(uint8_t (*x_base)[LINE_STRIDE], uint8_t (*y_base)[LINE_STRIDE],
                            const uint8_t *perm, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) {
        uint32_t idx = perm[i];
        do_mp_write(&x_base[idx][0], &y_base[idx][0]);
    }
}

__attribute__((noinline))
static void mp_reader_batch_raw(uint8_t (*y_base)[LINE_STRIDE], uint8_t (*x_base)[LINE_STRIDE],
                                const uint8_t *perm, uint32_t *out_y, uint32_t *out_x,
                                uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) {
        uint32_t idx = perm[i];
        do_mp_read(&y_base[idx][0], &x_base[idx][0], &out_y[i], &out_x[i], 0);
    }
}

__attribute__((noinline))
static void mp_reader_batch_fenced(uint8_t (*y_base)[LINE_STRIDE], uint8_t (*x_base)[LINE_STRIDE],
                                   const uint8_t *perm, uint32_t *out_y, uint32_t *out_x,
                                   uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) {
        uint32_t idx = perm[i];
        do_mp_read(&y_base[idx][0], &x_base[idx][0], &out_y[i], &out_x[i], 1);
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
    for (uint32_t b = 0; b < num_batches; b++) {
        uint32_t count = iterations - b * BATCH_SIZE;
        if (count > BATCH_SIZE) {
            count = BATCH_SIZE;
        }
        const uint8_t *perm = perm2 + (b & (BATCH_SIZE - 1u));

        prime_lines(arena.x);
        sync_worker1(2u * b + 1u);

        if (b & 1u) {
            delay_cycles(((b >> 1) & 15u) * 2u);
        }

        if (mode == MODE_SB) {
            if (fenced) {
                sb_batch_fenced(arena.y, arena.x, perm, arena.out1, count);
            } else {
                sb_batch_raw(arena.y, arena.x, perm, arena.out1, count);
            }
        } else if (mode == MODE_SB_STB) {
            if (fenced) {
                sb_stb_batch_fenced(arena.y, arena.x, perm, arena.out1, count,
                                    arena.stb_b, arena.stb_a);
            } else {
                sb_stb_batch_raw(arena.y, arena.x, perm, arena.out1, count,
                                 arena.stb_b, arena.stb_a);
            }
        } else {
            if (fenced) {
                mp_reader_batch_fenced(arena.y, arena.x, perm,
                                       arena.out1, arena.out1_b, count);
            } else {
                mp_reader_batch_raw(arena.y, arena.x, perm,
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
        fprintf(stderr, "usage: %s {sb|sb_stb|mp} {0|1} ITERATIONS [stress=0|1]\n",
                argc > 0 ? argv[0] : "native_litmus");
        return 2;
    }
    if (strcmp(argv[1], "sb") == 0) {
        mode = MODE_SB;
    } else if (strcmp(argv[1], "sb_stb") == 0) {
        mode = MODE_SB_STB;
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

    cpu_set_t avail;
    CPU_ZERO(&avail);
    if (sched_getaffinity(0, sizeof(avail), &avail) != 0) {
        perror("sched_getaffinity");
        return 2;
    }
    for (uint32_t cpu = 0; cpu < CPU_SETSIZE && ncpus < 4u; cpu++) {
        if (CPU_ISSET(cpu, &avail)) {
            cpus[ncpus++] = cpu;
        }
    }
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

    uint32_t counts[4] = {0};
    for (uint32_t b = 0; b < num_batches; b++) {
        uint32_t count = iterations - b * BATCH_SIZE;
        if (count > BATCH_SIZE) {
            count = BATCH_SIZE;
        }
        const uint8_t *perm = perm2 + (b & (BATCH_SIZE - 1u));

        prime_lines(arena.y);
        sync_worker0(2u * b + 1u);

        if (!(b & 1u)) {
            delay_cycles(((b >> 1) & 15u) * 2u);
        }

        if (mode == MODE_SB) {
            if (fenced) {
                sb_batch_fenced(arena.x, arena.y, perm, arena.out0, count);
            } else {
                sb_batch_raw(arena.x, arena.y, perm, arena.out0, count);
            }
        } else if (mode == MODE_SB_STB) {
            if (fenced) {
                sb_stb_batch_fenced(arena.x, arena.y, perm, arena.out0, count,
                                    arena.stb_a, arena.stb_b);
            } else {
                sb_stb_batch_raw(arena.x, arena.y, perm, arena.out0, count,
                                 arena.stb_a, arena.stb_b);
            }
        } else {
            mp_writer_batch(arena.x, arena.y, perm, count);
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

    const char *kind = fenced ? FENCE_CTRL_LABEL : FENCE_RAW_LABEL;
    const char *stress_str = num_stressors ? "on " : "off";
    const char *forb_name = (mode == MODE_MP) ? "10" : "00";
    uint32_t forb = counts[(mode == MODE_MP) ? 2u : 0u];
    uint32_t bp = calc_bp(forb, iterations);
    const char *verdict;
    if (fenced) {
        verdict = forb ? "==> UNEXPECTED (CHECK ENV!)" : "==> OK (ordered)";
    } else {
        verdict = forb ? "==> REORDERED (HW)" : "==> not observed";
    }

    printf("[%-7s | %-7s | %s | stress=%s | N=%-7u] forbidden(%s)=%-6u (%2u.%02u%%) "
           "[00:%-6u 01:%-6u 10:%-6u 11:%-6u] %s\n",
           HOST_ARCH_NAME, argv[1], kind, stress_str, (unsigned int)iterations,
           forb_name, (unsigned int)forb,
           (unsigned int)(bp / 100u), (unsigned int)(bp % 100u),
           (unsigned int)counts[0], (unsigned int)counts[1],
           (unsigned int)counts[2], (unsigned int)counts[3],
           verdict);
    fflush(stdout);
    return 0;
}
