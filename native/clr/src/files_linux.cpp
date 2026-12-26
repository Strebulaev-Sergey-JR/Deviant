#ifndef _WIN32
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <fnmatch.h>
#include <stdlib.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/time.h>
#include <unistd.h>

#include "files.h"

namespace clr::sys::files {

namespace {

std::string narrow(const char16* text) { size_t n = 0; while (text[n]) n++; return toUtf8(text, n); }
bool failed(i32* error) {
    switch (errno) {
        case ENOENT: *error = NO_FILE; break;
        case ENOTDIR: *error = NO_PATH; break;
        case EACCES: case EPERM: case EROFS: case EISDIR: *error = DENIED; break;
        case EBADF: *error = BAD_HANDLE; break;
        case EEXIST: *error = ALREADY; break;
        case ENOTEMPTY: *error = NOT_EMPTY; break;
        case ENOSPC: *error = FULL; break;
        case EINVAL: *error = BAD_VALUE; break;
        case ENAMETOOLONG: *error = BAD_NAME; break;
        default: *error = OTHER; break;
    }
    return false;
}
// When the folder of a file is missing that is told apart.
bool failedAt(const std::string& path, i32* error) {
    failed(error);
    if (*error != NO_FILE) return false;
    const size_t slash = path.rfind('/');
    if (slash != std::string::npos && slash && access(path.substr(0, slash).c_str(), F_OK)) *error = NO_PATH;
    return false;
}
constexpr i64 EPOCH = 116444736000000000;
i64 timeOf(const timespec& at) { return EPOCH + i64(at.tv_sec) * 10000000 + at.tv_nsec / 100; }
i32 attributesOf(const struct stat& at, const std::string& path) {
    const i32 only = access(path.c_str(), W_OK) && errno != ENOENT ? READ_ONLY : 0;
    return S_ISDIR(at.st_mode) ? FOLDER | only : only ? only : NORMAL;
}
bool result(int code, i32* error) { *error = FINE; return code == 0 || failed(error); }

struct Find { DIR* folder; std::string path, pattern; };

} // namespace

bool makeFolder(const char16* path, i32* error) { *error = FINE; const std::string at = narrow(path); return !mkdir(at.c_str(), 0777) || failedAt(at, error); }
bool removeFolder(const char16* path, i32* error) { return result(rmdir(narrow(path).c_str()), error); }
std::u16string currentFolder(i32* error) {
    char room[4096];
    *error = FINE;
    if (!getcwd(room, sizeof(room))) { failed(error); return {}; }
    return toUtf16(room);
}
bool setCurrentFolder(const char16* path, i32* error) { return result(chdir(narrow(path).c_str()), error); }
bool move(const char16* from, const char16* to, i32* error) {
    const std::string a = narrow(from), b = narrow(to);
    *error = FINE;
    struct stat there;
    if (!::stat(b.c_str(), &there)) { *error = ALREADY; return false; }
    return !rename(a.c_str(), b.c_str()) || failedAt(b, error);
}
bool copy(const char16* from, const char16* to, bool over, i32* error) {
    const std::string a = narrow(from), b = narrow(to);
    *error = FINE;
    const int in = ::open(a.c_str(), O_RDONLY | O_CLOEXEC);
    if (in < 0) return failedAt(a, error);
    struct stat about{};
    fstat(in, &about);
    const int out = ::open(b.c_str(), O_WRONLY | O_CREAT | O_CLOEXEC | (over ? O_TRUNC : O_EXCL), about.st_mode & 0777);
    if (out < 0) { failedAt(b, error); ::close(in); return false; }
    std::vector<char> room(256 << 10);
    ssize_t got;
    bool good = true;
    while (good && (got = ::read(in, room.data(), room.size())) > 0) good = ::write(out, room.data(), size_t(got)) == got;
    if (!good || got < 0) { good = false; failed(error); }
    const timespec times[] = {about.st_atim, about.st_mtim};
    futimens(out, times);
    ::close(in);
    ::close(out);
    return good;
}
bool remove(const char16* path, i32* error) {
    const std::string at = narrow(path);
    struct stat about;
    *error = FINE;
    if (!::stat(at.c_str(), &about) && S_ISDIR(about.st_mode)) { *error = DENIED; return false; }
    return !unlink(at.c_str()) || failedAt(at, error);
}
bool replace(const char16* with, const char16* path, const char16* backup, bool, i32* error) {
    const std::string at = narrow(path);
    *error = FINE;
    if (access(at.c_str(), F_OK)) return failed(error);
    if (backup && rename(at.c_str(), narrow(backup).c_str())) return failed(error);
    return !rename(narrow(with).c_str(), at.c_str()) || failed(error);
}
i32 attributes(const char16* path, i32* error) {
    const std::string at = narrow(path);
    struct stat about;
    *error = FINE;
    if (::stat(at.c_str(), &about)) { failedAt(at, error); return -1; }
    return attributesOf(about, at);
}
bool setAttributes(const char16* path, i32 attributes, i32* error) {
    const std::string at = narrow(path);
    struct stat about;
    *error = FINE;
    if (::stat(at.c_str(), &about)) return failedAt(at, error);
    return result(chmod(at.c_str(), attributes & READ_ONLY ? about.st_mode & ~0222u : about.st_mode | 0200), error);
}
bool stat(const char16* path, Stat* out, i32* error) {
    const std::string at = narrow(path);
    struct stat about;
    *error = FINE;
    if (::stat(at.c_str(), &about)) return failedAt(at, error);
    *out = {attributesOf(about, at), S_ISDIR(about.st_mode) ? 0 : i64(about.st_size), std::min(timeOf(about.st_mtim), timeOf(about.st_ctim)), timeOf(about.st_atim), timeOf(about.st_mtim)};
    return true;
}
i32 kind(Handle file, i32* error) {
    struct stat about;
    *error = FINE;
    if (fstat(int(file), &about)) { failed(error); return 0; }
    return S_ISREG(about.st_mode) || S_ISBLK(about.st_mode) || S_ISDIR(about.st_mode) ? 1 : S_ISCHR(about.st_mode) ? 2 : 3;
}
Handle findFirst(const char16* pattern, std::u16string& name, i32* attributes, i32* error) {
    const std::string whole = narrow(pattern);
    const size_t slash = whole.rfind('/');
    auto* const find = new Find{nullptr, slash == std::string::npos ? "." : whole.substr(0, slash + 1), slash == std::string::npos ? whole : whole.substr(slash + 1)};
    if (find->pattern == "*.*") find->pattern = "*";
    find->folder = opendir(find->path.c_str());
    if (!find->folder) { failed(error); if (*error == NO_FILE) *error = NO_PATH; delete find; return -1; }
    if (findNext(Handle(find), name, attributes, error)) return Handle(find);
    if (*error == NO_MORE) *error = NO_FILE;
    findClose(Handle(find));
    return -1;
}
bool findNext(Handle handle, std::u16string& name, i32* attributes, i32* error) {
    auto* const find = reinterpret_cast<Find*>(handle);
    while (const dirent* const one = readdir(find->folder)) {
        if (fnmatch(find->pattern.c_str(), one->d_name, 0)) continue;
        const std::string path = find->path + "/" + one->d_name;
        struct stat about;
        if (::stat(path.c_str(), &about) && lstat(path.c_str(), &about)) continue;
        name = toUtf16(one->d_name);
        *attributes = attributesOf(about, path);
        *error = FINE;
        return true;
    }
    *error = NO_MORE;
    return false;
}
bool findClose(Handle handle) {
    auto* const find = reinterpret_cast<Find*>(handle);
    closedir(find->folder);
    delete find;
    return true;
}

Handle open(const char16* path, i32 mode, i32 access, i32, i32 options, i32* error) {
    const std::string at = narrow(path);
    int flags = O_CLOEXEC | (access == 1 ? O_RDONLY : access == 2 ? O_WRONLY : O_RDWR);
    switch (mode) {
        case 1: flags |= O_CREAT | O_EXCL; break;
        case 2: flags |= O_CREAT | O_TRUNC; break;
        case 4: case 6: flags |= O_CREAT; break;
        case 5: flags |= O_TRUNC; break;
        default: break;
    }
    *error = FINE;
    const int file = ::open(at.c_str(), flags, 0666);
    if (file < 0) { const bool there = errno == EEXIST; failedAt(at, error); if (there) *error = EXISTS; return -1; }
    struct stat about;
    if (!fstat(file, &about) && S_ISDIR(about.st_mode)) { ::close(file); *error = DENIED; return -1; }
    if (options & 0x4000000) unlink(at.c_str());
    return file;
}
bool close(Handle file, i32* error) { return result(::close(int(file)), error); }
i32 read(Handle file, void* to, i32 count, i32* error) {
    *error = FINE;
    ssize_t got;
    do got = ::read(int(file), to, size_t(count)); while (got < 0 && errno == EINTR);
    if (got < 0) failed(error);
    return i32(got);
}
i32 write(Handle file, const void* from, i32 count, i32* error) {
    *error = FINE;
    ssize_t got;
    do got = ::write(int(file), from, size_t(count)); while (got < 0 && errno == EINTR);
    if (got < 0) failed(error);
    return i32(got);
}
i64 seek(Handle file, i64 offset, i32 from, i32* error) { *error = FINE; const i64 at = lseek(int(file), offset, from == 0 ? SEEK_SET : from == 1 ? SEEK_CUR : SEEK_END); if (at < 0) failed(error); return at; }
bool flush(Handle file, i32* error) { *error = FINE; return !fsync(int(file)) || errno == EINVAL || errno == EROFS || failed(error); }
i64 length(Handle file, i32* error) { struct stat about; *error = FINE; if (fstat(int(file), &about)) { failed(error); return -1; } return about.st_size; }
bool setLength(Handle file, i64 length, i32* error) { return result(ftruncate(int(file), length), error); }
bool setTimes(Handle file, i64, i64 used, i64 written, i32* error) {
    const auto time = [](i64 at) { return at < 0 ? timespec{0, UTIME_OMIT} : timespec{(at - EPOCH) / 10000000, (at - EPOCH) % 10000000 * 100}; };
    const timespec times[] = {time(used), time(written)};
    return result(futimens(int(file), times), error);
}
bool lock(Handle file, i64 from, i64 count, bool on, i32* error) {
    struct flock about{};
    about.l_type = on ? F_WRLCK : F_UNLCK;
    about.l_start = from;
    about.l_len = count;
    return result(fcntl(int(file), F_SETLK, &about), error);
}
Handle standard(int which) { return which; }
bool pipe(Handle* read, Handle* write, i32* error) {
    int both[2];
    if (!result(::pipe(both), error)) return false;
    *read = both[0];
    *write = both[1];
    return true;
}
bool duplicate(Handle, Handle from, Handle, Handle* to, i32, i32, i32, i32* error) { const int file = dup(int(from)); *to = file; return result(file < 0, error); }
std::string temporaryFolder() { const char* const said = getenv("TMPDIR"); std::string at = said && *said ? said : "/tmp"; if (at.back() != '/') at += '/'; return at; }

struct Mapping { int file; bool ours; i64 size; };
struct View { u8* at; size_t size; };

static Mapping* mappingOf(int file, bool ours, i64* capacity, i32 access, i32* error) {
    struct stat about;
    *error = 0;
    if (fstat(file, &about)) *error = NOT_OPENED;
    else if (!*capacity && !about.st_size) *error = NEEDS_SIZE;
    else if (*capacity && *capacity < about.st_size) *error = SMALLER;
    else if (*capacity > about.st_size && (access == READ || ftruncate(file, *capacity))) *error = REFUSED;
    if (*error) { if (ours) ::close(file); return nullptr; }
    if (!*capacity) *capacity = about.st_size;
    return new Mapping{file, ours, *capacity};
}
Mapping* openMapping(const char16* path, i32 mode, const char16*, i64* capacity, i32 access, i32* error) {
    if (!path) {
        if (*capacity <= 0) { *error = NEEDS_ROOM; return nullptr; }
        const int file = memfd_create("shared", MFD_CLOEXEC);
        if (file < 0) { *error = NOT_MAPPED; return nullptr; }
        return mappingOf(file, true, capacity, access, error);
    }
    static constexpr int modes[] = {-1, O_CREAT | O_EXCL, O_CREAT | O_TRUNC, 0, O_CREAT, O_TRUNC, -1};
    if (mode < 1 || mode > 5) { *error = BAD_MODE; return nullptr; }
    const int file = ::open(narrow(path).c_str(), O_CLOEXEC | modes[mode] | (access == READ || access == READ_RUN || access == COPY ? O_RDONLY : O_RDWR), 0666);
    if (file < 0) { *error = errno == ENOENT ? MISSING : errno == EEXIST ? THERE : errno == EACCES ? REFUSED : NOT_OPENED; return nullptr; }
    return mappingOf(file, true, capacity, access, error);
}
Mapping* openMapping(Handle file, i64* capacity, i32 access, i32* error) { return mappingOf(int(file), false, capacity, access, error); }
void closeMapping(Mapping* mapping) {
    if (mapping->ours) ::close(mapping->file);
    delete mapping;
}
i32 openView(Mapping* mapping, i64 offset, i64* size, i32 access, View** view, void** at) {
    if (offset < 0 || offset > mapping->size || *size > mapping->size - offset) return REFUSED;
    if (!*size) *size = mapping->size - offset;
    const i64 before = offset % sysconf(_SC_PAGESIZE);
    const size_t whole = size_t(*size + before);
    const int may = access == READ ? PROT_READ : access == READ_RUN ? PROT_READ | PROT_EXEC : access == READ_WRITE_RUN ? PROT_READ | PROT_WRITE | PROT_EXEC : PROT_READ | PROT_WRITE;
    void* const start = mmap(nullptr, whole, may, access == COPY ? MAP_PRIVATE : MAP_SHARED, mapping->file, offset - before);
    if (start == MAP_FAILED) return errno == EACCES ? REFUSED : NOT_MAPPED;
    *view = new View{static_cast<u8*>(start), whole};
    *at = static_cast<u8*>(start) + before;
    return 0;
}
void flushView(View* view) { msync(view->at, view->size, MS_SYNC); }
bool closeView(View* view) {
    const bool good = !munmap(view->at, view->size);
    delete view;
    return good;
}

bool diskSpace(const char16* path, u64* available, u64* total, u64* free, i32* error) {
    struct statvfs about;
    if (!result(statvfs(narrow(path).c_str(), &about), error)) return false;
    *available = u64(about.f_bavail) * about.f_frsize;
    *total = u64(about.f_blocks) * about.f_frsize;
    *free = u64(about.f_bfree) * about.f_frsize;
    return true;
}
u32 driveKind(const char16*) { return 3; }
std::string driveFormat(const char16*) { return "ext4"; }

} // namespace clr::sys::files

namespace clr::sys {

std::string osVersion() { return "5.0.0.0"; }
std::string userName() { const char* const name = getenv("USER"); return name ? name : "user"; }
std::string machineName() { char name[256] = {}; gethostname(name, sizeof(name) - 1); return name; }
i32 processId() { return getpid(); }
void endProcess(int code) { _exit(code); }
bool variable(const char* name, std::string& value) { const char* const got = getenv(name); if (!got) return false; value = got; return true; }
void setVariable(const char* name, const char* value) { if (value) setenv(name, value, 1); else unsetenv(name); }
std::vector<std::string> variables() {
    std::vector<std::string> all;
    for (char** at = environ; *at; at++) if (const char* const end = strchr(*at, '=')) all.push_back(std::string(static_cast<const char*>(*at), end));
    return all;
}
bool isTerminal(intptr_t file) { return isatty(int(file)); }
std::string folder(i32) { return ""; }
std::vector<std::string> drives() { return {"/"}; }
std::string fullPath(const char* path) { char* const whole = realpath(path, nullptr); const std::string out = whole ? whole : path; free(whole); return out; }

} // namespace clr::sys
#endif
