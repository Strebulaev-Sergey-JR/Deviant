// When a draw changes nothing. Which few of the game's numbers have to be nothing for that, or one, follows
// from the shaders and from the way they are blended. It is a proof and no guess: where a number could be
// anything, there is no such way.
#pragma once
#include "optimise.h"

#include <compare>
#include <vector>
#include <vulkan/vulkan_core.h>

namespace gd {

// Something that has to be so of one number. In the order in which it is best looked at.
struct Fact {
    enum Of : uint8_t { Constant, Texel, Input };
    enum Ask : uint8_t { Zero, One, Tame };       // the last: a number at all, and of no more than a thousand
    Of of;
    Ask ask;
    bool pixel;                                   // whether it is the pixel shader's
    uint16_t binding;
    uint32_t place;                               // as in a Term
    auto operator<=>(const Fact&) const = default;
};
using Way = std::vector<Fact>;                    // all of it has to be so,
using Ways = std::vector<Way>;                    // and one of these is enough

// What numbers a format can hold: any there are, those from -1 to 1, or those from 0 to 1.
enum class Reach : uint8_t { Any, Around, Above };
Reach reachOf(VkFormat format);

// One of the pictures that are drawn into.
struct Canvas {
    uint32_t location;
    VkPipelineColorBlendAttachmentState blend;
    Reach reach;
};

// When a draw leaves all of [canvases] as they are. [several]: they have several samples a pixel.
Ways waysInVain(const Terms& vertex, const Terms& pixel, const std::vector<Canvas>& canvases, bool several);

}  // namespace gd
