/* tests/threads.c: decode several members at once, each thread with its own
   heddle_state on its stack. Every image must come back whole.

       threads MEMBER IMAGE [MEMBER IMAGE ...] */

#ifdef _MSC_VER
#define _CRT_SECURE_NO_WARNINGS /* fopen */
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../heddle.h"
#ifdef _WIN32
#include <windows.h>
#include <process.h>
typedef HANDLE thread;
#define THREAD static unsigned __stdcall
#define START(t, f, arg) (((t) = (HANDLE)_beginthreadex(0, 0, f, arg, 0, 0)) == 0)
#define JOIN(t) WaitForSingleObject(t, INFINITE)
#else
#include <pthread.h>
typedef pthread_t thread;
#define THREAD static void *
#define START(t, f, arg) pthread_create(&(t), 0, f, arg)
#define JOIN(t) pthread_join(t, 0)
#endif

enum { EACH = 2, ROUNDS = 8, MOST = 16 };

typedef struct {
    uint8_t *member, *image;
    uint32_t bytes, size;
    int failed;
} job;

static uint8_t *load(const char *name, uint32_t *n)
{
    FILE *f = fopen(name, "rb");
    uint8_t *b;

    if (!f || fseek(f, 0, SEEK_END))
        exit(2);
    *n = (uint32_t)ftell(f);
    rewind(f);
    b = malloc(*n + 1u);
    if (!b || fread(b, 1, *n, f) != *n)
        exit(2);
    fclose(f);
    return b;
}

THREAD decode(void *arg)
{
    job *j = arg;
    heddle_state state;
    uint32_t need;

    memcpy(&need, j->member + 8, 4);
    for (int i = 0; i < ROUNDS; i++) {
        uint8_t *dst = malloc(j->size + 1u), *scratch = malloc(need);
        if (!dst || !scratch || heddle_decode_with(&state, j->member, j->bytes, dst, j->size, scratch, need)
            || memcmp(dst, j->image, j->size))
            j->failed = 1;
        free(dst);
        free(scratch);
    }
    return 0;
}

int main(int argc, char **argv)
{
    static job jobs[MOST];
    static thread threads[MOST];
    int n = 0, failed = 0;

    for (int i = 1; i + 1 < argc && n < MOST; i += 2)
        for (int k = 0; k < EACH; k++, n++) {
            jobs[n].member = load(argv[i], &jobs[n].bytes);
            jobs[n].image = load(argv[i + 1], &jobs[n].size);
        }
    for (int i = 0; i < n; i++)
        if (START(threads[i], decode, &jobs[i]))
            return fprintf(stderr, "no thread\n"), 2;
    for (int i = 0; i < n; i++) {
        JOIN(threads[i]);
        failed |= jobs[i].failed;
        free(jobs[i].member);
        free(jobs[i].image);
    }
    if (failed)
        return fprintf(stderr, "a thread's image is wrong\n"), 1;
    printf("%d threads decoded at once\n", n);
    return 0;
}
