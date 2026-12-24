/* Raw LZMA1 with an end marker, as Python's lzma module writes it with
   FORMAT_RAW. A solid stream uses lc=3, lp=0, pb=2; a block may use any
   lc + lp <= 3 and pb <= 4. The decoder includes only heddle.h, for
   <stdint.h> and the window, calls no other code and uses integer math,
   so a small stub can embed it.

   heddle_unpack(src, n, dst, size) writes exactly size bytes to dst and
   returns 0, or non-zero if the stream is damaged. With HEDDLE_CHECKED, a
   stream is accepted only when it is whole, by the same rule liblzma
   applies (FORMAT.md): its first byte is 0, it makes exactly size bytes,
   every distance is inside both the output so far and the 8 MiB window
   (HEDDLE_WINDOW_BITS), an end marker follows, the range coder's code is
   then 0, and that ends its n bytes.

   Whatever the input, it never reads past src[n - 1] or writes past
   dst[size - 1]. Input past the end reads as zeros, every match distance is
   checked against the output so far, and every copy stops at size. The
   output buffer is the dictionary, so there is no window to allocate. The
   16 KB of probabilities are static, since a stack that large would need a
   stack probe. With HEDDLE_STATE they are the caller's, with the rest of
   the state, and the functions below have _with after their names. */

#include "heddle.h"
/* MSVC, for the packer: its own words for the same. Clang for Windows
   says _MSC_VER too, and has the originals. */
#if defined _MSC_VER && !defined __clang__
#include <string.h>
#define __builtin_memcpy memcpy
#define __attribute__(x)
#endif

#define LC 3                   /* literal context: the previous byte's top bits */
#define PB 2                   /* position bits for the match and length contexts */

enum {                         /* offsets into p[], LZMA's probability tables */
    IS_MATCH = 0,              /* [state][pos] */
    IS_REP = 192,              /* [state], and the three below */
    IS_REP_G0 = 204,
    IS_REP_G1 = 216,
    IS_REP_G2 = 228,
    IS_REP0_LONG = 240,        /* [state][pos] */
    POS_SLOT = 432,            /* [length state][64] */
    POS_SPEC = 688,            /* the 115 for slots 4 to 13 */
    ALIGN = 803,               /* 16 */
    LEN = 819,                 /* 514 per length coder */
    REP_LEN = 1333,
    LIT = 1847,                /* [prev >> (8 - LC)][0x300] */
    NPROBS = LIT + (0x300 << LC)
};

/* The state is static, or with HEDDLE_STATE the caller's: then each function
   that uses it takes h, and these names mean h's. */
#ifdef HEDDLE_STATE
#define STATE heddle_state *h  /* as the only parameter, */
#define STATE_ STATE,          /* or before others */
#define H h                    /* and the arguments for them */
#define H_ H,
#define p h->p
#define in h->in
#define inlen h->inlen
#define inpos h->inpos
#define range h->range
#define code h->code
#define heddle_unpack heddle_unpack_with
#define heddle_join heddle_join_with
#define heddle_decode heddle_decode_with
#else
#define STATE void
#define STATE_
#define H
#define H_
static uint16_t p[NPROBS];
static const uint8_t *in;
static uint32_t inlen, inpos, range, code;
#endif

/* Past the end the input reads as zeros, and inpos stops at inlen + 1. */
static uint32_t next(STATE)
{
    uint32_t b = inpos < inlen ? in[inpos] : 0;
    inpos += inpos <= inlen;
    return b;
}

static void norm(STATE)
{
    if (range < 1u << 24) {
        range <<= 8;
        code = code << 8 | next(H);
    }
}

static unsigned bit(STATE_ uint16_t *q)
{
    uint32_t bound = (range >> 11) * *q;
    unsigned b = code >= bound;

    if (b) {
        range -= bound;
        code -= bound;
        *q -= *q >> 5;
    } else {
        range = bound;
        *q += (2048 - *q) >> 5;
    }
    norm(H);
    return b;
}

/* n bits, high first, through a tree of probabilities from q[1]. */
static unsigned tree(STATE_ uint16_t *q, int n)
{
    unsigned m = 1;
    int i;

    for (i = 0; i < n; i++)
        m = m * 2 + bit(H_ q + m);
    return m - (1u << n);
}

/* The same, low bit first. */
static unsigned rtree(STATE_ uint16_t *q, int n)
{
    unsigned m = 1, s = 0, b;
    int i;

    for (i = 0; i < n; i++) {
        b = bit(H_ q + m);
        m = m * 2 + b;
        s |= b << i;
    }
    return s;
}

/* A match length less 2: 0 to 271. */
static unsigned len(STATE_ uint16_t *q, unsigned ps)
{
    if (!bit(H_ q))
        return tree(H_ q + 2 + ps * 8, 3);
    if (!bit(H_ q + 1))
        return 8 + tree(H_ q + 130 + ps * 8, 3);
    return 16 + tree(H_ q + 258, 8);
}

static int expand(STATE_ const uint8_t *src, uint32_t n, uint8_t *dst, uint32_t size,
                  unsigned lc, unsigned lp, unsigned pb)
{
    uint32_t out = 0, rep[4] = { 0, 0, 0, 0 }, d, i;
    unsigned state = 0, ps, l, g;

    in = src;
    inlen = n;
    inpos = 0;
    range = 0xffffffff;
    code = next(H);            /* the first byte is always 0 */
#ifdef HEDDLE_CHECKED
    if (code)
        return 1;
#endif
    for (i = 0; i < 4; i++)
        code = code << 8 | next(H);
    for (i = 0; i < NPROBS; i++)
        p[i] = 1024;

#ifdef HEDDLE_CHECKED
    for (;;) {                 /* to the end marker */
#else
    while (out < size) {
#endif
        ps = out & ((1u << pb) - 1);
        if (!bit(H_ p + IS_MATCH + state * 16 + ps)) {
#ifdef HEDDLE_CHECKED
            if (out == size)
                return 1;
#endif
            /* A literal. After a match it is coded against the byte at
               rep[0], until the first bit that differs: offs is 0x100 while
               they agree and 0 after. */
            unsigned sym = 1, offs = state >= 7 ? 0x100 : 0, match, b, was;
            uint16_t *q = p + LIT + 0x300 * (((out & ((1u << lp) - 1)) << lc)
                                      + ((out ? dst[out - 1] : 0) >> (8 - lc)));
            match = offs ? dst[out - rep[0] - 1] : 0;
            while (sym < 0x100) {
                match <<= 1;
                was = offs;
                offs &= match;
                b = bit(H_ q + offs + was + sym);
                sym = sym * 2 + b;
                if (!b)
                    offs ^= was;
            }
            dst[out++] = (uint8_t)sym;
            state = state < 4 ? 0 : state < 10 ? state - 3 : state - 6;
            continue;
        }
        if (bit(H_ p + IS_REP + state)) {
            /* A repeated distance, rep[g]; every rep is below out once
               out > 0. None at the start, or after the last byte. */
            if (out - 1 >= size - 1)
                return 1;
            g = 0;
            if (bit(H_ p + IS_REP_G0 + state))
                g = bit(H_ p + IS_REP_G1 + state) ? 2 + bit(H_ p + IS_REP_G2 + state) : 1;
            else if (!bit(H_ p + IS_REP0_LONG + state * 16 + ps)) {
                state = state < 7 ? 9 : 11;
                dst[out] = dst[out - rep[0] - 1];
                out++;
                continue;
            }
            d = rep[g];
            l = len(H_ p + REP_LEN, ps);
            state = state < 7 ? 8 : 11;
        } else {
            /* A new distance: a 6-bit slot, then its low bits. */
            g = 3;
            l = len(H_ p + LEN, ps);
            state = state < 7 ? 7 : 10;
            d = tree(H_ p + POS_SLOT + (l < 3 ? l : 3) * 64, 6);
            if (d >= 4) {
                unsigned nd = (d >> 1) - 1;
                uint32_t base = (2 | (d & 1)) << nd;
                if (d < 14) {
                    base += rtree(H_ p + POS_SPEC + base - d, (int)nd);
                } else {
                    for (i = nd - 4; i; i--) {     /* direct bits, at even odds */
                        range >>= 1;
                        code -= range;
                        d = 0 - (code >> 31);
                        code += range & d;
                        base += (d + 1) << (i + 3);
                        norm(H);
                    }
                    base += rtree(H_ p + ALIGN, 4);
                }
                d = base;
            }
            if (d >= out || d >> HEDDLE_WINDOW_BITS) {  /* before the start or the window */
#ifdef HEDDLE_CHECKED
                if (d == ~0u && out == size)
                    break;     /* the end marker */
#endif
                return 1;
            }
        }
        for (; g; g--)         /* d moves to the front of the reps */
            rep[g] = rep[g - 1];
        rep[0] = d;
#ifdef HEDDLE_CHECKED
        if (l + 2 > size - out)
            return 1;
        for (l += 2; l--; out++)
#else
        for (l += 2; l-- && out < size; out++)
#endif
            dst[out] = dst[out - d - 1];
    }
#ifdef HEDDLE_CHECKED
    return code | (inpos != n);
#else
    return inpos > n;
#endif
}

int heddle_unpack(STATE_ const uint8_t *src, uint32_t n, uint8_t *dst, uint32_t size)
{
    return expand(H_ src, n, dst, size, LC, 0, PB);
}

#ifdef HEDDLE_CHECKED
int heddle_join(STATE_ uint8_t *, uint32_t, uint8_t *, uint32_t, int);

/* The final image buffer is available until heddle_join runs. Use it for
   the tokenized block so dictionary lookup needs no additional storage. */
static int opcodes(uint8_t *src, uint32_t n, uint8_t *dst, uint32_t size)
{
    uint16_t count;
    if (n < 2)
        return 1;
    __builtin_memcpy(&count, src, 2);
    uint32_t pos = 2 + 8u * count, out = 0;
    if (!count || count > 65025 || pos > n)
        return 1;
    unsigned short_tags = 255 - (count - 1) / 255;
    for (unsigned lane = 0; lane < 8; lane++) {
        uint8_t *column = src + 2 + lane * count;
        for (unsigned i = 1; i < count; i++)
            column[i] += column[i - 1];
    }
    while (pos < n) {
        unsigned tag = src[pos++], extra = 0, length, stride = 1;
        const uint8_t *bytes;
        if (!tag || tag > short_tags) {
            if (pos == n)
                return 1;
            extra = src[pos++];
        }
        if (!tag) {
            length = extra;
            if (length > n - pos)
                return 1;
            bytes = src + pos;
            pos += length;
        } else {
            unsigned index = tag - 1;
            if (tag > short_tags) {
                unsigned page = index - short_tags;
                index = short_tags + extra * (255 - short_tags) + page;
            }
            if (index >= count)
                return 1;
            bytes = src + 2 + index;
            stride = count;
            length = *bytes;
            bytes += stride;
            if (length > 7)
                return 1;
        }
        if (!length || length > size - out)
            return 1;
        for (unsigned j = 0; j < length; j++)
            dst[out++] = bytes[j * stride];
    }
    return out != size;
}

#ifdef HEDDLE_STATE
/* How far after dst an overlapping scratch must start: past the largest
   dictionary block's intermediate bytes, which go to dst, and at least a
   16th of the image, so unsplit.c slides the fields at most 16 times. */
uint32_t heddle_gap(const uint8_t *src, uint32_t bytes)
{
    uint32_t pos = 16, size, gap, packed, encoded;
    if (bytes < 21)
        return 0;
    __builtin_memcpy(&size, src + 4, 4);
    gap = size / 16;
    if (src[2] != 'B' && src[2] != 'X')
        return gap;
    while (bytes - pos >= 13) {
        __builtin_memcpy(&packed, src + pos + 1, 4);
        __builtin_memcpy(&encoded, src + pos + 9, 4);
        if (src[pos] == 253 && encoded > gap && encoded <= size)
            gap = encoded;
        pos += 9;
        if (packed > bytes - pos)
            break;
        pos += packed;
    }
    return gap;
}
#endif

int heddle_decode(STATE_ const uint8_t *src, uint32_t bytes, uint8_t *dst,
                  uint32_t capacity, uint8_t *scratch, uint32_t available)
{
    uint32_t size, need, stored, crc = ~0u;
    if (bytes < 21 || src[0] != 'H' || src[1] != 'D')
        return 1;
    unsigned kind = src[2];
    if (kind == 'L' ? src[3] != '1' :
        src[3] != '2' || (kind != 'S' && kind != 'B' && kind != 'X'))
        return 1;
    __builtin_memcpy(&size, src + 4, 4);
    __builtin_memcpy(&need, src + 8, 4);
    __builtin_memcpy(&stored, src + 12, 4);
    if (size > capacity || size > 0xffffff00u || need > available || need < 80)
        return 1;
#ifdef HEDDLE_STATE
    if ((uintptr_t)scratch - (uintptr_t)dst < heddle_gap(src, bytes))
        return 1;
#endif
#if PTRDIFF_MAX < UINT32_MAX
    /* unsplit.c subtracts pointers within scratch: with 32-bit pointers,
       scratch must not pass PTRDIFF_MAX. */
    if (need > PTRDIFF_MAX)
        return 1;
#endif
    for (uint32_t i = 0; i < bytes; i++) {
        if (i >= 12 && i < 16)
            continue;
        crc ^= src[i];
        for (unsigned j = 0; j < 8; j++)
            crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1)));
    }
    if (~crc != stored)
        return 1;
    if (kind == 'L' || kind == 'S') {
        if (heddle_unpack(H_ src + 16, bytes - 16, scratch, need))
            return 1;
    } else {
        uint32_t pos = 16, out = 0;
        while (pos < bytes) {
            uint32_t packed, raw;
            if (bytes - pos < 9)
                return 1;
            unsigned props = src[pos], lc = props % 9, lp = props / 9 % 5, pb = props / 45;
            __builtin_memcpy(&packed, src + pos + 1, 4);
            __builtin_memcpy(&raw, src + pos + 5, 4);
            pos += 9;
            if (packed > bytes - pos || raw > need - out)
                return 1;
            if (props == 253) {
                uint32_t encoded;
                if (packed < 4)
                    return 1;
                __builtin_memcpy(&encoded, src + pos, 4);
                if (encoded > size || expand(H_ src + pos + 4, packed - 4, dst, encoded, 3, 0, 0) ||
                    opcodes(dst, encoded, scratch + out, raw))
                    return 1;
            } else if (pb > 4 || lp + lc > 3 ||
                expand(H_ src + pos, packed, scratch + out, raw, lc, lp, pb))
                return 1;
            pos += packed;
            out += raw;
        }
        if (out != need)
            return 1;
    }
    return heddle_join(H_ dst, size, scratch, need, kind);
}
#endif

#undef STATE                   /* a stub may include this file */
#undef STATE_
#undef H
#undef H_
#ifdef HEDDLE_STATE
#undef p
#undef in
#undef inlen
#undef inpos
#undef range
#undef code
#undef heddle_unpack
#undef heddle_join
#undef heddle_decode
#endif
