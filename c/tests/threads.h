/*
 * threads.h - the few functions for threads that the tests need. The library
 * itself needs none.
 */
#ifndef MOXI_TESTS_THREADS_H
#define MOXI_TESTS_THREADS_H

#include <stdio.h>
#include <stdlib.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
typedef HANDLE thread_t;
#else
#include <pthread.h>
typedef pthread_t thread_t;
#endif

typedef struct thread_job {
    void (*fn)(void *ctx, int no);
    void *ctx;
    int no;
} thread_job;

#ifdef _WIN32
static DWORD WINAPI thread_main(LPVOID p)
#else
static void *thread_main(void *p)
#endif
{
    thread_job *j = (thread_job *)p;
    j->fn(j->ctx, j->no);
    return 0;
}

#define MAX_THREADS 64

/* Calls fn(ctx, 0) to fn(ctx, n - 1), each in a thread of its own, and waits for
 * all of them. */
static void run_threads(int n, void (*fn)(void *ctx, int no), void *ctx)
{
    thread_t t[MAX_THREADS];
    thread_job job[MAX_THREADS];
    int i, ok = n <= MAX_THREADS;
    for (i = 0; i < n && ok; i++) {
        job[i].fn = fn;
        job[i].ctx = ctx;
        job[i].no = i;
#ifdef _WIN32
        ok = (t[i] = CreateThread(NULL, 0, thread_main, &job[i], 0, NULL)) != NULL;
#else
        ok = pthread_create(&t[i], NULL, thread_main, &job[i]) == 0;
#endif
    }
    if (!ok) {
        fprintf(stderr, "cannot start a thread\n");
        exit(2);
    }
    for (i = 0; i < n; i++) {
#ifdef _WIN32
        WaitForSingleObject(t[i], INFINITE);
        CloseHandle(t[i]);
#else
        pthread_join(t[i], NULL);
#endif
    }
}

#endif
