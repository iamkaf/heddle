/* tests/window.c: an embedder's own stream, compressed by pack.c's
   compress() with a window larger than the readers' (64 MiB, liblzma's
   preset 9, as an embedder may ask), is still one heddle_unpack takes:
   compress() keeps every stream inside HEDDLE_WINDOW_BITS. The input is
   4 KiB of noise, 9 MiB of zeros and the noise again, so a window past
   8 MiB would find the noise a match too far back for any reader.

       window              exits 0 when the stream reads back whole

   Built as tests/pack.py builds pack.c, as it is and with liblzma. */

#define main heddle_main
#include "../pack.c"
#undef main

int heddle_unpack(const uint8_t *src, uint32_t n, uint8_t *dst, uint32_t size);   /* ../unpack.c */

int main(void)
{
    enum { NOISE = 4096, GAP = 9 << 20, N = NOISE + GAP + NOISE };
    static const setting wide = { 1u << 26, 32, 0, MF_BT4, MODE_NORMAL };
    uint8_t *in = calloc(N, 1), *back = malloc(N);
    uint32_t x = 1;
    buf out = { 0 };

    if (!in || !back)
        return fprintf(stderr, "window: no memory\n"), 1;
    for (size_t i = 0; i < NOISE; i++)
        x = x * 1103515245u + 12345u, in[i] = in[NOISE + GAP + i] = (uint8_t)(x >> 16);
    compress(&out, in, N, &wide, 3, 0, 2);
    if (heddle_unpack(out.b, (uint32_t)out.n, back, N) || memcmp(in, back, N))
        return fprintf(stderr, "window: a %zu-byte stream reaches past the readers' window\n", out.n), 1;
    printf("window: %zu bytes, read back whole\n", out.n);
    free(in), free(back), free(out.b);
    return 0;
}
