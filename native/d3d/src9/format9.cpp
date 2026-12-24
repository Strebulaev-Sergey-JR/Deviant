#include "format9.h"

#include <cstring>
#include <iterator>

namespace gd {
namespace {

void from44(uint8_t* to, const uint8_t* from, uint32_t n) {
    for (uint32_t i = 0; i < n; i++) {
        to[i * 2] = uint8_t((from[i] & 15) * 17);
        to[i * 2 + 1] = uint8_t((from[i] >> 4) * 17);
    }
}
void from332(uint8_t* to, const uint8_t* from, uint32_t n) {
    for (uint32_t i = 0; i < n; i++) {
        uint32_t v = from[i];
        to[i * 4] = uint8_t((v & 3) * 85);
        to[i * 4 + 1] = uint8_t((v >> 2 & 7) * 255 / 7);
        to[i * 4 + 2] = uint8_t((v >> 5) * 255 / 7);
        to[i * 4 + 3] = 255;
    }
}
void from888(uint8_t* to, const uint8_t* from, uint32_t n) {
    for (uint32_t i = 0; i < n; i++) {
        memcpy(to + i * 4, from + i * 3, 3);
        to[i * 4 + 3] = 255;
    }
}
int8_t signed5(uint32_t v) {
    int s = int(v << 27) >> 27;
    return int8_t(s < -15 ? -127 : s * 127 / 15);
}
// Bumps with a brightness: both become fractions that may be negative.
void from556(uint8_t* to, const uint8_t* from, uint32_t n) {
    for (uint32_t i = 0; i < n; i++) {
        uint32_t v = from[i * 2] | from[i * 2 + 1] << 8;
        to[i * 4] = uint8_t(signed5(v & 31));
        to[i * 4 + 1] = uint8_t(signed5(v >> 5 & 31));
        to[i * 4 + 2] = uint8_t((v >> 10) * 127 / 63);
        to[i * 4 + 3] = 127;
    }
}
void fromVu8L8(uint8_t* to, const uint8_t* from, uint32_t n) {
    for (uint32_t i = 0; i < n; i++) {
        to[i * 4] = from[i * 4];
        to[i * 4 + 1] = from[i * 4 + 1];
        to[i * 4 + 2] = from[i * 4 + 2] >> 1;
        to[i * 4 + 3] = 127;
    }
}

struct Row {
    D3DFORMAT format;
    uint8_t bytes, block;
    DXGI_FORMAT image, plain, srgb;
    const char* order;
    bool alpha, target;
    void (*convert)(uint8_t*, const uint8_t*, uint32_t);
};
#define ONE(name) DXGI_FORMAT_##name, DXGI_FORMAT_##name, DXGI_FORMAT_UNKNOWN
#define TWO(name) DXGI_FORMAT_##name##_TYPELESS, DXGI_FORMAT_##name##_UNORM, DXGI_FORMAT_##name##_UNORM_SRGB
constexpr DXGI_FORMAT NONE = DXGI_FORMAT_UNKNOWN;
const Row rows[] = {
    {D3DFMT_A8R8G8B8, 4, 1, TWO(B8G8R8A8), "rgba", true, true, nullptr},
    {D3DFMT_X8R8G8B8, 4, 1, TWO(B8G8R8A8), "rgb1", false, true, nullptr},
    {D3DFMT_A8B8G8R8, 4, 1, TWO(R8G8B8A8), "rgba", true, true, nullptr},
    {D3DFMT_X8B8G8R8, 4, 1, TWO(R8G8B8A8), "rgb1", false, true, nullptr},
    {D3DFMT_R8G8B8, 3, 1, TWO(B8G8R8A8), "rgb1", false, false, from888},
    {D3DFMT_R5G6B5, 2, 1, ONE(B5G6R5_UNORM), "rgb1", false, true, nullptr},
    {D3DFMT_X1R5G5B5, 2, 1, ONE(B5G5R5A1_UNORM), "rgb1", false, true, nullptr},
    {D3DFMT_A1R5G5B5, 2, 1, ONE(B5G5R5A1_UNORM), "rgba", true, true, nullptr},
    {D3DFMT_A4R4G4B4, 2, 1, ONE(B4G4R4A4_UNORM), "rgba", true, true, nullptr},
    {D3DFMT_X4R4G4B4, 2, 1, ONE(B4G4R4A4_UNORM), "rgb1", false, true, nullptr},
    {D3DFMT_R3G3B2, 1, 1, TWO(B8G8R8A8), "rgb1", false, false, from332},
    {D3DFMT_A2B10G10R10, 4, 1, ONE(R10G10B10A2_UNORM), "rgba", true, true, nullptr},
    {D3DFMT_A2R10G10B10, 4, 1, DXGI_FORMAT_A2R10G10B10, DXGI_FORMAT_A2R10G10B10, NONE, "rgba", true, true, nullptr},
    {D3DFMT_A8, 1, 1, ONE(R8_UNORM), "000r", true, false, nullptr},
    {D3DFMT_L8, 1, 1, ONE(R8_UNORM), "rrr1", false, false, nullptr},
    {D3DFMT_A8L8, 2, 1, ONE(R8G8_UNORM), "rrrg", true, false, nullptr},
    {D3DFMT_A4L4, 1, 1, ONE(R8G8_UNORM), "rrrg", true, false, from44},
    {D3DFMT_L16, 2, 1, ONE(R16_UNORM), "rrr1", false, false, nullptr},
    {D3DFMT_G16R16, 4, 1, ONE(R16G16_UNORM), "rg11", false, true, nullptr},
    {D3DFMT_A16B16G16R16, 8, 1, ONE(R16G16B16A16_UNORM), "rgba", true, true, nullptr},
    {D3DFMT_R16F, 2, 1, ONE(R16_FLOAT), "r111", false, true, nullptr},
    {D3DFMT_G16R16F, 4, 1, ONE(R16G16_FLOAT), "rg11", false, true, nullptr},
    {D3DFMT_A16B16G16R16F, 8, 1, ONE(R16G16B16A16_FLOAT), "rgba", true, true, nullptr},
    {D3DFMT_R32F, 4, 1, ONE(R32_FLOAT), "r111", false, true, nullptr},
    {D3DFMT_G32R32F, 8, 1, ONE(R32G32_FLOAT), "rg11", false, true, nullptr},
    {D3DFMT_A32B32G32R32F, 16, 1, ONE(R32G32B32A32_FLOAT), "rgba", true, true, nullptr},
    {D3DFMT_V8U8, 2, 1, ONE(R8G8_SNORM), "rg11", false, false, nullptr},
    {D3DFMT_Q8W8V8U8, 4, 1, ONE(R8G8B8A8_SNORM), "rgba", true, false, nullptr},
    {D3DFMT_V16U16, 4, 1, ONE(R16G16_SNORM), "rg11", false, false, nullptr},
    {D3DFMT_Q16W16V16U16, 8, 1, ONE(R16G16B16A16_SNORM), "rgba", true, false, nullptr},
    {D3DFMT_L6V5U5, 2, 1, ONE(R8G8B8A8_SNORM), "rgb1", false, false, from556},
    {D3DFMT_X8L8V8U8, 4, 1, ONE(R8G8B8A8_SNORM), "rgb1", false, false, fromVu8L8},
    {D3DFMT_DXT1, 8, 4, TWO(BC1), "rgba", true, false, nullptr},
    {D3DFMT_DXT2, 16, 4, TWO(BC2), "rgba", true, false, nullptr},
    {D3DFMT_DXT3, 16, 4, TWO(BC2), "rgba", true, false, nullptr},
    {D3DFMT_DXT4, 16, 4, TWO(BC3), "rgba", true, false, nullptr},
    {D3DFMT_DXT5, 16, 4, TWO(BC3), "rgba", true, false, nullptr},
    {FORMAT_ATI1, 8, 4, ONE(BC4_UNORM), "rrr1", false, false, nullptr},
    {FORMAT_ATI2, 16, 4, ONE(BC5_UNORM), "gr11", false, false, nullptr},
    // Known to games' memory only.
    {D3DFMT_P8, 1, 1, NONE, NONE, NONE, "rgba", true, false, nullptr},
    {D3DFMT_A8P8, 2, 1, NONE, NONE, NONE, "rgba", true, false, nullptr},
    {D3DFMT_A8R3G3B2, 2, 1, NONE, NONE, NONE, "rgba", true, false, nullptr},
    {D3DFMT_A2W10V10U10, 4, 1, NONE, NONE, NONE, "rgba", true, false, nullptr},
    // Drawn into for its size alone.
    {FORMAT_NULL, 4, 1, NONE, NONE, NONE, "rgba", true, true, nullptr},
    // What indices and bare buffers are called.
    {D3DFMT_INDEX16, 2, 1, NONE, NONE, NONE, "rgba", false, false, nullptr},
    {D3DFMT_INDEX32, 4, 1, NONE, NONE, NONE, "rgba", false, false, nullptr},
};
struct Deep {
    D3DFORMAT format;
    uint8_t bytes;
    DXGI_FORMAT image, read, drawn;
    uint8_t bits;
    bool stencil, compares;
};
const Deep deeps[] = {
    {D3DFMT_D16, 2, DXGI_FORMAT_R16_TYPELESS, DXGI_FORMAT_R16_UNORM, DXGI_FORMAT_D16_UNORM, 16, false, true},
    {D3DFMT_D16_LOCKABLE, 2, DXGI_FORMAT_R16_TYPELESS, DXGI_FORMAT_R16_UNORM, DXGI_FORMAT_D16_UNORM, 16, false, true},
    {D3DFMT_D15S1, 2, DXGI_FORMAT_R24G8_TYPELESS, DXGI_FORMAT_R24_UNORM_X8_TYPELESS, DXGI_FORMAT_D24_UNORM_S8_UINT, 24, true, true},
    {D3DFMT_D24S8, 4, DXGI_FORMAT_R24G8_TYPELESS, DXGI_FORMAT_R24_UNORM_X8_TYPELESS, DXGI_FORMAT_D24_UNORM_S8_UINT, 24, true, true},
    {D3DFMT_D24X8, 4, DXGI_FORMAT_R24G8_TYPELESS, DXGI_FORMAT_R24_UNORM_X8_TYPELESS, DXGI_FORMAT_D24_UNORM_S8_UINT, 24, false, true},
    {D3DFMT_D24X4S4, 4, DXGI_FORMAT_R24G8_TYPELESS, DXGI_FORMAT_R24_UNORM_X8_TYPELESS, DXGI_FORMAT_D24_UNORM_S8_UINT, 24, true, true},
    {D3DFMT_D24FS8, 4, DXGI_FORMAT_R32G8X24_TYPELESS, DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS, DXGI_FORMAT_D32_FLOAT_S8X24_UINT, 23, true, true},
    {D3DFMT_D32, 4, DXGI_FORMAT_R32_TYPELESS, DXGI_FORMAT_R32_FLOAT, DXGI_FORMAT_D32_FLOAT, 23, false, true},
    {D3DFMT_D32F_LOCKABLE, 4, DXGI_FORMAT_R32_TYPELESS, DXGI_FORMAT_R32_FLOAT, DXGI_FORMAT_D32_FLOAT, 23, false, true},
    {FORMAT_INTZ, 4, DXGI_FORMAT_R24G8_TYPELESS, DXGI_FORMAT_R24_UNORM_X8_TYPELESS, DXGI_FORMAT_D24_UNORM_S8_UINT, 24, true, false},
    {FORMAT_DF24, 4, DXGI_FORMAT_R24G8_TYPELESS, DXGI_FORMAT_R24_UNORM_X8_TYPELESS, DXGI_FORMAT_D24_UNORM_S8_UINT, 24, false, false},
    {FORMAT_DF16, 2, DXGI_FORMAT_R16_TYPELESS, DXGI_FORMAT_R16_UNORM, DXGI_FORMAT_D16_UNORM, 16, false, false},
};

constexpr size_t COUNT = std::size(rows) + std::size(deeps);
struct Table {
    Format9 all[COUNT];
    Table() {
        size_t n = 0;
        for (auto& r : rows) {
            Format9& f = all[n++];
            f.format = r.format;
            f.bytes = r.bytes;
            f.block = r.block;
            f.image = r.image;
            f.plain = r.plain;
            f.srgb = r.srgb;
            f.order = r.order;
            f.alpha = r.alpha;
            f.target = r.target;
            f.convert = r.convert;
        }
        for (auto& d : deeps) {
            Format9& f = all[n++];
            f.format = d.format;
            f.bytes = d.bytes;
            f.image = d.image;
            f.plain = d.read;
            f.depth = d.drawn;
            f.order = "rrrr";
            f.bits = d.bits;
            f.stencil = d.stencil;
            f.compares = d.compares;
        }
    }
};

}  // namespace

VkComponentMapping Format9::swizzle() const {
    auto one = [](char c) {
        switch (c) {
        case 'r': return VK_COMPONENT_SWIZZLE_R;
        case 'g': return VK_COMPONENT_SWIZZLE_G;
        case 'b': return VK_COMPONENT_SWIZZLE_B;
        case 'a': return VK_COMPONENT_SWIZZLE_A;
        case '1': return VK_COMPONENT_SWIZZLE_ONE;
        default: return VK_COMPONENT_SWIZZLE_ZERO;
        }
    };
    return {one(order[0]), one(order[1]), one(order[2]), one(order[3])};
}

const Format9& format9(D3DFORMAT format) {
    static const Table table;
    static const Format9 none;
    for (auto& f : table.all)
        if (f.format == format) return f;
    return none;
}

}  // namespace gd
