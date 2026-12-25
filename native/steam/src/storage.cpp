// The game's saves in Steam's cloud. They are files on the phone, written at once and as a whole;
// the app brings them down from Steam before the game starts and up again after it.
#include "calls.h"

#include <set>
#include <unordered_map>

namespace {

constexpr int LargestFile = 100 << 20;

struct Kept {
    std::string name;
    i32 size;
};
std::vector<Kept> listed;
// Written since the game started, so not in Steam's cloud yet.
std::set<std::string> written;

struct Stream {
    std::string name;
    std::vector<u8> data;
};
std::unordered_map<u64, Stream> streams;
std::unordered_map<u64, std::vector<u8>> reads;
u64 lastStream = 0;

std::string lower(std::string name) {
    for (char& c : name)
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    return name;
}

// Where a file lies, or nothing for a name that leads out of the folder.
std::wstring place(const char* name) {
    if (!name || !*name || game.saves.empty()) return {};
    std::string path = name;
    for (char& c : path)
        if (c == '/') c = '\\';
    if (path[0] == '\\' || path.find(':') != std::string::npos) return {};
    size_t from = 0;
    for (;;) {
        const size_t to = path.find('\\', from);
        const std::string part = path.substr(from, to == std::string::npos ? to : to - from);
        if (part.empty() || part == "." || part == "..") return {};
        if (to == std::string::npos) break;
        from = to + 1;
    }
    return wide(game.saves + '\\' + path);
}

void makeFolders(const std::wstring& path) {
    for (size_t at = path.find(L'\\', 3); at != std::wstring::npos; at = path.find(L'\\', at + 1))
        CreateDirectoryW(path.substr(0, at).c_str(), nullptr);
}

bool attributes(const char* name, WIN32_FILE_ATTRIBUTE_DATA& found) {
    const std::wstring path = place(name);
    return !path.empty() && GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &found) &&
        !(found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY);
}

void list(const std::wstring& folder, const std::string& before, std::vector<Kept>& into) {
    WIN32_FIND_DATAW found;
    const HANDLE search = FindFirstFileW((folder + L"\\*").c_str(), &found);
    if (search == INVALID_HANDLE_VALUE) return;
    do {
        const std::string name = narrow(found.cFileName);
        if (name == "." || name == "..") continue;
        if (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) list(folder + L'\\' + found.cFileName, before + name + '/', into);
        // Half written when the game or the phone stopped.
        else if (!name.ends_with(".gamedeck-new")) into.push_back({before + name, i32(found.nFileSizeLow)});
    } while (FindNextFileW(search, &found));
    FindClose(search);
}

std::vector<Kept> all() {
    std::vector<Kept> files;
    if (!game.saves.empty()) list(wide(game.saves), "", files);
    return files;
}

u64 used() {
    u64 sum = 0;
    for (const Kept& file : all()) sum += u32(file.size);
    return sum;
}

bool write(const char* name, const void* data, size_t size) {
    const std::wstring path = place(name);
    if (path.empty() || size > LargestFile || (size && !data)) return false;
    WIN32_FILE_ATTRIBUTE_DATA before;
    const u64 now = attributes(name, before) ? before.nFileSizeLow : 0;
    if (used() - now + size > game.room) return false;
    makeFolders(path);
    // The old file stays whole until the new one is.
    const std::wstring fresh = path + L".gamedeck-new";
    const HANDLE file = CreateFileW(fresh.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD count = 0;
    const bool whole = WriteFile(file, data, DWORD(size), &count, nullptr) && count == size && FlushFileBuffers(file);
    CloseHandle(file);
    if (!whole || !MoveFileExW(fresh.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(fresh.c_str());
        return false;
    }
    written.insert(lower(name));
    return true;
}

int read(const char* name, void* into, u32 from, int size) {
    const std::wstring path = place(name);
    if (path.empty() || !into || size <= 0) return 0;
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) return 0;
    LARGE_INTEGER at;
    at.QuadPart = from;
    DWORD count = 0;
    SetFilePointerEx(file, at, nullptr, FILE_BEGIN);
    ReadFile(file, into, DWORD(size), &count, nullptr);
    CloseHandle(file);
    return int(count);
}

}  // namespace

bool RemoteStorage::FileWrite(const char* name, const void* data, int size) {
    Locked lock;
    return size >= 0 && write(name, data, size_t(size));
}
int RemoteStorage::GetFileSize(const char* name) {
    Locked lock;
    WIN32_FILE_ATTRIBUTE_DATA found;
    return attributes(name, found) ? int(found.nFileSizeLow) : 0;
}
int RemoteStorage::FileRead(const char* name, void* into, int size) {
    Locked lock;
    return read(name, into, 0, size);
}
bool RemoteStorage::FileDelete(const char* name) {
    Locked lock;
    const std::wstring path = place(name);
    if (path.empty() || !DeleteFileW(path.c_str())) return false;
    written.insert(lower(name));
    return true;
}
bool RemoteStorage::FileExists(const char* name) {
    Locked lock;
    WIN32_FILE_ATTRIBUTE_DATA found;
    return attributes(name, found);
}
bool RemoteStorage::FilePersisted(const char* name) {
    if (!FileExists(name)) return false;
    Locked lock;
    const std::string plain = lower(name);
    if (!account.cloud || written.contains(plain)) return false;
    for (const std::string& unsent : game.unsent)
        if (lower(unsent) == plain) return false;
    return true;
}
u64 RemoteStorage::GetFileTimestamp(const char* name) {
    Locked lock;
    WIN32_FILE_ATTRIBUTE_DATA found;
    if (!attributes(name, found)) return 0;
    // From tenths of a microsecond since 1601 to seconds since 1970.
    const u64 time = u64(found.ftLastWriteTime.dwHighDateTime) << 32 | found.ftLastWriteTime.dwLowDateTime;
    return time / 10000000 - 11644473600ull;
}
// Every one of them: a save goes to all of the player's machines.
int RemoteStorage::GetSyncPlatforms(const char* name) { return FileExists(name) ? -1 : 0; }

int RemoteStorage::GetFileCount() {
    Locked lock;
    listed = all();
    return int(listed.size());
}
const char* RemoteStorage::GetFileNameAndSize(int n, i32* size) {
    Locked lock;
    if (listed.empty()) listed = all();
    if (n < 0 || size_t(n) >= listed.size()) {
        if (size) *size = 0;
        return "";
    }
    if (size) *size = listed[size_t(n)].size;
    return keep(listed[size_t(n)].name);
}

bool RemoteStorage::GetQuotaInt64(u64* total, u64* left) {
    Locked lock;
    const u64 taken = used();
    if (total) *total = game.room;
    if (left) *left = game.room > taken ? game.room - taken : 0;
    return true;
}
bool RemoteStorage::GetQuota(i32* total, i32* left) {
    u64 wideTotal = 0, wideLeft = 0;
    GetQuotaInt64(&wideTotal, &wideLeft);
    if (total) *total = i32(std::min<u64>(wideTotal, INT32_MAX));
    if (left) *left = i32(std::min<u64>(wideLeft, INT32_MAX));
    return true;
}
bool RemoteStorage::IsCloudEnabledForAccount() {
    Locked lock;
    return account.cloud;
}
bool RemoteStorage::IsCloudEnabledForApp() {
    Locked lock;
    return game.room > 0;
}
// The player has not said so, and saves are to be kept.
void RemoteStorage::SetCloudEnabledForApp(u8) {}

u64 RemoteStorage::FileWriteStreamOpen(const char* name) {
    Locked lock;
    if (place(name).empty()) return ~0ull;
    streams[++lastStream] = {name, {}};
    return lastStream;
}
bool RemoteStorage::FileWriteStreamWriteChunk(u64 stream, const void* data, int size) {
    Locked lock;
    const auto found = streams.find(stream);
    if (found == streams.end() || size < 0 || !data || found->second.data.size() + size_t(size) > LargestFile) return false;
    const u8* from = static_cast<const u8*>(data);
    found->second.data.insert(found->second.data.end(), from, from + size);
    return true;
}
bool RemoteStorage::FileWriteStreamClose(u64 stream) {
    Locked lock;
    const auto found = streams.find(stream);
    if (found == streams.end()) return false;
    const Stream whole = std::move(found->second);
    streams.erase(found);
    return write(whole.name.c_str(), whole.data.data(), whole.data.size());
}
bool RemoteStorage::FileWriteStreamCancel(u64 stream) {
    Locked lock;
    return streams.erase(stream);
}

u64 RemoteStorage::FileWriteAsync(const char* name, const void* data, int size) {
    return finished(WriteDone, i32(FileWrite(name, data, size) ? Ok : Fail));
}
u64 RemoteStorage::FileReadAsync(const char* name, int from, int size) {
    struct {
        u64 call;
        i32 result;
        u32 from, count;
    } said{newCall(), FileNotFound, u32(from), 0};
    {
        Locked lock;
        WIN32_FILE_ATTRIBUTE_DATA found;
        if (size < 0 || size > LargestFile) return 0;
        if (attributes(name, found)) {
            std::vector<u8> data(std::min(size_t(size), size_t(found.nFileSizeLow)));
            said.count = u32(read(name, data.data(), u32(from), int(data.size())));
            said.result = Ok;
            data.resize(said.count);
            reads[said.call] = std::move(data);
        }
    }
    finish(said.call, ReadDone, false, &said, sizeof said);
    return said.call;
}
bool RemoteStorage::FileReadAsyncComplete(u64 call, void* into, int size) {
    Locked lock;
    const auto found = reads.find(call);
    if (found == reads.end()) return false;
    const bool fits = into && size >= 0 && size_t(size) >= found->second.size();
    if (fits) memcpy(into, found->second.data(), found->second.size());
    reads.erase(found);
    return fits;
}

// Every file is written as a whole already.
bool RemoteStorage::BeginFileWriteBatch() { return true; }
bool RemoteStorage::EndFileWriteBatch() { return true; }
