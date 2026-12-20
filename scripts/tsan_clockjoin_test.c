#define _GNU_SOURCE
#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>

int pthread_clockjoin_np(pthread_t thread, void **retval, clockid_t clockid,
                         const struct timespec *abstime);

static atomic_int stop = 0;

static void *spin(void *arg) {
    (void)arg;
    while (!atomic_load(&stop)) {
    }
    return (void *)0x2222;
}

static void *quick(void *arg) {
    (void)arg;
    return (void *)0x1234;
}

static void expired(struct timespec *ts) {
    clock_gettime(CLOCK_MONOTONIC, ts);
    ts->tv_sec -= 10;
}

int main(void) {
    struct timespec past;
    expired(&past);

    // An expired deadline still collects a thread that has already finished.
    pthread_t finished;
    if (pthread_create(&finished, NULL, quick, NULL) != 0)
        return 1;
    usleep(50000);
    void *result = NULL;
    if (pthread_clockjoin_np(finished, &result, CLOCK_MONOTONIC, &past) != 0 ||
        result != (void *)0x1234) {
        fprintf(stderr, "expired deadline did not collect a finished thread\n");
        return 2;
    }

    // An expired deadline reports ETIMEDOUT while the thread still runs.
    pthread_t running;
    if (pthread_create(&running, NULL, spin, NULL) != 0)
        return 3;
    const int timedOut = pthread_clockjoin_np(running, NULL, CLOCK_MONOTONIC, &past);
    if (timedOut != ETIMEDOUT) {
        fprintf(stderr, "expired deadline returned %d instead of ETIMEDOUT\n", timedOut);
        return 4;
    }
    atomic_store(&stop, 1);
    result = NULL;
    if (pthread_join(running, &result) != 0 || result != (void *)0x2222)
        return 5;

    // A future deadline blocks and joins normally.
    pthread_t waiting;
    if (pthread_create(&waiting, NULL, quick, NULL) != 0)
        return 6;
    struct timespec future;
    clock_gettime(CLOCK_MONOTONIC, &future);
    future.tv_sec += 5;
    result = NULL;
    if (pthread_clockjoin_np(waiting, &result, CLOCK_MONOTONIC, &future) != 0 ||
        result != (void *)0x1234)
        return 7;

    puts("clockjoin self-test ok");
    return 0;
}
