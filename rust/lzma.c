/* Keep the two native LZMA option structures on the C side of the ABI. */
#include <stdint.h>
#include <stdlib.h>
#include "../heddle.h"
#ifdef HEDDLE_LIBLZMA
#include <lzma.h>
#else
#include "../lzma/LzmaEnc.h"

static void *allocate(void *p, size_t n) { (void)p; return malloc(n); }
static void release(void *p, void *q) { (void)p; free(q); }
#endif

/* heddle_decode with its state on this call's stack, so threads need no lock. */
int heddle_read(const uint8_t *src, uint32_t bytes, uint8_t *dst, uint32_t capacity,
                uint8_t *scratch, uint32_t available)
{
    heddle_state state;
    return heddle_decode_with(&state, src, bytes, dst, capacity, scratch, available);
}

/* Return 0 on success, 1 for a short output buffer and -1 on error. */
int heddle_lzma(const uint8_t *src, size_t n, uint8_t *dst, size_t *size,
                uint32_t dict, uint32_t nice, uint32_t depth, unsigned mf,
                unsigned mode, unsigned props)
{
    unsigned lc = props % 9, lp = props / 9 % 5, pb = props / 45;
#ifdef HEDDLE_LIBLZMA
    lzma_options_lzma opt;
    lzma_lzma_preset(&opt, 9 | LZMA_PRESET_EXTREME);
    opt.dict_size = dict, opt.nice_len = nice, opt.depth = depth;
    opt.mf = (lzma_match_finder)mf, opt.mode = (lzma_mode)mode;
    opt.lc = lc, opt.lp = lp, opt.pb = pb;
    lzma_filter filters[] = { { LZMA_FILTER_LZMA1, &opt }, { LZMA_VLI_UNKNOWN, NULL } };
    size_t pos = 0;
    lzma_ret r = lzma_raw_buffer_encode(filters, NULL, src, n, dst, &pos, *size);
    *size = pos;
    return r == LZMA_OK ? 0 : r == LZMA_BUF_ERROR ? 1 : -1;
#else
    ISzAlloc heap = { allocate, release };
    CLzmaEncProps opt;
    LzmaEncProps_Init(&opt);
    opt.level = 9, opt.dictSize = dict < n ? dict : n < 4096 ? 4096 : (uint32_t)n;
    opt.fb = (int)nice, opt.btMode = (mf >> 4) & 1, opt.numHashBytes = mf & 15;
    opt.mc = depth ? depth : opt.btMode ? 16 + nice / 2 : 4 + nice / 4;
    opt.algo = mode == 2, opt.numThreads = 1, opt.writeEndMark = 1;
    opt.lc = (int)lc, opt.lp = (int)lp, opt.pb = (int)pb;
    Byte header[LZMA_PROPS_SIZE];
    size_t len = sizeof header;
    SRes r = LzmaEncode(dst, size, src, n, &opt, header, &len, 1, NULL, &heap, &heap);
    return r == SZ_OK ? 0 : r == SZ_ERROR_OUTPUT_EOF ? 1 : -1;
#endif
}
