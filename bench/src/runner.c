#include "runner.h"

#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

struct worker_ctx {
    atomic_bool *stop_flag;
    int32_t cpu_id;
    uint64_t count;
};

static bool apply_cpu_affinity(int32_t cpu_id, bool verbose);
static bool apply_rt_policy(int32_t prio, bool strict_rt, bool verbose, bool *rt_active);
static bool start_worker(pthread_t *tid, struct worker_ctx *wctx);
static void *worker_loop(void *arg);
static uint64_t run_syscall_burst(uint64_t count);
static bool run_periodic_loop(const struct workload_config *cfg, uint64_t *samples);
static void add_ns_to_timespec(struct timespec *ts, uint64_t add_ns);
static double timeval_diff_sec(struct timeval start, struct timeval end);

bool runner_wait_for_start(void) {
    sigset_t mask;
    sigemptyset(&mask);
    sigaddset(&mask, SIGUSR1);

    /* Mask before printing READY so SIGUSR1 cannot arrive before sigwait. */
    if (pthread_sigmask(SIG_BLOCK, &mask, NULL) != 0) {
        fprintf(stderr, "ERROR: failed to mask SIGUSR1: %s\n", strerror(errno));
        return false;
    }

    fprintf(stderr, "READY %ld\n", (long)getpid());
    fflush(stderr);

    int sig = 0;
    if (sigwait(&mask, &sig) != 0) {
        fprintf(stderr, "ERROR: sigwait failed: %s\n", strerror(errno));
        return false;
    }
    return true;
}

bool runner_execute(const struct workload_config *cfg, struct runner_result *out) {
    if (cfg == NULL || out == NULL) {
        return false;
    }
    memset(out, 0, sizeof(*out));

    bool has_periodic = (cfg->mode == WORKLOAD_MODE_PERIODIC || cfg->mode == WORKLOAD_MODE_MIXED);
    uint64_t *scratch = NULL;
    if (has_periodic) {
        out->raw_samples = calloc(cfg->samples, sizeof(uint64_t));
        scratch = calloc(cfg->samples, sizeof(uint64_t));
        if (out->raw_samples == NULL || scratch == NULL) {
            fprintf(stderr, "ERROR: failed to allocate sample buffers\n");
            free(scratch);
            runner_result_free(out);
            return false;
        }
        out->raw_samples_count = cfg->samples;
    }

    if (!apply_cpu_affinity(cfg->cpu, cfg->verbose)) {
        free(scratch);
        runner_result_free(out);
        return false;
    }

    atomic_bool stop_worker = false;
    pthread_t worker_tid;
    struct worker_ctx wctx = {.stop_flag = &stop_worker, .cpu_id = cfg->worker_cpu, .count = 0U};
    bool worker_started = false;

    if (cfg->mode == WORKLOAD_MODE_MIXED) {
        if (!start_worker(&worker_tid, &wctx)) {
            free(scratch);
            runner_result_free(out);
            return false;
        }
        worker_started = true;
    }

    if (!apply_rt_policy(cfg->rt_prio, cfg->strict_rt, cfg->verbose, &out->rt_active)) {
        if (worker_started) {
            atomic_store_explicit(&stop_worker, true, memory_order_relaxed);
            pthread_join(worker_tid, NULL);
        }
        free(scratch);
        runner_result_free(out);
        return false;
    }

    struct timespec wall_start;
    struct timespec wall_end;
    struct rusage ru_start;
    struct rusage ru_end;
    clock_gettime(CLOCK_MONOTONIC, &wall_start);
    getrusage(RUSAGE_SELF, &ru_start);

    bool run_ok = true;
    if (cfg->mode == WORKLOAD_MODE_SYSCALL) {
        out->syscalls_executed = run_syscall_burst(cfg->syscalls);
    } else {
        run_ok = run_periodic_loop(cfg, out->raw_samples);
    }

    if (worker_started) {
        atomic_store_explicit(&stop_worker, true, memory_order_relaxed);
        pthread_join(worker_tid, NULL);
        out->syscalls_executed = wctx.count;
    }

    getrusage(RUSAGE_SELF, &ru_end);
    clock_gettime(CLOCK_MONOTONIC, &wall_end);

    if (!run_ok) {
        free(scratch);
        runner_result_free(out);
        return false;
    }

    uint64_t wall_ns = 0U;
    if (stats_timespec_diff_ns(wall_start, wall_end, &wall_ns) != STATS_OK) {
        free(scratch);
        runner_result_free(out);
        return false;
    }
    out->wall_ms = (double)wall_ns / 1e6;
    out->user_s = timeval_diff_sec(ru_start.ru_utime, ru_end.ru_utime);
    out->sys_s = timeval_diff_sec(ru_start.ru_stime, ru_end.ru_stime);

    if (has_periodic) {
        uint64_t deadline_ns = cfg->deadline_us * 1000ULL;
        stats_status_t st = stats_compute(out->raw_samples, out->raw_samples_count, scratch,
                                          deadline_ns, &out->jitter_stats);
        if (st != STATS_OK) {
            fprintf(stderr, "ERROR: stats_compute failed: %s\n", stats_status_str(st));
            free(scratch);
            runner_result_free(out);
            return false;
        }
    }

    free(scratch);
    return true;
}

void runner_result_free(struct runner_result *result) {
    if (result == NULL) {
        return;
    }
    free(result->raw_samples);
    result->raw_samples = NULL;
    result->raw_samples_count = 0U;
}

static bool apply_cpu_affinity(int32_t cpu_id, bool verbose) {
    if (cpu_id == WORKLOAD_CPU_UNPINNED) {
        return true;
    }
    cpu_set_t set;
    CPU_ZERO(&set);
    /* Explicit size_t cast avoids -Wsign-conversion inside glibc CPU_SET macro. */
    CPU_SET((size_t)cpu_id, &set);
    if (sched_setaffinity(0, sizeof(set), &set) != 0) {
        fprintf(stderr, "ERROR: sched_setaffinity(cpu=%d) failed: %s\n", cpu_id, strerror(errno));
        return false;
    }
    if (verbose) {
        fprintf(stderr, "INFO: pinned thread to CPU %d\n", cpu_id);
    }
    return true;
}

static bool apply_rt_policy(int32_t prio, bool strict_rt, bool verbose, bool *rt_active) {
    *rt_active = false;
    if (prio <= 0) {
        return true;
    }

    struct sched_param sp = {.sched_priority = prio};
    if (sched_setscheduler(0, SCHED_FIFO, &sp) != 0) {
        if (strict_rt) {
            fprintf(stderr, "ERROR: SCHED_FIFO(prio=%d) failed: %s\n", prio, strerror(errno));
            return false;
        }
        fprintf(stderr, "WARN: SCHED_FIFO(prio=%d) unavailable (%s), using SCHED_OTHER\n", prio,
                strerror(errno));
        return true;
    }

    if (mlockall(MCL_CURRENT | MCL_FUTURE) != 0) {
        if (strict_rt) {
            fprintf(stderr, "ERROR: mlockall failed: %s\n", strerror(errno));
            return false;
        }
        fprintf(stderr, "WARN: mlockall failed (%s), continuing with SCHED_FIFO\n",
                strerror(errno));
    }

    *rt_active = true;
    if (verbose) {
        fprintf(stderr, "INFO: SCHED_FIFO active at priority %d\n", prio);
    }
    return true;
}

static bool start_worker(pthread_t *tid, struct worker_ctx *wctx) {
    pthread_attr_t attr;
    if (pthread_attr_init(&attr) != 0) {
        fprintf(stderr, "ERROR: pthread_attr_init failed\n");
        return false;
    }
    /* Keep background syscall worker in SCHED_OTHER even if main elevates to RT. */
    pthread_attr_setinheritsched(&attr, PTHREAD_EXPLICIT_SCHED);
    pthread_attr_setschedpolicy(&attr, SCHED_OTHER);

    if (wctx->cpu_id != WORKLOAD_CPU_UNPINNED) {
        cpu_set_t set;
        CPU_ZERO(&set);
        /* Explicit size_t cast avoids -Wsign-conversion inside glibc CPU_SET macro. */
        CPU_SET((size_t)wctx->cpu_id, &set);
        int aff_rc = pthread_attr_setaffinity_np(&attr, sizeof(set), &set);
        if (aff_rc != 0) {
            fprintf(stderr, "ERROR: pthread_attr_setaffinity_np(cpu=%d) failed: %s\n", wctx->cpu_id,
                    strerror(aff_rc));
            pthread_attr_destroy(&attr);
            return false;
        }
    }

    int rc = pthread_create(tid, &attr, worker_loop, wctx);
    pthread_attr_destroy(&attr);
    if (rc != 0) {
        fprintf(stderr, "ERROR: pthread_create failed: %s\n", strerror(rc));
        return false;
    }
    return true;
}

static void *worker_loop(void *arg) {
    struct worker_ctx *wctx = (struct worker_ctx *)arg;
    volatile long sink = 0;
    uint64_t calls = 0U;
    while (!atomic_load_explicit(wctx->stop_flag, memory_order_relaxed)) {
        sink += syscall(SYS_getpid);
        ++calls;
    }
    (void)sink;
    wctx->count = calls;
    return NULL;
}

static uint64_t run_syscall_burst(uint64_t count) {
    volatile long sink = 0;
    for (uint64_t i = 0; i < count; ++i) {
        sink += syscall(SYS_getpid);
    }
    (void)sink;
    return count;
}

static bool run_periodic_loop(const struct workload_config *cfg, uint64_t *samples) {
    struct timespec target;
    struct timespec actual;
    if (clock_gettime(CLOCK_MONOTONIC, &target) != 0) {
        fprintf(stderr, "ERROR: clock_gettime failed: %s\n", strerror(errno));
        return false;
    }

    uint64_t period_ns = cfg->period_us * 1000ULL;
    size_t total = cfg->warmup + cfg->samples;

    for (size_t i = 0; i < total; ++i) {
        add_ns_to_timespec(&target, period_ns);
        int rc = 0;
        do {
            rc = clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &target, NULL);
        } while (rc == EINTR);

        if (rc != 0) {
            fprintf(stderr, "ERROR: clock_nanosleep failed: %s\n", strerror(rc));
            return false;
        }
        if (clock_gettime(CLOCK_MONOTONIC, &actual) != 0) {
            fprintf(stderr, "ERROR: clock_gettime failed: %s\n", strerror(errno));
            return false;
        }

        if (i >= cfg->warmup) {
            uint64_t jitter_ns = 0U;
            if (stats_timespec_diff_ns(target, actual, &jitter_ns) != STATS_OK) {
                return false;
            }
            samples[i - cfg->warmup] = jitter_ns;
        }
    }
    return true;
}

static void add_ns_to_timespec(struct timespec *ts, uint64_t add_ns) {
    uint64_t total_ns = (uint64_t)ts->tv_nsec + (add_ns % 1000000000ULL);
    ts->tv_sec += (time_t)(add_ns / 1000000000ULL);
    ts->tv_sec += (time_t)(total_ns / 1000000000ULL);
    ts->tv_nsec = (long)(total_ns % 1000000000ULL);
}

static double timeval_diff_sec(struct timeval start, struct timeval end) {
    int64_t us = ((int64_t)end.tv_sec - (int64_t)start.tv_sec) * 1000000LL +
                 ((int64_t)end.tv_usec - (int64_t)start.tv_usec);
    if (us < 0) {
        return 0.0;
    }
    return (double)us / 1e6;
}
