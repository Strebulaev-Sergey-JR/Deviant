// What each DXGI format is to Vulkan.
#pragma once
#include "vk.h"

#include <dxgiformat.h>
#include <string>

namespace gd {

struct Format {
    VkFormat vk = VK_FORMAT_UNDEFINED;
    uint8_t bytes = 0;    // of a texel, or of a block
    uint8_t block = 1;    // texels along a side of a block
    VkImageAspectFlags aspects = VK_IMAGE_ASPECT_COLOR_BIT;
    VkComponentMapping swizzle = {};
    enum Numbers : uint8_t { Fraction, Signed, Unsigned } numbers = Fraction;
    bool typeless = false;
    bool planar = false;  // a picture of a video: this is of its brightness, and its colours lie apart

    explicit operator bool() const { return vk != VK_FORMAT_UNDEFINED; }
};

// Not a format of DXGI, and none of its numbers: red and blue change places in R10G10B10A2.
constexpr DXGI_FORMAT DXGI_FORMAT_A2R10G10B10 = DXGI_FORMAT(0x7FFF0001);

// [depth] is whether the image has depth in it: then its colour formats mean one of its aspects.
Format formatOf(DXGI_FORMAT format, bool depth);
// Whether an image of this format can only be one with depth.
bool depthOnly(DXGI_FORMAT format);
// The formats views of an image may take, itself included. Drivers keep an image compressed only when
// told, and only when all of them are packed alike: older Adreno chips can do no more than count light
// in another way. So unless [all] are asked for there is but the format itself and that one.
uint32_t formatFamily(DXGI_FORMAT format, bool all, VkFormat out[8]);
// The same numbers with light counted the other way, or the format itself when there is no such thing.
VkFormat otherLight(VkFormat format);
// The same with red and blue in each other's place, for four plain bytes; else the format itself.
VkFormat otherOrder(VkFormat format);
// What the colours of a [planar] picture are kept as, two numbers for every four texels.
DXGI_FORMAT coloursOf(DXGI_FORMAT format);
// What an image of this format could be made smaller from: 0 when it cannot, 1 when it is four
// fractions of 8 bits, 2 when these are with red and blue changed over, 3 when the chip has to decode it.
int smallerKind(VkFormat format);
// Whether its numbers count light the way eyes do.
bool isLight(VkFormat format);
// A short name for the app's report.
std::string nameOf(VkFormat format);
// Changes the depth format where the driver lacks 24-bit depth.
void useDepth32ForDepth24(bool use);

}  // namespace gd
