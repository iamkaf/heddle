/* The C side of the in-process benchmark: bench IMAGE LO HI STREAM MEMBER N.

   Times pack.c's split and opcode dictionary, unsplit.c, the LZMA decoder and
   the whole reader, N times each, and prints one line per part: its name, the
   CRC-32 of what it made, and each run's nanoseconds. bench.blood and rust/
   print the same lines, so that their outputs can be held against each other.
   Buffers are made, and outputs hashed, off the clock. */
#define main heddle_main
#include "../../pack.c"
#undef main
#include <time.h>

int heddle_unpack(const uint8_t *, uint32_t, uint8_t *, uint32_t);

static uint64_t now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000000u + (uint64_t)t.tv_nsec;
}

static void row(const char *name, uint32_t crc, const uint64_t *ns, int n)
{
    printf("%s %08x", name, crc);
    for (int i = 0; i < n; i++)
        printf(" %llu", (unsigned long long)ns[i]);
    printf("\n");
}

int main(int argc, char **argv)
{
    if (argc != 7)
        return 2;
    buf in = { 0 }, stream = { 0 }, whole = { 0 }, fields = { 0 }, tokens = { 0 }, dict = { 0 };
    slurp(&in, argv[1]), slurp(&stream, argv[4]), slurp(&whole, argv[5]);
    size_t lo = strtoull(argv[2], NULL, 0), hi = strtoull(argv[3], NULL, 0);
    int n = atoi(argv[6]);
    uint64_t *ns = malloc((size_t)n * sizeof *ns), t;
    tables();

    for (int i = 0; i < n; i++) {       /* the first grows the streams, as a packer's only one does */
        for (int s = 0; s < NS; s++)
            free(st[s].b), st[s] = (buf){ 0 };
        free(fields.b), free(tokens.b), fields = tokens = (buf){ 0 };
        t = now();
        split(&fields, in.b, in.n, lo, hi, &tokens);
        ns[i] = now() - t;
    }
    row("split", crc32(0, fields.b, fields.n), ns, n);

    for (int i = 0; i < n; i++) {
        free(dict.b), dict = (buf){ 0 };
        t = now();
        encode(&dict, st[OP].b, &tokens);
        ns[i] = now() - t;
    }
    row("dictionary", crc32(0, dict.b, dict.n), ns, n);

    uint8_t *image = calloc(in.n + 1, 1), *scratch = malloc(fields.n);
    int bad = 0;
    for (int i = 0; i < n; i++) {
        memcpy(scratch, fields.b, fields.n);
        t = now();
        bad |= heddle_join(image, (uint32_t)in.n, scratch, (uint32_t)fields.n, 'S');
        ns[i] = now() - t;
    }
    row("unsplit", crc32(0, image, in.n), ns, n);

    for (int i = 0; i < n; i++) {
        t = now();
        bad |= heddle_unpack(stream.b, (uint32_t)stream.n, scratch, (uint32_t)fields.n);
        ns[i] = now() - t;
    }
    row("lzma", crc32(0, scratch, fields.n), ns, n);

    for (int i = 0; i < n; i++) {
        t = now();
        bad |= heddle_decode(whole.b, (uint32_t)whole.n, image, (uint32_t)in.n, scratch, (uint32_t)fields.n);
        ns[i] = now() - t;
    }
    row("reader", crc32(0, image, in.n), ns, n);
    return bad;
}
