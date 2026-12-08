// Alpha test shared by the texture uploader and the on-disk BC3 pack.
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string.h>

static inline int bc3_block_opaque(const uint8_t *block) {
    // Both alpha endpoints are 255. Only index 6 then decodes to zero.
    if (block[0] != 255 || block[1] != 255) return 0;
    uint64_t indices = 0;
    memcpy(&indices, block + 2, 6);
    uint64_t match = ~(indices ^ 0xDB6DB6DB6DB6ull);
    return !(match & (match >> 1) & (match >> 2) & 0x249249249249ull);
}

static inline int vkt_bc3_opaque(const uint8_t *src, size_t size) {
    for (size_t off = 0; off + 16 <= size; off += 16)
        if (!bc3_block_opaque(src + off)) return 0;
    return 1;
}
