// The formats of Direct3D 9: how they lie in memory, and what stands for them on the chip.
#pragma once
#include "../src/format.h"

#include <d3d9.h>

namespace gd {

constexpr D3DFORMAT fourcc(char a, char b, char c, char d) {
    return D3DFORMAT(uint32_t(uint8_t(a)) | uint32_t(uint8_t(b)) << 8 | uint32_t(uint8_t(c)) << 16 | uint32_t(uint8_t(d)) << 24);
}
constexpr D3DFORMAT FORMAT_INTZ = fourcc('I', 'N', 'T', 'Z'), FORMAT_DF24 = fourcc('D', 'F', '2', '4'), FORMAT_DF16 = fourcc('D', 'F', '1', '6'),
                    FORMAT_NULL = fourcc('N', 'U', 'L', 'L'), FORMAT_ATI1 = fourcc('A', 'T', 'I', '1'), FORMAT_ATI2 = fourcc('A', 'T', 'I', '2');

struct Format9 {
    D3DFORMAT format = D3DFMT_UNKNOWN;
    uint8_t bytes = 0;                      // of a texel or of a block, in the game's memory
    uint8_t block = 1;
    DXGI_FORMAT image = DXGI_FORMAT_UNKNOWN;    // without a type where views of two kinds are taken
    DXGI_FORMAT plain = DXGI_FORMAT_UNKNOWN, srgb = DXGI_FORMAT_UNKNOWN;
    DXGI_FORMAT depth = DXGI_FORMAT_UNKNOWN;    // of what is drawn into as depth
    const char* order = nullptr;            // which part each of the four numbers read is: rgba, 0 or 1
    // Where the chip has no such format: turns texels into what it has.
    void (*convert)(uint8_t* to, const uint8_t* from, uint32_t texels) = nullptr;
    uint8_t bits = 0;                       // of depth, for its bias
    bool stencil = false, alpha = false;
    bool target = false;                    // may be drawn into
    bool compares = false;                  // reading it compares

    explicit operator bool() const { return format != D3DFMT_UNKNOWN; }
    bool chip() const { return image != DXGI_FORMAT_UNKNOWN; }
    uint32_t pitch(uint32_t width) const { return block > 1 ? (width + block - 1) / block * bytes : (width * bytes + 3) & ~3u; }
    uint32_t rows(uint32_t height) const { return (height + block - 1) / block; }
    VkComponentMapping swizzle() const;
};

const Format9& format9(D3DFORMAT format);

}  // namespace gd
