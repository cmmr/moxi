/*
 * test_processes - several programs at one file: writers take turns, readers see
 * complete files only, and a killed writer leaves neither damage nor a lock.
 *
 * usage: test_processes            in a folder that it may write to
 *
 * It starts copies of itself for the other programs.
 */
#if !defined(_WIN32) && !defined(__APPLE__)
#define _XOPEN_SOURCE 700 /* nanosleep, kill and the like */
#endif

#include "moxi.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <process.h>
typedef intptr_t child;
static child start(const char *self, const char *role, const char *times)
{
    child p = _spawnl(_P_NOWAIT, self, self, role, times, NULL);
    if (p == -1) exit(2);
    return p;
}
static int finish(child p)
{
    int status = 0;
    return _cwait(&status, p, 0) == -1 ? -1 : status;
}
static void end(child p)
{
    TerminateProcess((HANDLE)p, 9);
    finish(p);
}
static void pause_ms(int ms) { Sleep((DWORD)ms); }
static double seconds(void) { return (double)GetTickCount() / 1000; }
#else
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
typedef pid_t child;
static child start(const char *self, const char *role, const char *times)
{
    child p;
    fflush(stdout);
    p = fork();
    if (p < 0) exit(2);
    if (p == 0) {
        execl(self, self, role, times, (char *)NULL);
        _exit(3);
    }
    return p;
}
static int finish(child p)
{
    int status = 0;
    if (waitpid(p, &status, 0) != p) return -1;
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}
static void end(child p)
{
    kill(p, SIGKILL);
    finish(p);
}
static void pause_ms(int ms)
{
    struct timespec t;
    t.tv_sec = ms / 1000;
    t.tv_nsec = (long)(ms % 1000) * 1000000;
    nanosleep(&t, NULL);
}
static double seconds(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + 1e-9 * (double)t.tv_nsec;
}
#endif

#define PATH "test_processes.moxi"
#define HELD "test_processes.held" /* there while a holder has the path */
#define COUNTER "test:count"

static int n_checks = 0, n_failed = 0;
static int replaces_open = 1; /* an open file can be replaced here */

#define CHECK(cond)                                                \
    do {                                                           \
        n_checks++;                                                \
        if (!(cond)) {                                             \
            n_failed++;                                            \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        }                                                          \
    } while (0)

static int exists(const char *path)
{
    FILE *fp = fopen(path, "rb");
    if (fp != NULL) fclose(fp);
    return fp != NULL;
}

/* Opens a writer on PATH. */
static int open_writer(int lock, moxi_writer **w, char err[256])
{
    moxi_writer_options o;
    moxi_writer_options_init(&o);
    o.lock = lock;
    o.errbuf = err;
    o.errbuf_size = 256;
    err[0] = '\0';
    return moxi_writer_open_path(PATH, &o, w);
}

/* Reads the counter in PATH after validating all of it; -1 when that fails. */
static long read_count(void)
{
    char err[256] = "";
    moxi_open_options o;
    moxi_file *f = NULL;
    moxi_array a;
    moxi_attr at;
    int64_t v = -1;
    memset(&o, 0, sizeof o);
    o.errbuf = err;
    o.errbuf_size = sizeof err;
    if (moxi_open_path(PATH, &o, &f) != MOXI_OK) {
        printf("cannot open: %s\n", err);
        return -1;
    }
    if (moxi_validate(f) != MOXI_OK || moxi_get_attr(f, moxi_find_attr(f, MOXI_OWNER_FILE, 0, COUNTER, strlen(COUNTER)), &at) != MOXI_OK ||
        moxi_read_array(f, at.array, &a) != MOXI_OK) {
        printf("cannot read: %s\n", moxi_errmsg(f));
    } else {
        moxi_array_copy(&a, MOXI_INT64, &v, NULL);
        moxi_free_array(f, &a);
    }
    moxi_close(f);
    return (long)v;
}

/* A file with a counter, and enough in it to take a moment. */
static int write_count(moxi_writer *w, long count)
{
    static double cells[200 * 50];
    static char names[200][8];
    const char *ids[200];
    moxi_matrix_spec ms;
    moxi_cells c;
    moxi_values v;
    uint32_t a, i;
    int64_t n = count;
    int rc;
    for (i = 0; i < 200; i++) {
        sprintf(names[i], "n%u", (unsigned)i);
        ids[i] = names[i];
    }
    for (i = 0; i < 200 * 50; i++) cells[i] = (double)(i * 7919u % 1000u) + (double)count / 8;
    memset(&ms, 0, sizeof ms);
    memset(&c, 0, sizeof c);
    memset(&v, 0, sizeof v);
    ms.name = "m";
    ms.name_len = 1;
    ms.col_axis = 1;
    ms.row_map = ms.col_map = MOXI_NONE;
    ms.n_rows = 200;
    ms.n_cols = 50;
    c.values.data = cells;
    c.values.type = MOXI_FLOAT64;
    v.data = &n;
    v.type = MOXI_INT64;
    if ((rc = moxi_add_strings(w, ids, NULL, 200, &a)) != MOXI_OK || (rc = moxi_add_axis(w, "sample", 6, MOXI_ROLE_SAMPLE, a, NULL)) != MOXI_OK ||
        (rc = moxi_add_strings(w, ids, NULL, 50, &a)) != MOXI_OK || (rc = moxi_add_axis(w, "asv", 3, MOXI_ROLE_FEATURE, a, NULL)) != MOXI_OK ||
        (rc = moxi_write_matrix(w, &ms, &c, NULL)) != MOXI_OK || (rc = moxi_add_values(w, &v, 1, MOXI_L_NONE, 0, &a)) != MOXI_OK ||
        (rc = moxi_add_attr(w, MOXI_OWNER_FILE, 0, COUNTER, strlen(COUNTER), a, 1)) != MOXI_OK)
        return rc;
    return moxi_writer_finish(w);
}

static int say(const char *what, const char *why)
{
    printf("%s: %s\n", what, why);
    return 1;
}

/* ---- the other programs ---------------------------------------------------- */

/* Adds one to the counter, over and over: only right when no other writer comes
 * between reading and writing. */
static int adder(int times)
{
    char err[256];
    for (; times > 0; times--) {
        moxi_writer *w;
        long n;
        if (open_writer(MOXI_LOCK_WAIT, &w, err) != MOXI_OK) return say("adder", err);
        n = read_count();
        if (n < 0) return 1;
        if (write_count(w, n + 1) != MOXI_OK) return say("adder", moxi_writer_errmsg(w));
        if (moxi_writer_close(w) != MOXI_OK) return say("adder", "close");
    }
    return 0;
}

/* Reads until the counter has reached the number; it never goes back. */
static int reader(int until)
{
    long last = 0;
    while (last < until) {
        long n = read_count();
        if (n < last) return say("reader", "the counter went back, or cannot be read");
        last = n;
    }
    return 0;
}

/* Begins a file and never ends it. */
static int holder(void)
{
    static const char *const id = "half";
    char err[256];
    moxi_writer *w;
    uint32_t a;
    FILE *fp;
    if (open_writer(MOXI_LOCK_WAIT, &w, err) != MOXI_OK) return say("holder", err);
    moxi_add_strings(w, &id, NULL, 1, &a);
    fp = fopen(HELD, "wb");
    if (fp != NULL) fclose(fp);
    pause_ms(600000);
    return 1;
}

/* Waits for its turn, then writes 1000. */
static int waiter(void)
{
    char err[256];
    moxi_writer *w;
    if (open_writer(MOXI_LOCK_WAIT, &w, err) != MOXI_OK) return say("waiter", err);
    if (write_count(w, 1000) != MOXI_OK) return say("waiter", moxi_writer_errmsg(w));
    return moxi_writer_close(w);
}

/* ---- the tests ------------------------------------------------------------- */

static void test_one_program(void)
{
    char err[256];
    moxi_writer *w = NULL, *w2 = NULL;
    /* a second writer is refused, and is let in when the first one is done */
    CHECK(open_writer(MOXI_LOCK_TRY, &w, err) == MOXI_OK);
#ifndef _WIN32 /* where no other can open it */
    CHECK(exists(PATH ".lock"));
#endif
    CHECK(open_writer(MOXI_LOCK_TRY, &w2, err) == MOXI_E_BUSY && w2 == NULL);
    CHECK(strcmp(err, "another writer is at " PATH) == 0);
    CHECK(strcmp(moxi_status_class(MOXI_E_BUSY), "io") == 0);
    CHECK(write_count(w, 0) == MOXI_OK);
    CHECK(read_count() == 0);
    CHECK(!exists(PATH ".lock")); /* finishing is enough */
    CHECK(open_writer(MOXI_LOCK_TRY, &w2, err) == MOXI_OK);
    CHECK(moxi_writer_close(w) == MOXI_OK); /* takes nothing from the second one */
    CHECK(open_writer(MOXI_LOCK_TRY, &w, err) == MOXI_E_BUSY);
    CHECK(moxi_writer_close(w2) == MOXI_OK); /* given up */
    CHECK(!exists(PATH ".lock"));
    CHECK(read_count() == 0);
    /* without a lock, the last to finish wins */
    CHECK(open_writer(MOXI_LOCK_WAIT, &w, err) == MOXI_OK);
    CHECK(open_writer(MOXI_LOCK_NONE, &w2, err) == MOXI_OK);
    CHECK(write_count(w, 1) == MOXI_OK);
    CHECK(read_count() == 1);
    CHECK(write_count(w2, 2) == MOXI_OK);
    CHECK(read_count() == 2);
    moxi_writer_close(w);
    moxi_writer_close(w2);
}

static void test_replace_open(void)
{
    char err[256];
    moxi_writer *w = NULL;
    moxi_file *f = NULL;
    int rc;
    CHECK(moxi_open_path(PATH, NULL, &f) == MOXI_OK);
    CHECK(open_writer(MOXI_LOCK_WAIT, &w, err) == MOXI_OK);
    rc = write_count(w, 3);
#ifdef _WIN32
    if (rc == MOXI_E_IO) { /* older than Windows 10, or not NTFS */
        printf("  an open file cannot be replaced here: %s\n", moxi_writer_errmsg(w));
        replaces_open = 0;
        CHECK(moxi_writer_close(w) == MOXI_E_IO);
        CHECK(moxi_validate(f) == MOXI_OK);
        moxi_close(f);
        CHECK(read_count() == 2);
        return;
    }
#endif
    CHECK(rc == MOXI_OK);
    CHECK(moxi_writer_close(w) == MOXI_OK);
    CHECK(moxi_validate(f) == MOXI_OK); /* still the older one */
    moxi_close(f);
    CHECK(read_count() == 3);
}

static void test_killed(const char *self)
{
    char err[256];
    moxi_writer *w = NULL;
    child holds, waits;
    long before = read_count();
    double t;
    remove(HELD);
    holds = start(self, "hold", "1");
    for (t = seconds(); !exists(HELD) && seconds() - t < 60;) pause_ms(10);
    CHECK(exists(HELD));
    CHECK(open_writer(MOXI_LOCK_TRY, &w, err) == MOXI_E_BUSY);
    waits = start(self, "wait", "1");
    pause_ms(300);
    CHECK(read_count() == before); /* readers do not wait, and see the older file */
    end(holds);
    CHECK(finish(waits) == 0);
    CHECK(read_count() == 1000);
    CHECK(open_writer(MOXI_LOCK_TRY, &w, err) == MOXI_OK);
    CHECK(moxi_writer_close(w) == MOXI_OK);
    CHECK(!exists(PATH ".lock"));
    remove(HELD);
}

static void test_many(const char *self)
{
    enum { WRITERS = 4, READERS = 4 };
    const int readers = replaces_open ? READERS : 0; /* they would keep the writers from finishing */
    child w[WRITERS], r[READERS];
    moxi_writer *start_w = NULL;
    char err[256];
    int i;
    CHECK(open_writer(MOXI_LOCK_WAIT, &start_w, err) == MOXI_OK);
    CHECK(write_count(start_w, 0) == MOXI_OK);
    moxi_writer_close(start_w);
    for (i = 0; i < readers; i++) r[i] = start(self, "read", "100");
    for (i = 0; i < WRITERS; i++) w[i] = start(self, "add", "25");
    for (i = 0; i < WRITERS; i++) CHECK(finish(w[i]) == 0);
    CHECK(read_count() == 100); /* no turn is lost */
    if (n_failed > 0) for (i = 0; i < readers; i++) end(r[i]);
    else for (i = 0; i < readers; i++) CHECK(finish(r[i]) == 0);
    CHECK(!exists(PATH ".lock"));
}

int main(int argc, char **argv)
{
    int times = argc > 2 ? atoi(argv[2]) : 0;
    if (argc > 1) {
        if (strcmp(argv[1], "add") == 0) return adder(times);
        if (strcmp(argv[1], "read") == 0) return reader(times);
        if (strcmp(argv[1], "hold") == 0) return holder();
        if (strcmp(argv[1], "wait") == 0) return waiter();
        return 2;
    }
    remove(PATH);
    test_one_program();
    test_replace_open();
    test_killed(argv[0]);
    test_many(argv[0]);
    remove(PATH);
    printf("processes: %d checks, %d failed\n", n_checks, n_failed);
    return n_failed == 0 ? 0 : 1;
}
