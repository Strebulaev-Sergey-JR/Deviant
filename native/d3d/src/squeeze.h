// Makes what is kept on the disk or put aside in memory shorter, without losing any of it.
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

namespace gd {

// [stride] is after how many bytes one of the same kind follows, in blocks or texels: 1, 2, 4, 8 or 16. What
// cannot be made shorter comes out as it is, and a few bytes longer.
std::vector<uint8_t> squeeze(const uint8_t* data, size_t size, uint32_t stride);

// The [size] bytes behind the first [start], written in order into memory that may be slow to read. False
// when they are not to be had, whatever [from] is.
bool spread(const uint8_t* from, size_t length, size_t start, uint8_t* to, size_t size);

}  // namespace gd
