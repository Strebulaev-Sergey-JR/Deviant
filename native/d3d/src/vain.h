// Draws in vain: a game goes on drawing its fades and its darkness over the whole picture while there is
// nothing to be seen of them, and the chip works out every pixel. When that is so follows from the shaders
// and the blending, see proof.h. It is worked out once, away from the threads that draw, and each draw then
// only has a few numbers looked at. As long as it is not known, or not so, the draw is made.
#pragma once
#include "proof.h"
#include "state.h"

#include <atomic>

namespace gd {

// A fact as it is looked at before a draw.
struct Look {
    Fact::Of of;
    Fact::Ask ask;
    uint8_t stage, slot;          // whose numbers or textures; of vertices only the buffer
    uint8_t bytes;                // how long the number is there,
    bool instanced;
    uint32_t at;                  // and where it begins
    uint32_t mask, right;         // what counts of it, and what that has to be, or at the most
    bool holds(uint32_t bits) const { return ask == Fact::Tame ? (bits & mask) <= right : (bits & mask) == right; }
};

struct Vain {
    std::atomic<bool> known = false;       // that there is a way. The rest is for whoever has seen this.
    std::vector<std::vector<Look>> ways;

    // Work for a thread that has the time.
    void find(ShaderCode& vertex, ShaderCode& pixel, const InputLayout* layout, const std::vector<Canvas>& canvases, bool several);
};

// What there is one of each for. Shaders, blending and layouts are kept for as long as the device is there.
struct VainKey {
    const void* of[4];
    uint64_t canvases;                     // two bits for the reach of each, and whether they have several samples
    bool operator==(const VainKey&) const = default;
};
struct VainHash {
    size_t operator()(const VainKey& k) const { return size_t(hashBytes(&k, sizeof k).lo); }
};

// Which vertices a draw is made of.
struct Corners {
    uint32_t count, first;                 // of indices, if it has any
    int32_t base;
    uint32_t instances, firstInstance;
    bool indexed;
};

}  // namespace gd
