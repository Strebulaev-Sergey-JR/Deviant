// Makes textures smaller in a format that every phone's graphics chip reads by itself.
#pragma once
#include <cstdint>

namespace gd {

// Encodes [width] x [height] texels of 8-bit red, green, blue and opacity in blocks of [block] by
// [block] texels, 16 bytes each, rows one after another. Returns the sum of the squared errors of all
// four numbers of all texels. What lies behind the edges repeats the last texel. [worst] grows to the
// mean error of the block that has most of it.
uint64_t encodeAstc(const uint8_t* texels, uint32_t rowPitch, uint32_t width, uint32_t height, uint32_t block, uint8_t* out, float* worst = nullptr);

// The error alone, of every [step]th block.
double tryAstc(const uint8_t* texels, uint32_t rowPitch, uint32_t width, uint32_t height, uint32_t block, uint32_t step, float* worst = nullptr);

}  // namespace gd
