#ifdef _WIN32
#include "files.h"

#include <windows.h>

namespace clr::sys::files {

namespace {

const wchar_t* w(const char16* text) { return reinterpret_cast<const wchar_t*>(text); }
std::u16string made(const wchar_t* text, size_t length) { return std::u16string(reinterpret_cast<const char16*>(text), length); }
// Windows has said why, in the numbers the class library knows.
bool result(bool good, i32* error) { *error = good ? FINE : i32(GetLastError()); return good; }
i64 timeOf(const FILETIME& at) { return i64(u64(at.dwHighDateTime) << 32 | at.dwLowDateTime); }

bool skipped(const WIN32_FIND_DATAW& one) { return !wcscmp(one.cFileName, L".") || !wcscmp(one.cFileName, L".."); }

} // namespace

bool makeFolder(const char16* path, i32* error) { return result(CreateDirectoryW(w(path), nullptr), error); }
bool removeFolder(const char16* path, i32* error) { return result(RemoveDirectoryW(w(path)), error); }
std::u16string currentFolder(i32* error) {
    std::vector<wchar_t> room(MAX_PATH);
    for (;;) {
        const DWORD size = GetCurrentDirectoryW(DWORD(room.size()), room.data());
        if (!result(size, error)) return {};
        if (size < room.size()) return made(room.data(), size);
        room.resize(size + 1);
    }
}
bool setCurrentFolder(const char16* path, i32* error) { return result(SetCurrentDirectoryW(w(path)), error); }
bool move(const char16* from, const char16* to, i32* error) { return result(MoveFileExW(w(from), w(to), MOVEFILE_COPY_ALLOWED), error); }
bool copy(const char16* from, const char16* to, bool over, i32* error) { return result(CopyFileW(w(from), w(to), !over), error); }
bool remove(const char16* path, i32* error) { return result(DeleteFileW(w(path)), error); }
bool replace(const char16* with, const char16* path, const char16* backup, bool ignore, i32* error) {
    return result(ReplaceFileW(w(path), w(with), backup ? w(backup) : nullptr, ignore ? REPLACEFILE_IGNORE_MERGE_ERRORS : 0, nullptr, nullptr), error);
}
i32 attributes(const char16* path, i32* error) {
    const DWORD all = GetFileAttributesW(w(path));
    result(all != INVALID_FILE_ATTRIBUTES, error);
    return i32(all);
}
bool setAttributes(const char16* path, i32 attributes, i32* error) { return result(SetFileAttributesW(w(path), DWORD(attributes)), error); }
bool stat(const char16* path, Stat* out, i32* error) {
    WIN32_FILE_ATTRIBUTE_DATA about;
    if (!result(GetFileAttributesExW(w(path), GetFileExInfoStandard, &about), error)) return false;
    *out = {i32(about.dwFileAttributes), i64(u64(about.nFileSizeHigh) << 32 | about.nFileSizeLow), timeOf(about.ftCreationTime), timeOf(about.ftLastAccessTime), timeOf(about.ftLastWriteTime)};
    return true;
}
i32 kind(Handle file, i32* error) {
    SetLastError(0);
    const DWORD kind = GetFileType(HANDLE(file));
    result(kind != FILE_TYPE_UNKNOWN || !GetLastError(), error);
    return i32(kind);
}
Handle findFirst(const char16* pattern, std::u16string& name, i32* attributes, i32* error) {
    WIN32_FIND_DATAW one;
    const HANDLE handle = FindFirstFileW(w(pattern), &one);
    if (!result(handle != INVALID_HANDLE_VALUE, error)) return -1;
    while (skipped(one)) if (!FindNextFileW(handle, &one)) { *error = NO_FILE; FindClose(handle); return -1; }
    name = made(one.cFileName, wcslen(one.cFileName));
    *attributes = i32(one.dwFileAttributes);
    return Handle(handle);
}
bool findNext(Handle find, std::u16string& name, i32* attributes, i32* error) {
    WIN32_FIND_DATAW one;
    do if (!result(FindNextFileW(HANDLE(find), &one), error)) return false; while (skipped(one));
    name = made(one.cFileName, wcslen(one.cFileName));
    *attributes = i32(one.dwFileAttributes);
    return true;
}
bool findClose(Handle find) { return FindClose(HANDLE(find)); }

Handle open(const char16* path, i32 mode, i32 access, i32 share, i32 options, i32* error) {
    static constexpr DWORD modes[] = {0, CREATE_NEW, CREATE_ALWAYS, OPEN_EXISTING, OPEN_ALWAYS, TRUNCATE_EXISTING, OPEN_ALWAYS};
    if (mode < 1 || mode > 6) { *error = BAD_VALUE; return -1; }
    DWORD flags = 0;
    if (options & 0x4000) flags |= FILE_ATTRIBUTE_ENCRYPTED;
    if (options & 0x4000000) flags |= FILE_FLAG_DELETE_ON_CLOSE;
    if (options & 0x8000000) flags |= FILE_FLAG_SEQUENTIAL_SCAN;
    if (options & 0x10000000) flags |= FILE_FLAG_RANDOM_ACCESS;
    if (options & i32(0x80000000)) flags |= FILE_FLAG_WRITE_THROUGH;
    // A folder can be opened as well, for its times to be set.
    const DWORD there = GetFileAttributesW(w(path));
    if (there != INVALID_FILE_ATTRIBUTES && there & FILE_ATTRIBUTE_DIRECTORY) flags |= FILE_FLAG_BACKUP_SEMANTICS;
    SECURITY_ATTRIBUTES kept{sizeof(kept), nullptr, TRUE};
    const HANDLE file = CreateFileW(w(path), (access & 1 ? GENERIC_READ : 0) | (access & 2 ? GENERIC_WRITE : 0), DWORD(share & 7), share & 16 ? &kept : nullptr, modes[mode], flags, nullptr);
    return result(file != INVALID_HANDLE_VALUE, error) ? Handle(file) : -1;
}
bool close(Handle file, i32* error) { return result(CloseHandle(HANDLE(file)), error); }
i32 read(Handle file, void* to, i32 count, i32* error) {
    DWORD got = 0;
    const bool good = ReadFile(HANDLE(file), to, DWORD(count), &got, nullptr);
    // The other end of a pipe is gone: that is its end.
    if (!good && GetLastError() == ERROR_BROKEN_PIPE) { *error = FINE; return 0; }
    return result(good, error) ? i32(got) : -1;
}
i32 write(Handle file, const void* from, i32 count, i32* error) {
    DWORD done = 0;
    return result(WriteFile(HANDLE(file), from, DWORD(count), &done, nullptr), error) ? i32(done) : -1;
}
i64 seek(Handle file, i64 offset, i32 from, i32* error) {
    LARGE_INTEGER by, at;
    by.QuadPart = offset;
    return result(SetFilePointerEx(HANDLE(file), by, &at, DWORD(from)), error) ? at.QuadPart : -1;
}
bool flush(Handle file, i32* error) { return result(FlushFileBuffers(HANDLE(file)), error); }
i64 length(Handle file, i32* error) {
    LARGE_INTEGER size;
    return result(GetFileSizeEx(HANDLE(file), &size), error) ? size.QuadPart : -1;
}
bool setLength(Handle file, i64 length, i32* error) {
    // The place in the file stays where it was.
    const i64 before = seek(file, 0, FILE_CURRENT, error);
    if (before < 0 || seek(file, length, FILE_BEGIN, error) < 0) return false;
    if (!result(SetEndOfFile(HANDLE(file)), error)) return false;
    return seek(file, std::min(before, length), FILE_BEGIN, error) >= 0;
}
bool setTimes(Handle file, i64 created, i64 used, i64 written, i32* error) {
    const auto time = [](i64 at) { return FILETIME{DWORD(at), DWORD(u64(at) >> 32)}; };
    const FILETIME a = time(created), b = time(used), c = time(written);
    return result(SetFileTime(HANDLE(file), created < 0 ? nullptr : &a, used < 0 ? nullptr : &b, written < 0 ? nullptr : &c), error);
}
bool lock(Handle file, i64 from, i64 count, bool on, i32* error) {
    const DWORD low = DWORD(from), high = DWORD(u64(from) >> 32), many = DWORD(count), more = DWORD(u64(count) >> 32);
    return result(on ? LockFile(HANDLE(file), low, high, many, more) : UnlockFile(HANDLE(file), low, high, many, more), error);
}
Handle standard(int which) {
    const HANDLE one = GetStdHandle(which == 0 ? STD_INPUT_HANDLE : which == 1 ? STD_OUTPUT_HANDLE : STD_ERROR_HANDLE);
    if (one && one != INVALID_HANDLE_VALUE) return Handle(one);
    // A program with a window has none, and the class library fails on that when Console is first
    // touched. What is written to nowhere gets lost, and nothing is there to be read.
    static const HANDLE nowhere = CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    return Handle(nowhere);
}
bool pipe(Handle* read, Handle* write, i32* error) {
    SECURITY_ATTRIBUTES kept{sizeof(kept), nullptr, TRUE};
    HANDLE in, out;
    if (!result(CreatePipe(&in, &out, &kept, 0), error)) return false;
    *read = Handle(in);
    *write = Handle(out);
    return true;
}
bool duplicate(Handle fromProcess, Handle from, Handle toProcess, Handle* to, i32 access, i32 inherit, i32 options, i32* error) {
    HANDLE made = nullptr;
    const bool good = result(DuplicateHandle(HANDLE(fromProcess), HANDLE(from), HANDLE(toProcess), &made, DWORD(access), inherit, DWORD(options)), error);
    *to = Handle(made);
    return good;
}
std::string temporaryFolder() {
    wchar_t path[MAX_PATH + 1];
    const DWORD size = GetTempPathW(MAX_PATH + 1, path);
    return toUtf8(reinterpret_cast<const char16*>(path), size);
}

struct Mapping { HANDLE mapping; i64 size; };
struct View { void* at; };

static i32 mappingError() {
    switch (GetLastError()) {
        case ERROR_FILE_NOT_FOUND: case ERROR_PATH_NOT_FOUND: return MISSING;
        case ERROR_FILE_EXISTS: case ERROR_ALREADY_EXISTS: return THERE;
        case ERROR_ACCESS_DENIED: return REFUSED;
        default: return NOT_OPENED;
    }
}
static Mapping* mappingOf(HANDLE file, const char16* name, i64* capacity, i32 access, i32* error) {
    static constexpr DWORD protections[] = {PAGE_READWRITE, PAGE_READONLY, PAGE_READWRITE, PAGE_WRITECOPY, PAGE_EXECUTE_READ, PAGE_EXECUTE_READWRITE};
    LARGE_INTEGER size{};
    *error = 0;
    if (file != INVALID_HANDLE_VALUE) {
        if (!GetFileSizeEx(file, &size)) *error = NOT_OPENED;
        else if (!*capacity && !size.QuadPart) *error = NEEDS_SIZE;
        else if (*capacity && *capacity < size.QuadPart) *error = SMALLER;
    } else if (*capacity <= 0) {
        *error = NEEDS_ROOM;
    }
    if (*error) return nullptr;
    if (!*capacity) *capacity = size.QuadPart;
    const HANDLE mapping = CreateFileMappingW(file, nullptr, protections[access], DWORD(u64(*capacity) >> 32), DWORD(*capacity), name ? w(name) : nullptr);
    if (!mapping) { *error = GetLastError() == ERROR_ACCESS_DENIED ? REFUSED : NOT_MAPPED; return nullptr; }
    return new Mapping{mapping, *capacity};
}
Mapping* openMapping(const char16* path, i32 mode, const char16* name, i64* capacity, i32 access, i32* error) {
    if (access < 0 || access > READ_WRITE_RUN) { *error = BAD_MODE; return nullptr; }
    if (!path) return mappingOf(INVALID_HANDLE_VALUE, name, capacity, access, error);
    static constexpr DWORD modes[] = {0, CREATE_NEW, CREATE_ALWAYS, OPEN_EXISTING, OPEN_ALWAYS, TRUNCATE_EXISTING};
    if (mode < 1 || mode > 5) { *error = BAD_MODE; return nullptr; }
    const bool reads = access == READ || access == READ_RUN || access == COPY;
    const HANDLE file = CreateFileW(w(path), GENERIC_READ | (reads ? 0 : GENERIC_WRITE), FILE_SHARE_READ, nullptr, modes[mode], 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) { *error = mappingError(); return nullptr; }
    Mapping* const mapping = mappingOf(file, name, capacity, access, error);
    CloseHandle(file);
    return mapping;
}
Mapping* openMapping(Handle file, i64* capacity, i32 access, i32* error) { return mappingOf(HANDLE(file), nullptr, capacity, access, error); }
void closeMapping(Mapping* mapping) {
    CloseHandle(mapping->mapping);
    delete mapping;
}
i32 openView(Mapping* mapping, i64 offset, i64* size, i32 access, View** view, void** at) {
    static constexpr DWORD rights[] = {FILE_MAP_WRITE, FILE_MAP_READ, FILE_MAP_WRITE, FILE_MAP_COPY, FILE_MAP_READ | FILE_MAP_EXECUTE, FILE_MAP_WRITE | FILE_MAP_EXECUTE};
    if (offset < 0 || offset > mapping->size || *size > mapping->size - offset) return REFUSED;
    if (!*size) *size = mapping->size - offset;
    SYSTEM_INFO about;
    GetSystemInfo(&about);
    const i64 before = offset % about.dwAllocationGranularity, from = offset - before;
    void* const start = MapViewOfFile(mapping->mapping, rights[access], DWORD(u64(from) >> 32), DWORD(from), size_t(*size + before));
    if (!start) return GetLastError() == ERROR_ACCESS_DENIED ? REFUSED : NOT_MAPPED;
    *view = new View{start};
    *at = static_cast<u8*>(start) + before;
    return 0;
}
void flushView(View* view) { FlushViewOfFile(view->at, 0); }
bool closeView(View* view) {
    const bool good = UnmapViewOfFile(view->at);
    delete view;
    return good;
}

bool diskSpace(const char16* path, u64* available, u64* total, u64* free, i32* error) {
    ULARGE_INTEGER a, b, c;
    if (!result(GetDiskFreeSpaceExW(w(path), &a, &b, &c), error)) return false;
    *available = a.QuadPart;
    *total = b.QuadPart;
    *free = c.QuadPart;
    return true;
}
u32 driveKind(const char16* root) { return GetDriveTypeW(w(root)); }
std::string driveFormat(const char16* root) {
    wchar_t name[MAX_PATH + 1] = {};
    GetVolumeInformationW(w(root), nullptr, 0, nullptr, nullptr, nullptr, name, MAX_PATH);
    return toUtf8(reinterpret_cast<const char16*>(name), wcslen(name));
}

} // namespace clr::sys::files
#endif
