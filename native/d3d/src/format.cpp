#include "format.h"

namespace gd {
namespace {

bool depth32 = false;

constexpr VkComponentSwizzle ID = VK_COMPONENT_SWIZZLE_IDENTITY, R = VK_COMPONENT_SWIZZLE_R,
                             ZERO = VK_COMPONENT_SWIZZLE_ZERO, ONE = VK_COMPONENT_SWIZZLE_ONE;
constexpr VkImageAspectFlags D = VK_IMAGE_ASPECT_DEPTH_BIT, S = VK_IMAGE_ASPECT_STENCIL_BIT;

Format plain(VkFormat vk, int bytes, Format::Numbers numbers = Format::Fraction, bool typeless = false) {
    Format f;
    f.vk = vk;
    f.bytes = uint8_t(bytes);
    f.numbers = numbers;
    f.typeless = typeless;
    return f;
}
Format blocks(VkFormat vk, int bytes, bool typeless = false) {
    Format f = plain(vk, bytes, Format::Fraction, typeless);
    f.block = 4;
    return f;
}
Format deep(VkFormat vk, int bytes, VkImageAspectFlags aspects, bool typeless = false) {
    Format f = plain(vk, bytes, Format::Fraction, typeless);
    f.aspects = aspects;
    if (aspects == S) {
        // Stencil is read from the second component.
        f.swizzle = {ZERO, R, ZERO, ZERO};
        f.numbers = Format::Unsigned;
    }
    return f;
}

constexpr auto U = Format::Unsigned;
constexpr auto I = Format::Signed;

}  // namespace

int smallerKind(VkFormat f) {
    switch (f) {
    case VK_FORMAT_R8G8B8A8_UNORM: case VK_FORMAT_R8G8B8A8_SRGB: return 1;
    case VK_FORMAT_B8G8R8A8_UNORM: case VK_FORMAT_B8G8R8A8_SRGB: return 2;
    case VK_FORMAT_BC2_UNORM_BLOCK: case VK_FORMAT_BC2_SRGB_BLOCK: case VK_FORMAT_BC3_UNORM_BLOCK: case VK_FORMAT_BC3_SRGB_BLOCK:
    case VK_FORMAT_BC7_UNORM_BLOCK: case VK_FORMAT_BC7_SRGB_BLOCK: return 3;
    default: return 0;
    }
}
bool isLight(VkFormat f) {
    return f == VK_FORMAT_R8G8B8A8_SRGB || f == VK_FORMAT_B8G8R8A8_SRGB || f == VK_FORMAT_BC2_SRGB_BLOCK || f == VK_FORMAT_BC3_SRGB_BLOCK || f == VK_FORMAT_BC7_SRGB_BLOCK;
}

std::string nameOf(VkFormat f) {
    switch (f) {
    case VK_FORMAT_R8G8B8A8_UNORM: return "rgba8";
    case VK_FORMAT_R8G8B8A8_SRGB: return "rgba8srgb";
    case VK_FORMAT_B8G8R8A8_UNORM: return "bgra8";
    case VK_FORMAT_B8G8R8A8_SRGB: return "bgra8srgb";
    case VK_FORMAT_A2B10G10R10_UNORM_PACK32: return "rgb10a2";
    case VK_FORMAT_B10G11R11_UFLOAT_PACK32: return "r11g11b10f";
    case VK_FORMAT_R16G16B16A16_SFLOAT: return "rgba16f";
    case VK_FORMAT_R32G32B32A32_SFLOAT: return "rgba32f";
    case VK_FORMAT_R16G16_SFLOAT: return "rg16f";
    case VK_FORMAT_R16_SFLOAT: return "r16f";
    case VK_FORMAT_R32_SFLOAT: return "r32f";
    case VK_FORMAT_R8G8_UNORM: return "rg8";
    case VK_FORMAT_R8_UNORM: return "r8";
    case VK_FORMAT_D16_UNORM: return "d16";
    case VK_FORMAT_D32_SFLOAT: return "d32f";
    case VK_FORMAT_D24_UNORM_S8_UINT: return "d24s8";
    case VK_FORMAT_D32_SFLOAT_S8_UINT: return "d32fs8";
    default: return "format" + std::to_string(int(f));
    }
}

void useDepth32ForDepth24(bool use) { depth32 = use; }

bool depthOnly(DXGI_FORMAT format) {
    switch (format) {
    case DXGI_FORMAT_D32_FLOAT_S8X24_UINT: case DXGI_FORMAT_R32G8X24_TYPELESS: case DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS:
    case DXGI_FORMAT_X32_TYPELESS_G8X24_UINT: case DXGI_FORMAT_D32_FLOAT: case DXGI_FORMAT_R24G8_TYPELESS:
    case DXGI_FORMAT_D24_UNORM_S8_UINT: case DXGI_FORMAT_R24_UNORM_X8_TYPELESS: case DXGI_FORMAT_X24_TYPELESS_G8_UINT:
    case DXGI_FORMAT_D16_UNORM:
        return true;
    default: return false;
    }
}

Format formatOf(DXGI_FORMAT format, bool depth) {
    VkFormat d24 = depth32 ? VK_FORMAT_D32_SFLOAT_S8_UINT : VK_FORMAT_D24_UNORM_S8_UINT;
    if (depth) {
        switch (format) {
        case DXGI_FORMAT_R32_TYPELESS: case DXGI_FORMAT_D32_FLOAT: case DXGI_FORMAT_R32_FLOAT: return deep(VK_FORMAT_D32_SFLOAT, 4, D, format == DXGI_FORMAT_R32_TYPELESS);
        case DXGI_FORMAT_R16_TYPELESS: case DXGI_FORMAT_D16_UNORM: case DXGI_FORMAT_R16_UNORM: return deep(VK_FORMAT_D16_UNORM, 2, D, format == DXGI_FORMAT_R16_TYPELESS);
        default: break;
        }
    }
    switch (format) {
    case DXGI_FORMAT_R32G32B32A32_TYPELESS: return plain(VK_FORMAT_R32G32B32A32_SFLOAT, 16, Format::Fraction, true);
    case DXGI_FORMAT_R32G32B32A32_FLOAT: return plain(VK_FORMAT_R32G32B32A32_SFLOAT, 16);
    case DXGI_FORMAT_R32G32B32A32_UINT: return plain(VK_FORMAT_R32G32B32A32_UINT, 16, U);
    case DXGI_FORMAT_R32G32B32A32_SINT: return plain(VK_FORMAT_R32G32B32A32_SINT, 16, I);
    case DXGI_FORMAT_R32G32B32_TYPELESS: return plain(VK_FORMAT_R32G32B32_SFLOAT, 12, Format::Fraction, true);
    case DXGI_FORMAT_R32G32B32_FLOAT: return plain(VK_FORMAT_R32G32B32_SFLOAT, 12);
    case DXGI_FORMAT_R32G32B32_UINT: return plain(VK_FORMAT_R32G32B32_UINT, 12, U);
    case DXGI_FORMAT_R32G32B32_SINT: return plain(VK_FORMAT_R32G32B32_SINT, 12, I);
    case DXGI_FORMAT_R16G16B16A16_TYPELESS: return plain(VK_FORMAT_R16G16B16A16_SFLOAT, 8, Format::Fraction, true);
    case DXGI_FORMAT_R16G16B16A16_FLOAT: return plain(VK_FORMAT_R16G16B16A16_SFLOAT, 8);
    case DXGI_FORMAT_R16G16B16A16_UNORM: return plain(VK_FORMAT_R16G16B16A16_UNORM, 8);
    case DXGI_FORMAT_R16G16B16A16_UINT: return plain(VK_FORMAT_R16G16B16A16_UINT, 8, U);
    case DXGI_FORMAT_R16G16B16A16_SNORM: return plain(VK_FORMAT_R16G16B16A16_SNORM, 8);
    case DXGI_FORMAT_R16G16B16A16_SINT: return plain(VK_FORMAT_R16G16B16A16_SINT, 8, I);
    case DXGI_FORMAT_R32G32_TYPELESS: return plain(VK_FORMAT_R32G32_SFLOAT, 8, Format::Fraction, true);
    case DXGI_FORMAT_R32G32_FLOAT: return plain(VK_FORMAT_R32G32_SFLOAT, 8);
    case DXGI_FORMAT_R32G32_UINT: return plain(VK_FORMAT_R32G32_UINT, 8, U);
    case DXGI_FORMAT_R32G32_SINT: return plain(VK_FORMAT_R32G32_SINT, 8, I);
    case DXGI_FORMAT_R32G8X24_TYPELESS: return deep(VK_FORMAT_D32_SFLOAT_S8_UINT, 8, D | S, true);
    case DXGI_FORMAT_D32_FLOAT_S8X24_UINT: return deep(VK_FORMAT_D32_SFLOAT_S8_UINT, 8, D | S);
    case DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS: return deep(VK_FORMAT_D32_SFLOAT_S8_UINT, 8, D);
    case DXGI_FORMAT_X32_TYPELESS_G8X24_UINT: return deep(VK_FORMAT_D32_SFLOAT_S8_UINT, 8, S);
    case DXGI_FORMAT_R10G10B10A2_TYPELESS: return plain(VK_FORMAT_A2B10G10R10_UNORM_PACK32, 4, Format::Fraction, true);
    case DXGI_FORMAT_R10G10B10A2_UNORM: return plain(VK_FORMAT_A2B10G10R10_UNORM_PACK32, 4);
    case DXGI_FORMAT_R10G10B10A2_UINT: return plain(VK_FORMAT_A2B10G10R10_UINT_PACK32, 4, U);
    case DXGI_FORMAT_R11G11B10_FLOAT: return plain(VK_FORMAT_B10G11R11_UFLOAT_PACK32, 4);
    case DXGI_FORMAT_R8G8B8A8_TYPELESS: return plain(VK_FORMAT_R8G8B8A8_UNORM, 4, Format::Fraction, true);
    case DXGI_FORMAT_R8G8B8A8_UNORM: return plain(VK_FORMAT_R8G8B8A8_UNORM, 4);
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: return plain(VK_FORMAT_R8G8B8A8_SRGB, 4);
    case DXGI_FORMAT_R8G8B8A8_UINT: return plain(VK_FORMAT_R8G8B8A8_UINT, 4, U);
    case DXGI_FORMAT_R8G8B8A8_SNORM: return plain(VK_FORMAT_R8G8B8A8_SNORM, 4);
    case DXGI_FORMAT_R8G8B8A8_SINT: return plain(VK_FORMAT_R8G8B8A8_SINT, 4, I);
    case DXGI_FORMAT_R16G16_TYPELESS: return plain(VK_FORMAT_R16G16_SFLOAT, 4, Format::Fraction, true);
    case DXGI_FORMAT_R16G16_FLOAT: return plain(VK_FORMAT_R16G16_SFLOAT, 4);
    case DXGI_FORMAT_R16G16_UNORM: return plain(VK_FORMAT_R16G16_UNORM, 4);
    case DXGI_FORMAT_R16G16_UINT: return plain(VK_FORMAT_R16G16_UINT, 4, U);
    case DXGI_FORMAT_R16G16_SNORM: return plain(VK_FORMAT_R16G16_SNORM, 4);
    case DXGI_FORMAT_R16G16_SINT: return plain(VK_FORMAT_R16G16_SINT, 4, I);
    case DXGI_FORMAT_R32_TYPELESS: return plain(VK_FORMAT_R32_SFLOAT, 4, Format::Fraction, true);
    case DXGI_FORMAT_D32_FLOAT: return deep(VK_FORMAT_D32_SFLOAT, 4, D);
    case DXGI_FORMAT_R32_FLOAT: return plain(VK_FORMAT_R32_SFLOAT, 4);
    case DXGI_FORMAT_R32_UINT: return plain(VK_FORMAT_R32_UINT, 4, U);
    case DXGI_FORMAT_R32_SINT: return plain(VK_FORMAT_R32_SINT, 4, I);
    case DXGI_FORMAT_R24G8_TYPELESS: return deep(d24, 4, D | S, true);
    case DXGI_FORMAT_D24_UNORM_S8_UINT: return deep(d24, 4, D | S);
    case DXGI_FORMAT_R24_UNORM_X8_TYPELESS: return deep(d24, 4, D);
    case DXGI_FORMAT_X24_TYPELESS_G8_UINT: return deep(d24, 4, S);
    case DXGI_FORMAT_R8G8_TYPELESS: return plain(VK_FORMAT_R8G8_UNORM, 2, Format::Fraction, true);
    case DXGI_FORMAT_R8G8_UNORM: return plain(VK_FORMAT_R8G8_UNORM, 2);
    case DXGI_FORMAT_R8G8_UINT: return plain(VK_FORMAT_R8G8_UINT, 2, U);
    case DXGI_FORMAT_R8G8_SNORM: return plain(VK_FORMAT_R8G8_SNORM, 2);
    case DXGI_FORMAT_R8G8_SINT: return plain(VK_FORMAT_R8G8_SINT, 2, I);
    case DXGI_FORMAT_R16_TYPELESS: return plain(VK_FORMAT_R16_SFLOAT, 2, Format::Fraction, true);
    case DXGI_FORMAT_R16_FLOAT: return plain(VK_FORMAT_R16_SFLOAT, 2);
    case DXGI_FORMAT_D16_UNORM: return deep(VK_FORMAT_D16_UNORM, 2, D);
    case DXGI_FORMAT_R16_UNORM: return plain(VK_FORMAT_R16_UNORM, 2);
    case DXGI_FORMAT_R16_UINT: return plain(VK_FORMAT_R16_UINT, 2, U);
    case DXGI_FORMAT_R16_SNORM: return plain(VK_FORMAT_R16_SNORM, 2);
    case DXGI_FORMAT_R16_SINT: return plain(VK_FORMAT_R16_SINT, 2, I);
    case DXGI_FORMAT_R8_TYPELESS: return plain(VK_FORMAT_R8_UNORM, 1, Format::Fraction, true);
    case DXGI_FORMAT_R8_UNORM: return plain(VK_FORMAT_R8_UNORM, 1);
    case DXGI_FORMAT_R8_UINT: return plain(VK_FORMAT_R8_UINT, 1, U);
    case DXGI_FORMAT_R8_SNORM: return plain(VK_FORMAT_R8_SNORM, 1);
    case DXGI_FORMAT_R8_SINT: return plain(VK_FORMAT_R8_SINT, 1, I);
    case DXGI_FORMAT_A8_UNORM: {
        Format f = plain(VK_FORMAT_R8_UNORM, 1);
        f.swizzle = {ZERO, ZERO, ZERO, R};
        return f;
    }
    case DXGI_FORMAT_R9G9B9E5_SHAREDEXP: return plain(VK_FORMAT_E5B9G9R9_UFLOAT_PACK32, 4);
    case DXGI_FORMAT_B5G6R5_UNORM: return plain(VK_FORMAT_R5G6B5_UNORM_PACK16, 2);
    case DXGI_FORMAT_B5G5R5A1_UNORM: return plain(VK_FORMAT_A1R5G5B5_UNORM_PACK16, 2);
    case DXGI_FORMAT_B4G4R4A4_UNORM: return plain(VK_FORMAT_A4R4G4B4_UNORM_PACK16, 2);
    case DXGI_FORMAT_B8G8R8A8_TYPELESS: return plain(VK_FORMAT_B8G8R8A8_UNORM, 4, Format::Fraction, true);
    case DXGI_FORMAT_B8G8R8A8_UNORM: return plain(VK_FORMAT_B8G8R8A8_UNORM, 4);
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB: return plain(VK_FORMAT_B8G8R8A8_SRGB, 4);
    case DXGI_FORMAT_B8G8R8X8_TYPELESS: case DXGI_FORMAT_B8G8R8X8_UNORM: case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB: {
        Format f = plain(format == DXGI_FORMAT_B8G8R8X8_UNORM_SRGB ? VK_FORMAT_B8G8R8A8_SRGB : VK_FORMAT_B8G8R8A8_UNORM, 4,
                         Format::Fraction, format == DXGI_FORMAT_B8G8R8X8_TYPELESS);
        f.swizzle = {ID, ID, ID, ONE};
        return f;
    }
    case DXGI_FORMAT_A2R10G10B10: return plain(VK_FORMAT_A2R10G10B10_UNORM_PACK32, 4);
    case DXGI_FORMAT_BC1_TYPELESS: return blocks(VK_FORMAT_BC1_RGBA_UNORM_BLOCK, 8, true);
    case DXGI_FORMAT_BC1_UNORM: return blocks(VK_FORMAT_BC1_RGBA_UNORM_BLOCK, 8);
    case DXGI_FORMAT_BC1_UNORM_SRGB: return blocks(VK_FORMAT_BC1_RGBA_SRGB_BLOCK, 8);
    case DXGI_FORMAT_BC2_TYPELESS: return blocks(VK_FORMAT_BC2_UNORM_BLOCK, 16, true);
    case DXGI_FORMAT_BC2_UNORM: return blocks(VK_FORMAT_BC2_UNORM_BLOCK, 16);
    case DXGI_FORMAT_BC2_UNORM_SRGB: return blocks(VK_FORMAT_BC2_SRGB_BLOCK, 16);
    case DXGI_FORMAT_BC3_TYPELESS: return blocks(VK_FORMAT_BC3_UNORM_BLOCK, 16, true);
    case DXGI_FORMAT_BC3_UNORM: return blocks(VK_FORMAT_BC3_UNORM_BLOCK, 16);
    case DXGI_FORMAT_BC3_UNORM_SRGB: return blocks(VK_FORMAT_BC3_SRGB_BLOCK, 16);
    case DXGI_FORMAT_BC4_TYPELESS: return blocks(VK_FORMAT_BC4_UNORM_BLOCK, 8, true);
    case DXGI_FORMAT_BC4_UNORM: return blocks(VK_FORMAT_BC4_UNORM_BLOCK, 8);
    case DXGI_FORMAT_BC4_SNORM: return blocks(VK_FORMAT_BC4_SNORM_BLOCK, 8);
    case DXGI_FORMAT_BC5_TYPELESS: return blocks(VK_FORMAT_BC5_UNORM_BLOCK, 16, true);
    case DXGI_FORMAT_BC5_UNORM: return blocks(VK_FORMAT_BC5_UNORM_BLOCK, 16);
    case DXGI_FORMAT_BC5_SNORM: return blocks(VK_FORMAT_BC5_SNORM_BLOCK, 16);
    case DXGI_FORMAT_BC6H_TYPELESS: return blocks(VK_FORMAT_BC6H_UFLOAT_BLOCK, 16, true);
    case DXGI_FORMAT_BC6H_UF16: return blocks(VK_FORMAT_BC6H_UFLOAT_BLOCK, 16);
    case DXGI_FORMAT_BC6H_SF16: return blocks(VK_FORMAT_BC6H_SFLOAT_BLOCK, 16);
    case DXGI_FORMAT_BC7_TYPELESS: return blocks(VK_FORMAT_BC7_UNORM_BLOCK, 16, true);
    case DXGI_FORMAT_BC7_UNORM: return blocks(VK_FORMAT_BC7_UNORM_BLOCK, 16);
    case DXGI_FORMAT_BC7_UNORM_SRGB: return blocks(VK_FORMAT_BC7_SRGB_BLOCK, 16);
    case DXGI_FORMAT_NV12: case DXGI_FORMAT_P010: case DXGI_FORMAT_P016: {
        Format f = format == DXGI_FORMAT_NV12 ? plain(VK_FORMAT_R8_UNORM, 1, Format::Fraction, true) : plain(VK_FORMAT_R16_UNORM, 2, Format::Fraction, true);
        f.planar = true;
        return f;
    }
    default: return {};
    }
}

DXGI_FORMAT coloursOf(DXGI_FORMAT format) { return format == DXGI_FORMAT_NV12 ? DXGI_FORMAT_R8G8_TYPELESS : DXGI_FORMAT_R16G16_TYPELESS; }

VkFormat otherLight(VkFormat f) {
    switch (f) {
    case VK_FORMAT_R8G8B8A8_UNORM: return VK_FORMAT_R8G8B8A8_SRGB;
    case VK_FORMAT_R8G8B8A8_SRGB: return VK_FORMAT_R8G8B8A8_UNORM;
    case VK_FORMAT_B8G8R8A8_UNORM: return VK_FORMAT_B8G8R8A8_SRGB;
    case VK_FORMAT_B8G8R8A8_SRGB: return VK_FORMAT_B8G8R8A8_UNORM;
    default: return f;
    }
}

VkFormat otherOrder(VkFormat f) {
    switch (f) {
    case VK_FORMAT_R8G8B8A8_UNORM: return VK_FORMAT_B8G8R8A8_UNORM;
    case VK_FORMAT_R8G8B8A8_SRGB: return VK_FORMAT_B8G8R8A8_SRGB;
    case VK_FORMAT_B8G8R8A8_UNORM: return VK_FORMAT_R8G8B8A8_UNORM;
    case VK_FORMAT_B8G8R8A8_SRGB: return VK_FORMAT_R8G8B8A8_SRGB;
    default: return f;
    }
}

uint32_t formatFamily(DXGI_FORMAT format, bool all, VkFormat out[8]) {
    if (!all) {
        out[0] = formatOf(format, false).vk;
        out[1] = otherLight(out[0]);
        return out[1] == out[0] ? 1 : 2;
    }
    if (formatOf(format, false).planar) format = format == DXGI_FORMAT_NV12 ? DXGI_FORMAT_R8_TYPELESS : DXGI_FORMAT_R16_TYPELESS;
    // Each family begins with its typeless member and the others follow it in the numbering.
    struct { DXGI_FORMAT first, last; } static const families[] = {
        {DXGI_FORMAT_R32G32B32A32_TYPELESS, DXGI_FORMAT_R32G32B32A32_SINT}, {DXGI_FORMAT_R16G16B16A16_TYPELESS, DXGI_FORMAT_R16G16B16A16_SINT},
        {DXGI_FORMAT_R32G32_TYPELESS, DXGI_FORMAT_R32G32_SINT}, {DXGI_FORMAT_R10G10B10A2_TYPELESS, DXGI_FORMAT_R10G10B10A2_UINT},
        {DXGI_FORMAT_R8G8B8A8_TYPELESS, DXGI_FORMAT_R8G8B8A8_SINT}, {DXGI_FORMAT_R16G16_TYPELESS, DXGI_FORMAT_R16G16_SINT},
        {DXGI_FORMAT_R32_TYPELESS, DXGI_FORMAT_R32_SINT}, {DXGI_FORMAT_R8G8_TYPELESS, DXGI_FORMAT_R8G8_SINT},
        {DXGI_FORMAT_R16_TYPELESS, DXGI_FORMAT_R16_SINT}, {DXGI_FORMAT_R8_TYPELESS, DXGI_FORMAT_R8_SINT},
        {DXGI_FORMAT_BC1_TYPELESS, DXGI_FORMAT_BC1_UNORM_SRGB}, {DXGI_FORMAT_BC2_TYPELESS, DXGI_FORMAT_BC2_UNORM_SRGB},
        {DXGI_FORMAT_BC3_TYPELESS, DXGI_FORMAT_BC3_UNORM_SRGB}, {DXGI_FORMAT_BC4_TYPELESS, DXGI_FORMAT_BC4_SNORM},
        {DXGI_FORMAT_BC5_TYPELESS, DXGI_FORMAT_BC5_SNORM}, {DXGI_FORMAT_BC6H_TYPELESS, DXGI_FORMAT_BC6H_SF16},
        {DXGI_FORMAT_BC7_TYPELESS, DXGI_FORMAT_BC7_UNORM_SRGB},
    };
    uint32_t count = 0;
    auto add = [&](VkFormat f) {
        for (uint32_t i = 0; i < count; i++)
            if (out[i] == f) return;
        if (f != VK_FORMAT_UNDEFINED && count < 8) out[count++] = f;
    };
    add(formatOf(format, false).vk);
    for (auto& family : families) {
        if (format < family.first || format > family.last) continue;
        for (int f = family.first; f <= int(family.last); f++)
            if (f != DXGI_FORMAT_D32_FLOAT && f != DXGI_FORMAT_D16_UNORM) add(formatOf(DXGI_FORMAT(f), false).vk);
    }
    if (format >= DXGI_FORMAT_B8G8R8A8_UNORM && format <= DXGI_FORMAT_B8G8R8X8_UNORM_SRGB && format != DXGI_FORMAT_R10G10B10_XR_BIAS_A2_UNORM) {
        add(VK_FORMAT_B8G8R8A8_UNORM);
        add(VK_FORMAT_B8G8R8A8_SRGB);
    }
    return count;
}

}  // namespace gd
