// Makes a translated shader shorter, and less exact where nobody can see it.
#pragma once
#include <cstdint>
#include <vector>

namespace gd {

// How near a colour has to come to what the shader asks for. What is off by a part of itself is never
// seen; what is off by a part of white is seen in the dark, once a target holds light and not its picture.
enum class Colours : uint8_t { Exact, Light, Picture };

// What is known of a shader only once it is part of a pipeline.
struct Wanted {
    uint32_t outputs = ~0u;     // the locations the next stage reads, a bit each
    Colours colours[8] = {};    // of a pixel shader: what each of its targets is good for
};

// Registers become values, what is worked out twice is worked out once, and what nobody uses goes.
// A module with anything in it that is not known here comes back as it was. [reads] are the locations it
// still looks at, a bit each.
std::vector<uint32_t> optimise(const std::vector<uint32_t>& code, uint32_t& reads);
// The same shader for one pipeline: without what the next stage does not read, and with half the bits
// for colours that cannot be told apart from those with all of them.
std::vector<uint32_t> fitted(const std::vector<uint32_t>& code, const Wanted& wanted);

// Shaders are kept for as long as the game runs, so they are kept small.
std::vector<uint8_t> packed(const std::vector<uint32_t>& words);
std::vector<uint32_t> unpacked(const std::vector<uint8_t>& bytes);

}  // namespace gd
