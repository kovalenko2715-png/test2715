// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT
//
// Linked into every executable and shared library of a GCC ThreadSanitizer build on Linux
// (JasperSanitizers.cmake): glibc calls GCC 11's TSan runtime does not intercept, sent to ones it
// does. A binary's own definition comes before libc's, so these take every such call.
// - pthread_cond_clockwait, pthread_mutex_clocklock: libstdc++ calls them for every steady-clock
//   wait (condition_variable::wait_for and wait_until, timed_mutex::try_lock_for). TSan missed the
//   unlock and relock inside the wait, or the lock, and reported double locks and races that cannot
//   happen. They become pthread_cond_timedwait and pthread_mutex_timedlock, the deadline moved onto
//   the realtime clock, which libstdc++'s condition variables are made with (a clock step during
//   the wait only shortens or stretches it).
// - __longjmp_chk, _longjmp: with _FORTIFY_SOURCE, which Ubuntu's GCC defines from -O1, longjmp,
//   _longjmp and siglongjmp all compile to __longjmp_chk. TSan never unwound its shadow stack on a
//   jump, so every Lua error and yield (ldo.c) and every fault CrashGuard recovered left frames on
//   it: each stack it recorded grew (10,000 suspended coroutines held 15 GB of them), the shadow
//   stack ran past its end (a SEGV inside TSan), and a handler left by siglongjmp stayed "inside a
//   signal". They become longjmp, which jumps the same way (it restores a mask sigsetjmp saved).
// Built without instrumentation and without _FORTIFY_SOURCE (its longjmp would be __longjmp_chk).

#define _GNU_SOURCE
#include <errno.h>
#include <pthread.h>
#include <setjmp.h>
#include <stdint.h>
#include <time.h>

// false for a clock glibc's clock variants refuse (EINVAL there too)
static int je_tsan_realtime_deadline(clockid_t clock, const struct timespec* abstime, struct timespec* out){
    if (clock == CLOCK_REALTIME) {
        *out = *abstime;
        return 1;
    }
    if (clock != CLOCK_MONOTONIC) return 0;
    struct timespec now, realNow;
    clock_gettime(CLOCK_MONOTONIC, &now);
    clock_gettime(CLOCK_REALTIME, &realNow);
    int64_t sec = (int64_t)abstime->tv_sec - (int64_t)now.tv_sec;
    int64_t nsec = (int64_t)abstime->tv_nsec - (int64_t)now.tv_nsec + (int64_t)realNow.tv_nsec;
    while (nsec < 0) { nsec += 1000000000; sec -= 1; }
    while (nsec >= 1000000000) { nsec -= 1000000000; sec += 1; }
    // time_point::max() and the like: the latest deadline time_t holds
    if (__builtin_add_overflow(realNow.tv_sec, sec, &out->tv_sec)) {
        out->tv_sec = sec < 0 ? 0 : (time_t)INT64_MAX;
        nsec = 0;
    }
    out->tv_nsec = (long)nsec;
    return 1;
}

int pthread_cond_clockwait(pthread_cond_t* cond, pthread_mutex_t* mutex, clockid_t clock, const struct timespec* abstime){
    struct timespec deadline;
    if (!je_tsan_realtime_deadline(clock, abstime, &deadline)) return EINVAL;
    return pthread_cond_timedwait(cond, mutex, &deadline);
}

int pthread_mutex_clocklock(pthread_mutex_t* mutex, clockid_t clock, const struct timespec* abstime){
    struct timespec deadline;
    if (!je_tsan_realtime_deadline(clock, abstime, &deadline)) return EINVAL;
    return pthread_mutex_timedlock(mutex, &deadline);
}

__attribute__((noreturn)) void __longjmp_chk(struct __jmp_buf_tag env[1], int val){
    longjmp(env, val);
}

__attribute__((noreturn)) void _longjmp(struct __jmp_buf_tag env[1], int val){
    longjmp(env, val);
}
