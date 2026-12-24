#ifndef HEDDLE_H
#define HEDDLE_H
#include <stdint.h>

/* The readers' window: every LZMA stream, a member's or one given to
   heddle_unpack, is decoded with each match distance below
   1 << HEDDLE_WINDOW_BITS (8 MiB), and a stream reaching further back is
   refused. Heddle's packers keep every stream they write inside it, and
   heddle.py reads the number from here, so the two sides cannot drift. */
#define HEDDLE_WINDOW_BITS 23

/* Compile unpack.c and unsplit.c with -DHEDDLE_CHECKED. Little-endian host.
   A member starts with a four-byte tag (HDS2, HDB2, HDX2, or version 1's
   HDL1; FORMAT.md), then little-endian u32 output and scratch sizes and
   CRC32. Set your own resource limits before allocating either buffer.
   Limits, which the writer keeps and this reader checks: a member is at
   most 0xffffffff bytes, its image at most 0xffffff00, and its scratch at
   most 0xffffffff, or PTRDIFF_MAX on a host with 32-bit pointers.
   Pass three disjoint buffers with their actual lengths. Contents of dst
   and scratch are unspecified on error. Success clears the used scratch.
   Peak caller storage = input + output + scratch, plus fixed static state
   and a small call stack. Calls must be serialized. Zero means success. */
int heddle_decode(const uint8_t *src, uint32_t bytes, uint8_t *dst,
                  uint32_t capacity, uint8_t *scratch, uint32_t available);

/* The same with the state the caller's, so calls may run at once, each with
   its own: compile unpack.c and unsplit.c with -DHEDDLE_STATE too, which
   gives heddle_decode_with in place of heddle_decode. The state needs no
   setting up and carries nothing from one call to the next. */
typedef struct {
    uint16_t p[7991];                   /* unpack.c's NPROBS */
    const uint8_t *in;
    uint32_t inlen, inpos, range, code;
    uint8_t *dst, *st[20], *end[20];    /* unsplit.c's */
    uint32_t o, lim, floor;
    int failed, legacy;
} heddle_state;
int heddle_decode_with(heddle_state *state, const uint8_t *src, uint32_t bytes,
                       uint8_t *dst, uint32_t capacity, uint8_t *scratch,
                       uint32_t available);

/* With HEDDLE_STATE, scratch may also overlap dst, if it starts at least
   heddle_gap(src, bytes) bytes after it: the image is then put together over
   the fields it is made from. One buffer of the gap and the member's scratch
   size holds both. The gap is never more than the image size; a smaller one
   than the member needs is refused. */
uint32_t heddle_gap(const uint8_t *src, uint32_t bytes);
#endif
