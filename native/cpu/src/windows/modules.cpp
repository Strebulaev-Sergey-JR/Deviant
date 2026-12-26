#include "modules.h"

#include <algorithm>
#include <cstring>

#include "nt.h"

namespace cpu {

namespace {

// Libraries for either width are read, whatever this one is for.
struct Volatile {
    uint32_t size, version, listed, listedSize, covered, coveredSize;
};

// Whether all of that can be read, and belongs to the same module.
bool isReadable(uint64_t base, uint64_t at, uint64_t size) {
    while (size) {
        MEMORY_BASIC_INFORMATION info;
        if (NtQueryVirtualMemory(nt::PROCESS, reinterpret_cast<void*>(at), 0, &info, sizeof(info), nullptr)) return false;
        if (info.State != MEM_COMMIT || uint64_t(info.AllocationBase) != base || info.Protect & (PAGE_NOACCESS | PAGE_GUARD | PAGE_EXECUTE)) return false;
        const uint64_t there = uint64_t(info.BaseAddress) + info.RegionSize - at;
        if (there >= size) break;
        at += there;
        size -= there;
    }
    return true;
}

}  // namespace

void Modules::read(uint64_t base, Module& module) const {
    const auto* const start = reinterpret_cast<const uint8_t*>(base);
    if (!isReadable(base, base, 0x1000)) return;
    const auto& dos = *reinterpret_cast<const IMAGE_DOS_HEADER*>(start);
    if (dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew < 0 || dos.e_lfanew > 0x10000) return;
    const uint64_t at = base + uint32_t(dos.e_lfanew);
    if (!isReadable(base, at, sizeof(IMAGE_NT_HEADERS64))) return;
    // Both kinds start alike.
    const auto& nt32 = *reinterpret_cast<const IMAGE_NT_HEADERS32*>(at);
    const auto& nt64 = *reinterpret_cast<const IMAGE_NT_HEADERS64*>(at);
    if (nt32.Signature != IMAGE_NT_SIGNATURE) return;
    const bool wide = nt32.OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR64_MAGIC;
    if (!wide && nt32.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR32_MAGIC) return;
    const uint64_t size = wide ? nt64.OptionalHeader.SizeOfImage : nt32.OptionalHeader.SizeOfImage;
    module.size = size;

    const uint64_t sections = at + offsetof(IMAGE_NT_HEADERS32, OptionalHeader) + nt32.FileHeader.SizeOfOptionalHeader;
    const uint32_t count = nt32.FileHeader.NumberOfSections;
    if (!isReadable(base, sections, count * sizeof(IMAGE_SECTION_HEADER))) return;
    // When it was made and how it is laid out. The rest of the start depends on where it lies in memory.
    const auto add = [&](uint64_t number) { module.identity = (module.identity ^ number) * 0x9E3779B97F4A7C15 ^ module.identity >> 29; };
    add(nt32.FileHeader.TimeDateStamp);
    add(nt32.FileHeader.Machine | uint64_t(count) << 16);
    // These have the same place in both kinds.
    add(nt32.OptionalHeader.SizeOfCode | uint64_t(nt32.OptionalHeader.AddressOfEntryPoint) << 32);
    add(nt32.OptionalHeader.SizeOfImage | uint64_t(nt32.OptionalHeader.CheckSum) << 32);
    for (uint32_t n = 0; n < count; n++) {
        const auto& section = reinterpret_cast<const IMAGE_SECTION_HEADER*>(sections)[n];
        add(section.VirtualAddress | uint64_t(section.Misc.VirtualSize) << 32);
        add(section.PointerToRawData | uint64_t(section.SizeOfRawData) << 32);
    }
    for (uint32_t n = 0; n < count; n++) {
        const auto& section = reinterpret_cast<const IMAGE_SECTION_HEADER*>(sections)[n];
        if (section.Characteristics & IMAGE_SCN_MEM_WRITE || section.VirtualAddress >= size) continue;
        const uint64_t end = section.VirtualAddress + uint64_t(section.Misc.VirtualSize);
        module.constant.push_back({section.VirtualAddress, uint32_t(end < size ? end : size)});
    }

    const uint32_t directories = wide ? nt64.OptionalHeader.NumberOfRvaAndSizes : nt32.OptionalHeader.NumberOfRvaAndSizes;
    if (directories <= IMAGE_DIRECTORY_ENTRY_LOAD_CONFIG) return;
    const auto& directory = (wide ? nt64.OptionalHeader.DataDirectory : nt32.OptionalHeader.DataDirectory)[IMAGE_DIRECTORY_ENTRY_LOAD_CONFIG];
    const uint64_t config = base + directory.VirtualAddress;
    const uint32_t place = wide ? 0x100 : 0xA0, width = wide ? 8 : 4;
    const auto inside = [&](uint64_t from, uint64_t length) {
        return from >= base && from - base <= size && length <= size - (from - base) && isReadable(base, from, length);
    };
    // How much there is of it, it says itself.
    if (!directory.VirtualAddress || !inside(config, place + width) || *reinterpret_cast<const uint32_t*>(config) < place + width) return;
    uint64_t where = 0;
    memcpy(&where, reinterpret_cast<const void*>(config + place), width);
    Volatile list;
    if (!where || !inside(where, sizeof(list))) return;
    memcpy(&list, reinterpret_cast<const void*>(where), sizeof(list));
    if (list.size < sizeof(list) || list.listedSize % 4 || list.coveredSize % 8 || !list.coveredSize) return;
    if (!inside(base + list.listed, list.listedSize) || !inside(base + list.covered, list.coveredSize)) return;
    module.listed.resize(list.listedSize / 4);
    memcpy(module.listed.data(), start + list.listed, list.listedSize);
    module.covered.resize(list.coveredSize / 8);
    memcpy(module.covered.data(), start + list.covered, list.coveredSize);
    for (Range& range : module.covered) range.to = range.to < size - range.from ? range.from + range.to : uint32_t(size);
    // Both come in order. A list that does not is none.
    if (!std::is_sorted(module.listed.begin(), module.listed.end()) ||
        !std::is_sorted(module.covered.begin(), module.covered.end(), [](const Range& a, const Range& b) { return a.from < b.from; })) module.covered.clear();
}

const Modules::Module* Modules::find(uint64_t address, uint64_t& base) {
    auto after = modules.upper_bound(address);
    if (after != modules.begin()) {
        const auto& [start, module] = *std::prev(after);
        base = start;
        if (address - start < module.size) return &module;
    }
    MEMORY_BASIC_INFORMATION info;
    if (NtQueryVirtualMemory(nt::PROCESS, reinterpret_cast<void*>(address), 0, &info, sizeof(info), nullptr)) return nullptr;
    if (info.State != MEM_COMMIT || info.Type != MEM_IMAGE) return nullptr;
    base = uint64_t(info.AllocationBase);
    Module& module = modules[base];
    module = {};
    read(base, module);
    // One that says nothing about itself is not asked about again for these pages.
    if (module.size <= address - base) module.size = address - base + 0x1000;
    if (!module.covered.empty()) __atomic_fetch_add(&facts.lists, 1, __ATOMIC_RELAXED);
    if (module.identity) {
        found.push_back({base, module.size, module.identity});
        __atomic_fetch_add(&count, 1, __ATOMIC_RELEASE);
    }
    return &module;
}

bool Modules::next(Found& one) {
    const system::Holding holding(lock);
    if (found.empty()) return false;
    one = found.front();
    found.erase(found.begin());
    return true;
}

bool Modules::at(uint64_t address, Found& one) {
    const system::Holding holding(lock);
    uint64_t base;
    const Module* const module = find(address, base);
    if (!module || !module->identity) return false;
    one = {base, module->size, module->identity};
    return true;
}

void Modules::free(uint64_t from, uint64_t to, uint64_t* bits) {
    const system::Holding holding(lock);
    uint64_t base;
    const Module* const module = find(from, base);
    if (!module || module->covered.empty()) return;
    const uint32_t first = uint32_t(from - base), last = uint32_t(to - base);
    // Large modules have thousands of them.
    auto range = std::partition_point(module->covered.begin(), module->covered.end(), [&](const Range& one) { return one.to <= first; });
    for (; range != module->covered.end() && range->from < last; ++range) {
        for (uint32_t at = range->from > first ? range->from : first; at < range->to && at < last; at++) bits[(at - first) / 64] |= 1ull << (at - first) % 64;
    }
    for (auto at = std::lower_bound(module->listed.begin(), module->listed.end(), first); at != module->listed.end() && *at < last; ++at) {
        bits[(*at - first) / 64] &= ~(1ull << (*at - first) % 64);
    }
}

bool Modules::isConstant(uint64_t pc, uint64_t address) {
    const system::Holding holding(lock);
    uint64_t base;
    const Module* const module = find(pc, base);
    if (!module || address < base || address - base >= module->size) return false;
    for (const Range& range : module->constant) if (address - base >= range.from && address - base < range.to) return true;
    return false;
}

void Modules::drop(uint64_t from, uint64_t size) {
    const system::Holding holding(lock);
    auto at = modules.upper_bound(from);
    if (at != modules.begin() && from - std::prev(at)->first < std::prev(at)->second.size) --at;
    while (at != modules.end() && at->first < from + size) at = modules.erase(at);
}

}  // namespace cpu
