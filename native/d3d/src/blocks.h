// Takes the blocks apart in which games for a PC keep their textures.
#pragma once
#include <cstdint>

namespace gd {

enum class Blocks : uint8_t { Bc2, Bc3, Bc7 };

// One row of blocks of 16 bytes, for a texture [width] texels wide, of which [rows] rows of texels, four at
// most, are written as 8 bits each of red, green, blue and opacity.
void plainOf(Blocks kind, const uint8_t* blocks, uint32_t width, uint32_t rows, uint8_t* texels, uint32_t rowPitch);

}  // namespace gd
