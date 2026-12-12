/* heddle: pack, unpack and compare x86-64 programs (README.md). The
   packer splits the code into the field streams of split.py, writes a
   version 2 member (FORMAT.md) and reads it back with the C reader before
   it is written out. heddle.py is the reference it is held to (tests/pack.py).

   cc -O2 -DHEDDLE_CHECKED -D_7ZIP_ST pack.c unpack.c unsplit.c lzma/LzmaEnc.c lzma/LzFind.c lzma/Bra86.c -o heddle

   With -DHEDDLE_LIBLZMA and -llzma in place of lzma/LzmaEnc.c and
   lzma/LzFind.c, liblzma compresses, and the members are the Python
   packer's byte for byte, given the same setting (PROFILE in tests/pack.py). */
#define _POSIX_C_SOURCE 200809L
#define _DARWIN_C_SOURCE               /* macOS: mkdtemp, which POSIX has but Apple hides */
#define _CRT_SECURE_NO_WARNINGS        /* MSVC: fopen, strerror and getenv are fine */
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "heddle.h"
#ifdef HEDDLE_LIBLZMA
#include <lzma.h>
#else
#include "lzma/LzmaEnc.h"
#endif
#include "lzma/Bra.h"
#ifdef _WIN32
#include <direct.h>
#include <process.h>
#include <windows.h>
#define popen _popen
#define pclose _pclose
#else
#include <pthread.h>
#include <unistd.h>
#endif

#define LIMIT 0xFFFFFFFFu               /* every length in a member is a u32 */

static void die(const char *what)
{
    fprintf(stderr, "heddle: %s\n", what);
    exit(1);
}

typedef struct {
    uint8_t *b;
    size_t n, cap;
} buf;

static void grow(buf *x, size_t n)
{
    if (n > SIZE_MAX - x->n)
        die("out of memory");
    if (x->n + n <= x->cap)
        return;
    size_t cap = x->cap ? x->cap : 256;
    while (cap < x->n + n)
        cap = cap > SIZE_MAX / 2 ? x->n + n : cap * 2;
    if (!(x->b = realloc(x->b, cap)))
        die("out of memory");
    x->cap = cap;
}

static void put(buf *x, const void *p, size_t n)
{
    grow(x, n);
    if (n)
        memcpy(x->b + x->n, p, n);
    x->n += n;
}

static void put1(buf *x, unsigned v)
{
    uint8_t b = (uint8_t)v;
    put(x, &b, 1);
}

static void store4(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v, p[1] = (uint8_t)(v >> 8), p[2] = (uint8_t)(v >> 16), p[3] = (uint8_t)(v >> 24);
}

static void put4(buf *x, uint32_t v)
{
    grow(x, 4);
    store4(x->b + x->n, v);
    x->n += 4;
}

static uint32_t load4(const uint8_t *p)
{
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* ---- The split, as split.py walks it ---- */

enum { SIB, J8, D8, D8S, D8L, D32, D32S, D32L, RIP, I8, ISH, I32, IMR, I64, JCC, JMP, CALL, MOV, OP, NS };
static const uint8_t ORDER[NS] = { SIB, J8, D8, D8L, D8S, D32, D32S, D32L, RIP, ISH, I8, I32, IMR, I64,
                                   JCC, JMP, CALL, MOV, OP };
enum { JCC_AT = 14 };                   /* JCC's place in ORDER */

/* What follows an opcode: 8 a ModRM byte, plus 1 imm8, 2 imm16/32,
   3 imm16/32/64, 4 rel8, 5 a call's rel32, 6 a jump's rel32, 7 TEST's
   immediate (F6, F7). ONE for opcodes of one byte, TWO for those after 0F. */
static uint8_t ONE[256], TWO[256];

static void tables(void)
{
    static const uint8_t modrm[] = { 0x62, 0x63, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8A, 0x8B, 0x8C,
        0x8D, 0x8E, 0x8F, 0xC4, 0xC5, 0xD0, 0xD1, 0xD2, 0xD3, 0xD8, 0xD9, 0xDA, 0xDB, 0xDC, 0xDD,
        0xDE, 0xDF, 0xFE, 0xFF };
    static const uint8_t other[][2] = { { 0x69, 10 }, { 0x6B, 9 }, { 0x80, 9 }, { 0x81, 10 },
        { 0x83, 9 }, { 0xC0, 9 }, { 0xC1, 9 }, { 0xC6, 9 }, { 0xC7, 10 }, { 0xF6, 15 }, { 0xF7, 15 },
        { 0x68, 2 }, { 0x6A, 1 }, { 0xA8, 1 }, { 0xA9, 2 }, { 0xCD, 1 }, { 0xE8, 5 }, { 0xE9, 6 },
        { 0xEB, 4 } };
    static const uint8_t bare[] = { 0x05, 0x06, 0x07, 0x08, 0x09, 0x0B, 0x0E, 0x30, 0x31, 0x32, 0x33,
        0x34, 0x35, 0x37, 0x77, 0xA0, 0xA1, 0xA2, 0xA8, 0xA9, 0xAA };
    static const uint8_t nine[] = { 0x70, 0x71, 0x72, 0x73, 0xA4, 0xAC, 0xBA, 0xC2, 0xC4, 0xC5, 0xC6 };
    unsigned b;

    for (b = 0; b < 0x40; b++)
        ONE[b] = b % 8 < 4 ? 8 : b % 8 == 4 ? 1 : b % 8 == 5 ? 2 : 0;
    for (b = 0; b < sizeof modrm; b++)
        ONE[modrm[b]] = 8;
    for (b = 0; b < sizeof other / 2; b++)
        ONE[other[b][0]] = other[b][1];
    for (b = 0x70; b < 0x80; b++)
        ONE[b] = 4;
    for (b = 0xB0; b < 0xC0; b++)
        ONE[b] = b < 0xB8 ? 1 : 3;
    for (b = 0xE0; b < 0xE8; b++)
        ONE[b] = 1;
    memset(TWO, 8, sizeof TWO);
    for (b = 0; b < sizeof bare; b++)
        TWO[bare[b]] = 0;
    for (b = 0xC8; b < 0xD0; b++)
        TWO[b] = 0;
    for (b = 0x80; b < 0x90; b++)
        TWO[b] = 6;
    for (b = 0; b < sizeof nine; b++)
        TWO[nine[b]] = 9;
}

static const uint8_t *code;             /* the code, read as zeros past its end */
static size_t size, o, last[NS];
static buf st[NS];
static unsigned k;                      /* the instruction's length so far */

static unsigned at(size_t i)
{
    return i < size ? code[i] : 0;
}

/* Moves the next n bytes to stream s and gives the last. */
static unsigned part(int s, unsigned n)
{
    k += n;
    last[s] = st[s].n;
    for (unsigned i = 0; i < n; i++)
        put1(&st[s], at(o + i));
    o += n;
    return at(o - 1);
}

/* One instruction. Gives the stream of its call, conditional jump or
   RIP-relative field, and where it is from the instruction's start; -1 if
   it has none. */
static int walk(unsigned *field)
{
    unsigned op, p66 = 0, w = 0, m = 0, kind, two;
    int s = -1;

    k = 0;
    for (;;) {
        op = part(OP, 1);
        if (op != 0x66 && op != 0x67 && op != 0xF2 && op != 0xF3 && op != 0xF0 && op != 0x2E
            && op != 0x3E && op != 0x26 && op != 0x64 && op != 0x65 && op != 0x36)
            break;
        p66 |= op == 0x66;
    }
    if ((op & 0xF0) == 0x40) {
        w = op & 8;
        op = part(OP, 1);
    }
    two = op == 0x0F;
    if (two) {
        op = part(OP, 1);
        if (op == 0x38 || op == 0x3A) {
            kind = op == 0x3A ? 9 : 8;
            part(OP, 1);
        } else
            kind = TWO[op];
    } else
        kind = ONE[op];
    if (kind & 8) {
        unsigned mod, rm, stack = 0, lea = op == 0x8D;
        m = part(OP, 1);
        mod = m >> 6, rm = m & 7;
        if (mod != 3) {                 /* LEA's, and those off the stack pointer: apart */
            if (rm == 4) {
                unsigned base = part(SIB, 1) & 7;
                stack = base == 4;
                if (base == 5 && mod == 0)
                    part(D32, 4);
            } else if (mod == 0 && rm == 5) {
                *field = k, s = RIP;
                part(RIP, 4);
            }
            if (mod == 1)
                part(lea ? D8L : stack ? D8S : D8, 1);
            else if (mod == 2)
                part(lea ? D32L : stack ? D32S : D32, 4);
        }
    }
    kind &= 7;
    if (kind == 7)
        kind = m >> 3 & 6 ? 0 : op == 0xF6 ? 1 : 2;
    if (kind == 1)                      /* a shift's count apart */
        part((op & 0xFE) == 0xC0 ? ISH : I8, 1);
    else if (kind == 2)
        part(op == 0xC7 ? MOV : I32, p66 ? 2 : 4);
    else if (kind == 3)                 /* MOV r, imm apart */
        part(w ? I64 : IMR, w ? 8 : p66 ? 2 : 4);
    else if (kind == 4)
        part(J8, 1);
    else if (kind == 5) {
        *field = k, s = CALL;
        part(CALL, 4);
    } else if (kind == 6 && two) {
        *field = k, s = JCC;
        part(JCC, 4);
    } else if (kind == 6)
        part(JMP, 4);
    return s;
}

/* The fields of mem with its code at [lo, hi): the 21 u32s, the streams,
   then the data. Each instruction's OP bytes start at tokens[i] in the OP
   stream, which ends the list. */
static void split(buf *fields, const uint8_t *mem, size_t n, size_t lo, size_t hi, buf *tokens)
{
    if (!(lo <= hi && hi <= n && n <= 0xFFFFFF00u))
        die("invalid image size or code bounds");
    code = mem + lo, size = hi - lo, o = 0;
    for (int s = 0; s < NS; s++)
        st[s].n = 0;
    tokens->n = 0;
    while (o < size) {
        size_t start = o;
        unsigned field = 0;
        put4(tokens, (uint32_t)st[OP].n);
        int s = walk(&field);
        if (s >= 0 && start + k <= size)
            store4(st[s].b + last[s], (uint32_t)(load4(code + start + field) + lo + start + k));
    }
    put4(tokens, (uint32_t)st[OP].n);
    fields->n = 0;
    put4(fields, (uint32_t)lo);
    put4(fields, (uint32_t)hi);
    for (int i = 0; i < NS; i++)
        put4(fields, (uint32_t)st[ORDER[i]].n);
    for (int i = 0; i < NS; i++)
        put(fields, st[ORDER[i]].b, st[ORDER[i]].n);
    put(fields, mem, lo);
    put(fields, mem + hi, n - hi);
}

/* ---- The opcode dictionary, as opcodes.py encodes it ---- */

typedef struct {
    uint64_t key;                       /* the length, then up to seven bytes */
    uint32_t count, first, matches;
    int32_t row;
} form;

static form *forms;

static int by_count(const void *a, const void *b)
{
    const form *x = &forms[*(const uint32_t *)a], *y = &forms[*(const uint32_t *)b];
    if (x->count != y->count)
        return x->count > y->count ? -1 : 1;
    return x->first < y->first ? -1 : x->first > y->first;
}

static int by_length(const void *a, const void *b)
{
    uint64_t x = forms[*(const uint32_t *)a].key, y = forms[*(const uint32_t *)b].key;
    if (x >> 56 != y >> 56)
        return x >> 56 < y >> 56 ? -1 : 1;
    for (int i = 0; i < 56; i += 8)
        if ((x >> i & 255) != (y >> i & 255))
            return (x >> i & 255) < (y >> i & 255) ? -1 : 1;
    return 0;
}

static void literals(buf *data, buf *pending)
{
    for (size_t i = 0; i < pending->n; i += 255) {
        size_t chunk = pending->n - i < 255 ? pending->n - i : 255;
        put1(data, 0);
        put1(data, (unsigned)chunk);
        put(data, pending->b + i, chunk);
    }
    pending->n = 0;
}

/* Count the forms at the given OP offsets. A form too long for a
   dictionary row gets no index. */
static size_t index_forms(const uint8_t *ops, const uint32_t *offset, size_t count,
                          uint32_t *id, uint32_t *slot, size_t slots)
{
    size_t nforms = 0;
    memset(slot, 0xFF, slots * sizeof *slot);
    for (size_t i = 0; i < count; i++) {
        uint32_t from = offset[i], len = offset[i + 1] - from;
        id[i] = UINT32_MAX;
        if (len > 7)
            continue;
        uint64_t key = (uint64_t)len << 56;
        for (uint32_t j = 0; j < len; j++)
            key |= (uint64_t)ops[from + j] << 8 * j;
        size_t h = (size_t)(key * 0x9E3779B97F4A7C15u >> 20) & (slots - 1);
        while (slot[h] != UINT32_MAX && forms[slot[h]].key != key)
            h = (h + 1) & (slots - 1);
        if (slot[h] == UINT32_MAX) {
            slot[h] = (uint32_t)nforms;
            forms[nforms++] = (form){ key, 0, (uint32_t)i, 0, -1 };
        }
        id[i] = slot[h];
        form *f = &forms[id[i]];
        f->count++;
        if (f->first && id[i - 1] == id[f->first - 1])
            f->matches++;
    }
    return nforms;
}

/* Try only the predecessor at first sight, keeping one count per form.
   Omit the boundary if this pair is common and accounts for at least
   three quarters of the form's uses. Never exceed a seven-byte row. */
static size_t combine(uint32_t *offset, const uint32_t *id, size_t count)
{
    size_t kept = 0;
    for (size_t i = 0; i < count; i++) {
        if (i && id[i] != UINT32_MAX) {
            const form *f = &forms[id[i]];
            if (f->matches >= 16 && f->matches >= f->count - f->count / 4
                && id[i - 1] == id[f->first - 1] && offset[i + 1] - offset[kept - 1] <= 7)
                continue;
        }
        offset[kept++] = offset[i];
    }
    offset[kept] = offset[count];
    return kept;
}

static unsigned bits(uint64_t n)
{
    unsigned b = 0;
    for (; n; n >>= 1)
        b++;
    return b;
}

/* Group short tags by the bytes that follow them. With lc=3, each
   group of 32 shares a literal model. Long tags contribute followers
   to the model of their second byte, but their positions stay fixed. */
static void cluster(uint32_t *rank, const uint32_t *id, size_t count, size_t shorts)
{
    uint32_t (*follows)[256] = calloc(256 + 8, sizeof *follows);
    uint32_t order[256];
    size_t prev = 0;
    if (!follows)
        die("out of memory");
    for (size_t i = 0; i < count; i++) {
        int32_t row = id[i] == UINT32_MAX ? -1 : forms[id[i]].row;
        if (row < 0) {
            prev = 0;
            continue;
        }
        size_t first = (size_t)row + 1, tail = first;
        if ((size_t)row >= shorts) {
            size_t index = (size_t)row - shorts;
            first = shorts + 1 + index % (255 - shorts);
            tail = 256 + (index / (255 - shorts) >> 5);
        }
        if (prev)
            follows[prev][first]++;
        prev = tail;
    }
    for (size_t i = 1; i <= shorts; i++)
        order[i] = (uint32_t)i;
    for (int pass = 0; pass < 12; pass++) {
        /* Estimate the bit cost of each tag's followers in each model.
           Index by original tag so swaps within a pass need no recount. */
        int64_t cost[8][256] = { { 0 } };
        for (size_t g = 0; g <= shorts >> 5; g++) {
            uint64_t hist[256], total = 0;
            for (int b = 0; b < 256; b++) {
                hist[b] = 1ull + follows[256 + g][b];
                for (size_t i = 1; i <= shorts; i++)
                    if (i >> 5 == g)
                        hist[b] += follows[order[i]][b];
                total += hist[b];
            }
            for (int b = 0; b < 256; b++) {
                int64_t price = bits(total) - bits(hist[b]);
                for (size_t i = 1; i <= shorts; i++)
                    cost[g][i] += price * follows[i][b];
            }
        }
        int changed = 0;
        for (size_t i = 1; i <= shorts; i++) {
            size_t a = i >> 5, best = i;
            uint32_t x = order[i];
            int64_t gain = 0;
            for (size_t j = 1; j <= shorts; j++) {
                size_t b = j >> 5;
                uint32_t y = order[j];
                int64_t saved = cost[a][x] + cost[b][y] - cost[a][y] - cost[b][x];
                if (saved > gain)
                    best = j, gain = saved;
            }
            if (gain) {
                uint32_t tmp = order[i];
                order[i] = order[best], order[best] = tmp;
                changed = 1;
            }
        }
        if (!changed)
            break;
    }
    /* Keep the original length/byte order inside each model. */
    for (size_t i = 1; i <= shorts; i++)
        order[i] = rank[order[i] - 1];
    for (size_t i = 1; i <= shorts; ) {
        size_t end = (i / 32 + 1) * 32;
        if (end > shorts + 1)
            end = shorts + 1;
        qsort(order + i, end - i, sizeof *order, by_length);
        i = end;
    }
    memcpy(rank, order + 1, shorts * sizeof *rank);
    free(follows);
}

/* Even a form seen once can cost less as a long tag than as a literal.
   Keep up to the format's 65,025 rows, most common first. Empty when
   no form repeats. */
static void encode(buf *data, const uint8_t *ops, const buf *tokens)
{
    size_t count = tokens->n / 4 - 1, slots = 1;
    data->n = 0;
    while (slots < 2 * count + 2)
        slots *= 2;
    uint32_t *slot = malloc(slots * sizeof *slot);
    uint32_t *id = malloc((count + 1) * sizeof *id);
    uint32_t *offset = malloc((count + 1) * sizeof *offset);
    uint32_t *rank = malloc((count + 1) * sizeof *rank);
    forms = malloc((count + 1) * sizeof *forms);
    if (!slot || !forms || !rank || !offset || !id)
        die("out of memory");
    for (size_t i = 0; i <= count; i++)
        offset[i] = load4(tokens->b + 4 * i);
    size_t nforms = index_forms(ops, offset, count, id, slot, slots);
    /* Pair forms only for large tables, where long-tag prefixes
       occupy at least one whole literal context. */
    if (nforms > 32 * 255) {
        size_t combined = combine(offset, id, count);
        if (combined < count) {
            count = combined;
            nforms = index_forms(ops, offset, count, id, slot, slots);
        }
    }
    for (size_t i = 0; i < nforms; i++)
        rank[i] = (uint32_t)i;
    qsort(rank, nforms, sizeof *rank, by_count);
    size_t rows = nforms < 65025 ? nforms : 65025;
    if (rows && forms[rank[0]].count >= 2) {
        /* With lc=3 each run of 32 possible previous bytes shares a
           literal model. Align the long-tag prefixes in large tables. */
        size_t pages = (rows - 1) / 255;
        size_t aligned = (pages + 31) / 32 * 32 * 255 + 1;
        size_t total = pages > 32 && rows < aligned && aligned <= 65025 ? aligned : rows;
        size_t s = 255 - (total - 1) / 255;
        size_t shorts = s < rows ? s : rows;
        /* Frequent long tags get low second bytes. Sort within each
           band to keep the column deltas small. */
        size_t frequent = shorts;
        while (frequent < rows && forms[rank[frequent]].count >= 24)
            frequent++;
        qsort(rank, shorts, sizeof *rank, by_length);
        qsort(rank + shorts, frequent - shorts, sizeof *rank, by_length);
        qsort(rank + frequent, rows - frequent, sizeof *rank, by_length);
        for (size_t i = 0; i < rows; i++)
            forms[rank[i]].row = (int32_t)i;
        if (s >= 32 && 255 - s >= 32) {
            cluster(rank, id, count, shorts);
            for (size_t i = 0; i < shorts; i++)
                forms[rank[i]].row = (int32_t)i;
        }
        put1(data, (unsigned)(total & 255));
        put1(data, (unsigned)(total >> 8));
        for (int lane = 0; lane < 8; lane++) {   /* each column delta coded */
            unsigned before = 0;
            for (size_t i = 0; i < rows; i++) {
                uint64_t key = forms[rank[i]].key;
                unsigned b = lane ? key >> 8 * (lane - 1) & 255 : key >> 56;
                put1(data, i ? (b - before) & 255 : b);
                before = b;
            }
            for (size_t i = rows; i < total; i++)
                put1(data, 0);          /* unused rows repeat the last */
        }
        buf pending = { 0 };
        for (size_t i = 0; i < count; i++) {
            int32_t row = id[i] == UINT32_MAX ? -1 : forms[id[i]].row;
            if (row < 0) {
                put(&pending, ops + offset[i], offset[i + 1] - offset[i]);
                continue;
            }
            literals(data, &pending);
            if ((size_t)row < s)
                put1(data, (unsigned)row + 1);
            else {
                put1(data, (unsigned)(s + 1 + (row - s) % (255 - s)));
                put1(data, (unsigned)((row - s) / (255 - s)));
            }
        }
        literals(data, &pending);
        free(pending.b);
    }
    free(slot);
    free(forms);
    free(rank);
    free(id);
    free(offset);
}

/* ---- LZMA: raw LZMA1 with an end marker ---- */

/* How the encoder looks for matches, in liblzma's terms (its
   lzma_options_lzma and numbers): the window, the match finder (its hash
   bytes, plus 0x10 for a binary tree), how deep it looks (0: liblzma's
   default for the finder), the nice length and the mode. lc/lp/pb are
   each stream's own. Every stream's window is at most the readers' 8 MiB
   (HEDDLE_WINDOW_BITS, FORMAT.md), an embedder's own streams too, since
   heddle_unpack is what reads them: compress() keeps it there. */
enum { MF_HC3 = 0x03, MF_HC4 = 0x04, MF_BT2 = 0x12, MF_BT3 = 0x13, MF_BT4 = 0x14 };
enum { MODE_FAST = 1, MODE_NORMAL = 2 };
typedef struct {
    uint32_t dict_size, nice_len, depth;
    unsigned mf, mode;
} setting;

/* A member's setting unless told otherwise: an 8 MiB window, BT3, depth
   256, nice length 64, which packed the README's game core smallest with
   this encoder. */
static const setting MEMBER = { 1u << HEDDLE_WINDOW_BITS, 64, 256, MF_BT3, MODE_NORMAL };

/* The window a stream is written with: the setting's, but never past the
   readers' (HEDDLE_WINDOW_BITS), whatever an embedder's setting asks, so
   every stream this encoder writes is one heddle_unpack takes. A larger
   window would let a match reach further back than any reader looks. */
static uint32_t window(const setting *s)
{
    return s->dict_size < 1u << HEDDLE_WINDOW_BITS ? s->dict_size : 1u << HEDDLE_WINDOW_BITS;
}

#ifdef HEDDLE_LIBLZMA
static void compress(buf *out, const uint8_t *in, size_t n, const setting *s, unsigned lc, unsigned lp, unsigned pb)
{
    lzma_options_lzma opt;
    lzma_lzma_preset(&opt, 9 | LZMA_PRESET_EXTREME);
    opt.dict_size = window(s), opt.mf = (lzma_match_finder)s->mf, opt.depth = s->depth;
    opt.nice_len = s->nice_len, opt.mode = (lzma_mode)s->mode;
    opt.lc = lc, opt.lp = lp, opt.pb = pb;
    lzma_filter filters[] = { { LZMA_FILTER_LZMA1, &opt }, { LZMA_VLI_UNKNOWN, NULL } };
    size_t pos = 0, room = lzma_stream_buffer_bound(n);  /* .xz's bound: raw LZMA1 of random bytes takes more */
    lzma_ret r;
    out->n = 0;
    grow(out, room);
    while ((r = lzma_raw_buffer_encode(filters, NULL, in, n, out->b, &pos, out->cap)) == LZMA_BUF_ERROR)
        pos = 0, grow(out, out->cap + room);
    if (r != LZMA_OK)
        die("liblzma failed");
    out->n = pos;
}
#else
typedef struct {
    ISeqInStream in;
    const uint8_t *p;
    size_t n;
} reader;

typedef struct {
    ISeqOutStream out;
    buf *to;
} writer;

static SRes read_some(void *p, void *to, size_t *n)
{
    reader *r = p;
    if (*n > r->n)
        *n = r->n;
    if (*n)
        memcpy(to, r->p, *n);
    r->p += *n, r->n -= *n;
    return SZ_OK;
}

static size_t write_some(void *p, const void *from, size_t n)
{
    put(((writer *)p)->to, from, n);
    return n;
}

static void *alloc(void *p, size_t n) { (void)p; return malloc(n); }
static void release(void *p, void *q) { (void)p; free(q); }
static ISzAlloc heap = { alloc, release };

/* The SDK's names for the setting. Its own default depth is not
   liblzma's, so 0 is given as liblzma's. A window larger than the input
   finds nothing more, and the SDK clears a hash table as large as the
   window before it starts: so the window (window()) is cut to the input. */
static void compress(buf *out, const uint8_t *in, size_t n, const setting *s, unsigned lc, unsigned lp, unsigned pb)
{
    CLzmaEncProps props;
    unsigned tree = s->mf >> 4 & 1;
    uint32_t d = window(s);
    LzmaEncProps_Init(&props);
    props.level = 9, props.dictSize = d < n ? d : n < 4096 ? 4096 : (uint32_t)n;
    props.algo = s->mode == MODE_NORMAL;
    props.btMode = (int)tree, props.numHashBytes = (int)(s->mf & 15), props.fb = (int)s->nice_len;
    props.mc = s->depth ? s->depth : tree ? 16 + s->nice_len / 2 : 4 + s->nice_len / 4;
    props.numThreads = 1, props.writeEndMark = 1;
    props.lc = (int)lc, props.lp = (int)lp, props.pb = (int)pb;
    reader r = { { read_some }, in, n };
    writer w = { { write_some }, out };
    CLzmaEncHandle e = LzmaEnc_Create(&heap);
    out->n = 0;
    if (!e || LzmaEnc_SetProps(e, &props) != SZ_OK
        || LzmaEnc_Encode(e, &w.out, &r.in, NULL, &heap, &heap) != SZ_OK)
        die("the LZMA encoder failed");
    LzmaEnc_Destroy(e, &heap, &heap);
}
#endif

/* ---- Side by side ---- */

/* Candidates cover fields [start, stop), in order of increasing stop.
   The header goes with the first field, and field 19 is the data.
   A single block can use different properties than a solid member. */
typedef struct {
    unsigned start, stop, lc, lp, pb;
} group;

static const group SOLID = { 0, NS + 1, 3, 0, 2 };
static const group GROUPS[] = {
    { 0, 1, 0, 0, 1 }, { 1, 2, 3, 0, 0 }, { 2, 5, 0, 0, 0 }, { 5, 9, 0, 2, 2 },
    { 0, 9, 0, 0, 2 },
    { 0, 11, 0, 0, 2 }, { 9, 11, 0, 0, 0 },
    { 0, 14, 0, 0, 2 }, { 0, 14, 0, 0, 0 },
    { 9, 18, 1, 2, 2 }, { 11, 18, 1, 2, 2 }, { 11, 18, 0, 1, 2 }, { 14, 18, 0, 1, 2 },
    { 18, 19, 3, 0, 0 },
    { 19, 20, 0, 1, 2 }, { 19, 20, 0, 1, 1 }, { 19, 20, 3, 0, 1 },
    { 19, 20, 3, 0, 3 }, { 19, 20, 2, 0, 1 },
    { 0, 20, 0, 0, 0 }, { 0, 20, 2, 0, 0 },
};
enum { NGROUPS = sizeof GROUPS / sizeof *GROUPS, MAX_JOBS = 1 + 2 * NGROUPS };

typedef struct {
    const group *g;
    const uint8_t *in;
    size_t n;
    const setting *s;
    int xored, dictionary;
    buf out;
} job;

#ifdef _WIN32
static unsigned __stdcall work(void *p)
#else
static void *work(void *p)
#endif
{
    job *j = p;
    if (j->n)
        compress(&j->out, j->in, j->n, j->s, j->g->lc, j->g->lp, j->g->pb);
    return 0;
}

/* Each of n jobs, at most MAX_JOBS, in a thread of its own, side by side, as
   heddle.py compresses a member's tries: the same bytes as one after
   another, in the time of the longest. */
static void side_by_side(job *jobs, int n)
{
#ifdef _WIN32
    HANDLE t[MAX_JOBS];
    for (int i = 0; i < n; i++)
        if (!(t[i] = (HANDLE)_beginthreadex(NULL, 1u << 20, work, &jobs[i], 0, NULL)))
            die("cannot start a thread");
    for (int i = 0; i < n; i++)
        WaitForSingleObject(t[i], INFINITE), CloseHandle(t[i]);
#else
    pthread_t t[MAX_JOBS];
    pthread_attr_t a;
    if (pthread_attr_init(&a) || pthread_attr_setstacksize(&a, 1u << 20))
        die("cannot start a thread");
    for (int i = 0; i < n; i++)
        if (pthread_create(&t[i], &a, work, &jobs[i]))
            die("cannot start a thread");
    for (int i = 0; i < n; i++)
        pthread_join(t[i], NULL);
    pthread_attr_destroy(&a);
#endif
}

/* ---- The member ---- */

static uint32_t crc32(uint32_t crc, const uint8_t *p, size_t n)
{
    static uint32_t table[256];
    if (!table[1])
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int j = 0; j < 8; j++)
                c = c & 1 ? 0xEDB88320u ^ c >> 1 : c >> 1;
            table[i] = c;
        }
    crc = ~crc;
    while (n--)
        crc = table[(crc ^ *p++) & 255] ^ crc >> 8;
    return ~crc;
}

/* Keep the cheapest path to each field boundary, including the block
   headers and the dictionary's intermediate size. An empty range costs
   nothing and writes no block. The solid stream is always an option. */
static void member(buf *out, const buf *fields, size_t n, const uint8_t *ops, const buf *tokens, const setting *s)
{
    const uint8_t *f = fields->b;
    size_t offset[NS + 2] = { 0 };
    buf xored = { 0 }, dict = { 0 }, blocks = { 0 };
    job jobs[MAX_JOBS], *best[NS + 2] = { 0 };
    uint64_t cost[NS + 2] = { 0 };
    int njobs = 0;
    const char *magic = "HDS2";

    if (n > 0xFFFFFF00u || fields->n > LIMIT)
        die("an image is at most 0xffffff00 bytes");
    jobs[njobs++] = (job){ &SOLID, f, fields->n, s, 0, 0, { 0 } };
    if (fields->n >= 1024) {
        size_t end = 4 * (NS + 2);
        for (int i = 0; i < NS; i++) {
            end += load4(f + 8 + 4 * i);
            offset[i + 1] = end;
        }
        offset[NS + 1] = fields->n;
        if (offset[JCC_AT] < offset[JCC_AT + 1]) {
            put(&xored, f, offset[OP]);
            uint32_t prev = 0;
            for (size_t p = offset[JCC_AT]; p < offset[JCC_AT + 1]; p += 4) {
                uint32_t v = load4(f + p);
                store4(xored.b + p, v ^ prev);
                prev = v;
            }
        }
        for (int i = 0; i < NGROUPS; i++) {
            const group *g = &GROUPS[i];
            size_t a = offset[g->start], b = offset[g->stop];
            if (!g->start && g->stop == NS + 1 && fields->n > 65536)
                continue;
            jobs[njobs++] = (job){ g, f + a, b - a, s, 0, 0, { 0 } };
            if (xored.n && g->start <= JCC_AT && JCC_AT < g->stop && g->stop <= OP)
                jobs[njobs++] = (job){ g, xored.b + a, b - a, s, 1, 0, { 0 } };
            else if (g->start == OP && tokens->n > 4) {
                encode(&dict, ops, tokens);
                if (dict.n && dict.n <= n)
                    jobs[njobs++] = (job){ g, dict.b, dict.n, s, 0, 1, { 0 } };
            }
        }
    }
    side_by_side(jobs, njobs);
    for (int i = 1; i < njobs; i++) {
        job *j = &jobs[i];
        unsigned a = j->g->start, b = j->g->stop;
        uint64_t packed = (uint64_t)j->out.n + (j->dictionary ? 4 : 0);
        if ((a && !best[a]) || packed > LIMIT)
            continue;
        uint64_t bytes = cost[a] + (j->n ? 9 + packed : 0);
        if (!best[b] || bytes < cost[b])
            best[b] = j, cost[b] = bytes;
    }
    buf *payload = &jobs[0].out;
    if (best[NS + 1] && cost[NS + 1] < payload->n) {
        job *path[NS + 1];
        int length = 0;
        for (unsigned b = NS + 1; b; b = best[b]->g->start)
            path[length++] = best[b];
        magic = "HDB2";
        while (length) {
            job *j = path[--length];
            const group *g = j->g;
            if (!j->n)
                continue;
            if (j->xored)
                magic = "HDX2";
            put1(&blocks, j->dictionary ? 253 : (g->pb * 5 + g->lp) * 9 + g->lc);
            put4(&blocks, (uint32_t)j->out.n + (j->dictionary ? 4 : 0));
            put4(&blocks, (uint32_t)(offset[g->stop] - offset[g->start]));
            if (j->dictionary)
                put4(&blocks, (uint32_t)dict.n);
            put(&blocks, j->out.b, j->out.n);
        }
        payload = &blocks;
    }
    if (payload->n > LIMIT - 16)
        die("a member is at most 4 GiB - 1 bytes, the C reader's limit");
    out->n = 0;
    put(out, magic, 4);
    put4(out, (uint32_t)n);
    put4(out, (uint32_t)fields->n);
    put4(out, crc32(crc32(0, out->b, 12), payload->b, payload->n));
    put(out, payload->b, payload->n);
    for (int i = 0; i < njobs; i++)
        free(jobs[i].out.b);
    free(xored.b), free(dict.b), free(blocks.b);
}

/* The member of mem, read back by the C reader before it is given. */
static void pack(buf *out, const uint8_t *mem, size_t n, size_t lo, size_t hi, const setting *s)
{
    buf fields = { 0 }, tokens = { 0 };
    split(&fields, mem, n, lo, hi, &tokens);
    member(out, &fields, n, st[OP].b, &tokens, s);
    uint8_t *image = malloc(n + 1), *scratch = malloc(fields.n);
    if (!image || !scratch)
        die("out of memory");
    if (heddle_decode(out->b, (uint32_t)out->n, image, (uint32_t)n, scratch, (uint32_t)fields.n)
        || memcmp(image, mem, n))
        die("the member does not make the input again");
    free(image), free(scratch), free(fields.b), free(tokens.b);
}

int heddle_join(uint8_t *, uint32_t, uint8_t *, uint32_t, int);     /* unsplit.c */

/* The filter alone, for a packer that compresses elsewhere (heddle.py's
   pack(native=...)): a u32, the length of mem's fields, the fields as
   split.py makes them, then opcodes.py's dictionary of them, empty when no
   form repeats. The C reader's join makes the input again from the fields
   before they are given. */
static void fields_of(buf *out, const uint8_t *mem, size_t n, size_t lo, size_t hi)
{
    buf fields = { 0 }, tokens = { 0 }, dict = { 0 };
    split(&fields, mem, n, lo, hi, &tokens);
    if (fields.n > LIMIT)
        die("an image is at most 0xffffff00 bytes");
    if (tokens.n > 4)
        encode(&dict, st[OP].b, &tokens);
    uint8_t *image = malloc(n + 1), *scratch = malloc(fields.n);
    if (!image || !scratch)
        die("out of memory");
    memcpy(scratch, fields.b, fields.n);
    if (heddle_join(image, (uint32_t)n, scratch, (uint32_t)fields.n, 'S') || memcmp(image, mem, n))
        die("the fields do not make the input again");
    out->n = 0;
    put4(out, (uint32_t)fields.n);
    put(out, fields.b, fields.n);
    put(out, dict.b, dict.n);
    free(image), free(scratch), free(fields.b), free(tokens.b), free(dict.b);
}

/* ---- Files ---- */

static uint64_t rd(const uint8_t *d, size_t n, uint64_t off, int bytes)
{
    uint64_t v = 0;
    if (off > n || (uint64_t)bytes > n - off)
        die("invalid executable headers");
    for (int i = bytes; i--;)
        v = v << 8 | d[off + i];
    return v;
}

static int has(const uint8_t *d, size_t n, uint64_t off, const char *what, size_t len)
{
    return off <= n && len <= n - off && !memcmp(d + off, what, len);
}

/* File offsets of .text in a little-endian x86-64 ELF or PE. */
static void code_bounds(const uint8_t *d, size_t n, size_t *lo, size_t *hi)
{
    uint64_t offset = 0, length = 0;

    if (has(d, n, 0, "\x7f" "ELF\x02\x01", 6) && rd(d, n, 18, 2) == 62) {
        uint64_t table = rd(d, n, 40, 8), step = rd(d, n, 58, 2), count = rd(d, n, 60, 2);
        uint64_t names = rd(d, n, 62, 2), i;
        if (step < 64 || names >= count || table > n || step * count > n - table)
            die("invalid ELF section table");
        uint64_t start = rd(d, n, table + step * names + 24, 8);
        uint64_t avail = rd(d, n, table + step * names + 32, 8);
        avail = start > n ? 0 : avail < n - start ? avail : n - start;
        for (i = 0; i < count; i++) {
            uint64_t entry = table + i * step, name = rd(d, n, entry, 4);
            if (name <= avail && 6 <= avail - name && !memcmp(d + start + name, ".text", 6)
                && rd(d, n, entry + 4, 4) == 1 && rd(d, n, entry + 8, 8) & 4) {
                offset = rd(d, n, entry + 24, 8), length = rd(d, n, entry + 32, 8);
                break;
            }
        }
        if (i == count)
            die("missing executable .text");
    } else if (has(d, n, 0, "MZ", 2)) {
        uint64_t pe = rd(d, n, 60, 4), i, count;
        if (!has(d, n, pe, "PE\0\0\x64\x86", 6))
            die("expected x86-64 PE");
        count = rd(d, n, pe + 6, 2);
        uint64_t optional = rd(d, n, pe + 20, 2);
        for (i = 0; i < count; i++) {
            uint64_t entry = pe + 24 + optional + i * 40;
            if (has(d, n, entry, ".text\0\0\0", 8)) {
                uint64_t virtual = rd(d, n, entry + 8, 4), stored = rd(d, n, entry + 16, 4);
                offset = rd(d, n, entry + 20, 4), length = virtual < stored ? virtual : stored;
                break;
            }
        }
        if (i == count)
            die("missing PE .text");
    } else
        die("supply --code LO HI for a raw image");
    if (offset > n || length > n - offset)
        die("code runs past end of file");
    *lo = (size_t)offset, *hi = (size_t)(offset + length);
}

static void fail(const char *path)
{
    fprintf(stderr, "heddle: %s: %s\n", path, strerror(errno));
    exit(1);
}

static void slurp(buf *x, const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        fail(path);
    for (;;) {
        grow(x, 1 << 16);
        size_t got = fread(x->b + x->n, 1, x->cap - x->n, f);
        x->n += got;
        if (!got)
            break;
    }
    if (ferror(f))
        fail(path);
    fclose(f);
}

static void spill(const char *path, const uint8_t *p, size_t n)
{
    FILE *f = fopen(path, "wb");
    if (!f || fwrite(p, 1, n, f) != n || fclose(f))
        fail(path);
}

/* BCJ2 with three LZMA streams, as 7-Zip packs it, if 7z or 7zz runs. */
static long long bcj2(const uint8_t *d, size_t n)
{
    static const char *const sevens[] = { "7z", "7zz" };
    char dir[4096], file[4200], arc[4200], cmd[9000], line[512];
    long long packed = -1;
#ifdef _WIN32
    const char *null = "NUL", *c = "";
    char *name = _tempnam(NULL, "heddle");
    if (!name || snprintf(dir, sizeof dir, "%s", name) >= (int)sizeof dir || _mkdir(dir))
        return free(name), -1;
    free(name);
    snprintf(file, sizeof file, "%s\\bin", dir);
    snprintf(arc, sizeof arc, "%s\\a.7z", dir);
#else
    const char *tmp = getenv("TMPDIR"), *null = "/dev/null", *c = "LC_ALL=C ";
    snprintf(dir, sizeof dir, "%s/heddle-XXXXXX", tmp && *tmp ? tmp : "/tmp");
    if (!mkdtemp(dir))
        return -1;
    snprintf(file, sizeof file, "%s/bin", dir);
    snprintf(arc, sizeof arc, "%s/a.7z", dir);
#endif
    spill(file, d, n);
    for (int i = 0; i < 2 && packed < 0; i++) {
        snprintf(cmd, sizeof cmd, "%s a -m0=BCJ2 -m1=LZMA:d=8m:fb=96 -m2=LZMA:d=8m:fb=96 "
                 "-m3=LZMA:d=8m:fb=96 -mb0:1 -mb0s1:2 -mb0s2:3 -sibin \"%s\" <\"%s\" >%s 2>&1",
                 sevens[i], arc, file, null);
        if (system(cmd)) {
            remove(arc);
            continue;
        }
        snprintf(cmd, sizeof cmd, "%s%s l -slt \"%s\" 2>%s", c, sevens[i], arc, null);
        FILE *p = popen(cmd, "r");
        while (p && fgets(line, sizeof line, p))
            if (packed < 0 && !strncmp(line, "Packed Size = ", 14))
                packed = strtoll(line + 14, NULL, 10);
        if (p)
            pclose(p);
        remove(arc);
    }
    remove(file);
#ifdef _WIN32
    _rmdir(dir);
#else
    rmdir(dir);
#endif
    return packed;
}

static size_t lzma_size(const uint8_t *d, size_t n, int x86, const setting *s)
{
    buf in = { 0 }, out = { 0 };
    put(&in, d, n);
    if (x86) {
        UInt32 state;
        x86_Convert_Init(state);
        x86_Convert(in.b, n, 0, &state, 1);
    }
    compress(&out, in.b, n, s, 3, 0, 2);
    free(in.b), free(out.b);
    return out.n;
}

/* ---- The command ---- */

static void usage(void)
{
    fputs("usage: heddle pack INPUT OUTPUT [--code LO HI] [SETTING]\n"
          "       heddle unpack INPUT OUTPUT\n"
          "       heddle fields INPUT OUTPUT [--code LO HI]\n"
          "       heddle compare INPUT [--code LO HI] [SETTING]\n"
          "SETTING: --dict-size N (at most 8 MiB), --nice-len N, --depth N,\n"
          "         --mf hc3|hc4|bt2|bt3|bt4, --mode fast|normal\n", stderr);
    exit(2);
}

/* A number as Python's int(s, 0) reads it: decimal, 0x, 0o or 0b. */
static uint64_t number(const char *s)
{
    unsigned base = 10;
    uint64_t v = 0;
    int digits = 0;

    if (s[0] == '0' && s[1] && strchr("xXoObB", s[1]))
        base = strchr("xX", s[1]) ? 16 : strchr("oO", s[1]) ? 8 : 2, s += 2;
    else if (s[0] == '0' && s[1])
        usage();
    for (; *s; s++) {
        unsigned d = *s >= '0' && *s <= '9' ? (unsigned)(*s - '0')
                   : *s >= 'a' && *s <= 'f' ? (unsigned)(*s - 'a' + 10)
                   : *s >= 'A' && *s <= 'F' ? (unsigned)(*s - 'A' + 10) : 99;
        if (*s == '_' && digits)
            continue;
        if (d >= base || v > (UINT64_MAX - d) / base)
            usage();
        v = v * base + d, digits++;
    }
    if (!digits)
        usage();
    return v;
}

/* The setting's option name, with its value: 1 if name is one of them. A
   window past the readers' 8 MiB is refused, not cut. */
static int option(setting *s, const char *name, const char *value)
{
    static const char *const finders[] = { "hc3", "hc4", "bt2", "bt3", "bt4" };
    static const unsigned mfs[] = { MF_HC3, MF_HC4, MF_BT2, MF_BT3, MF_BT4 };
    uint64_t v;
    int f = 0;

    if (!strcmp(name, "--mf")) {
        while (f < 5 && strcmp(value, finders[f]))
            f++;
        if (f == 5)
            usage();
        s->mf = mfs[f];
    } else if (!strcmp(name, "--mode")) {
        if (strcmp(value, "fast") && strcmp(value, "normal"))
            usage();
        s->mode = strcmp(value, "fast") ? MODE_NORMAL : MODE_FAST;
    } else if (!strcmp(name, "--dict-size")) {
        if ((v = number(value)) < 4096 || v > 1u << HEDDLE_WINDOW_BITS)
            usage();
        s->dict_size = (uint32_t)v;
    } else if (!strcmp(name, "--nice-len")) {
        if ((v = number(value)) < 2 || v > 273)
            usage();
        s->nice_len = (uint32_t)v;
    } else if (!strcmp(name, "--depth")) {
        if ((v = number(value)) > UINT32_MAX)
            usage();
        s->depth = (uint32_t)v;
    } else
        return 0;
    return 1;
}

int main(int argc, char **argv)
{
    const char *cmd = argc > 1 ? argv[1] : "", *path[2] = { 0 };
    int paths = 0, bounded = 0, want;
    uint64_t lo = 0, hi = 0;
    setting s = MEMBER;

    want = !strcmp(cmd, "compare") ? 1
         : !strcmp(cmd, "pack") || !strcmp(cmd, "unpack") || !strcmp(cmd, "fields") ? 2 : 0;
    if (!want)
        usage();
    for (int i = 2; i < argc; i++)
        if (!strcmp(argv[i], "--code") && strcmp(cmd, "unpack") && i + 2 < argc && !bounded)
            lo = number(argv[i + 1]), hi = number(argv[i + 2]), i += 2, bounded = 1;
        else if ((!strcmp(cmd, "pack") || !strcmp(cmd, "compare")) && i + 1 < argc
                 && option(&s, argv[i], argv[i + 1]))
            i++;
        else if (argv[i][0] == '-' && argv[i][1])
            usage();
        else if (paths < want)
            path[paths++] = argv[i];
        else
            usage();
    if (paths != want)
        usage();

    tables();
    buf in = { 0 }, out = { 0 };
    slurp(&in, path[0]);
    if (!strcmp(cmd, "unpack")) {
        if (in.n < 16 || in.n > LIMIT
            || (memcmp(in.b, "HDL1", 4) && memcmp(in.b, "HDS2", 4) && memcmp(in.b, "HDB2", 4)
                && memcmp(in.b, "HDX2", 4))
            || load4(in.b + 4) > 256u << 20 || load4(in.b + 8) > 256u << 20)
            die("invalid header or size limit exceeded");
        uint32_t n = load4(in.b + 4), need = load4(in.b + 8);
        uint8_t *image = malloc(n + 1), *scratch = malloc(need + 1);
        if (!image || !scratch)
            die("out of memory");
        if (heddle_decode(in.b, (uint32_t)in.n, image, n, scratch, need))
            die("invalid member");
        spill(path[1], image, n);
        free(image), free(scratch), free(in.b);
        return 0;
    }
    size_t l, h;
    if (bounded) {
        if (lo > hi || hi > in.n)
            die("invalid image size or code bounds");
        l = (size_t)lo, h = (size_t)hi;
    } else
        code_bounds(in.b, in.n, &l, &h);
    if (!strcmp(cmd, "fields")) {
        fields_of(&out, in.b, in.n, l, h);
        spill(path[1], out.b, out.n);
        free(in.b), free(out.b);
        return 0;
    }
    pack(&out, in.b, in.n, l, h, &s);
    if (!strcmp(cmd, "pack"))
        spill(path[1], out.b, out.n);
    else {
        long long seven = bcj2(in.b, in.n);
        printf("input\tLZMA\tx86 BCJ\tBCJ2\theddle\n%llu\t%llu\t%llu\t", (unsigned long long)in.n,
               (unsigned long long)lzma_size(in.b, in.n, 0, &s), (unsigned long long)lzma_size(in.b, in.n, 1, &s));
        if (seven < 0)
            printf("n/a");
        else
            printf("%lld", seven);
        printf("\t%llu\n", (unsigned long long)(out.n - 16));
    }
    free(in.b), free(out.b);
    return 0;
}
