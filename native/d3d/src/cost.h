// What a draw costs the chip, as far as that can be told from outside, for the app's report.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "vk.h"

namespace gd {

// What a shader does each time it runs, a loop counted as if it went round once. A sum of four numbers is
// four instructions, as it is for the chips of phones.
struct ShaderCost {
    uint32_t instructions = 0, looks = 0;  // at textures
    // For weighing one against another: a look takes about as long as so many instructions.
    uint64_t weight() const { return instructions + looks * 16ull; }
};
ShaderCost costOf(const std::vector<uint32_t>& words);

// What a shader does, short enough for a report: "kind=how often+...|look+look+...", the commonest kinds first.
// A look is "binding<what its place is made of": "in" what comes from the corners, "in~" the same after something
// was worked out of it, "c" the game's numbers, "#2" what the third look has brought. Alike ones are counted, "*4",
// and "@" stands behind one that is done in every round of a loop, however many these are.
std::string outlineOf(const std::vector<uint32_t>& words);

// How what is drawn goes together with what is there, as "source/destination"; "over" when it is simply put there.
std::string blendingOf(const VkPipelineColorBlendAttachmentState& blend);

}  // namespace gd
