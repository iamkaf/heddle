/* The C and Blood readers on the same damaged members, in one process.

   differential SEED COUNT MEMBER...

   Each case changes one to four bytes of a member's payload, or its header's
   sizes, or cuts it short, and then makes the checksum good again, so that the
   damage is met by the readers' own checks. Both must give the same verdict,
   and for a member they accept the same image and a clear scratch. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../heddle.h"

int heddle_blood_decode(const uint8_t *, size_t, uint8_t *, size_t, uint8_t *, size_t);

static uint64_t state;

static uint32_t draw(uint32_t below)
{
    state ^= state << 13, state ^= state >> 7, state ^= state << 17;
    return (uint32_t)((state >> 16) % below);
}

static uint32_t load(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }

static void seal(uint8_t *m, uint32_t n)
{
    uint32_t crc = ~0u;
    for (uint32_t i = 0; i < n; i++) {
        if (i >= 12 && i < 16)
            continue;
        crc ^= m[i];
        for (int j = 0; j < 8; j++)
            crc = crc >> 1 ^ (0xedb88320u & (0u - (crc & 1)));
    }
    crc = ~crc;
    memcpy(m + 12, &crc, 4);
}

int main(int argc, char **argv)
{
    unsigned long accepted = 0, refused = 0;
    if (argc < 4)
        return 2;
    state = strtoull(argv[1], NULL, 0) * 0x9E3779B97F4A7C15u + 1;
    long count = atol(argv[2]);
    for (int a = 3; a < argc; a++) {
        FILE *f = fopen(argv[a], "rb");
        static uint8_t whole[1 << 24];
        uint32_t n = f ? (uint32_t)fread(whole, 1, sizeof whole, f) : 0;
        if (n < 21)
            return fprintf(stderr, "%s: no member\n", argv[a]), 2;
        fclose(f);
        for (long c = 0; c < count; c++) {
            uint32_t size = n;
            uint8_t *m = malloc(n);
            memcpy(m, whole, n);
            unsigned kind = draw(16);
            if (kind == 0)
                size = 21 + draw(n - 20);
            else if (kind == 1)
                m[4 + draw(8)] ^= (uint8_t)(1u << draw(8));
            else if (kind == 2)
                m[2] = "SBXL"[draw(4)], m[3] = m[2] == 'L' ? '1' : '2';
            else
                for (unsigned i = 1 + draw(4); i--;)
                    m[16 + (draw(2) ? draw(n - 16) : draw(n - 16 < 64 ? n - 16 : 64))] ^= (uint8_t)(1 + draw(255));
            seal(m, size);
            uint32_t image = load(m + 4), fields = load(m + 8);
            if (image > 1u << 26 || fields > 1u << 26)
                image = load(whole + 4), fields = load(whole + 8);
            uint8_t *d[2], *s[2];
            for (int i = 0; i < 2; i++) {
                d[i] = calloc(image + 1, 1), s[i] = malloc(fields + 1);
                memset(s[i], 0xac, fields);
            }
            int x = heddle_decode(m, size, d[0], image, s[0], fields);
            int y = heddle_blood_decode(m, size, d[1], image, s[1], fields);
            if (!x != !y)
                return fprintf(stderr, "%s case %ld: C %d, Blood %d\n", argv[a], c, x, y), 3;
            if (!x) {
                if (memcmp(d[0], d[1], image) || memcmp(s[0], s[1], fields))
                    return fprintf(stderr, "%s case %ld: other bytes\n", argv[a], c), 4;
                accepted++;
            } else
                refused++;
            for (int i = 0; i < 2; i++)
                free(d[i]), free(s[i]);
            free(m);
        }
    }
    printf("%lu damaged members: %lu accepted alike, %lu refused alike\n", accepted + refused, accepted, refused);
    return 0;
}
