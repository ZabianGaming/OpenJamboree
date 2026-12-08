// OpenJamboree - see LICENSE.txt and NOTICE.txt.
// Consume bounded block-linear texture levels on stdin and use the runtime pack codec.
#include "vk_astc.h"
#include "s2tex.h"

#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <fcntl.h>
#include <io.h>
#include <vector>

extern "C" void nxrt_logf(const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    vfprintf(stderr, fmt, args);
    va_end(args);
    fputc('\n', stderr);
}

extern "C" uint64_t now_ns() {
    using namespace std::chrono;
    return duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count();
}

struct level_header {
    uint32_t width, height, block_w, block_h, srgb, block_height, size;
};
static_assert(sizeof(level_header) == 28);

static int fail(const char *message) {
    fprintf(stderr, "%s\n", message);
    return 1;
}

int main() {
    if (_setmode(_fileno(stdin), _O_BINARY) < 0 || !vka_pack_ready())
        return fail("Cannot open texture prep input or cache");
    size_t written = 0, reused = 0;
    std::vector<uint8_t> tiled, linear, rgba, bc3;
    level_header level;
    while (true) {
        size_t got = fread(&level, 1, sizeof(level), stdin);
        if (!got && feof(stdin) && !ferror(stdin)) break;
        if (got != sizeof(level)) return fail("Incomplete texture level header");
        auto [w, h, bw, bh, srgb, block_height, size] = level;
        if (!w || !h || w > 4096 || h > 4096 || bw < 4 || bw > 12 ||
            bh < 4 || bh > 12 || srgb > 1 || block_height > 5)
            return fail("Unsupported texture level");
        s2tex_surface surface = {(w + bw - 1) / bw, (h + bh - 1) / bh,
                                 1, 16, block_height, 0, 0, S2TEX_TX1};
        if (size != s2tex_size(&surface)) return fail("Incorrect block-linear texture size");
        tiled.resize(size);
        if (fread(tiled.data(), 1, size, stdin) != size) return fail("Incomplete texture level");
        const size_t pitch = size_t(surface.width) * 16;
        linear.resize(pitch * surface.height);
        if (s2tex_deswizzle(&surface, tiled.data(), size, linear.data(), pitch, 0))
            return fail("Cannot linearize texture level");

        vka_key key;
        vka_key_of(linear.data(), linear.size(), w, h, 1, bw, bh, srgb, &key);
        const size_t out_size = vka_bc7_size(w, h, 1);
        if (vka_pack_has(&key, out_size)) {
            ++reused;
            continue;
        }
        rgba.resize(size_t(w) * h * 4);
        bc3.resize(out_size);
        if (vka_decode_rgba8(linear.data(), w, h, 1, bw, bh, srgb, rgba.data()) ||
            vka_encode_bc7_st(rgba.data(), w, h, VKA_FAST, bc3.data()))
            return fail("Cannot convert texture level");
        vka_pack_put(&key, bc3.data(), out_size);
        if (!vka_pack_has(&key, out_size)) return fail("Cannot store texture level in cache");
        ++written;
    }
    printf("Vulkan texture cache: %zu levels written, %zu reused\n", written, reused);
    return 0;
}
