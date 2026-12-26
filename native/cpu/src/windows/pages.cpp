#include "pages.h"

#include <cstring>

#include "nt.h"

namespace cpu {

namespace {

// Each write that comes here takes about as long as twenty thousand instructions. So many may come at
// once, and one more in every so many thousandths of a second.
constexpr uint32_t WRITES = 64, EACH = 4;
// For how long a page is loose at first. It is twice as long each time it happens again.
constexpr uint32_t LOOSE = 125, MOST_TRIES = 6;

uint32_t now() { return uint32_t(system::ticks() / 1000000); }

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

Pages::Page* Pages::known(uint64_t page) {
    if (page != lastAsked) {
        const auto found = pages.find(page);
        if (found == pages.end()) return nullptr;
        lastAsked = page;
        last = &found->second;
    }
    return last;
}

const Pages::Page* Pages::find(uint64_t page, bool guess) {
    const Page* const known = this->known(page);
    if (known) {
        const Page& p = *known;
        if (guess || p.kind == Fixed || p.kind == Watched) return &p;
        if (p.kind == Loose && now() - p.since < LOOSE << p.tries) return &p;
    }
    // That is none of the program's. If it were ours, we could not write there any more.
    if (foreign && foreign(nullptr, page)) return nullptr;
    MEMORY_BASIC_INFORMATION info;
    if (NtQueryVirtualMemory(nt::PROCESS, reinterpret_cast<void*>(page), 0, &info, sizeof(info), nullptr)) return nullptr;
    if (info.State != MEM_COMMIT || info.Protect & (PAGE_NOACCESS | PAGE_GUARD)) return nullptr;
    // What a runtime may still be writing can be looked at, but is not watched before it runs. Numbers are no
    // code, and in 64 bits no program can run them. Our own lie among those of the program: a write of ours that
    // was kept back would wait for a lock that this very thread has.
    const bool isCode = !isWritable(info.Protect) || info.Protect & (PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY);
    if (!isCode && (guess || foreign)) return nullptr;
    if (guess && isWritable(info.Protect)) return &changing;
    for (const Change& c : changes) if (page >= c.from && page < c.to) return &changing;
    Page next = {Fixed, info.Type == MEM_IMAGE, WRITES, 0, info.Protect, now()};
    if (known) {
        const Page& p = *known;
        next.tries = p.tries;
        // One that was loose has to show that this is over.
        next.left = p.kind == Loose ? WRITES / 4 : p.left;
        if (p.kind == Open) next.since = p.since;
    }
    if (isWritable(info.Protect)) next.kind = protect(page, PAGE_EXECUTE_READ) ? Watched : Loose;
    return &pages.insert_or_assign(page, next).first->second;
}

size_t Pages::read(uint64_t from, uint8_t* to, size_t count, bool guess) {
    const system::Holding holding(lock);
    size_t done = 0;
    while (done < count) {
        const uint64_t at = from + done, page = at & ~(SIZE - 1);
        // The end of an instruction may lie in the next page, or none of it.
        if (!find(page, guess || done)) break;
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
    Page* const known = this->known(at);
    if (known && known->kind == Watched) {
        Page& page = *known;
        if (!protect(at, page.protection)) return false;
        const uint32_t time = now(), more = (time - page.since) / EACH;
        if (more) {
            page.since = time;
            if (page.left + more < WRITES) {
                page.left = uint8_t(page.left + more);
            } else {
                page.left = WRITES;
                page.tries = 0;
            }
        }
        if (page.left) {
            page.left--;
            page.kind = Open;
        } else {
            page.kind = Loose;
            page.since = time;
            if (page.tries < MOST_TRIES) page.tries++;
        }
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
    lastAsked = ~0ull;
    auto at = pages.lower_bound(from & ~(SIZE - 1));
    while (at != pages.end() && at->first < from + size) {
        if (at->second.kind == Watched) protect(at->first, at->second.protection);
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

Care Pages::care(uint64_t address) {
    const system::Holding holding(lock);
    const Page* const page = find(address & ~(SIZE - 1));
    if (!page || (page->kind == Fixed && page->file)) return Care::None;
    // What a program wrote itself it may write anew, even if it has to say so first.
    return page->kind == Loose ? Care::Loose : Care::Watched;
}

}  // namespace cpu
