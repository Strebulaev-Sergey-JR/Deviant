// Which graphics chip there is, for games that ask before they make a device.
#pragma once
#include "vk.h"

namespace gd {

struct Chip {
    wchar_t name[128] = L"GameDeck";
    uint32_t vendor = 0, device = 0;
    uint64_t memory = 1ull << 30;
    LUID luid = {1000, 0};
};

// Asked of the driver once: it takes a while and never changes.
const Chip& chip();

// How much memory games are told there is for pictures.
uint64_t videoMemory();

}  // namespace gd
