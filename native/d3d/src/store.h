// Keeps textures out of memory that nobody looks at, and the others small.
//
// Games load far more textures than any one picture shows, as large as a PC can take them. Each of
// them is put on the disk once, as the game hands it over, under a name made of its contents. From
// there it can be had again at any time, in this run and in the next. So one that was not drawn for a
// while leaves the memory, but for its smallest sizes, and comes back when it is drawn. Meanwhile
// threads nobody waits for make a smaller one of it in a format of phones, once and for all. One that
// comes without mips gets one, of half the size, for where it is drawn far smaller than it is. What the
// game draws into and then leaves alone waits in plain memory.
#pragma once
#include "live.h"
#include "resource.h"

#include <atomic>
#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace gd {

class Renderer;

struct Digest {
    uint64_t a = 0x243F6A8885A308D3ull, b = 0x13198A2E03707344ull;
    void add(const void* data, size_t size);
    bool operator==(const Digest& o) const { return a == o.a && b == o.b; }
};

// Contents that lie beside the image for a moment, counted as long as they are there.
struct Aside {
    std::vector<uint8_t> bytes;
    std::shared_ptr<std::atomic<int64_t>> all;
    Aside(size_t size, std::shared_ptr<std::atomic<int64_t>> count) : bytes(size), all(std::move(count)) { *all += int64_t(size); }
    ~Aside() { *all -= int64_t(bytes.size()); }
    Aside(const Aside&) = delete;
};

// One mip of one layer as the game has handed it over, row after row without gaps.
struct Handed {
    Digest digest;
    std::shared_ptr<const Aside> aside;  // null when there was no room, or no need
};

// What the store knows of an image. The recording thread's, but for what is said.
struct Keep {
    enum State : uint8_t { Whole, Small, Away } state = Whole;
    bool target = false;    // drawn into, not loaded
    uint32_t job = 0;       // the number of the one that is at it
    bool onDisk = false;    // [digest] names its contents
    std::atomic<bool> plainOnly = false;  // what it is used for cannot be had of the smaller kind
    bool wanted = false;    // about to be used
    uint8_t block = 0;      // of the smaller kind: 0 when not known, 255 when it is not worth it
    uint32_t version = 0, changes = 0;
    ULONGLONG changedAt = 0, usedAt = 0;
    ULONGLONG retryAt = 0;  // there was no memory for it
    bool failed = false;    // to come back while nobody waited: the next to need it sees to it
    // Drawn while only a part of it was there: since when without a pause, last, and in which period it was counted.
    ULONGLONG partSince = 0, partAt = 0;
    uint32_t partIn = ~0u;
    uint64_t seenUse = 0;
    VkDeviceSize size = 0;  // when whole
    Digest digest;
    std::shared_ptr<std::vector<uint8_t>> bytes;  // of a target that is away
    bool squeezed = false;                        // and whether they were made shorter
    // What the game has handed over since [partsOf], of every mip of every layer.
    std::vector<std::shared_ptr<const Handed>> parts;
    uint32_t partsOf = 0;
    // How often it did, and whether the first of it is known from an earlier run. Any thread.
    std::atomic<uint32_t> times = 0;
    std::atomic<bool> known = false;
};

// What an image is needed for.
enum class Want : uint8_t {
    Something,  // to be looked at in one picture of many: for a moment its smallest mips will do
    All,        // to be looked at, all of it
    Exact,      // to be copied, written to, or read number by number
};

class Store {
public:
    // Null when the app has named no place for it.
    static std::unique_ptr<Store> open(Gpu& gpu);
    ~Store();

    // Any thread. Whether the store may have to do with an image that was just made.
    void add(Image& image);
    void remove(Image& image);
    // Makes the image from what is on the disk, if its contents are known, and remembers them if not. Any
    // thread, before add().
    bool recognize(Image& image, const D3D11_SUBRESOURCE_DATA* data);
    // Any thread. Remembers all of one mip that is about to be written. Null when that is of no use.
    std::shared_ptr<const Handed> take(Image& image, uint32_t mip, uint32_t layer, const void* data, uint32_t rowPitch);

    // ---- The recording thread ----
    // Does a little of all that is to be done, as a part of the submission that is about to go out.
    void step(Renderer& renderer);
    // The image is about to be used, and it is not all there. True when its views have changed. If it is
    // still marked as altered after it was wanted exactly, there is no memory for it.
    bool bring(Image& image, Want want);
    // The image is drawn, and not all of it is there: for the report.
    void inPart(Image& image);
    // What was taken is in the image now, which was at version [before] until then.
    void handed(Image& image, uint32_t mip, uint32_t layer, std::shared_ptr<const Handed> part, uint32_t before);

private:
    struct Head;
    struct Fresh {
        VkImage handle = VK_NULL_HANDLE;
        Memory memory;
        Staging staging;
        std::vector<VkBufferImageCopy> copies;
        uint32_t block = 0;
    };
    enum class Outcome : uint8_t {
        Good,
        NoRoom,
        Unread,  // it could not be opened just now
        Gone,    // it is not what was written there
    };
    struct Job;
    struct Found {
        Digest name;
        uint64_t size, used;
    };

    Store(Gpu& gpu, std::string folder);
    std::string pathOf(const Digest& digest, bool sure = true) const;
    bool shrinks(const Image& image) const;
    int64_t mostAside() const;
    bool calm(ULONGLONG now) const;  // whether no burst of new textures came for a while
    bool knows(const Digest& digest);
    // [own] where a resource is being made, see Gpu::stage.
    Outcome load(const Image& image, const Digest& digest, bool whole, Fresh& out, bool own = false);
    Outcome fill(const Image& image, const std::vector<uint8_t>* bytes, bool squeezed, Fresh& out);
    bool ready(const Image& image, VkDeviceSize size, uint32_t block, Fresh& out, bool own = false);
    void put(Image& image, Fresh& fresh, Keep::State state);
    void discard(Fresh& fresh);
    void leave(Renderer& renderer, Image& image);

    void look(Renderer& renderer, ULONGLONG now);
    void start(Renderer& renderer, Image& image, ULONGLONG now);
    void startLoad(Image& image);
    bool advance(Renderer& renderer, Job& job);
    void tidy(Renderer& renderer);
    void readBack(Renderer& renderer, Job& job);
    // On threads of its own:
    void examine(Job& job);
    void choose(Job& job);
    void encode(Job& job, uint32_t place, uint32_t row, uint32_t rows);
    void finishSmall(Job& job);
    bool write(Job& job);
    bool makeRoom(uint64_t bytes);
    void forget(const Digest& digest);
    void clean();
    void confirm(const Digest& digest, bool look);
    std::string state();
    void report(ULONGLONG now);
    void retell();

    void run(bool urgent, std::function<void()> work, bool first = false);
    static DWORD WINAPI worker(void* store);
    static DWORD WINAPI loader(void* store);
    void work(bool urgent);

    Gpu& gpu_;
    const std::string folder_;
    // The chip can read the smaller format, and it is wanted just now.
    bool encodes() const { return able_ && live::now().small; }
    bool able_ = false;
    uint64_t most_ = 1ull << 30;
    VkDeviceSize least_ = 0;  // smaller ones are not worth the trouble
    ULONGLONG settle_ = 3000, idle_ = 45000;

    Mutex lock_;
    std::vector<Image*> images_;
    ULONGLONG windowAt_ = 0;                             // the second in which new textures are being counted,
    VkDeviceSize arrived_ = 0;                           // and how much of them came in it
    std::atomic<ULONGLONG> busyAt_ = 0;                  // when that was last a burst
    std::unordered_multimap<uint64_t, uint64_t> known_;  // what is on the disk: both halves of the names
    std::unordered_set<uint64_t> used_;                  // second halves of those that this run had to do with, turned round while one is at work on them
    std::deque<Found> old_;                              // from earlier runs, those not used for longest first
    uint64_t onDisk_ = 0;
    const std::shared_ptr<std::atomic<int64_t>> aside_ = std::make_shared<std::atomic<int64_t>>(0);

    std::vector<std::unique_ptr<Job>> jobs_;
    std::deque<std::pair<ULONGLONG, Digest>> unsure_;  // files that may not be on the disk in full yet
    Mutex unsureLock_;
    ULONGLONG lookedAt_ = 0, tidyAt_ = 0, hurriedAt_ = 0;
    std::atomic<ULONGLONG> reportedAt_ = 0;
    ULONGLONG shortAt_ = 0;  // when there was last no memory for one that was needed
    ULONGLONG phoneAt_ = 0;  // when the phone was last asked how much it has
    uint32_t hurried_ = 0, patience_ = 1;
    VkDeviceSize loaded_ = 0;  // in this submission
    VkDeviceSize loading_ = 0;  // of what the other thread is loading
    std::atomic<VkDeviceSize> saved_ = 0;  // what the images would take beyond what they do
    uint32_t jobsBegun_ = 0;
    std::atomic<uint32_t> counts_[3] = {}, left_ = 0;
    std::atomic<uint32_t> back_ = 0, shrunk_ = 0;

    Mutex workLock_;
    CONDITION_VARIABLE more_ = CONDITION_VARIABLE_INIT;
    std::deque<std::function<void()>> work_[2];
    std::atomic<bool> ending_ = false;
    std::vector<HANDLE> threads_;
};

}  // namespace gd
