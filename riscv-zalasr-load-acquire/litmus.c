/*
 * Store-buffering litmus probe for RISC-V Zalasr lw.aqrl ordering.
 * Usage: litmus [ITERATIONS]   (default: 200000)
 */
#define _GNU_SOURCE
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#define BATCH 128u

#if defined(__riscv)
#if __riscv_xlen == 64
#define TARGET_NAME "rv64"
#else
#define TARGET_NAME "rv32"
#endif
static inline uint32_t load_tested(const uint32_t *addr)
{
    uint32_t val;
    __asm__ volatile(".insn r 0x2f, 2, 0x1b, %0, %1, x0"
                     : "=r"(val) : "r"(addr) : "memory");
    return val;
}
#else
#if defined(__aarch64__)
#define TARGET_NAME "aarch64"
#elif defined(__arm__)
#define TARGET_NAME "armv7"
#elif defined(__x86_64__)
#define TARGET_NAME "x86_64"
#else
#define TARGET_NAME "native"
#endif
static inline uint32_t load_tested(const uint32_t *addr)
{
    __atomic_signal_fence(__ATOMIC_SEQ_CST);
    return __atomic_load_n(addr, __ATOMIC_RELAXED);
}
#endif

#ifndef CACHELINE_SIZE
#ifdef __GCC_DESTRUCTIVE_SIZE
#define CACHELINE_SIZE __GCC_DESTRUCTIVE_SIZE
#else
#define CACHELINE_SIZE 64
#endif
#endif

struct cell {
    _Alignas(CACHELINE_SIZE) uint32_t val;
};

static struct cell x[BATCH], y[BATCH];
static _Alignas(CACHELINE_SIZE) uint32_t out0[BATCH], out1[BATCH];
static struct cell bar0, bar1;
static uint32_t cpus[2], iterations, num_batches;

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

static inline void sync_peer(struct cell *mine, const struct cell *theirs,
                             uint32_t seq)
{
    __atomic_store_n(&mine->val, seq, __ATOMIC_RELEASE);
    while (__atomic_load_n(&theirs->val, __ATOMIC_ACQUIRE) < seq) {
    }
}

static inline void prime_lines(struct cell *lines, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) {
        __atomic_store_n(&lines[i].val, 0u, __ATOMIC_RELAXED);
    }
}

__attribute__((noinline))
static void sb_raw(struct cell *own, const struct cell *other,
                   uint32_t *out, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) {
        __atomic_store_n(&own[i].val, 1u, __ATOMIC_RELAXED);
        out[i] = load_tested(&other[i].val);
    }
}

__attribute__((noinline))
static void sb_ctrl(struct cell *own, const struct cell *other,
                    uint32_t *out, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) {
        __atomic_store_n(&own[i].val, 1u, __ATOMIC_RELAXED);
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        out[i] = load_tested(&other[i].val);
    }
}

static void *worker1_fn(void *arg)
{
    int use_fence = (int)(uintptr_t)arg;
    pin_to_cpu(cpus[1]);

    for (uint32_t b = 0; b < num_batches; b++) {
        uint32_t n = iterations - b * BATCH;
        if (n > BATCH) {
            n = BATCH;
        }
        prime_lines(x, n);
        sync_peer(&bar1, &bar0, 2u * b + 1u);
        if (use_fence) {
            sb_ctrl(y, x, out1, n);
        } else {
            sb_raw(y, x, out1, n);
        }
        sync_peer(&bar1, &bar0, 2u * b + 2u);
    }
    return NULL;
}

static void run_phase(int use_fence)
{
    pthread_t w1;
    uint32_t counts[4] = {0};

    bar0.val = 0;
    bar1.val = 0;
    if (pthread_create(&w1, NULL, worker1_fn,
                       (void *)(uintptr_t)use_fence) != 0) {
        perror("pthread_create");
        exit(2);
    }
    pin_to_cpu(cpus[0]);

    for (uint32_t b = 0; b < num_batches; b++) {
        uint32_t n = iterations - b * BATCH;
        if (n > BATCH) {
            n = BATCH;
        }
        prime_lines(y, n);
        sync_peer(&bar0, &bar1, 2u * b + 1u);
        if (use_fence) {
            sb_ctrl(x, y, out0, n);
        } else {
            sb_raw(x, y, out0, n);
        }
        sync_peer(&bar0, &bar1, 2u * b + 2u);

        for (uint32_t k = 0; k < n; k++) {
            uint32_t a = out0[k], c = out1[k];
            if (a > 1u || c > 1u) {
                fprintf(stderr, "ERROR: unexpected value %u %u\n", a, c);
                exit(2);
            }
            counts[2u * a + c]++;
        }
    }

    pthread_join(w1, NULL);

    uint32_t forb = counts[0];
    double pct = (double)forb * 100.0 / (double)iterations;
    const char *verdict = use_fence
        ? (forb ? "UNEXPECTED" : "OK (ordered)")
        : (forb ? "REORDERED" : "not observed");
    printf("[%-7s | %-4s | N=%-7u] forbidden(00)=%-6u (%5.2f%%) "
           "[00:%-6u 01:%-6u 10:%-6u 11:%-6u] ==> %s\n",
           TARGET_NAME, use_fence ? "CTRL" : "RAW", iterations,
           forb, pct, counts[0], counts[1], counts[2], counts[3], verdict);
}

int main(int argc, char **argv)
{
    if (argc > 2) {
        fprintf(stderr, "usage: %s [ITERATIONS]\n", argv[0]);
        return 2;
    }
    iterations = 200000u;
    if (argc == 2) {
        char *end = NULL;
        errno = 0;
        unsigned long v = strtoul(argv[1], &end, 10);
        if (errno || !end || *end != '\0' || argv[1][0] < '0' ||
            argv[1][0] > '9' || v == 0 || v > 100000000UL) {
            fprintf(stderr, "ERROR: invalid iterations: %s\n", argv[1]);
            return 2;
        }
        iterations = (uint32_t)v;
    }

    cpu_set_t avail;
    CPU_ZERO(&avail);
    if (sched_getaffinity(0, sizeof(avail), &avail) != 0) {
        perror("sched_getaffinity");
        return 2;
    }
    uint32_t ncpus = 0;
    for (uint32_t cpu = 0; cpu < CPU_SETSIZE && ncpus < 2u; cpu++) {
        if (CPU_ISSET(cpu, &avail)) {
            cpus[ncpus++] = cpu;
        }
    }
    if (ncpus < 2u) {
        fprintf(stderr, "ERROR: need at least 2 CPUs\n");
        return 2;
    }

    num_batches = (iterations + BATCH - 1u) / BATCH;
    run_phase(0);
    run_phase(1);
    return 0;
}
