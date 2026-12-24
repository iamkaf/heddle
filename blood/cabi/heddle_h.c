/* heddle.h's entry point on the Blood reader. A C uint32_t argument leaves the top half of its
   register undefined, and Blood's slices take a size_t, so the lengths are widened here. */
#include <stddef.h>
#include "../../heddle.h"

int heddle_blood_decode(const uint8_t *, size_t, uint8_t *, size_t, uint8_t *, size_t);

int heddle_decode(const uint8_t *src, uint32_t bytes, uint8_t *dst, uint32_t capacity,
                  uint8_t *scratch, uint32_t available)
{
    return heddle_blood_decode(src, bytes, dst, capacity, scratch, available);
}
