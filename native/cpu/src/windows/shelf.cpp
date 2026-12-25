#include "shelf.h"

#include <cstring>
#include <memory>
#include <vector>

#include "../system.h"
#include "common.h"

extern "C" const IMAGE_DOS_HEADER __ImageBase;

namespace cpu::shelf {

namespace {

constexpr uint64_t MOST = 96u << 20;            // what one file may grow to
constexpr size_t MUCH = 1u << 20;               // so much is written at once
constexpr uint64_t LONG_ENOUGH = 3000000000;    // or whatever there is after three seconds
constexpr WCHAR FOLDER[] = L"\\??\\C:\\gamedeck-cpu";

struct Library {
    uint64_t base, size;
    std::unique_ptr<Book> book;
    void* view = nullptr;
    uint64_t end = 0;    // how much of the file is known
    uint64_t since = 0;  // when something was written last
    bool writes = false;  // a thread is just doing that
    WCHAR path[sizeof(FOLDER) / sizeof(WCHAR) + 40];
};

bool on = false;
bool ended = false;
uint64_t version = 0;
system::Lock lock;
std::vector<Library*>* libraries;
uint64_t noneFrom = 0, noneTo = 0;  // memory last seen that belongs to no library

Library* find(uint64_t pc) {
    for (Library* const l : *libraries) if (pc - l->base < l->size) return l;
    return nullptr;
}

const IMAGE_NT_HEADERS* headersOf(uint64_t base) {
    const auto* const dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < 0 || dos->e_lfanew > 0xC00) return nullptr;
    const auto* const nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + uint64_t(dos->e_lfanew));
    return nt->Signature == IMAGE_NT_SIGNATURE ? nt : nullptr;
}

// What is translated by another edition of this library, or in another way, is of no use.
uint64_t versionOf(const Options& o) {
    const uint64_t base = uint64_t(&__ImageBase);
    const IMAGE_NT_HEADERS* const nt = headersOf(base);
    if (!nt) return 0;
    uint64_t so = uint64_t(o.wide) | uint64_t(o.newer) << 1 | uint64_t(o.fences) << 2 | uint64_t(o.strict) << 3 | uint64_t(o.avx) << 4;
    const IMAGE_SECTION_HEADER* const sections = IMAGE_FIRST_SECTION(nt);
    for (int n = 0; n < nt->FileHeader.NumberOfSections; n++) {
        if (!memcmp(sections[n].Name, ".text", 6)) so = mix(so, reinterpret_cast<const void*>(base + sections[n].VirtualAddress), sections[n].Misc.VirtualSize);
    }
    return so;
}

// Tells one library from others. That its code is the same is looked at for each stretch.
uint64_t nameOf(const IMAGE_NT_HEADERS* nt) {
    const struct { uint32_t time, sum, size, entry; } parts = {nt->FileHeader.TimeDateStamp, nt->OptionalHeader.CheckSum,
        nt->OptionalHeader.SizeOfImage, nt->OptionalHeader.AddressOfEntryPoint};
    return mix(mix(nt->FileHeader.Machine, &parts, sizeof(parts)), IMAGE_FIRST_SECTION(nt),
        size_t(nt->FileHeader.NumberOfSections) * sizeof(IMAGE_SECTION_HEADER));
}

void writeNumber(WCHAR*& to, uint64_t number) {
    for (int n = 60; n >= 0; n -= 4) *to++ = L"0123456789abcdef"[number >> n & 15];
}

NTSTATUS openFile(const WCHAR* path, HANDLE& file, ACCESS_MASK access, ULONG share, ULONG how, ULONG options) {
    UNICODE_STRING name;
    RtlInitUnicodeString(&name, path);
    OBJECT_ATTRIBUTES what = {};
    what.Length = sizeof(what);
    what.ObjectName = &name;
    what.Attributes = OBJ_CASE_INSENSITIVE;
    IO_STATUS_BLOCK done;
    return NtCreateFile(&file, access | SYNCHRONIZE, &what, &done, nullptr, FILE_ATTRIBUTE_NORMAL, share, how,
        options | FILE_SYNCHRONOUS_IO_NONALERT, nullptr, 0);
}

uint64_t sizeOf(HANDLE file) {
    struct { LARGE_INTEGER allocated, end; ULONG links; BOOLEAN deleted, folder; } about = {};
    IO_STATUS_BLOCK done;
    constexpr auto STANDARD = static_cast<FILE_INFORMATION_CLASS>(5);
    return NtQueryInformationFile(file, &done, &about, sizeof(about), STANDARD) ? 0 : uint64_t(about.end.QuadPart);
}

bool readAt(HANDLE file, uint64_t at, void* to, size_t count) {
    LARGE_INTEGER from;
    from.QuadPart = LONGLONG(at);
    IO_STATUS_BLOCK done = {};
    return !NtReadFile(file, nullptr, nullptr, nullptr, &done, to, ULONG(count), &from, nullptr) && done.Information == count;
}

void open(Library& l) {
    HANDLE file, section;
    if (openFile(l.path, file, FILE_READ_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, FILE_OPEN, FILE_NON_DIRECTORY_FILE)) return;
    const uint64_t size = sizeOf(file);
    if (size && size <= MOST && !NtCreateSection(&section, SECTION_MAP_READ | SECTION_QUERY, nullptr, nullptr, PAGE_READONLY, SEC_COMMIT, file)) {
        SIZE_T whole = 0;
        constexpr int UNMAP = 2;  // new processes do not get it
        if (NtMapViewOfSection(section, nt::PROCESS, &l.view, 0, 0, nullptr, &whole, UNMAP, MEM_TOP_DOWN, PAGE_READONLY)) l.view = nullptr;
        else l.end = l.book->open(static_cast<const uint8_t*>(l.view), size_t(size < whole ? size : whole));
        NtClose(section);
    }
    NtClose(file);
}

void write(Library& l) {
    std::vector<Kept> pending = machine().takeKept(*l.book);
    if (pending.empty()) return;
    HANDLE file;
    // Only one process writes at a time. The others try again later.
    const auto mine = [&] { return openFile(l.path, file, FILE_READ_DATA | FILE_WRITE_DATA, FILE_SHARE_READ, FILE_OPEN_IF, FILE_NON_DIRECTORY_FILE); };
    NTSTATUS status = mine();
    if (status == STATUS_OBJECT_PATH_NOT_FOUND) {
        HANDLE folder;
        if (openFile(FOLDER, folder, FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, FILE_OPEN_IF, FILE_DIRECTORY_FILE)) return;
        NtClose(folder);
        status = mine();
    }
    if (status == STATUS_SHARING_VIOLATION) return machine().giveKept(*l.book, std::move(pending));
    if (status) return;
    // Others may have written the same in the meantime.
    const uint64_t size = sizeOf(file);
    std::vector<uint32_t> known;
    std::vector<Book::Place> places;
    while (l.end + sizeof(Book::Batch) <= size) {
        Book::Batch batch;
        if (!readAt(file, l.end, &batch, sizeof(batch)) || batch.magic != Book::MAGIC || batch.bytes > size - l.end || batch.count > batch.bytes / sizeof(Book::Place)) break;
        places.resize(batch.count);
        if (!readAt(file, l.end + sizeof(batch), places.data(), batch.count * sizeof(Book::Place)) || !Book::good(batch, places.data(), size_t(size - l.end))) break;
        for (const Book::Place& p : places) known.push_back(p.at);
        l.end += batch.bytes;
    }
    const std::vector<uint64_t> batch = Book::batch(pending, known);
    if (!batch.empty() && l.end + batch.size() * 8 <= MOST) {
        LARGE_INTEGER at;
        at.QuadPart = LONGLONG(l.end);
        IO_STATUS_BLOCK done = {};
        if (!NtWriteFile(file, nullptr, nullptr, nullptr, &done, const_cast<uint64_t*>(batch.data()), ULONG(batch.size() * 8), &at, nullptr) &&
            done.Information == batch.size() * 8) l.end += batch.size() * 8;
    }
    NtClose(file);
}

// Whether this thread is the one to write.
bool claim(Library& l) {
    if (!l.book || l.writes) return false;
    l.writes = true;
    return true;
}

void writeAndGoOn(Library& l) {
    write(l);
    const system::Holding holding(lock);
    l.since = system::ticks();
    l.writes = false;
}

}  // namespace

void begin(const Options& options) {
    version = versionOf(options);
    libraries = new std::vector<Library*>;
    on = version != 0;
}

void meet(uint64_t pc) {
    if (!on) return;
    {
        lock.lock();
        Library* const l = find(pc);
        const bool none = pc >= noneFrom && pc < noneTo;
        const bool due = l && l->book && l->book->waiting() && (l->book->waiting() >= MUCH || system::ticks() - l->since > LONG_ENOUGH) && claim(*l);
        lock.unlock();
        if (due) writeAndGoOn(*l);
        if (l || none) return;
    }
    MEMORY_BASIC_INFORMATION info;
    if (NtQueryVirtualMemory(nt::PROCESS, reinterpret_cast<void*>(pc), 0, &info, sizeof(info), nullptr) || info.State != MEM_COMMIT) return;
    const uint64_t base = uint64_t(info.AllocationBase);
    const IMAGE_NT_HEADERS* const nt = info.Type == MEM_IMAGE ? headersOf(base) : nullptr;
    if (!nt) {
        const system::Holding holding(lock);
        noneFrom = uint64_t(info.BaseAddress);
        noneTo = noneFrom + info.RegionSize;
        return;
    }
    auto* const l = new Library{};
    l->base = base;
    l->size = nt->OptionalHeader.SizeOfImage;
    memcpy(l->path, FOLDER, sizeof(FOLDER));
    WCHAR* to = l->path + sizeof(FOLDER) / sizeof(WCHAR) - 1;
    *to++ = L'\\';
    writeNumber(to, nameOf(nt));
    *to++ = L'-';
    writeNumber(to, version);
    *to = 0;
    {
        // Others go on without it for as long as it is being opened.
        const system::Holding holding(lock);
        if (find(pc)) return delete l;
        l->writes = true;
        libraries->push_back(l);
    }
    auto book = std::make_unique<Book>(l->base, l->size);
    std::swap(l->book, book);
    open(*l);
    const system::Holding holding(lock);
    l->since = system::ticks();
    l->writes = false;
}

Book* bookOf(uint64_t pc) {
    if (!on) return nullptr;
    const system::Holding holding(lock);
    Library* const l = find(pc);
    return l && !(l->writes && !l->since) ? l->book.get() : nullptr;
}

void close(const void* at) {
    if (!on) return;
    Library* gone = nullptr;
    {
        const system::Holding holding(lock);
        noneFrom = noneTo = 0;
        for (size_t n = 0; n < libraries->size(); n++) {
            Library* const l = (*libraries)[n];
            if (uint64_t(at) - l->base >= l->size) continue;
            libraries->erase(libraries->begin() + ptrdiff_t(n));
            // Whoever is busy with it right now would find it gone. That is rare enough to let it be.
            if (claim(*l)) gone = l;
            break;
        }
    }
    if (!gone) return;
    // Nobody finds it any more, and taking what is new waits for those who had found it before.
    write(*gone);
    if (gone->view) NtUnmapViewOfSection(nt::PROCESS, gone->view);
    delete gone;
}

void end(HANDLE process) {
    // Asked to end nothing in particular, Windows ends all other threads. When it is asked once more,
    // they are gone, maybe with a lock in their hands.
    if (!on || ended || (process && process != nt::PROCESS)) return;
    ended = true;
    std::vector<Library*> all;
    {
        const system::Holding holding(lock);
        for (Library* const l : *libraries) if (claim(*l)) all.push_back(l);
    }
    for (Library* const l : all) writeAndGoOn(*l);
}

}  // namespace cpu::shelf
