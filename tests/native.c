/* Run a batch of independent cases. Exact allocations give ASan red zones
   at the end of each caller buffer, including for undersized buffers. With
   HEDDLE_STATE the decoder's state is allocated too, and starts dirty, and
   each case runs again with dst and scratch overlapping in one buffer. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../heddle.h"
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

static void read_bytes(void *p, size_t n)
{
    if (fread(p, 1, n, stdin) != n)
        exit(2);
}

#ifdef HEDDLE_STATE
/* The case again in one buffer, scratch the member's gap after dst: the same
   verdict and bytes, and zeros after the image. A byte less is refused, and
   no gap is over the image size the member states. */
static int overlap(heddle_state *state, const uint8_t *in, const uint32_t h[4], const uint8_t *expected)
{
    uint32_t gap = heddle_gap(in, h[0]), size = 0;
    size_t whole = (size_t)gap + h[2];
    uint8_t *one = malloc(whole);
    if (h[0] >= 8)
        memcpy(&size, in + 4, 4);
    if (gap > size)
        return 1;
    if (!one)
        exit(2);
    memset(one, 0xac, whole);
    int err = heddle_decode_with(state, in, h[0], one, h[1], one + gap, h[2]);
    if (h[3] == 1)
        err = !err;
    else if (h[3] == 0 && !err) {
        err = memcmp(expected, one, h[1]);
        for (size_t i = h[1]; i < whole; i++)
            err |= one[i];
        if (gap)
            err |= !heddle_decode_with(state, in, h[0], one, h[1], one + gap - 1, h[2]);
    }
    free(one);
    return err;
}
#endif

int main(void)
{
    uint32_t h[4], index = 0;
#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);   /* the cases are bytes */
#endif
    while (fread(h, sizeof h, 1, stdin) == 1) {
        uint8_t *in = malloc(h[0]), *dst = malloc(h[1]), *tmp = malloc(h[2]);
        uint8_t *expected = malloc(h[1]);
        if (!in || !dst || !tmp || !expected)
            return 2;
        read_bytes(in, h[0]);
        memset(tmp, 0xac, h[2]);
#ifdef HEDDLE_STATE
        heddle_state *state = malloc(sizeof *state);
        if (!state)
            return 2;
        memset(state, 0xac, sizeof *state);
        int err = heddle_decode_with(state, in, h[0], dst, h[1], tmp, h[2]);
#else
        int err = heddle_decode(in, h[0], dst, h[1], tmp, h[2]);
#endif
        if (h[3] == 0) {
            read_bytes(expected, h[1]);
            if (err || memcmp(expected, dst, h[1])) {
                fprintf(stderr, "case %u: %s\n", index, err ? "rejected" : "other bytes");
                return 3;
            }
            for (uint32_t i = 0; i < h[2]; i++)
                if (tmp[i]) {
                    fprintf(stderr, "case %u: scratch left\n", index);
                    return 4;
                }
        } else if (h[3] == 1 && !err) {
            fprintf(stderr, "case %u: accepted\n", index);
            return 5;
        }
#ifdef HEDDLE_STATE
        if (overlap(state, in, h, expected)) {
            fprintf(stderr, "case %u: another result when dst and scratch overlap\n", index);
            return 6;
        }
        free(state);
#endif
        index++;
        free(in);
        free(dst);
        free(tmp);
        free(expected);
    }
    return 0;
}
