#include "store.h"

#include "astc.h"
#include "log.h"
#include "renderer.h"

#include <algorithm>
#include <cstdio>

namespace gd {
namespace {

constexpr char MARK[8] = {'g', 'd', 't', 'e', 'x', '0', '0', '1'};
constexpr uint32_t TAIL = 64;                 // texels along a side of what stays of one that is away
constexpr uint32_t STEP_TEXELS = 1 << 20;     // decoded at once
constexpr VkDeviceSize AT_ONCE = 2 << 20;     // loaded in one submission while the game waits
constexpr float BAD_BLOCK = 400;              // mean squared error of one block, among those tried
constexpr float WORST_BLOCK = 900;            // and among all of them
constexpr uint32_t BLOCKS = 60;               // rows that are whole blocks of 4, 5 and 6
constexpr VkDeviceSize MOVED_AT_ONCE = 1 << 20;

uint64_t setting(const char* name, uint64_t otherwise) {
    char value[24] = {};
    DWORD length = GetEnvironmentVariableA(name, value, sizeof value);
    return length && length < sizeof value ? strtoull(value, nullptr, 10) : otherwise;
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

std::vector<VkBufferImageCopy> copiesOf(const Image& i, const std::vector<Place>& places, VkDeviceSize start) {
    std::vector<VkBufferImageCopy> copies;
    uint32_t mips = i.desc.mips - i.dropped;
    for (uint32_t k = 0; k < places.size(); k++) {
        VkBufferImageCopy c = {};
        c.bufferOffset = start + places[k].offset;
        c.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, k % mips, k / mips, 1};
        c.imageExtent = i.extent(i.dropped + k % mips);
        copies.push_back(c);
    }
    return copies;
}

VkImageMemoryBarrier2 fresh(VkImage image) {
    VkImageMemoryBarrier2 b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    b.srcStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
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

// In front of the contents, which begin at DATA; the smaller ones follow.
struct Store::Head {
    char mark[8];
    uint32_t format, width, height, mips, layers;
    uint32_t block;  // of the smaller kind: 0 when it was not made yet, 255 when it is not worth it
    uint64_t whole, shrunk;
};
constexpr uint64_t DATA = 4096;

struct Store::Job {
    enum Phase { Read, Examined, Decoded, Ready, Done } phase = Read;
    std::atomic<bool> working = false;
    Ref<Image> image;
    uint32_t version = 0;
    uint64_t submission = 0;
    uint32_t id = 0;
    bool loads = false, target = false, whole = false, plainOnly = false;

    // Contents, as the chip wrote them down.
    VkBuffer buffer = VK_NULL_HANDLE;
    Memory memory;
    std::vector<Place> places;
    VkDeviceSize size = 0;

    Digest digest;
    bool onDisk = false;
    uint32_t block = 0;
    float worst = 0;

    // The smaller kind, a few rows at a time.
    VkImage picture = VK_NULL_HANDLE;
    Memory pictureMemory;
    uint32_t pictureWidth = 0, pictureRows = 0;
    std::vector<std::vector<Part>> steps;
    size_t next = 0;
    std::vector<Place> smallPlaces;
    std::vector<uint8_t> shrunk;

    std::shared_ptr<std::vector<uint8_t>> bytes;
    Fresh fresh;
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
    for (int i = 0; i < 2; i++) {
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
        if (job->picture) gpu_.vk.DestroyImage(gpu_.device, job->picture, nullptr);
        if (job->buffer) gpu_.vk.DestroyBuffer(gpu_.device, job->buffer, nullptr);
        gpu_.release(job->pictureMemory);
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

void Store::run(bool urgent, std::function<void()> work) {
    {
        Guard guard(workLock_);
        work_[urgent].push_back(std::move(work));
    }
    WakeAllConditionVariable(&more_);
}

void Store::work(bool urgent) {
    while (true) {
        std::function<void()> next;
        {
            Guard guard(workLock_);
            while (!ending_ && work_[urgent].empty()) SleepConditionVariableSRW(&more_, workLock_.native(), INFINITE, 0);
            if (ending_) return;
            next = std::move(work_[urgent].front());
            work_[urgent].pop_front();
        }
        next();
    }
}

std::string Store::pathOf(const Digest& d) const {
    char name[48];
    snprintf(name, sizeof name, "\\%016llx%016llx.tex", static_cast<unsigned long long>(d.a), static_cast<unsigned long long>(d.b));
    return folder_ + name;
}

// Finds out what there is, and makes room by what was not used for longest.
void Store::clean() {
    struct Found {
        std::string name;
        uint64_t size, used;
    };
    std::vector<Found> all;
    WIN32_FIND_DATAA found;
    HANDLE search = FindFirstFileA((folder_ + "\\*").c_str(), &found);
    if (search == INVALID_HANDLE_VALUE) return;
    uint64_t total = 0;
    do {
        std::string name = found.cFileName;
        if (name.size() > 4 && name.ends_with(".new")) DeleteFileA((folder_ + "\\" + name).c_str());
        if (name.size() != 36 || !name.ends_with(".tex")) continue;
        uint64_t size = uint64_t(found.nFileSizeHigh) << 32 | found.nFileSizeLow;
        all.push_back({name, size, uint64_t(found.ftLastWriteTime.dwHighDateTime) << 32 | found.ftLastWriteTime.dwLowDateTime});
        total += size;
    } while (FindNextFileA(search, &found));
    FindClose(search);
    if (total > most_) {
        std::sort(all.begin(), all.end(), [](auto& a, auto& b) { return a.used < b.used; });
        for (auto& f : all) {
            if (total <= most_ / 5 * 4) break;
            if (DeleteFileA((folder_ + "\\" + f.name).c_str())) total -= f.size, f.size = 0;
        }
    }
    Guard guard(lock_);
    onDisk_ += total;
    for (auto& f : all)
        if (f.size) known_[strtoull(f.name.substr(0, 16).c_str(), nullptr, 16)] = strtoull(f.name.substr(16, 16).c_str(), nullptr, 16);
}

// ================ Images ================

bool Store::shrinks(const Image& i) const { return encodes_ && smallerKind(i.format.vk) && !i.keep->plainOnly && i.desc.width >= 16 && i.desc.height >= 16 && i.desc.width <= 4096; }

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
    i.keep->version = i.version;
    i.keep->changedAt = i.keep->usedAt = GetTickCount64();
    Guard guard(lock_);
    images_.push_back(&i);
}

void Store::remove(Image& i) {
    Guard guard(lock_);
    auto at = std::find(images_.begin(), images_.end(), &i);
    if (at == images_.end()) return;
    *at = images_.back();
    images_.pop_back();
}

bool Store::recognize(Image& i, const D3D11_SUBRESOURCE_DATA* data) {
    if (!suits(i) || (i.desc.bind & D3D11_BIND_RENDER_TARGET) || sizeOf(i) < least_) return false;
    {
        Guard guard(lock_);
        if (known_.empty()) return false;
    }
    std::vector<Place> places;
    layWhole(i, places);
    Digest digest;
    uint32_t mips = i.desc.mips - i.dropped;
    const uint32_t what[] = {uint32_t(i.format.vk), i.extent(i.dropped).width, i.extent(i.dropped).height, mips, i.desc.layers};
    digest.add(what, sizeof what);
    for (uint32_t k = 0; k < places.size(); k++) {
        auto& from = data[k / mips * i.desc.mips + i.dropped + k % mips];
        if (!from.pSysMem) return false;
        for (uint32_t y = 0; y < places[k].rows; y++) digest.add(static_cast<const uint8_t*>(from.pSysMem) + size_t(y) * from.SysMemPitch, places[k].row);
    }
    {
        Guard guard(lock_);
        auto known = known_.find(digest.a);
        if (known == known_.end() || known->second != digest.b) return false;
    }
    i.keep = std::make_unique<Keep>();
    Fresh made;
    if (load(i, digest, false, made) != Outcome::Good) {
        discard(made);
        i.keep = nullptr;
        return false;
    }
    auto& keep = *i.keep;
    keep.size = sizeOf(i);
    keep.digest = digest;
    keep.onDisk = true;
    put(i, made, made.block ? Keep::Small : Keep::Whole);
    return true;
}

// Reads an image from the disk into one that nothing refers to yet. Any thread.
Store::Outcome Store::load(const Image& i, const Digest& digest, bool whole, Fresh& out) {
    File file(pathOf(digest), false, OPEN_EXISTING);
    Head head;
    if (!file || !file.read(0, &head, sizeof head) || memcmp(head.mark, MARK, sizeof MARK)) return Outcome::Gone;
    std::vector<Place> places;
    VkDeviceSize size = layWhole(i, places);
    if (head.whole != size || head.format != uint32_t(i.format.vk) || head.width != i.extent(i.dropped).width) return Outcome::Gone;
    uint64_t at = DATA;
    if (!whole && head.block >= 4 && head.block <= 6 && shrinks(i)) {
        out.block = head.block;
        at += alignUp<uint64_t>(size, 4096);
        size = lay(i, head.block, 16, places);
        if (head.shrunk != size) return Outcome::Gone;
    }
    out.staging = gpu_.stage(size, 16);
    if (!out.staging.buffer) return Outcome::NoRoom;
    if (!file.read(at, out.staging.mapped, size)) return Outcome::Gone;
    if (FAILED(i.make(out.block ? smallFormat(out.block, isLight(i.format.vk)) : i.format.vk, 0, out.handle, out.memory))) return Outcome::NoRoom;
    out.copies = copiesOf(i, places, out.staging.offset);
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    File touched(pathOf(digest), true, OPEN_EXISTING);
    if (touched) SetFileTime(touched.handle, nullptr, nullptr, &now);
    return Outcome::Good;
}

Store::Outcome Store::fill(const Image& i, const std::vector<uint8_t>& bytes, Fresh& out) {
    std::vector<Place> places;
    layWhole(i, places);
    out.staging = gpu_.stage(bytes.size(), 16);
    if (!out.staging.buffer || FAILED(i.make(i.format.vk, 0, out.handle, out.memory))) return Outcome::NoRoom;
    memcpy(out.staging.mapped, bytes.data(), bytes.size());
    out.copies = copiesOf(i, places, out.staging.offset);
    return Outcome::Good;
}

void Store::discard(Fresh& f) {
    if (f.handle) gpu_.vk.DestroyImage(gpu_.device, f.handle, nullptr);
    gpu_.release(f.memory);
    f = {};
}

// From now on the image is this one.
void Store::put(Image& i, Fresh& f, Keep::State state) {
    gpu_.early([&](VkCommandBuffer c) {
        VkImageMemoryBarrier2 b = fresh(f.handle);
        wait(gpu_, c, &b, nullptr);
        gpu_.vk.CmdCopyBufferToImage(c, f.staging.buffer, f.handle, VK_IMAGE_LAYOUT_GENERAL, uint32_t(f.copies.size()), f.copies.data());
    });
    i.become(f.handle, f.memory, f.block ? smallFormat(f.block, false) : VK_FORMAT_UNDEFINED, 0);
    auto& keep = *i.keep;
    if (keep.state == Keep::Away) back_++;
    keep.state = state;
    keep.bytes = nullptr;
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
    if (want == Want::Something && i.handle && !keep.plainOnly && (keep.job || loaded_ >= AT_ONCE)) {
        if (!keep.job) startLoad(i);
        return false;
    }
    ULONGLONG now = GetTickCount64();
    if (want != Want::Exact && now < keep.retryAt) return false;

    Fresh made;
    auto attempt = [&] {
        Outcome how = !keep.target ? load(i, keep.digest, whole, made) : keep.bytes ? fill(i, *keep.bytes, made) : Outcome::Gone;
        if (how == Outcome::Gone) {
            discard(made);
            GD_LOG_SOME("a texture of %ux%u could not be brought back", i.desc.width, i.desc.height);
            // It is black rather than nothing at all.
            how = fill(i, std::vector<uint8_t>(size_t(sizeOf(i))), made);
            if (how == Outcome::Good) keep.onDisk = false;
        }
        if (how != Outcome::Good) discard(made);
        return how == Outcome::Good;
    };
    bool good = attempt();
    if (!good) {
        // What was let go of may still wait for the chip to be done with it.
        gpu_.wait(gpu_.recording - 1);
        gpu_.collect();
        good = attempt();
    }
    if (!good) {
        GD_LOG_SOME("no memory to bring back a texture of %ux%u", i.desc.width, i.desc.height);
        keep.retryAt = now + 500;
        return false;
    }
    keep.retryAt = 0;
    keep.usedAt = now;
    loaded_ += keep.size;
    if (want != Want::Exact) hurried_++;
    put(i, made, made.block ? Keep::Small : Keep::Whole);
    // What was begun for it is of no use now.
    keep.job = 0;
    return true;
}

// ================ What is to be done ================

void Store::step(Renderer& r) {
    loaded_ = 0;
    if (gpu_.lost) return;
    std::erase_if(jobs_, [&](auto& job) { return !job->working.load(std::memory_order_acquire) && advance(r, *job); });
    ULONGLONG now = GetTickCount64();
    if (now - lookedAt_ < std::min<ULONGLONG>(250, settle_ / 4 + 1)) return;
    lookedAt_ = now;
    look(r, now);
    tidy(r);
    if (now - reportedAt_ >= 3000) report(now);
}

void Store::look(Renderer& r, ULONGLONG now) {
    // Coming back too often means that too much is sent away.
    if (hurried_ > 4) patience_ = std::min(8u, patience_ * 2);
    else if (!hurried_ && patience_ > 1 && ++calm_ >= 120) patience_ /= 2, calm_ = 0;
    if (hurried_) calm_ = 0;
    hurried_ = 0;

    std::vector<Ref<Image>> save, leave;
    VkDeviceSize whole = 0, have = 0;
    uint32_t counts[3] = {}, room = jobs_.size() < 6 ? uint32_t(6 - jobs_.size()) : 0;
    {
        Guard guard(lock_);
        // The aim is a quarter of what all would take.
        bool above = gpu_.taken > (gpu_.taken + saved_) / 4;
        ULONGLONG idle = (above ? idle_ / 4 : idle_) * patience_;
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
            if (k.job || k.state == Keep::Away || !room) continue;
            auto take = [&](std::vector<Ref<Image>>& to) {
                if (!i->tryHold()) return;
                to.push_back(Ref<Image>(i));
                i->drop();
                room--;
            };
            bool quiet = now - k.changedAt >= settle_ << std::min(k.changes, 6u);
            if (k.target) {
                if (now - k.usedAt >= idle_ * patience_ && quiet && k.size >= 4 * least_) take(save);
            } else if (!k.onDisk || (!k.block && shrinks(*i))) {
                if (quiet) take(save);
            } else if (now - k.usedAt >= idle) {
                take(leave);
            }
        }
    }
    saved_ = whole - std::min(whole, have);
    memcpy(counts_, counts, sizeof counts);
    for (auto& i : save) start(r, *i, now);
    for (auto& i : leave) this->leave(r, *i);
}

void Store::start(Renderer& r, Image& i, ULONGLONG) {
    auto job = std::make_unique<Job>();
    job->image = &i;
    job->version = i.version;
    job->target = i.keep->target;
    job->plainOnly = !shrinks(i);
    readBack(r, *job);
    if (!job->buffer) return;
    i.keep->job = job->id = ++jobsBegun_;
    jobs_.push_back(std::move(job));
}

void Store::startLoad(Image& i) {
    auto job = std::make_unique<Job>();
    job->image = &i;
    job->version = i.version;
    job->loads = true;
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
        }
        it->working.store(false, std::memory_order_release);
    });
}

// Takes a job a step on. True when there is nothing left to do.
bool Store::advance(Renderer& r, Job& job) {
    Image& i = *job.image;
    auto& keep = *i.keep;
    bool stale = i.version != job.version || keep.job != job.id;
    auto after = [&](auto work) {
        job.working = true;
        run(false, [this, &job, work] {
            (this->*work)(job);
            job.working.store(false, std::memory_order_release);
        });
    };
    auto end = [&] {
        if (job.buffer || job.picture)
            gpu_.later([gpu = &gpu_, buffer = job.buffer, picture = job.picture, a = job.memory, b = job.pictureMemory] {
                if (buffer) gpu->vk.DestroyBuffer(gpu->device, buffer, nullptr);
                if (picture) gpu->vk.DestroyImage(gpu->device, picture, nullptr);
                gpu->release(a);
                gpu->release(b);
            });
        discard(job.fresh);
        if (keep.job == job.id) keep.job = 0;
        return true;
    };
    if (stale) return end();
    switch (job.phase) {
    case Job::Read:
        if (gpu_.completed() < job.submission) return false;
        readable(gpu_, job.memory);
        after(&Store::examine);
        return false;
    case Job::Examined:
        // It has a name now, and may leave whenever nobody looks.
        if (job.target) {
            if (i.lastUse == keep.seenUse && job.bytes) {
                keep.bytes = job.bytes;
                leave(r, i);
            }
            return end();
        }
        keep.onDisk = job.onDisk;
        keep.digest = job.digest;
        keep.block = uint8_t(job.block);
        if (!job.onDisk || job.steps.empty() || job.plainOnly) return end();
        decode(r, job);
        if (job.picture) return false;
        keep.block = 255;
        return end();
    case Job::Decoded:
        if (gpu_.completed() < job.submission) return false;
        readable(gpu_, job.memory);
        after(&Store::encode);
        return false;
    case Job::Ready:
        if (loaded_ >= AT_ONCE * 4) return false;
        loaded_ += keep.size;
        if (job.fresh.handle && !keep.plainOnly) {
            if (!job.loads) keep.onDisk = job.onDisk, keep.digest = job.digest;
            // An image that is away stays so, only its smaller kind is on the disk now.
            if (job.loads || keep.state != Keep::Away) put(i, job.fresh, job.fresh.block ? Keep::Small : Keep::Whole);
        }
        return end();
    case Job::Done:
        if (!job.loads) {
            keep.onDisk = job.onDisk;
            keep.digest = job.digest;
            keep.block = uint8_t(job.block);
            if (!job.onDisk || (!job.block && shrinks(i))) {
                // No room for it: asked again later, and ever less often.
                keep.changedAt = GetTickCount64();
                keep.changes = std::min(keep.changes + 2, 6u);
            }
        }
        return end();
    }
    return end();
}

// Moves what is left in partly empty pieces of memory together, so that the pieces can be given back.
// A little at a time: the chip copies it within the frame.
void Store::tidy(Renderer& r) {
    if (!jobs_.empty()) return;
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
                if (i->handle) ours[i->memory.chunk] += i->memory.size;
            from = gpu_.clearOut(ours);
            if (!from) return;
        }
        VkDeviceSize bytes = 0;
        for (Image* i : images_)
            if (i->handle && !i->keep->job && i->memory.chunk == from && bytes < MOVED_AT_ONCE && i->tryHold()) {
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

void Store::readBack(Renderer& r, Job& job) {
    Image& i = *job.image;
    job.size = layWhole(i, job.places);
    if (!gpu_.createBuffer(job.size, VK_BUFFER_USAGE_TRANSFER_DST_BIT, Use::Readback, job.buffer, job.memory)) return;
    uint64_t used = i.lastUse;
    VkCommandBuffer c = r.prepare({&i}, {});
    auto copies = copiesOf(i, job.places, 0);
    gpu_.vk.CmdCopyImageToBuffer(c, i.handle, VK_IMAGE_LAYOUT_GENERAL, job.buffer, uint32_t(copies.size()), copies.data());
    job.submission = gpu_.recording;
    // Nobody has looked at it but us.
    if (i.keep->seenUse == used) i.keep->seenUse = i.lastUse;
}

// Has the chip write down the next rows as plain numbers.
void Store::decode(Renderer& r, Job& job) {
    Image& i = *job.image;
    if (!job.picture) {
        VkImageCreateInfo info = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        info.imageType = VK_IMAGE_TYPE_2D;
        info.format = isLight(i.format.vk) ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM;
        info.extent = {job.pictureWidth, job.pictureRows, 1};
        info.mipLevels = info.arrayLayers = 1;
        info.samples = VK_SAMPLE_COUNT_1_BIT;
        info.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        if (gpu_.vk.CreateImage(gpu_.device, &info, nullptr, &job.picture) != VK_SUCCESS) return void(job.picture = VK_NULL_HANDLE);
        VkImageMemoryRequirementsInfo2 which = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_REQUIREMENTS_INFO_2, nullptr, job.picture};
        VkMemoryRequirements2 needs = {VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2};
        gpu_.vk.GetImageMemoryRequirements2(gpu_.device, &which, &needs);
        // The contents themselves are on the disk by now: their place is for the numbers.
        VkBuffer old = job.buffer;
        Memory oldMemory = job.memory;
        gpu_.later([gpu = &gpu_, old, oldMemory] {
            gpu->vk.DestroyBuffer(gpu->device, old, nullptr);
            gpu->release(oldMemory);
        });
        job.buffer = VK_NULL_HANDLE;
        job.memory = {};
        if (!gpu_.allocate(needs.memoryRequirements, Use::Image, false, VK_NULL_HANDLE, job.pictureMemory) ||
            gpu_.vk.BindImageMemory(gpu_.device, job.picture, job.pictureMemory.memory, job.pictureMemory.offset) != VK_SUCCESS ||
            !gpu_.createBuffer(VkDeviceSize(job.pictureWidth) * job.pictureRows * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, Use::Readback, job.buffer, job.memory)) {
            gpu_.vk.DestroyImage(gpu_.device, job.picture, nullptr);
            job.picture = VK_NULL_HANDLE;
            return;
        }
    }
    uint64_t used = i.lastUse;
    VkCommandBuffer c = r.prepare({&i}, {});
    VkImageMemoryBarrier2 b = fresh(job.picture);
    b.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    wait(gpu_, c, &b, nullptr);
    for (auto& p : job.steps[job.next]) {
        VkExtent3D e = i.extent(i.dropped + p.mip);
        VkImageBlit blit = {};
        blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, p.mip, p.layer, 1};
        blit.srcOffsets[0] = {0, int32_t(p.y), 0};
        blit.srcOffsets[1] = {int32_t(e.width), int32_t(p.y + p.rows), 1};
        blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        blit.dstOffsets[0] = {0, int32_t(p.at), 0};
        blit.dstOffsets[1] = {int32_t(e.width), int32_t(p.at + p.rows), 1};
        gpu_.vk.CmdBlitImage(c, i.handle, VK_IMAGE_LAYOUT_GENERAL, job.picture, VK_IMAGE_LAYOUT_GENERAL, 1, &blit, VK_FILTER_NEAREST);
    }
    VkMemoryBarrier2 between = {VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    between.srcStageMask = between.dstStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
    between.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    between.dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT;
    wait(gpu_, c, nullptr, &between);
    VkBufferImageCopy copy = {};
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageExtent = {job.pictureWidth, job.pictureRows, 1};
    gpu_.vk.CmdCopyImageToBuffer(c, job.picture, VK_IMAGE_LAYOUT_GENERAL, job.buffer, 1, &copy);
    if (i.keep->seenUse == used) i.keep->seenUse = i.lastUse;
    job.submission = gpu_.recording;
    job.phase = Job::Decoded;
}

// ================ On a thread that nobody waits for ================

void Store::examine(Job& job) {
    const Image& i = *job.image;
    const uint8_t* data = job.memory.mapped;
    job.phase = Job::Examined;
    if (job.target) {
        job.bytes = std::make_shared<std::vector<uint8_t>>(data, data + job.size);
        return;
    }
    uint32_t mips = i.desc.mips - i.dropped;
    const uint32_t what[] = {uint32_t(i.format.vk), i.extent(i.dropped).width, i.extent(i.dropped).height, mips, i.desc.layers};
    job.digest.add(what, sizeof what);
    for (auto& p : job.places)
        for (uint32_t y = 0; y < p.rows; y++) job.digest.add(data + p.offset + size_t(y) * p.row, p.row);

    Head head = {};
    bool there = false;
    {
        File file(pathOf(job.digest), false, OPEN_EXISTING);
        there = file && file.read(0, &head, sizeof head) && !memcmp(head.mark, MARK, sizeof MARK) && head.whole == job.size;
    }
    if (there) {
        job.onDisk = true;
        job.block = head.block;
    } else if (!write(job)) {
        job.phase = Job::Done;
        return;
    }
    if (job.plainOnly || job.block == 255) return;
    if (job.block) {
        // Somebody has made the smaller one before, most likely we in an earlier run.
        job.phase = load(i, job.digest, false, job.fresh) == Outcome::Good ? Job::Ready : Job::Done;
        if (job.phase == Job::Done) discard(job.fresh);
        return;
    }
    // In what steps the chip decodes it, the first being some rows from the middle to judge by.
    VkExtent3D top = i.extent(i.dropped);
    job.pictureWidth = top.width;
    job.pictureRows = std::max(BLOCKS, std::min(alignUp(top.height, BLOCKS), STEP_TEXELS / top.width / BLOCKS * BLOCKS));
    uint32_t middle = top.height > job.pictureRows ? (top.height - job.pictureRows) / 2 / BLOCKS * BLOCKS : 0;
    job.steps.emplace_back().push_back(Part{0, 0, middle, std::min(job.pictureRows, top.height - middle), 0});
    uint32_t at = job.pictureRows;
    for (uint32_t layer = 0; layer < i.desc.layers; layer++)
        for (uint32_t mip = 0; mip < mips; mip++) {
            uint32_t height = i.extent(i.dropped + mip).height;
            for (uint32_t y = 0; y < height;) {
                if (at + std::min(BLOCKS, height - y) > job.pictureRows) {
                    job.steps.emplace_back();
                    at = 0;
                }
                uint32_t rows = std::min(height - y, (job.pictureRows - at) / BLOCKS * BLOCKS);
                if (!rows) rows = std::min(height - y, job.pictureRows - at);
                job.steps.back().push_back({mip, layer, y, rows, at});
                y += rows;
                at += rows;
            }
        }
    int kind = smallerKind(i.format.vk);
    if (kind == 3) return;

    // Numbers as they are: no need for the chip.
    auto turned = [&](const Place& p, uint32_t y, uint32_t rows, std::vector<uint8_t>& out) {
        out.assign(data + p.offset + size_t(y) * p.row, data + p.offset + size_t(y + rows) * p.row);
        if (kind == 2)
            for (size_t k = 0; k + 3 < out.size(); k += 4) std::swap(out[k], out[k + 2]);
    };
    std::vector<uint8_t> texels;
    const Part& judged = job.steps[0][0];
    turned(job.places[0], judged.y, judged.rows, texels);
    choose(job, texels.data(), job.places[0].row, top.width, judged.rows);
    if (job.block != 255)
        for (size_t s = 1; s < job.steps.size() && !ending_; s++)
            for (auto& p : job.steps[s]) {
                size_t k = p.layer * mips + p.mip;
                turned(job.places[k], p.y, p.rows, texels);
                encodeAstc(texels.data(), job.places[k].row, i.extent(i.dropped + p.mip).width, p.rows, job.block,
                           job.shrunk.data() + job.smallPlaces[k].offset + size_t(p.y / job.block) * job.smallPlaces[k].row, &job.worst);
            }
    finishSmall(job);
}

// Finds the largest blocks that still look like it.
void Store::choose(Job& job, const uint8_t* texels, uint32_t rowPitch, uint32_t width, uint32_t rows) {
    bool large = job.image->format.block == 1;
    uint32_t step = std::max(1u, width * rows / 36 / 700);
    job.block = 255;
    for (uint32_t block : {6u, 5u, 4u}) {
        // Blocks of 4 are no smaller than what games have already, but for plain numbers.
        if (block == 4 && !large) break;
        float worst = 0;
        if (tryAstc(texels, rowPitch, width, rows, block, step, &worst) > (block == 4 ? 40 : 14) || worst > BAD_BLOCK) continue;
        job.block = block;
        break;
    }
    if (job.block != 255) job.shrunk.resize(size_t(lay(*job.image, job.block, 16, job.smallPlaces)));
}

void Store::encode(Job& job) {
    const Image& i = *job.image;
    const uint8_t* data = job.memory.mapped;
    const uint32_t row = job.pictureWidth * 4, mips = i.desc.mips - i.dropped;
    if (!job.next) {
        choose(job, data, row, job.pictureWidth, job.steps[0][0].rows);
    } else {
        for (auto& p : job.steps[job.next]) {
            size_t k = p.layer * mips + p.mip;
            encodeAstc(data + size_t(p.at) * row, row, i.extent(i.dropped + p.mip).width, p.rows, job.block,
                       job.shrunk.data() + job.smallPlaces[k].offset + size_t(p.y / job.block) * job.smallPlaces[k].row, &job.worst);
        }
    }
    job.phase = Job::Examined;
    if (job.block == 255 || ++job.next == job.steps.size()) finishSmall(job);
}

bool Store::write(Job& job) {
    const Image& i = *job.image;
    {
        Guard guard(lock_);
        if (onDisk_ + DATA + job.size * 2 > most_) return false;
    }
    ULARGE_INTEGER free;
    if (!GetDiskFreeSpaceExA(folder_.c_str(), &free, nullptr, nullptr) || free.QuadPart < job.size * 2 + (2ull << 30)) return false;
    Head head = {};
    memcpy(head.mark, MARK, sizeof MARK);
    head.format = uint32_t(i.format.vk);
    head.width = i.extent(i.dropped).width;
    head.height = i.extent(i.dropped).height;
    head.mips = i.desc.mips - i.dropped;
    head.layers = i.desc.layers;
    head.whole = job.size;
    std::string path = pathOf(job.digest), aside = path + ".new";
    {
        File file(aside, true, CREATE_ALWAYS);
        // All of it is there before it gets its name: the phone may go off at any moment.
        if (!file || !file.write(0, &head, sizeof head) || !file.write(DATA, job.memory.mapped, job.size) || !FlushFileBuffers(file.handle)) return false;
    }
    if (!MoveFileExA(aside.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) return false;
    job.onDisk = true;
    Guard guard(lock_);
    onDisk_ += DATA + job.size;
    known_[job.digest.a] = job.digest.b;
    return true;
}

// The smaller one goes behind the other, and the new image is made of it.
void Store::finishSmall(Job& job) {
    job.phase = Job::Done;
    if (ending_) return;
    // Good on the whole, but somewhere in it something is lost, like writing on a wall.
    if (job.worst > WORST_BLOCK) job.block = 255;
    {
        File file(pathOf(job.digest), true, OPEN_EXISTING);
        Head head;
        if (!file || !file.read(0, &head, sizeof head)) return;
        if (job.block != 255) {
            head.shrunk = job.shrunk.size();
            if (!file.write(DATA + alignUp<uint64_t>(head.whole, 4096), job.shrunk.data(), job.shrunk.size()) || !FlushFileBuffers(file.handle)) return;
            Guard guard(lock_);
            onDisk_ += job.shrunk.size();
        }
        head.block = job.block;
        if (!file.write(0, &head, sizeof head)) return;
    }
    job.shrunk = {};
    if (job.block == 255) return;
    shrunk_++;
    if (load(*job.image, job.digest, false, job.fresh) == Outcome::Good) job.phase = Job::Ready;
    else discard(job.fresh);
}

std::string Store::state() {
    uint64_t disk;
    {
        Guard guard(lock_);
        disk = onDisk_;
    }
    const Gpu::Account of = gpu_.account();
    char text[512];
    int length = snprintf(text, sizeof text, "taken %llu saved %llu disk %llu whole %u small %u away %u left %u back %u shrunk %u textures %llu targets %llu buffers %llu staging %llu loose %llu\n", static_cast<unsigned long long>(gpu_.taken >> 10),
                          static_cast<unsigned long long>(saved_ >> 10), static_cast<unsigned long long>(disk >> 10), counts_[Keep::Whole], counts_[Keep::Small],
                          counts_[Keep::Away], left_, back_.load(), shrunk_.load(),
                          static_cast<unsigned long long>(of.images >> 10), static_cast<unsigned long long>(of.targets >> 10), static_cast<unsigned long long>(of.buffers >> 10),
                          static_cast<unsigned long long>(of.staging >> 10), static_cast<unsigned long long>(of.loose >> 10));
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
