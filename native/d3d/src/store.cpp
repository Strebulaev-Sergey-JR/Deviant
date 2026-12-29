#include "store.h"

#include "astc.h"
#include "blocks.h"
#include "log.h"
#include "meter.h"
#include "renderer.h"
#include "squeeze.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace gd {
namespace {

constexpr char MARK[8] = {'g', 'd', 't', 'e', 'x', '0', '0', '2'};
constexpr uint32_t TAIL = 64;                    // texels along a side of what stays of one that is away
constexpr VkDeviceSize AT_ONCE = 2 << 20;        // loaded in one submission while the game waits
constexpr VkDeviceSize READ_AT_ONCE = 1 << 20;   // written down by the chip in one submission
constexpr VkDeviceSize LOADING_AT_ONCE = 8 << 20;  // on their way back from the disk on the other thread
constexpr ULONGLONG RETOLD = 3000;                // how often the report is written while nothing is submitted
// The store of the device that did something last: there is one report, and a device at rest must not have it.
std::atomic<const void*> lately = nullptr;
constexpr float BAD_BLOCK = 400;                 // mean squared error of one block, among those tried
constexpr float WORST_BLOCK = 900;               // and among all of them
constexpr uint32_t ROWS = 60;                    // rows that are whole blocks of 4, 5 and 6
constexpr VkDeviceSize MOVED_AT_ONCE = 1 << 20;
// Of what the game has handed over, until it is on the disk: as a rule, on a phone with little memory, and
// while that is short.
constexpr int64_t MOST_ASIDE = 48 << 20, LITTLE_ASIDE = 24 << 20, SHORT_ASIDE = 12 << 20;
constexpr VkDeviceSize BURST = 8 << 20;          // of new textures within a second: the game is loading
constexpr size_t SUMMED = 1 << 20;
constexpr ULONGLONG SHORT_FOR = 5000;            // for so long memory counts as short once there was none
constexpr ULONGLONG NEVER = ~0ull;
constexpr ULONGLONG AGAIN = 250;                 // until what could not be had is asked for again
constexpr ULONGLONG SURE_AFTER = 60000;          // by then the system has written a file down by itself

uint64_t setting(const char* name, uint64_t otherwise) {
    char value[24] = {};
    DWORD length = GetEnvironmentVariableA(name, value, sizeof value);
    return length && length < sizeof value ? strtoull(value, nullptr, 10) : otherwise;
}

// Whether the phone, not only the chip, is nearly out of memory: what it keeps compressed is nearly
// full, or little is free. Android does not refuse memory then, so nothing else would tell.
bool phoneShort() {
    HANDLE file = CreateFileA("Z:\\proc\\meminfo", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    char text[2048] = {};
    DWORD length = 0;
    const bool read = ReadFile(file, text, sizeof text - 1, &length, nullptr);
    CloseHandle(file);
    if (!read) return false;
    auto of = [&](const char* name) -> uint64_t {
        const char* at = strstr(text, name);
        return at ? strtoull(at + strlen(name), nullptr, 10) : 0;
    };
    const uint64_t total = of("MemTotal:"), available = of("MemAvailable:"), swap = of("SwapTotal:");
    return (available && available < total / 6) || (swap && of("SwapFree:") < swap / 3);
}

// ---- The smaller kind ----

VkFormat smallFormat(uint32_t block, bool light) {
    VkFormat plain = block == 4 ? VK_FORMAT_ASTC_4x4_UNORM_BLOCK : block == 5 ? VK_FORMAT_ASTC_5x5_UNORM_BLOCK : VK_FORMAT_ASTC_6x6_UNORM_BLOCK;
    return VkFormat(plain + (light ? 1 : 0));
}

// ---- How contents lie on the disk and in plain memory: no gaps but to 16 bytes between mips ----

struct Place {
    VkDeviceSize offset;
    uint32_t row, rows;  // bytes in a row, and rows
};

VkDeviceSize lay(const Image& i, uint32_t block, uint32_t bytes, std::vector<Place>& out) {
    VkDeviceSize total = 0;
    out.clear();
    for (uint32_t layer = 0; layer < i.desc.layers; layer++)
        for (uint32_t mip = i.dropped; mip < i.desc.mips; mip++) {
            VkExtent3D e = i.extent(mip);
            Place p = {total, (e.width + block - 1) / block * bytes, (e.height + block - 1) / block};
            out.push_back(p);
            total = alignUp<VkDeviceSize>(total + VkDeviceSize(p.row) * p.rows, 16);
        }
    return total;
}
VkDeviceSize layWhole(const Image& i, std::vector<Place>& out) { return lay(i, i.format.block, i.format.bytes, out); }

// The smaller kind, with the one of half the size behind it.
VkDeviceSize laySmall(const Image& i, uint32_t block, std::vector<Place>& out) {
    VkDeviceSize total = lay(i, block, 16, out);
    if (!i.halves()) return total;
    const VkExtent3D e = i.extent(1);
    out.push_back({total, (e.width + block - 1) / block * 16, (e.height + block - 1) / block});
    return total + VkDeviceSize(out.back().row) * out.back().rows;
}

std::vector<VkBufferImageCopy> copiesOf(const Image& i, const std::vector<Place>& places, VkDeviceSize start) {
    std::vector<VkBufferImageCopy> copies;
    const uint32_t mips = i.desc.mips - i.dropped;
    for (uint32_t k = 0; k < places.size(); k++) {
        const bool half = k == mips * i.desc.layers;
        VkBufferImageCopy c = {};
        c.bufferOffset = start + places[k].offset;
        c.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, half ? 1 : k % mips, half ? 0 : k / mips, 1};
        c.imageExtent = i.extent(i.dropped + c.imageSubresource.mipLevel);
        copies.push_back(c);
    }
    return copies;
}


VkImageMemoryBarrier2 fresh(VkImage image) {
    VkImageMemoryBarrier2 b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    // The image is new: there is nothing in it that would have to be waited for.
    b.dstStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
    b.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image;
    b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS};
    return b;
}
void wait(Gpu& gpu, VkCommandBuffer c, const VkImageMemoryBarrier2* image, const VkMemoryBarrier2* memory) {
    VkDependencyInfo d = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    d.imageMemoryBarrierCount = image ? 1 : 0;
    d.pImageMemoryBarriers = image;
    d.memoryBarrierCount = memory ? 1 : 0;
    d.pMemoryBarriers = memory;
    gpu.vk.CmdPipelineBarrier2(c, &d);
}

void readable(Gpu& gpu, const Memory& memory) {
    if (memory.coherent) return;
    VkMappedMemoryRange range = {VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE, nullptr, memory.memory, memory.offset, memory.size};
    gpu.vk.InvalidateMappedMemoryRanges(gpu.device, 1, &range);
}

// What the tests let run short for a while: 1 is memory, 2 is room on the disk.
bool shortOf(uint64_t what) { return setting("GAMEDECK_TEST_SHORT", 0) & what; }

// ---- Files ----

struct File {
    HANDLE handle = INVALID_HANDLE_VALUE;
    File(const std::string& path, bool write, DWORD how)
        : handle(CreateFileA(path.c_str(), write ? GENERIC_READ | GENERIC_WRITE : GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, how,
                             FILE_ATTRIBUTE_NORMAL, nullptr)) {}
    ~File() {
        if (*this) CloseHandle(handle);
    }
    File(const File&) = delete;
    explicit operator bool() const { return handle != INVALID_HANDLE_VALUE; }
    bool read(uint64_t at, void* to, uint64_t size) { return move(at, to, size, false); }
    bool write(uint64_t at, const void* from, uint64_t size) { return move(at, const_cast<void*>(from), size, true); }

private:
    bool move(uint64_t at, void* data, uint64_t size, bool out) {
        LARGE_INTEGER to;
        to.QuadPart = LONGLONG(at);
        if (!SetFilePointerEx(handle, to, nullptr, FILE_BEGIN)) return false;
        auto bytes = static_cast<uint8_t*>(data);
        while (size) {
            DWORD part = DWORD(std::min<uint64_t>(size, 8 << 20)), done = 0;
            if (!(out ? WriteFile(handle, bytes, part, &done, nullptr) : ReadFile(handle, bytes, part, &done, nullptr)) || !done) return false;
            bytes += done;
            size -= done;
        }
        return true;
    }
};

}  // namespace

void Digest::add(const void* data, size_t size) {
    auto p = static_cast<const uint8_t*>(data);
    uint64_t x = a ^ size, y = b + size;
    for (; size >= 16; p += 16, size -= 16) {
        uint64_t v, w;
        memcpy(&v, p, 8);
        memcpy(&w, p + 8, 8);
        x = (x ^ v) * 0x9E3779B185EBCA87ull;
        x ^= x >> 29;
        y = (y ^ w) * 0xC2B2AE3D27D4EB4Full;
        y ^= y >> 31;
    }
    uint64_t rest[2] = {};
    memcpy(rest, p, size);
    x = (x ^ rest[0]) * 0x9E3779B185EBCA87ull;
    y = (y ^ rest[1]) * 0xC2B2AE3D27D4EB4Full;
    a = x ^ (x >> 32) ^ (y << 7 | y >> 57);
    b = y ^ (y >> 29) ^ (x << 17 | x >> 47);
}

namespace {

Digest sumOf(const void* data, size_t size) {
    Digest sum;
    for (size_t at = 0; at < size; at += SUMMED) sum.add(static_cast<const uint8_t*>(data) + at, std::min(SUMMED, size - at));
    return sum;
}

// The name begins with what is known as soon as the game has handed over the first of it.
Digest nameOf(const Image& i, const Digest& first, const std::vector<Digest>& all) {
    Digest a, b;
    const uint32_t what[] = {uint32_t(i.format.vk), i.extent(i.dropped).width, i.extent(i.dropped).height, i.desc.mips - i.dropped, i.desc.layers};
    a.add(what, sizeof what);
    a.add(&first, sizeof first);
    for (auto& d : all) b.add(&d, sizeof d);
    return {a.a ^ a.b, b.a ^ a.a};
}

struct Payload {
    uint64_t length;  // in the file: as many as they are, or fewer when they were made shorter
    Digest sum;
};

}  // namespace

// In front of the contents. The smaller ones follow behind them.
struct Store::Head {
    char mark[8];
    uint32_t format, width, height, mips, layers;
    uint32_t block;  // of the smaller kind: 0 when it was not made yet, 255 when it is not worth it
    uint64_t whole, shrunk;
    Payload is[2];
    uint64_t sum;

    uint64_t summed() const { return sumOf(this, offsetof(Head, sum)).a; }
    bool good() const { return !memcmp(mark, MARK, sizeof MARK) && sum == summed(); }
};

struct Store::Job {
    enum Phase { Read, Ready, Done } phase = Read;
    std::atomic<bool> working = false;
    Ref<Image> image;
    uint32_t version = 0;
    uint64_t submission = 0;
    uint32_t id = 0;
    bool loads = false, target = false, plainOnly = false;
    bool failed = false;
    bool later = false;  // the rest of it is for another time

    // Contents: as the chip writes them down, a piece at a time,
    VkBuffer buffer = VK_NULL_HANDLE;
    Memory memory;
    std::vector<VkBufferImageCopy> pieces;
    size_t next = 0;
    // or as the game has handed them over.
    std::vector<std::shared_ptr<const Handed>> parts;
    std::vector<uint8_t> all;
    const uint8_t* data = nullptr;
    std::vector<Place> places;
    VkDeviceSize size = 0;

    Digest digest;
    bool named = false, onDisk = false, busy = false;

    // The smaller kind, made by several threads.
    uint32_t block = 0;
    std::vector<Place> smallPlaces;
    std::vector<uint8_t> shrunk;
    std::atomic<uint32_t> left = 0;
    Mutex worstLock;
    float worst = 0;

    std::shared_ptr<std::vector<uint8_t>> bytes;
    bool squeezed = false;
    Fresh fresh;
    VkDeviceSize weight = 0;  // counted in what is being loaded
};

// ================ Beginning and end ================

std::unique_ptr<Store> Store::open(Gpu& gpu) {
    char folder[MAX_PATH] = "";
    DWORD length = GetEnvironmentVariableA("GAMEDECK_TEXTURE_STORE", folder, sizeof folder);
    if (!length || length >= sizeof folder) return nullptr;
    CreateDirectoryA(folder, nullptr);
    return std::unique_ptr<Store>(new Store(gpu, folder));
}

Store::Store(Gpu& gpu, std::string folder) : gpu_(gpu), folder_(std::move(folder)) {
    most_ = setting("GAMEDECK_TEXTURE_STORE_MOST", 1024) << 20;
    least_ = setting("GAMEDECK_TEXTURE_LEAST", 64) << 10;
    settle_ = setting("GAMEDECK_TEXTURE_SETTLE", 3000);
    idle_ = setting("GAMEDECK_TEXTURE_IDLE", 45000);
    encodes_ = setting("GAMEDECK_TEXTURE_SMALL", 0) == 1 && gpu.caps.features.textureCompressionASTC_LDR;
    SYSTEM_INFO system;
    GetSystemInfo(&system);
    const int makers = int(std::clamp<DWORD>(system.dwNumberOfProcessors / 2, 1, 3));
    for (int i = 0; i <= makers; i++) {
        HANDLE thread = CreateThread(nullptr, 0, i ? worker : loader, this, 0, nullptr);
        if (!thread) continue;
        if (i) SetThreadPriority(thread, THREAD_PRIORITY_LOWEST);
        threads_.push_back(thread);
    }
    run(true, [this] { clean(); });
    log("textures are kept on the disk%s", encodes_ ? ", in a smaller format too" : "");
}

Store::~Store() {
    {
        Guard guard(workLock_);
        ending_ = true;
    }
    WakeAllConditionVariable(&more_);
    for (HANDLE thread : threads_) {
        WaitForSingleObject(thread, INFINITE);
        CloseHandle(thread);
    }
    for (auto& job : jobs_) {
        discard(job->fresh);
        if (job->buffer) gpu_.vk.DestroyBuffer(gpu_.device, job->buffer, nullptr);
        gpu_.release(job->memory);
    }
    jobs_.clear();
    std::string said = state();
    File file(folder_ + "\\state", true, CREATE_ALWAYS);
    if (file) file.write(0, said.data(), said.size());
}

DWORD WINAPI Store::worker(void* store) {
    static_cast<Store*>(store)->work(false);
    return 0;
}
DWORD WINAPI Store::loader(void* store) {
    static_cast<Store*>(store)->work(true);
    return 0;
}

void Store::run(bool urgent, std::function<void()> work, bool first) {
    {
        Guard guard(workLock_);
        if (first) work_[urgent].push_front(std::move(work));
        else work_[urgent].push_back(std::move(work));
    }
    WakeAllConditionVariable(&more_);
}

void Store::work(bool urgent) {
    while (true) {
        std::function<void()> next;
        {
            Guard guard(workLock_);
            while (!ending_ && work_[urgent].empty())
                if (!SleepConditionVariableSRW(&more_, workLock_.native(), urgent ? DWORD(RETOLD) : INFINITE, 0)) break;
            if (ending_) return;
            if (!work_[urgent].empty()) {
                next = std::move(work_[urgent].front());
                work_[urgent].pop_front();
            }
        }
        if (next) next();
        if (urgent) retell();
    }
}

// A game that loads may submit nothing for a long while, and that is when the figures matter. Only on the
// thread that writes the report anyway.
void Store::retell() {
    const ULONGLONG now = GetTickCount64();
    if (lately != this || now - reportedAt_ < 2 * RETOLD) return;
    reportedAt_ = now;
    const std::string said = state();
    File file(folder_ + "\\state", true, CREATE_ALWAYS);
    if (file) file.write(0, said.data(), said.size());
}

// Only one that is [sure] to be on the disk in full, whatever happens to the phone, has the name for good.
std::string Store::pathOf(const Digest& d, bool sure) const {
    char name[48];
    snprintf(name, sizeof name, "\\%016llx%016llx.%s", static_cast<unsigned long long>(d.a), static_cast<unsigned long long>(d.b), sure ? "gdt" : "new");
    return folder_ + name;
}

bool Store::knows(const Digest& d) {
    Guard guard(lock_);
    auto [from, to] = known_.equal_range(d.a);
    return std::any_of(from, to, [&](auto& k) { return k.second == d.b; });
}

// Finds out what there is.
void Store::clean() {
    std::vector<Found> all;
    std::vector<Digest> unsure;
    WIN32_FIND_DATAA found;
    HANDLE search = FindFirstFileA((folder_ + "\\*").c_str(), &found);
    if (search == INVALID_HANDLE_VALUE) return;
    uint64_t total = 0;
    do {
        std::string name = found.cFileName;
        if (name.size() < 5 || name == "state") continue;
        const std::string kind = name.substr(name.size() - 4);
        if (kind != ".gdt" && kind != ".new" && kind != ".tex") continue;
        // Of an earlier version, or cut short.
        if (name.size() != 36 || kind == ".tex") {
            DeleteFileA((folder_ + "\\" + name).c_str());
            continue;
        }
        const Digest is = {strtoull(name.substr(0, 16).c_str(), nullptr, 16), strtoull(name.substr(16, 16).c_str(), nullptr, 16)};
        if (kind == ".new") {
            unsure.push_back(is);
            continue;
        }
        const uint64_t size = uint64_t(found.nFileSizeHigh) << 32 | found.nFileSizeLow;
        all.push_back({is, size, uint64_t(found.ftLastWriteTime.dwHighDateTime) << 32 | found.ftLastWriteTime.dwLowDateTime});
        total += size;
    } while (FindNextFileA(search, &found));
    FindClose(search);
    std::sort(all.begin(), all.end(), [](auto& a, auto& b) { return a.used < b.used; });
    {
        Guard guard(lock_);
        onDisk_ += total;
        for (auto& f : all) known_.emplace(f.name.a, f.name.b);
        old_.assign(all.begin(), all.end());
    }
    makeRoom(0);
    for (auto& d : unsure) run(false, [this, d] { confirm(d, true); });
}

// Gives a file its name for good. One from a run that ended early is [look]ed through first.
void Store::confirm(const Digest& d, bool look) {
    const std::string path = pathOf(d, false);
    uint64_t size = 0;
    bool good;
    if (look) {
        // The game may have loaded the same by now, and it is written anew.
        Guard guard(lock_);
        if (!used_.insert(~d.b).second) return;
    }
    {
        File file(path, true, OPEN_EXISTING);
        good = bool(file);
        if (good && look) {
            Head head;
            good = file.read(0, &head, sizeof head) && head.good();
            uint64_t at = sizeof head;
            for (int k = 0; k < (good && head.block >= 4 && head.block <= 6 ? 2 : 1) && good; k++) {
                std::vector<uint8_t> bytes(head.is[k].length);
                good = file.read(at, bytes.data(), bytes.size()) && sumOf(bytes.data(), bytes.size()) == head.is[k].sum;
                at += bytes.size();
            }
            size = at;
        }
        // By now there is hardly anything left to be written.
        good = good && FlushFileBuffers(file.handle);
    }
    good = good && MoveFileExA(path.c_str(), pathOf(d).c_str(), MOVEFILE_REPLACE_EXISTING);
    if (!look) return;
    if (!good) DeleteFileA(path.c_str());
    const bool there = knows(d);
    Guard guard(lock_);
    used_.erase(~d.b);
    if (!good || there) return;
    onDisk_ += size;
    known_.emplace(d.a, d.b);
    old_.push_back({d, size, 0});
}

// A file that is not what it was.
void Store::forget(const Digest& d) {
    for (bool sure : {true, false}) DeleteFileA(pathOf(d, sure).c_str());
    Guard guard(lock_);
    auto [from, to] = known_.equal_range(d.a);
    from = std::find_if(from, to, [&](auto& k) { return k.second == d.b; });
    if (from != to) known_.erase(from);
}

// Lets go of what was not used for longest, but of nothing that this run may still want.
bool Store::makeRoom(uint64_t bytes) {
    Guard guard(lock_);
    while (onDisk_ + bytes > most_ && !old_.empty()) {
        const Found f = old_.front();
        old_.pop_front();
        if (used_.contains(f.name.b) || !DeleteFileA(pathOf(f.name).c_str())) continue;
        onDisk_ -= std::min(onDisk_, f.size);
        auto [from, to] = known_.equal_range(f.name.a);
        from = std::find_if(from, to, [&](auto& k) { return k.second == f.name.b; });
        if (from != to) known_.erase(from);
    }
    return onDisk_ + bytes <= most_;
}

// ================ Images ================

bool Store::shrinks(const Image& i) const { return encodes_ && smallerKind(i.format.vk) && !i.keep->plainOnly && i.desc.width >= 16 && i.desc.height >= 16; }

static bool suits(const Image& i) {
    auto& d = i.desc;
    return d.dimension == D3D11_RESOURCE_DIMENSION_TEXTURE2D && !i.plain && !i.shared && !i.dxgiOwner && !i.borrowed && !i.depth && !i.format.planar && d.samples == 1 &&
           i.format.bytes % 3 && (i.format.block == 1 || i.gpu.caps.readsBlocks) && !(d.bind & ~UINT(D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET)) &&
           !(d.misc & ~UINT(D3D11_RESOURCE_MISC_TEXTURECUBE | D3D11_RESOURCE_MISC_GENERATE_MIPS | D3D11_RESOURCE_MISC_RESOURCE_CLAMP));
}

static VkDeviceSize sizeOf(const Image& i) {
    std::vector<Place> places;
    return layWhole(i, places);
}

void Store::add(Image& i) {
    if (!i.keep) {
        if (!suits(i) || i.memory.size < least_) return;
        i.keep = std::make_unique<Keep>();
        i.keep->target = i.desc.bind & D3D11_BIND_RENDER_TARGET;
        i.keep->size = i.memory.size;
    }
    i.keep->version = i.keep->partsOf = i.version;
    i.keep->changedAt = i.keep->usedAt = GetTickCount64();
    Guard guard(lock_);
    images_.push_back(&i);
    const ULONGLONG now = i.keep->changedAt;
    if (now - windowAt_ >= 1000) windowAt_ = now, arrived_ = 0;
    if ((arrived_ += i.keep->size) >= BURST) busyAt_ = now;
}

int64_t Store::mostAside() const {
    if (gpu_.tight) return SHORT_ASIDE;
    return Gpu::stagingCap() <= VkDeviceSize(32) << 20 ? LITTLE_ASIDE : MOST_ASIDE;
}

// Making the smaller kind takes several cores for long, which a game that loads needs itself.
bool Store::calm(ULONGLONG now) const { return now >= busyAt_ + settle_; }

void Store::remove(Image& i) {
    Guard guard(lock_);
    auto at = std::find(images_.begin(), images_.end(), &i);
    if (at == images_.end()) return;
    *at = images_.back();
    images_.pop_back();
}

std::shared_ptr<const Handed> Store::take(Image& i, uint32_t mip, uint32_t layer, const void* data, uint32_t rowPitch) {
    if (!i.keep || i.keep->target || mip < i.dropped) return nullptr;
    auto& keep = *i.keep;
    // What is written again and again is no longer the same when the disk has it.
    if (keep.times.fetch_add(1) >= i.subresources() * 2) return nullptr;
    const VkExtent3D e = i.extent(mip);
    const uint32_t row = (e.width + i.format.block - 1) / i.format.block * i.format.bytes, rows = (e.height + i.format.block - 1) / i.format.block;
    auto part = std::make_shared<Handed>();
    auto from = static_cast<const uint8_t*>(data);
    for (uint32_t y = 0; y < rows; y++) part->digest.add(from + size_t(y) * rowPitch, row);
    if (mip == i.dropped && !layer) {
        const Digest name = nameOf(i, part->digest, {});
        Guard guard(lock_);
        keep.known = known_.contains(name.a);
    }
    const size_t size = size_t(row) * rows;
    if (keep.known || *aside_ + int64_t(size) > mostAside()) return part;
    auto aside = std::make_shared<Aside>(size, aside_);
    for (uint32_t y = 0; y < rows; y++) memcpy(aside->bytes.data() + size_t(y) * row, from + size_t(y) * rowPitch, row);
    part->aside = std::move(aside);
    return part;
}

void Store::handed(Image& i, uint32_t mip, uint32_t layer, std::shared_ptr<const Handed> part, uint32_t before) {
    auto& keep = *i.keep;
    const uint32_t mips = i.desc.mips - i.dropped;
    if (keep.partsOf != before) keep.parts.clear();
    keep.parts.resize(size_t(mips) * i.desc.layers);
    keep.parts[layer * mips + mip - i.dropped] = std::move(part);
    keep.partsOf = i.version;
}

namespace {

// The name of what the game has handed over, if that is all of it.
bool named(const Image& i, const std::vector<std::shared_ptr<const Handed>>& parts, Digest& out) {
    if (parts.empty()) return false;
    std::vector<Digest> all;
    for (auto& p : parts) {
        if (!p) return false;
        all.push_back(p->digest);
    }
    out = nameOf(i, all[0], all);
    return true;
}

}  // namespace

bool Store::recognize(Image& i, const D3D11_SUBRESOURCE_DATA* data) {
    if (!suits(i) || (i.desc.bind & D3D11_BIND_RENDER_TARGET) || sizeOf(i) < least_) return false;
    i.keep = std::make_unique<Keep>();
    auto& keep = *i.keep;
    keep.size = sizeOf(i);
    for (uint32_t layer = 0; layer < i.desc.layers; layer++)
        for (uint32_t mip = i.dropped; mip < i.desc.mips; mip++) {
            auto& from = data[layer * i.desc.mips + mip];
            if (!from.pSysMem) {
                keep.parts.clear();
                return false;
            }
            keep.parts.push_back(take(i, mip, layer, from.pSysMem, from.SysMemPitch));
        }
    if (!named(i, keep.parts, keep.digest) || !knows(keep.digest)) return false;
    const Room room(gpu_, keep.size);
    Fresh made;
    if (Outcome how = load(i, keep.digest, false, made, true); how != Outcome::Good) {
        discard(made);
        if (how == Outcome::Gone) forget(keep.digest);
        return false;
    }
    keep.onDisk = true;
    keep.parts.clear();
    put(i, made, made.block ? Keep::Small : Keep::Whole);
    return true;
}

// An image and what is to be copied into it, with nothing written there yet.
bool Store::ready(const Image& i, VkDeviceSize size, uint32_t block, Fresh& out, bool own) {
    if (shortOf(1)) return false;
    std::vector<Place> places;
    if (block) laySmall(i, block, places);
    else layWhole(i, places);
    out.block = block;
    out.staging = gpu_.stage(size, 16, own);
    if (!out.staging.buffer || FAILED(i.make(block ? smallFormat(block, isLight(i.format.vk)) : i.format.vk, 0, out.handle, out.memory))) return false;
    out.copies = copiesOf(i, places, out.staging.offset);
    return true;
}

namespace {

// Contents of a file, written in order into memory that may be slow to read.
bool fetch(File& file, uint64_t at, const Payload& is, uint8_t* to, uint64_t size) {
    if (is.length > size) return false;
    std::vector<uint8_t> bytes(is.length < size ? size_t(is.length) : std::min<size_t>(SUMMED, size_t(size)));
    if (is.length < size) return file.read(at, bytes.data(), is.length) && sumOf(bytes.data(), bytes.size()) == is.sum && spread(bytes.data(), bytes.size(), 0, to, size_t(size));
    Digest sum;
    for (uint64_t done = 0; done < size; done += bytes.size()) {
        const size_t part = size_t(std::min<uint64_t>(bytes.size(), size - done));
        if (!file.read(at + done, bytes.data(), part)) return false;
        sum.add(bytes.data(), part);
        memcpy(to + done, bytes.data(), part);
    }
    return sum == is.sum;
}

}  // namespace

// Reads an image from the disk into one that nothing refers to yet. Any thread.
Store::Outcome Store::load(const Image& i, const Digest& digest, bool whole, Fresh& out, bool own) {
    Head head;
    std::vector<Place> places;
    const VkDeviceSize size = layWhole(i, places);
    // It may be given its name for good just now.
    for (int turn = 0; turn < 4; turn++) {
        File file(pathOf(digest, turn % 2 == 0), false, OPEN_EXISTING);
        if (!file) continue;
        if (!file.read(0, &head, sizeof head) || !head.good() || head.whole != size || head.format != uint32_t(i.format.vk)) return Outcome::Gone;
        bool first;
        {
            Guard guard(lock_);
            first = used_.insert(digest.b).second;
        }
        if (first) {
            FILETIME now;
            GetSystemTimeAsFileTime(&now);
            File touched(pathOf(digest), true, OPEN_EXISTING);
            if (touched) SetFileTime(touched.handle, nullptr, nullptr, &now);
        }
        if (!whole && head.block >= 4 && head.block <= 6 && shrinks(i) && head.shrunk == laySmall(i, head.block, places)) {
            if (!ready(i, head.shrunk, head.block, out, own)) return Outcome::NoRoom;
            if (fetch(file, sizeof head + head.is[0].length, head.is[1], out.staging.mapped, head.shrunk)) return Outcome::Good;
            discard(out);
        }
        if (!ready(i, size, 0, out, own)) return Outcome::NoRoom;
        return fetch(file, sizeof head, head.is[0], out.staging.mapped, size) ? Outcome::Good : Outcome::Gone;
    }
    return Outcome::Unread;
}

// Without [bytes] it is black.
Store::Outcome Store::fill(const Image& i, const std::vector<uint8_t>* bytes, bool squeezed, Fresh& out) {
    const VkDeviceSize size = sizeOf(i);
    if (!ready(i, size, 0, out)) return Outcome::NoRoom;
    if (!bytes) memset(out.staging.mapped, 0, size_t(size));
    else if (squeezed) spread(bytes->data(), bytes->size(), 0, out.staging.mapped, size_t(size));
    else memcpy(out.staging.mapped, bytes->data(), bytes->size());
    return Outcome::Good;
}

void Store::discard(Fresh& f) {
    if (f.handle) gpu_.vk.DestroyImage(gpu_.device, f.handle, nullptr);
    gpu_.release(f.memory);
    // Nothing that is discarded was copied from.
    f.staging.unused();
    f = {};
}

// From now on the image is this one.
void Store::put(Image& i, Fresh& f, Keep::State state) {
    gpu_.early([&](VkCommandBuffer c) {
        VkImageMemoryBarrier2 b = fresh(f.handle);
        wait(gpu_, c, &b, nullptr);
        gpu_.vk.CmdCopyBufferToImage(c, f.staging.buffer, f.handle, VK_IMAGE_LAYOUT_GENERAL, uint32_t(f.copies.size()), f.copies.data());
        i.earlyUse = gpu_.recording;
        // Let go of while the early commands are held, as a block of a resource being made has to be.
        f.staging = Staging();
    });
    i.become(f.handle, f.memory, f.block ? smallFormat(f.block, false) : VK_FORMAT_UNDEFINED, 0);
    auto& keep = *i.keep;
    if (keep.state == Keep::Away) back_++;
    keep.retryAt = keep.partSince = 0;
    keep.failed = false;
    keep.state = state;
    keep.bytes = nullptr;
    keep.parts.clear();
    if (f.block) keep.block = uint8_t(f.block);
    f = {};
}

// Gives up the memory but for the smallest mips, of which the image can be drawn until it is back.
void Store::leave(Renderer& r, Image& i) {
    auto& keep = *i.keep;
    uint32_t mips = i.desc.mips - i.dropped, gone = 0;
    while (gone < mips && std::max(i.extent(i.dropped + gone).width, i.extent(i.dropped + gone).height) > TAIL) gone++;
    VkImage handle = VK_NULL_HANDLE;
    Memory memory;
    VkFormat now = i.instead ? smallFormat(keep.block, isLight(i.format.vk)) : i.format.vk;
    if (gone < mips && !keep.target && SUCCEEDED(i.make(now, gone, handle, memory))) {
        VkCommandBuffer c = r.prepare({&i}, {});
        VkImageMemoryBarrier2 b = fresh(handle);
        wait(gpu_, c, &b, nullptr);
        std::vector<VkImageCopy> copies;
        for (uint32_t m = gone; m < mips; m++) {
            VkImageCopy copy = {};
            copy.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, m, 0, i.desc.layers};
            copy.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, m - gone, 0, i.desc.layers};
            copy.extent = i.extent(i.dropped + m);
            copies.push_back(copy);
        }
        gpu_.vk.CmdCopyImage(c, i.handle, VK_IMAGE_LAYOUT_GENERAL, handle, VK_IMAGE_LAYOUT_GENERAL, uint32_t(copies.size()), copies.data());
        // Whoever looks at it next waits for this.
        i.writtenIn = r.stretch_;
    } else {
        gone = 0;
    }
    i.become(handle, memory, i.instead, gone);
    keep.state = Keep::Away;
    left_++;
}

bool Store::bring(Image& i, Want want) {
    auto& keep = *i.keep;
    if (keep.state == Keep::Whole) {
        // A view of it was asked for that the smaller kind has not got, and it has become whole since.
        i.absent = i.altered = false;
        return i.renew();
    }
    bool whole = want == Want::Exact || keep.plainOnly;
    if (!whole && !i.absent) return false;
    ULONGLONG now = GetTickCount64();
    if (want != Want::Exact && now < keep.retryAt) return false;
    // What has failed once is tried here, where more can be done about it than on a thread that nobody waits for.
    if (want == Want::Something && i.handle && !keep.plainOnly && !keep.failed && (keep.job || loaded_ >= AT_ONCE)) {
        if (!keep.job) startLoad(i);
        return false;
    }

    Fresh made;
    bool lost = false, unread = false;
    auto attempt = [&] {
        Outcome how = !keep.target ? load(i, keep.digest, whole, made) : keep.bytes ? fill(i, keep.bytes.get(), keep.squeezed, made) : Outcome::Gone;
        // Whoever writes to it cannot come back later, and for the others a bad piece may have been read badly.
        for (int turn = 0; !keep.target && (how == Outcome::Gone ? turn < 1 : how == Outcome::Unread && want == Want::Exact && turn < 5); turn++) {
            discard(made);
            if (how == Outcome::Unread) Sleep(5);
            how = load(i, keep.digest, whole, made);
        }
        // A file that cannot be opened now may be there in a moment: too many are open, or another program looks at it.
        unread = how == Outcome::Unread && want != Want::Exact;
        if (how == Outcome::Gone || (how == Outcome::Unread && !unread)) {
            discard(made);
            GD_LOG_SOME("a texture of %ux%u could not be brought back", i.desc.width, i.desc.height);
            if (!keep.target && how == Outcome::Gone) forget(keep.digest);
            // What is left of it is blurred, but better than nothing. The game may yet write it anew.
            if (want != Want::Exact && i.handle && !keep.plainOnly) {
                keep.retryAt = NEVER;
                lost = true;
                return false;
            }
            // It is black rather than nothing at all.
            how = fill(i, nullptr, false, made);
            if (how == Outcome::Good) keep.onDisk = false;
        }
        if (how != Outcome::Good) discard(made);
        return how == Outcome::Good;
    };
    bool good = attempt();
    if (!good && !lost && !unread) {
        // What was let go of may still wait for the chip to be done with it.
        gpu_.wait(gpu_.recording - 1);
        gpu_.collect();
        good = attempt();
    }
    if (lost) return false;
    if (!good) {
        if (unread) GD_LOG_SOME("a texture of %ux%u cannot be read just now", i.desc.width, i.desc.height);
        else GD_LOG_SOME("no memory to bring back a texture of %ux%u", i.desc.width, i.desc.height);
        keep.retryAt = now + AGAIN;
        if (!unread) shortAt_ = now;
        return false;
    }
    keep.usedAt = now;
    loaded_ += keep.size;
    if (want != Want::Exact) hurried_++;
    put(i, made, made.block ? Keep::Small : Keep::Whole);
    // What was begun for it is of no use now.
    keep.job = 0;
    return true;
}

void Store::inPart(Image& i) {
    auto& keep = *i.keep;
    const ULONGLONG now = GetTickCount64();
    if (!keep.partSince || now - keep.partAt > 1000) keep.partSince = now;
    keep.partAt = now;
    if (const uint32_t period = meter::period; keep.partIn != period) {
        keep.partIn = period;
        meter::count(meter::Partly);
    }
    if (const uint32_t time = uint32_t(now - keep.partSince); time > meter::partly) meter::partly = time;
}

// ================ What is to be done ================

void Store::step(Renderer& r) {
    lately = this;
    loaded_ = 0;
    if (gpu_.lost) return;
    std::erase_if(jobs_, [&](auto& job) { return !job->working.load(std::memory_order_acquire) && advance(r, *job); });
    ULONGLONG now = GetTickCount64();
    {
        Guard guard(unsureLock_);
        for (; !unsure_.empty() && now - unsure_.front().first >= SURE_AFTER; unsure_.pop_front())
            run(false, [this, d = unsure_.front().second] { confirm(d, false); });
    }
    // The sooner what was handed over is on the disk, the sooner there is room for more.
    if (now - lookedAt_ < std::min<ULONGLONG>(*aside_ > mostAside() / 4 ? 50 : 250, settle_ / 4 + 1)) return;
    lookedAt_ = now;
    look(r, now);
    tidy(r);
    if (now - reportedAt_ >= 3000) report(now);
}

void Store::look(Renderer& r, ULONGLONG now) {
    // Coming back too often means that too much is sent away.
    if (hurried_ > 4) patience_ = std::min(8u, patience_ * 2);
    else if (!hurried_ && patience_ > 1 && now - hurriedAt_ >= 30000) patience_ /= 2, hurriedAt_ = now;
    if (hurried_) hurriedAt_ = now;
    hurried_ = 0;
    if (now - phoneAt_ >= 1000) phoneAt_ = now, gpu_.tight = phoneShort();

    std::vector<Ref<Image>> save, leave;
    const bool encoding = calm(now);
    VkDeviceSize whole = 0, have = 0;
    uint32_t counts[3] = {}, room = jobs_.size() < 16 ? uint32_t(16 - jobs_.size()) : 0;
    {
        Guard guard(lock_);
        // The aim is a quarter of what all would take.
        bool above = gpu_.taken > (gpu_.taken + saved_) / 4;
        ULONGLONG idle = (above ? idle_ / 4 : idle_) * patience_;
        // One that is needed goes before all that are not.
        if (shortAt_ && now - shortAt_ < SHORT_FOR) idle = std::min<ULONGLONG>(idle, 1000);
        // Where the phone is short, what has not been looked at for some pictures goes as well.
        else if (gpu_.tight) idle = std::min<ULONGLONG>(idle, 5000);
        for (Image* i : images_) {
            Keep& k = *i->keep;
            whole += k.size;
            have += i->memory.size;
            counts[k.state]++;
            if (k.version != i->version) {
                k.version = i->version;
                k.changedAt = now;
                k.changes++;
                k.onDisk = false;
                k.block = 0;
            }
            if (k.wanted || k.seenUse != i->lastUse) {
                k.wanted = false;
                k.seenUse = i->lastUse;
                k.usedAt = now;
            }
            if (k.job || k.state == Keep::Away || !room || !i->inFull) continue;
            auto take = [&](std::vector<Ref<Image>>& to) {
                if (!i->tryHold()) return;
                to.push_back(Ref<Image>(i));
                i->drop();
                room--;
            };
            bool quiet = now - k.changedAt >= settle_ << std::min(k.changes, 6u);
            if (k.target) {
                if (now - k.usedAt >= idle_ * patience_ && quiet && k.size >= 4 * least_) take(save);
            } else if (!k.onDisk || (!k.block && encoding && shrinks(*i))) {
                // Nothing speaks against beginning at once with what is at hand. What has to be read back is
                // a burden for the chip, and done a little at a time.
                const bool given = k.partsOf == i->version && std::all_of(k.parts.begin(), k.parts.end(), [&](auto& p) { return p && (p->aside || k.known); }) && !k.parts.empty();
                if (given || (quiet && jobs_.size() + save.size() < 6)) take(save);
            } else if (now - k.usedAt >= idle) {
                take(leave);
            }
        }
    }
    saved_ = whole - std::min(whole, have);
    for (int k = 0; k < 3; k++) counts_[k] = counts[k];
    for (auto& i : save) start(r, *i, now);
    for (auto& i : leave) this->leave(r, *i);
}

void Store::start(Renderer& r, Image& i, ULONGLONG) {
    auto& keep = *i.keep;
    auto job = std::make_unique<Job>();
    job->image = &i;
    job->version = i.version;
    job->target = keep.target;
    job->plainOnly = !shrinks(i);
    job->size = layWhole(i, job->places);
    if (keep.onDisk) {
        job->digest = keep.digest;
        job->named = true;
    } else if (keep.partsOf == i.version && named(i, keep.parts, job->digest)) {
        job->named = true;
        job->parts = std::move(keep.parts);
        // Known by its beginning, and yet another: the rest of it was not kept.
        if (!knows(job->digest) && !std::all_of(job->parts.begin(), job->parts.end(), [](auto& p) { return p->aside; })) job->parts.clear(), job->named = false;
    }
    keep.parts.clear();
    if (!job->named) {
        if (!gpu_.createBuffer(job->size, VK_BUFFER_USAGE_TRANSFER_DST_BIT, Use::Readback, job->buffer, job->memory)) return;
        for (auto& c : copiesOf(i, job->places, 0)) {
            const Place& p = job->places[c.imageSubresource.baseArrayLayer * (i.desc.mips - i.dropped) + c.imageSubresource.mipLevel];
            const uint32_t block = i.format.block, step = uint32_t(std::max<VkDeviceSize>(1, READ_AT_ONCE / p.row));
            for (uint32_t y = 0; y < p.rows; y += step) {
                VkBufferImageCopy part = c;
                part.bufferOffset += VkDeviceSize(y) * p.row;
                part.imageOffset.y = int32_t(y * block);
                part.imageExtent.height = std::min(step * block, c.imageExtent.height - y * block);
                job->pieces.push_back(part);
            }
        }
    }
    keep.job = job->id = ++jobsBegun_;
    Job* it = job.get();
    jobs_.push_back(std::move(job));
    if (!it->named) return readBack(r, *it);
    it->working = true;
    run(false, [this, it] { examine(*it); });
}

void Store::startLoad(Image& i) {
    // What is on its way takes staging until it is put in place: only so much at once, or one that is larger.
    if (loading_ && loading_ + i.keep->size > LOADING_AT_ONCE) return;
    auto job = std::make_unique<Job>();
    job->image = &i;
    job->version = i.version;
    job->loads = true;
    loading_ += job->weight = i.keep->size;
    job->digest = i.keep->digest;
    job->phase = Job::Ready;
    job->working = true;
    i.keep->job = job->id = ++jobsBegun_;
    Job* it = job.get();
    jobs_.push_back(std::move(job));
    run(true, [this, it] {
        if (load(*it->image, it->digest, false, it->fresh) != Outcome::Good) {
            discard(it->fresh);
            it->phase = Job::Done;
            it->failed = true;
        }
        it->working.store(false, std::memory_order_release);
    });
}

// Takes a job a step on. True when there is nothing left to do.
bool Store::advance(Renderer& r, Job& job) {
    Image& i = *job.image;
    auto& keep = *i.keep;
    auto end = [&] {
        if (job.buffer)
            gpu_.later([gpu = &gpu_, buffer = job.buffer, memory = job.memory] {
                gpu->vk.DestroyBuffer(gpu->device, buffer, nullptr);
                gpu->release(memory);
            }, job.memory.size);
        discard(job.fresh);
        loading_ -= job.weight;
        if (keep.job == job.id) keep.job = 0;
        return true;
    };
    if (i.version != job.version || keep.job != job.id) return end();
    if (job.phase == Job::Read) {
        if (job.next < job.pieces.size()) return readBack(r, job), false;
        if (gpu_.completed() < job.submission) return false;
        readable(gpu_, job.memory);
        job.data = job.memory.mapped;
        job.working = true;
        run(false, [this, &job] { examine(job); });
        return false;
    }
    if (job.target) {
        if (i.lastUse == keep.seenUse && job.bytes) {
            keep.bytes = job.bytes;
            keep.squeezed = job.squeezed;
            leave(r, i);
        }
        return end();
    }
    keep.failed |= job.failed;
    if (job.phase == Job::Ready) {
        if (loaded_ >= AT_ONCE * 4) return false;
        loaded_ += keep.size;
    }
    if (!job.loads) {
        keep.onDisk = job.onDisk;
        keep.digest = job.digest;
        keep.block = uint8_t(job.block);
        if (job.later && !job.onDisk) keep.parts = std::move(job.parts);
        if (!job.later && (!job.onDisk || (!job.block && shrinks(i)))) {
            // No room for it: asked again later, and ever less often.
            keep.changedAt = GetTickCount64();
            keep.changes = std::min(keep.changes + 2, 6u);
        }
    }
    // An image that is away stays so, only its smaller kind is on the disk now.
    if (job.fresh.handle && !keep.plainOnly && (job.loads || keep.state != Keep::Away)) put(i, job.fresh, job.fresh.block ? Keep::Small : Keep::Whole);
    return end();
}

// Moves what is left in partly empty pieces of memory together, so that the pieces can be given back.
// A little at a time: the chip copies it within the frame.
void Store::tidy(Renderer& r) {
    // Beside jobs as well, or a game that loads would never have it done: an image that one is at stays.
    const ULONGLONG now = GetTickCount64();
    Chunk* from = gpu_.leaving();
    if (!from && now < tidyAt_) return;
    std::vector<Ref<Image>> moved;
    {
        Guard guard(lock_);
        if (!from) {
            tidyAt_ = now + 1000;
            std::map<Chunk*, VkDeviceSize> ours;
            for (Image* i : images_)
                if (i->handle && !i->keep->job) ours[i->memory.chunk] += i->memory.size;
            from = gpu_.clearOut(ours);
            if (!from) return;
        }
        VkDeviceSize bytes = 0;
        const VkDeviceSize most = gpu_.tight ? MOVED_AT_ONCE * 4 : MOVED_AT_ONCE;
        for (Image* i : images_)
            if (i->handle && !i->keep->job && i->memory.chunk == from && bytes < most && i->tryHold()) {
                bytes += i->memory.size;
                moved.push_back(Ref<Image>(i));
                i->drop();
            }
    }
    bool stuck = moved.empty();
    for (auto& held : moved) {
        Image& i = *held;
        VkImage handle = VK_NULL_HANDLE;
        Memory memory;
        VkFormat now = i.instead ? smallFormat(i.keep->block, isLight(i.format.vk)) : i.format.vk;
        // Into a new piece it would only change places.
        if (FAILED(i.make(now, i.gone, handle, memory, false))) {
            stuck = true;
            break;
        }
        VkCommandBuffer c = r.prepare({&i}, {});
        VkImageMemoryBarrier2 b = fresh(handle);
        wait(gpu_, c, &b, nullptr);
        std::vector<VkImageCopy> copies;
        for (uint32_t m = i.dropped + i.gone; m < i.desc.mips; m++) {
            VkImageCopy copy = {};
            copy.srcSubresource = copy.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, m - i.dropped - i.gone, 0, i.desc.layers};
            copy.extent = i.extent(m);
            copies.push_back(copy);
        }
        if (i.instead && i.halves()) {
            copies.push_back(copies.back());
            copies.back().srcSubresource.mipLevel = copies.back().dstSubresource.mipLevel = 1;
            copies.back().extent = i.extent(1);
        }
        gpu_.vk.CmdCopyImage(c, i.handle, VK_IMAGE_LAYOUT_GENERAL, handle, VK_IMAGE_LAYOUT_GENERAL, uint32_t(copies.size()), copies.data());
        i.writtenIn = r.stretch_;
        i.become(handle, memory, i.instead, i.gone);
        i.keep->seenUse = i.lastUse;
    }
    if (!stuck) return;
    // What has moved has filled gaps elsewhere, and there will be others.
    gpu_.stay();
    tidyAt_ = now + 10000;
}

// Has the chip write down the next of it.
void Store::readBack(Renderer& r, Job& job) {
    Image& i = *job.image;
    const uint64_t used = i.lastUse;
    std::vector<VkBufferImageCopy> now;
    for (VkDeviceSize bytes = 0; job.next < job.pieces.size() && bytes < READ_AT_ONCE; job.next++) {
        auto& p = job.pieces[job.next];
        const uint32_t block = i.format.block;
        bytes += VkDeviceSize((p.imageExtent.width + block - 1) / block) * ((p.imageExtent.height + block - 1) / block) * i.format.bytes;
        now.push_back(p);
    }
    VkCommandBuffer c = r.prepare({&i}, {});
    gpu_.vk.CmdCopyImageToBuffer(c, i.handle, VK_IMAGE_LAYOUT_GENERAL, job.buffer, uint32_t(now.size()), now.data());
    job.submission = gpu_.recording;
    // Nobody has looked at it but us.
    if (i.keep->seenUse == used) i.keep->seenUse = i.lastUse;
}

// ================ On threads that nobody waits for ================

void Store::examine(Job& job) {
    const Image& i = *job.image;
    auto end = [&](Job::Phase phase) {
        if (job.busy) {
            Guard guard(lock_);
            used_.erase(~job.digest.b);
        }
        job.phase = phase;
        if (job.busy) job.parts.clear();
        job.all = {};
        job.working.store(false, std::memory_order_release);
    };
    if (job.target) {
        // It has to be back within a frame, so only what is short enough to be spread that fast is made shorter.
        auto less = squeeze(job.data, size_t(job.size), i.format.bytes);
        job.squeezed = less.size() < job.size / 4;
        job.bytes = std::make_shared<std::vector<uint8_t>>(job.squeezed ? std::move(less) : std::vector<uint8_t>(job.data, job.data + job.size));
        return end(Job::Done);
    }
    if (!job.named) {
        std::vector<Digest> all;
        for (auto& p : job.places) {
            Digest d;
            for (uint32_t y = 0; y < p.rows; y++) d.add(job.data + p.offset + size_t(y) * p.row, p.row);
            all.push_back(d);
        }
        job.digest = nameOf(i, all[0], all);
    }
    {
        // Another image like it may be on its way.
        Guard guard(lock_);
        job.busy = used_.insert(~job.digest.b).second;
    }
    if (!job.busy) {
        job.later = true;
        return end(Job::Done);
    }
    // What the game has handed over, in one piece. Read from the disk if that is where it is.
    auto gather = [&] {
        if (job.data) return true;
        if (job.parts.size() == 1 && job.parts[0]->aside) {
            job.data = job.parts[0]->aside->bytes.data();
            return true;
        }
        job.all.resize(size_t(job.size));
        job.data = job.all.data();
        if (!job.parts.empty() && std::all_of(job.parts.begin(), job.parts.end(), [](auto& p) { return p->aside; })) {
            for (size_t k = 0; k < job.parts.size(); k++) memcpy(job.all.data() + job.places[k].offset, job.parts[k]->aside->bytes.data(), job.parts[k]->aside->bytes.size());
            return true;
        }
        for (bool sure : {true, false, true}) {
            File file(pathOf(job.digest, sure), false, OPEN_EXISTING);
            Head head;
            if (file) return file.read(0, &head, sizeof head) && head.good() && head.whole == job.size && fetch(file, sizeof head, head.is[0], job.all.data(), job.size);
        }
        return false;
    };
    Head head = {};
    bool there = false;
    for (bool sure : {true, false, true}) {
        if (!knows(job.digest)) break;
        File file(pathOf(job.digest, sure), false, OPEN_EXISTING);
        if (!file) continue;
        there = file.read(0, &head, sizeof head) && head.good() && head.whole == job.size;
        break;
    }
    if (there) {
        job.onDisk = true;
        job.block = head.block;
        Guard guard(lock_);
        used_.insert(job.digest.b);
    } else if (!gather() || !write(job)) {
        return end(Job::Done);
    }
    if (job.plainOnly || job.block == 255) return end(Job::Done);
    if (job.block) {
        // Somebody has made the smaller one before, most likely we in an earlier run.
        const bool good = load(i, job.digest, false, job.fresh) == Outcome::Good && job.fresh.block;
        if (!good) discard(job.fresh);
        return end(good ? Job::Ready : Job::Done);
    }
    // Not while the game loads: it is on the disk, and is taken up again later.
    if (!calm(GetTickCount64())) {
        job.later = true;
        return end(Job::Done);
    }
    // First all that is coming in is brought to the disk.
    if (!job.parts.empty() && *aside_ > mostAside() / 2) {
        job.later = true;
        return end(Job::Done);
    }
    if (!gather()) {
        forget(job.digest);
        job.onDisk = false;
        return end(Job::Done);
    }
    choose(job);
    if (job.block == 255) return finishSmall(job);
    std::vector<std::function<void()>> strips;
    for (uint32_t k = 0; k < job.smallPlaces.size(); k++) {
        const uint32_t height = i.extent(i.dropped + (k < job.places.size() ? k % (i.desc.mips - i.dropped) : 1)).height;
        for (uint32_t y = 0; y < height; y += ROWS)
            strips.push_back([this, &job, k, y, rows = std::min(ROWS, height - y)] {
                if (!ending_) encode(job, k, y, rows);
                if (job.left.fetch_sub(1) == 1) finishSmall(job);
            });
    }
    job.left = uint32_t(strips.size());
    for (auto& s : strips) run(false, std::move(s), true);
}

namespace {

// Rows of contents as 8 bits each of red, green, blue and opacity. [y] begins a row of blocks.
void plainRows(const Image& i, const Place& place, const uint8_t* data, uint32_t width, uint32_t y, uint32_t rows, uint8_t* out) {
    const int kind = smallerKind(i.format.vk);
    const uint8_t* from = data + place.offset + size_t(y / i.format.block) * place.row;
    const VkFormat f = i.format.vk;
    const Blocks blocks = f == VK_FORMAT_BC7_UNORM_BLOCK || f == VK_FORMAT_BC7_SRGB_BLOCK ? Blocks::Bc7 : f == VK_FORMAT_BC3_UNORM_BLOCK || f == VK_FORMAT_BC3_SRGB_BLOCK ? Blocks::Bc3 : Blocks::Bc2;
    if (kind == 3) {
        for (uint32_t k = 0; k < rows; k += 4, from += place.row) plainOf(blocks, from, width, std::min(4u, rows - k), out + size_t(k) * width * 4, width * 4);
        return;
    }
    memcpy(out, from, size_t(width) * rows * 4);
    if (kind == 2)
        for (size_t k = 0; k < size_t(width) * rows * 4; k += 4) std::swap(out[k], out[k + 2]);
}

// The mean of four texels each, by light where the format says that numbers are not in proportion to it.
void halve(const uint8_t* from, uint32_t width, bool light, uint8_t* out) {
    static const struct Curve {
        uint16_t light[256];
        uint8_t back[4097];
        Curve() {
            for (int v = 0; v < 256; v++) {
                const float c = float(v) / 255;
                light[v] = uint16_t((c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f)) * 65535 / 4 + 0.5f);
            }
            for (int v = 0; v <= 4096; v++) {
                const float c = float(v) / 4096;
                back[v] = uint8_t((c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1 / 2.4f) - 0.055f) * 255 + 0.5f);
            }
        }
    } curve;
    const uint8_t* below = from + size_t(width) * 4;
    for (uint32_t x = 0; x < width / 2; x++, from += 8, below += 8, out += 4)
        for (int c = 0; c < 4; c++) {
            if (light && c < 3) out[c] = curve.back[(curve.light[from[c]] + curve.light[from[c + 4]] + curve.light[below[c]] + curve.light[below[c + 4]] + 8) >> 4];
            else out[c] = uint8_t((from[c] + from[c + 4] + below[c] + below[c + 4] + 2) >> 2);
        }
}

}  // namespace

// Finds the largest blocks that still look like it, by some rows from all over it.
void Store::choose(Job& job) {
    const Image& i = *job.image;
    const VkExtent3D top = i.extent(i.dropped);
    const uint32_t bands = std::min(8u, (top.height + ROWS - 1) / ROWS), apart = std::max(1u, top.height / ROWS / bands) * ROWS;
    std::vector<uint8_t> texels(size_t(top.width) * 4 * ROWS * bands);
    std::vector<uint32_t> rows;
    uint32_t all = 0;
    for (uint32_t b = 0; b < bands; b++) {
        rows.push_back(std::min(ROWS, top.height - b * apart));
        all += rows.back();
        plainRows(i, job.places[0], job.data, top.width, b * apart, rows.back(), texels.data() + size_t(b) * ROWS * top.width * 4);
    }
    const bool large = i.format.block == 1;
    job.block = 255;
    for (uint32_t block : {6u, 5u, 4u}) {
        // Blocks of 4 are no smaller than what games have already, but for plain numbers.
        if (block == 4 && !large) break;
        const uint32_t step = std::max(1u, top.width * all / 36 / 700);
        float worst = 0;
        double error = 0;
        for (uint32_t b = 0; b < bands && worst <= BAD_BLOCK; b++)
            error += tryAstc(texels.data() + size_t(b) * ROWS * top.width * 4, top.width * 4, top.width, rows[b], block, step, &worst) * rows[b];
        if (worst > BAD_BLOCK || error / all > (block == 4 ? 40 : 14)) continue;
        job.block = block;
        break;
    }
    if (job.block != 255) job.shrunk.resize(size_t(laySmall(i, job.block, job.smallPlaces)));
}

// Some rows of one of its places in the smaller kind.
void Store::encode(Job& job, uint32_t place, uint32_t y, uint32_t rows) {
    const Image& i = *job.image;
    const bool half = place == job.places.size();
    const uint32_t width = i.extent(i.dropped + (half ? 1 : place % (i.desc.mips - i.dropped))).width;
    std::vector<uint8_t> texels(size_t(width) * rows * 4);
    if (half) {
        const uint32_t full = i.desc.width;
        std::vector<uint8_t> four(size_t(full) * 4 * 4);
        for (uint32_t k = 0; k < rows; k += 2) {
            const uint32_t from = (y + k) * 2, there = std::min(4u, i.desc.height - from);
            plainRows(i, job.places[0], job.data, full, from, there, four.data());
            for (uint32_t n = 0; n < 2 && k + n < rows; n++) halve(four.data() + size_t(n) * 2 * full * 4, full, isLight(i.format.vk), texels.data() + size_t(k + n) * width * 4);
        }
    } else {
        plainRows(i, job.places[place], job.data, width, y, rows, texels.data());
    }
    float worst = 0;
    const Place& to = job.smallPlaces[place];
    encodeAstc(texels.data(), width * 4, width, rows, job.block, job.shrunk.data() + to.offset + size_t(y / job.block) * to.row, &worst);
    Guard guard(job.worstLock);
    job.worst = std::max(job.worst, worst);
}

bool Store::write(Job& job) {
    const Image& i = *job.image;
    std::vector<uint8_t> less = squeeze(job.data, size_t(job.size), i.format.bytes);
    const bool shorter = less.size() < job.size;
    const uint8_t* from = shorter ? less.data() : job.data;
    Head head = {};
    memcpy(head.mark, MARK, sizeof MARK);
    head.format = uint32_t(i.format.vk);
    head.width = i.extent(i.dropped).width;
    head.height = i.extent(i.dropped).height;
    head.mips = i.desc.mips - i.dropped;
    head.layers = i.desc.layers;
    head.whole = job.size;
    head.is[0] = {shorter ? less.size() : job.size, sumOf(from, shorter ? less.size() : size_t(job.size))};
    head.sum = head.summed();
    const uint64_t length = sizeof head + head.is[0].length;
    ULARGE_INTEGER free;
    if (shortOf(2) || !makeRoom(length + job.size / 2) || !GetDiskFreeSpaceExA(folder_.c_str(), &free, nullptr, nullptr) || free.QuadPart < length * 2 + (2ull << 30)) return false;
    {
        File file(pathOf(job.digest, false), true, CREATE_ALWAYS);
        if (!file || !file.write(0, &head, sizeof head) || !file.write(sizeof head, from, head.is[0].length)) return false;
    }
    job.onDisk = true;
    {
        Guard guard(unsureLock_);
        unsure_.emplace_back(GetTickCount64(), job.digest);
    }
    Guard guard(lock_);
    onDisk_ += length;
    known_.emplace(job.digest.a, job.digest.b);
    used_.insert(job.digest.b);
    return true;
}

// The smaller one goes behind the other, and the new image is made of it.
void Store::finishSmall(Job& job) {
    // Good on the whole, but somewhere in it something is lost, like writing on a wall.
    if (job.worst > WORST_BLOCK) job.block = 255;
    bool told = false;
    for (bool sure : {true, false, true}) {
        if (ending_ || told) break;
        File file(pathOf(job.digest, sure), true, OPEN_EXISTING);
        Head head;
        if (!file) continue;
        if (!file.read(0, &head, sizeof head) || !head.good()) break;
        if (job.block != 255) {
            // It is wanted within a frame, and only what is much shorter is worth that time.
            auto less = squeeze(job.shrunk.data(), job.shrunk.size(), 16);
            const auto& out = less.size() < job.shrunk.size() / 5 * 3 ? less : job.shrunk;
            head.shrunk = job.shrunk.size();
            head.is[1] = {out.size(), sumOf(out.data(), out.size())};
            if (!file.write(sizeof head + head.is[0].length, out.data(), out.size())) break;
            Guard guard(lock_);
            onDisk_ += out.size();
        }
        head.block = job.block;
        head.sum = head.summed();
        told = file.write(0, &head, sizeof head);
    }
    job.phase = Job::Done;
    if (!told) {
        job.block = 0;
    } else if (job.block != 255) {
        shrunk_++;
        if (ready(*job.image, job.shrunk.size(), job.block, job.fresh)) {
            memcpy(job.fresh.staging.mapped, job.shrunk.data(), job.shrunk.size());
            job.phase = Job::Ready;
        } else {
            discard(job.fresh);
        }
    }
    {
        Guard guard(lock_);
        used_.erase(~job.digest.b);
    }
    job.shrunk = {};
    job.parts.clear();
    job.all = {};
    job.working.store(false, std::memory_order_release);
}

std::string Store::state() {
    uint64_t disk;
    {
        Guard guard(lock_);
        disk = onDisk_;
    }
    const Gpu::Account of = gpu_.account();
    // The time by the clock, for the app to say how old the figures are.
    FILETIME time;
    GetSystemTimeAsFileTime(&time);
    const uint64_t at = ((uint64_t(time.dwHighDateTime) << 32 | time.dwLowDateTime) - 116444736000000000ull) / 10'000'000;
    char text[768];
    int length = snprintf(text, sizeof text, "taken %llu saved %llu disk %llu whole %u small %u away %u left %u back %u shrunk %u textures %llu targets %llu buffers %llu staging %llu loose %llu loosetextures %llu loosebuffers %llu looseshelves %llu fixed %llu changing %llu waiting %llu readback %llu stagingleft %llu stagingmost %llu gaveup %u quiet %llu at %llu\n", static_cast<unsigned long long>(gpu_.taken >> 10),
                          static_cast<unsigned long long>(saved_.load() >> 10), static_cast<unsigned long long>(disk >> 10), counts_[Keep::Whole].load(), counts_[Keep::Small].load(),
                          counts_[Keep::Away].load(), left_.load(), back_.load(), shrunk_.load(),
                          static_cast<unsigned long long>(of.images >> 10), static_cast<unsigned long long>(of.targets >> 10), static_cast<unsigned long long>(of.buffers >> 10),
                          static_cast<unsigned long long>(of.staging >> 10), static_cast<unsigned long long>(of.loose >> 10),
                          static_cast<unsigned long long>(of.looseImages >> 10), static_cast<unsigned long long>(of.looseBuffers >> 10), static_cast<unsigned long long>(of.looseShelves >> 10),
                          static_cast<unsigned long long>(of.fixed >> 10), static_cast<unsigned long long>(of.changing >> 10), static_cast<unsigned long long>(of.waiting >> 10),
                          static_cast<unsigned long long>(of.readback >> 10), static_cast<unsigned long long>(of.stagingLeft >> 10), static_cast<unsigned long long>(of.stagingMost >> 10),
                          of.gaveUp, static_cast<unsigned long long>(of.quiet / 1000), static_cast<unsigned long long>(at));
    return std::string(text, size_t(length));
}

// For the app, which shows it in its report.
void Store::report(ULONGLONG now) {
    reportedAt_ = now;
    run(true, [path = folder_ + "\\state", said = state()] {
        File file(path, true, CREATE_ALWAYS);
        if (file) file.write(0, said.data(), said.size());
    });
}

}  // namespace gd
