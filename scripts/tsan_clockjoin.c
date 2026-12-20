#define _GNU_SOURCE
#include <errno.h>
#include <pthread.h>
#include <time.h>

// Qt 6.9+ QThread waits with pthread_clockjoin_np, which ThreadSanitizer does
// not intercept. Translate it to the intercepted pthread_join/timedjoin calls
// so TSan releases the old thread's registry entry before pthread_t reuse.
int pthread_clockjoin_np(pthread_t thread, void **retval, clockid_t clockid,
                         const struct timespec *abstime) {
    if (!abstime)
        return pthread_join(thread, retval);
    struct timespec now;
    if (clock_gettime(clockid, &now) != 0)
        return EINVAL;
    long long remaining = (long long)(abstime->tv_sec - now.tv_sec) * 1000000000LL +
                          (abstime->tv_nsec - now.tv_nsec);
    if (remaining <= 0) {
        const int joined = pthread_tryjoin_np(thread, retval);
        if (joined == 0)
            return 0;
        return joined == EBUSY ? ETIMEDOUT : joined;
    }
    struct timespec realtime;
    if (clock_gettime(CLOCK_REALTIME, &realtime) != 0)
        return EINVAL;
    long long deadline = (long long)realtime.tv_sec * 1000000000LL + realtime.tv_nsec + remaining;
    struct timespec absolute = {(time_t)(deadline / 1000000000LL),
                                (long)(deadline % 1000000000LL)};
    return pthread_timedjoin_np(thread, retval, &absolute);
}
