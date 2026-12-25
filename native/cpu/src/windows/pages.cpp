#include "pages.h"

#include <cstring>

#include "nt.h"

namespace cpu {

namespace {

constexpr uint8_t OFTEN = 24;

bool isWritable(uint32_t protection) {
    return protection & (PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY);
}

bool protect(uint64_t page, uint32_t protection) {
    void* at = reinterpret_cast<void*>(page);
    SIZE_T size = Pages::SIZE;
    ULONG old;
    return !NtProtectVirtualMemory(nt::PROCESS, &at, &size, protection, &old);
}

}  // namespace

const Pages::Page* Pages::find(uint64_t page) {
    const auto known = pages.find(page);
    if (known != pages.end() && known->second.kind != Fixed && known->second.protection) return &known->second;
    if (known != pages.end() && known->second.kind == Fixed) return &known->second;
    MEMORY_BASIC_INFORMATION info;
    if (NtQueryVirtualMemory(nt::PROCESS, reinterpret_cast<void*>(page), 0, &info, sizeof(info), nullptr)) return nullptr;
    if (info.State != MEM_COMMIT || info.Protect & (PAGE_NOACCESS | PAGE_GUARD)) return nullptr;
    for (const Change& c : changes) if (page >= c.from && page < c.to) return &changing;
    Page next = {Fixed, known != pages.end() ? known->second.times : uint8_t(0), info.Protect};
    if (isWritable(info.Protect)) {
        if (next.times >= OFTEN) next.kind = Loose;
        else next.kind = protect(page, PAGE_EXECUTE_READ) ? Watched : Loose;
    }
    return &pages.insert_or_assign(page, next).first->second;
}

size_t Pages::read(uint64_t from, uint8_t* to, size_t count) {
    const system::Holding holding(lock);
    size_t done = 0;
    while (done < count) {
        const uint64_t at = from + done, page = at & ~(SIZE - 1);
        if (!find(page)) break;
        size_t part = size_t(page + SIZE - at);
        if (part > count - done) part = count - done;
        memcpy(to + done, reinterpret_cast<const void*>(at), part);
        done += part;
    }
    return done;
}

bool Pages::release(uint64_t address) {
    const uint64_t at = address & ~(SIZE - 1);
    const system::Holding holding(lock);
    const auto known = pages.find(at);
    if (known != pages.end() && known->second.kind == Watched && known->second.protection) {
        Page& page = known->second;
        if (!protect(at, page.protection)) return false;
        page.protection = 0;
        if (page.times < OFTEN) page.times++;
        return true;
    }
    // Another thread may have been here since the write failed, and by now the page may be one that is
    // left alone, or not known at all. Whatever became of it, the write only has to be tried again.
    MEMORY_BASIC_INFORMATION info;
    if (NtQueryVirtualMemory(nt::PROCESS, reinterpret_cast<void*>(at), 0, &info, sizeof(info), nullptr)) return false;
    return info.State == MEM_COMMIT && !(info.Protect & PAGE_GUARD) && isWritable(info.Protect);
}

void Pages::drop(uint64_t from, uint64_t size) {
    const system::Holding holding(lock);
    auto at = pages.lower_bound(from & ~(SIZE - 1));
    while (at != pages.end() && at->first < from + size) {
        if (at->second.kind == Watched && at->second.protection) protect(at->first, at->second.protection);
        at = pages.erase(at);
    }
}

void Pages::change(uint64_t from, uint64_t size, bool done) {
    const Change change = {from & ~(SIZE - 1), (from + size + SIZE - 1) & ~(SIZE - 1)};
    const system::Holding holding(lock);
    if (!done) return changes.push_back(change);
    for (size_t n = 0; n < changes.size(); n++) {
        if (changes[n].from != change.from || changes[n].to != change.to) continue;
        changes[n] = changes.back();
        return changes.pop_back();
    }
}

bool Pages::isLoose(uint64_t address) {
    const system::Holding holding(lock);
    const Page* page = find(address & ~(SIZE - 1));
    return page && page->kind == Loose;
}

}  // namespace cpu
