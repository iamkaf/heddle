/* The benchmark's inputs from an image: stream IMAGE STREAM MEMBER prints the
   code's bounds and writes the fields as one LZMA stream, lc/lp/pb 3/0/2, and
   the member. */
#define main heddle_main
#include "../../pack.c"
#undef main

int main(int argc, char **argv)
{
    buf in = { 0 }, out = { 0 }, fields = { 0 }, tokens = { 0 };
    size_t lo, hi;
    if (argc != 4)
        return 2;
    tables();
    slurp(&in, argv[1]);
    code_bounds(in.b, in.n, &lo, &hi);
    split(&fields, in.b, in.n, lo, hi, &tokens);
    compress(&out, fields.b, fields.n, &MEMBER, 3, 0, 2);
    spill(argv[2], out.b, out.n);
    pack(&out, in.b, in.n, lo, hi, &MEMBER);
    spill(argv[3], out.b, out.n);
    printf("%zu %zu\n", lo, hi);
    return 0;
}
