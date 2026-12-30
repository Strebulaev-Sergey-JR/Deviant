// The graphics chip: the Vulkan device, its memory, and what is known of how far it has got.
#pragma once
#include "vk.h"

#include <atomic>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace gd {

class Mutex {
public:
    void lock() { AcquireSRWLockExclusive(&lock_); }
    void unlock() { ReleaseSRWLockExclusive(&lock_); }
    SRWLOCK* native() { return &lock_; }

private:
    SRWLOCK lock_ = SRWLOCK_INIT;
};
class Guard {
public:
    explicit Guard(Mutex& m) : m_(m) { m_.lock(); }
    ~Guard() { m_.unlock(); }
    Guard(const Guard&) = delete;

private:
    Mutex& m_;
};

struct Chunk;
class Store;

struct Memory {
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkDeviceSize offset = 0, size = 0;
    uint8_t* mapped = nullptr;
    Chunk* chunk = nullptr;
    bool coherent = true;
    bool target = false;  // of an image that is drawn into
};

enum class Use : uint8_t { Image, Upload, Readback };

struct Chunk {
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkDeviceSize size = 0;
    uint8_t* mapped = nullptr;
    uint32_t type = 0;
    Use use = Use::Image;
    std::map<VkDeviceSize, VkDeviceSize> free;  // from an offset to a length
    VkDeviceSize used = 0;
    bool alone = false;  // made for one resource, and gone with it
    bool little = false;  // of textures too small to be put away or moved
    bool leaving = false;  // about to be emptied: nothing new goes here
    ULONGLONG emptySince = 0;
    // All of it as one buffer, once there are places for buffers in it.
    VkBuffer buffer = VK_NULL_HANDLE;
    uint64_t serial = 0;
};

struct Slab;
struct Shelf;

// Where the contents of a buffer are at present.
struct Slice {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceSize offset = 0;
    uint8_t* mapped = nullptr;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    uint64_t serial = 0;  // of [buffer], whose handle another may have when it is gone
    Slab* slab = nullptr;
    uint32_t place = 0;
    bool operator==(const Slice& o) const { return serial == o.serial && offset == o.offset; }
};

// Several places of one size next to each other.
struct Slab {
    Memory memory;
    uint32_t count = 1, out = 0;   // of places, and of those that are not free
    std::vector<uint32_t> free;
    Shelf* shelf = nullptr;        // none for a place that stays with its buffer
    size_t index = 0;
    ULONGLONG idleSince = 0;
};

// All places of one size, for buffers that are written anew all the time. Every buffer of that size takes
// from here and gives back to here: hardly ever are all of them written anew at once.
struct Shelf {
    Shelf(VkDeviceSize stride, Use use) : stride(stride), use(use) {}
    const VkDeviceSize stride;
    const Use use;
    Mutex lock;
    std::vector<std::unique_ptr<Slab>> slabs;
    size_t first = 0;   // all before this one are full, so that the last ones empty
    struct Retired {
        Slab* slab;
        uint32_t place;
        uint64_t submission;
    };
    std::deque<Retired> retired;
};

// A block of the context's work is copied from by commands of the recording thread, or by early ones
// that go out no later than the submission they are numbered with. One of resources that are being made
// is copied from by early commands alone, which may go out by themselves: it counts in the numbers of
// those sends, so that it is free again while nothing is submitted.
struct StagingBlock {
    VkBuffer buffer = VK_NULL_HANDLE;
    Memory memory;
    VkDeviceSize size = 0, used = 0;
    std::atomic<uint32_t> held = 0;
    std::atomic<uint64_t> submission = 0;  // the last that may copy from it
    const std::atomic<uint64_t>* counter = nullptr;  // [recording], or the number of the last early send
    uint64_t ahead = 0;                              // what to add to it for the one that is being put together
    bool own = false;                                // of resources being made
};

// A piece of memory that the processor fills and the graphics chip copies from, once. The block it
// is a part of waits until every such piece is let go of and the chip is done.
class Staging {
public:
    Staging() = default;
    Staging(StagingBlock* block, VkDeviceSize at) : buffer(block->buffer), offset(at), mapped(block->memory.mapped + at), block_(block) { block_->held++; }
    Staging(const Staging& o) : buffer(o.buffer), offset(o.offset), mapped(o.mapped), block_(o.block_) {
        if (block_) block_->held++;
    }
    Staging(Staging&& o) noexcept : buffer(o.buffer), offset(o.offset), mapped(o.mapped), block_(std::exchange(o.block_, nullptr)) {}
    Staging& operator=(Staging o) noexcept {
        std::swap(buffer, o.buffer);
        std::swap(offset, o.offset);
        std::swap(mapped, o.mapped);
        std::swap(block_, o.block_);
        return *this;
    }
    ~Staging() {
        if (!block_) return;
        // Whatever copies from it has been recorded by now, so it goes out with what is being put together
        // at the latest. A block of resources being made is let go of under the lock of the early commands.
        const uint64_t last = *block_->counter + block_->ahead;
        uint64_t known = block_->submission;
        while (known < last && !block_->submission.compare_exchange_weak(known, last)) {}
        block_->held--;
    }

    // Lets go of a piece that nothing was ever recorded to copy from, without tying its block to a submission.
    void unused() {
        if (block_) std::exchange(block_, nullptr)->held--;
    }

    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceSize offset = 0;
    uint8_t* mapped = nullptr;

private:
    StagingBlock* block_ = nullptr;
};

struct Caps {
    VkPhysicalDeviceProperties properties = {};
    VkPhysicalDeviceVulkan12Properties properties12 = {};
    VkPhysicalDeviceMemoryProperties memory = {};
    VkPhysicalDeviceFeatures features = {};
    bool pipelineLibrary = false, transformFeedback = false, customBorder = false, readsBlocks = false, depthClip = false, maintenance5 = false;
    bool drawParameters = false, stencilExport = false, robustness2 = false, attributeDivisor = false, layerFromVertex = false;
    bool samplerMinMax = false, mirrorClamp = false, pipelineCacheControl = false, conservative = false;
    // Passes may lack what a pipeline was made to draw into, and pictures of the screen be seen in another format.
    bool unusedAttachments = false, mutableScreen = false;
    bool tellsWhenSeen = false;  // when a picture was first on the screen
};

// The way to the chip. All devices of a program go by the same one, so that a picture of one of
// them can be shown by another.
struct Connection {
    ~Connection();
    bool open();

    Vk vk;
    Caps caps;
    VkInstance instance = VK_NULL_HANDLE;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    Mutex queueLock;

private:
    bool createInstance();
    bool createDevice();
};

// Threads and locks. The game's threads make resources; the one among them that has the context goes by
// the recording thread, which alone submits to [timeline]. Locks are taken in this order, never back:
//
//   uploadLock_  one resource at a time asks for room; no other lock of Gpu is held on entry
//   sendLock_    from taking the early commands until they are submitted, so that they go out in order
//   earlyLock_   the early commands, and what of staging they copy from
//   stagingLock_ the staging blocks
//   memoryLock_  the chip's memory
//
// [queueLock] is taken under sendLock_ and takes nothing. garbageLock_ is held for no call. The recording
// thread never takes uploadLock_ to submit, so one that waits under it for the chip waits for nothing but
// what has been submitted. Every wait for room has an end: after it things go on without the room.
class Gpu : public std::enable_shared_from_this<Gpu> {
public:
    static std::shared_ptr<Gpu> create();
    explicit Gpu(std::shared_ptr<Connection> connection);
    ~Gpu();

private:
    std::shared_ptr<Connection> connection_;

public:
    const Vk& vk;
    const Caps& caps;
    const VkInstance instance;
    const VkPhysicalDevice physical;
    const VkDevice device;
    const VkQueue queue;
    Mutex& queueLock;
    VkPipelineCache pipelineCache = VK_NULL_HANDLE;
    std::atomic<bool> lost = false;
    // Sets it, and says so the first time.
    void gone(const char* how, int result);
    // Whether there are images that other devices see as well.
    std::atomic<bool> shares = false;
    // The phone has hardly any memory to spare, as the store of textures last found it.
    std::atomic<bool> tight = false;
    // ---- Room for what is in memory only until the chip has copied or finished it ----
    // Staging and what waits to be freed is kept below this: a game that loads may hand over hundreds of
    // megabytes between two pictures, or without any.
    static VkDeviceSize stagingCap();
    // The most staging there has been in the program, since it was last asked for [anew].
    static inline std::atomic<uint64_t> stagingPeak = 0;
    // For the context, which has the recording thread submit. Whether it is time to, and whether there is
    // no room for [more] until the chip is done with some of what was sent for that reason.
    bool due(VkDeviceSize more) const;
    bool full(VkDeviceSize more) const { return !lost && beyondStuck(more) > cap_; }
    bool awaitable() const { return roomPending_; }
    void asked() { fresh_ = 0; }
    // The recording thread: it has submitted for room, and it waits for the oldest such submissions.
    void sentForRoom();
    void awaitRoom(VkDeviceSize more);
    // For what makes a resource, on any thread, with no lock held: room for [more] bytes of staging, which
    // are spoken for until released. Sends the early commands by themselves where that frees some.
    void reserve(VkDeviceSize more);
    void released(VkDeviceSize more) { reserved_ -= more; }

    // ---- Memory ----
    // Unless it may [grow], only what is there already is given out.
    bool allocate(const VkMemoryRequirements& needs, Use use, bool alone, VkImage image, Memory& out, bool grow = true);
    void release(const Memory& memory);
    // Has a piece emptied that is partly empty and holds only what is [ours], by how much of each piece
    // that is: it takes nothing new until it is gone or told to [stay].
    Chunk* clearOut(const std::map<Chunk*, VkDeviceSize>& ours);
    Chunk* leaving();
    void stay();
    bool createBuffer(VkDeviceSize size, VkBufferUsageFlags usage, Use use, VkBuffer& buffer, Memory& memory);
    // Of all devices in the program.
    static inline std::atomic<uint64_t> taken = 0;

    // ---- Places for buffers ----
    // One that stays for as long as its buffer does.
    bool place(VkDeviceSize size, Use use, Slice& out);
    // One for contents that are written anew now and then. Any thread.
    Shelf& shelf(VkDeviceSize size, Use use);
    bool fresh(Shelf& shelf, Slice& out);
    // Takes back either, for when the chip is done with [submission].
    void retire(const Slice& slice, uint64_t submission);
    // Tells apart what the driver may give the same handle to, one after the other.
    uint64_t serial() { return serials_.fetch_add(1, std::memory_order_relaxed); }

    // Where textures go that nobody looks at. Null when they stay.
    std::unique_ptr<Store> store;
    // Held while an image becomes another one, and while a view of it is made.
    Mutex viewsLock;

    // ---- Progress ----
    // Every submission has a number. Work that is being put together now will go out as [recording].
    std::atomic<uint64_t> recording = 1;
    VkSemaphore timeline = VK_NULL_HANDLE;
    uint64_t completed();
    // A submission that failed: nothing more is sent.
    void refused(VkResult result);
    bool wait(uint64_t submission);

    // Runs [free] once the chip has finished everything recorded until now; it gives back [bytes].
    void later(std::function<void()> free, VkDeviceSize bytes = 0);
    void collect();
    // Waits for everything, and then frees everything.
    void finish();

    // ---- Work that goes ahead of the rest of a submission ----
    // Holds the lock of the early commands while [use] writes to them.
    template <class F>
    void early(F use) {
        Guard guard(earlyLock_);
        if (VkCommandBuffer commands = earlyCommands()) use(commands);
    }
    bool hasEarly() {
        Guard guard(earlyLock_);
        return early_;
    }
    // Has the chip do something at once, and waits for it.
    bool now(const std::function<void(VkCommandBuffer)>& use);
    // The early commands so far, finished, or null, and the number with which to signal [earlyTimeline]
    // once they are through; called when submitting, with sendLock() held until that is done.
    VkCommandBuffer takeEarly(uint64_t& number);
    Mutex& sendLock() { return sendLock_; }
    VkSemaphore earlyTimeline = VK_NULL_HANDLE;
    // Called by the recording thread after it has submitted [early], the number of the early commands in it or 0.
    void submitted(uint64_t early);
    // A block [own] is one of a resource being made: only early commands may copy from it, and it has to be
    // let go of while they are held.
    Staging stage(VkDeviceSize size, VkDeviceSize alignment, bool own = false);

    // Of sets alike there is one layout, so that what one shader looks at stays bound for the next.
    VkDescriptorSetLayout setLayout(VkShaderStageFlags stages, const std::vector<VkDescriptorType>& types);

    // What the memory is taken for, for the app's report.
    struct Account {
        VkDeviceSize images = 0, targets = 0, buffers = 0, staging = 0, loose = 0;
        // Of the buffers: those that stay where they are, those written anew all the time and those for
        // reading back. And all that waits for the chip before it is freed.
        VkDeviceSize fixed = 0, changing = 0, readback = 0, waiting = 0;
        // Staging as it was left when last some was freed, and the most there was.
        VkDeviceSize stagingLeft = 0, stagingMost = 0;
        uint32_t gaveUp = 0;  // waits for room that came to their end
        uint64_t quiet = 0;   // milliseconds since the last submission
        // Of what is loose: in pieces of textures, in pieces of buffers, and in places of one size.
        VkDeviceSize looseImages = 0, looseBuffers = 0, looseShelves = 0;
    };
    Account account();
    std::atomic<uint64_t> targets = 0;

    struct CommandPool {
        VkCommandPool pool = VK_NULL_HANDLE;
        VkCommandBuffer buffer = VK_NULL_HANDLE;
        uint64_t submission = 0;
        uint32_t uses = 0;
    };
    // A command buffer that has begun; it is used again once its submission is over.
    VkCommandBuffer begin(std::deque<CommandPool>& pools) { return begin(pools, completed(), recording); }

    // Keeps what the driver has made of shaders for the next run. Takes a while: not for a thread that draws.
    void savePipelines();
    std::atomic<uint32_t> newPipelines = 0;

private:
    void loadPipelines();
    // One whose submission is over once [done] has reached it is taken again, a new one is marked [mark].
    VkCommandBuffer begin(std::deque<CommandPool>& pools, uint64_t done, uint64_t mark);
    VkCommandBuffer earlyCommands();
    uint64_t earlyCompleted();
    // Submits the early commands alone. False when there are none.
    bool sendEarly();
    bool waitFor(VkSemaphore semaphore, uint64_t value);
    // Frees the staging blocks that are done with, but for so many [spares].
    void reclaim(size_t spares);
    int memoryType(uint32_t allowed, Use use) const;
    void drop(const Chunk& c);
    // Gives back what has been empty for a while.
    void giveBack();
    void closeMemory();
    VkBuffer createWide(VkDeviceSize size) const;
    void measureWide();
    bool wide(VkDeviceSize size, Use use, Memory& out);
    Slice sliceOf(Slab& s, uint32_t place, VkDeviceSize stride) const;
    void takeBack(Shelf& shelf);

    Mutex memoryLock_;
    std::vector<std::unique_ptr<Chunk>> chunks_;
    // What a buffer over a whole piece needs, and what it needs beyond its own length.
    VkMemoryRequirements wide_ = {};
    VkDeviceSize wideRest_ = 0;
    std::atomic<uint64_t> serials_ = 1;

    Mutex shelvesLock_;
    std::map<std::pair<Use, VkDeviceSize>, std::unique_ptr<Shelf>> shelves_;
    ULONGLONG shelvesAt_ = 0;
    struct Parted {
        uint64_t submission;
        std::unique_ptr<Slab> slab;
    };
    std::deque<Parted> parted_;

    std::atomic<uint64_t> completed_ = 0;

    struct Garbage {
        uint64_t submission;
        VkDeviceSize bytes;
        std::function<void()> free;
    };
    Mutex garbageLock_;
    std::deque<Garbage> garbage_;

    Mutex earlyLock_;
    std::deque<CommandPool> earlyPools_;
    VkCommandBuffer early_ = VK_NULL_HANDLE;

    Mutex setLayoutsLock_;
    std::map<std::pair<VkShaderStageFlags, std::vector<VkDescriptorType>>, VkDescriptorSetLayout> setLayouts_;

    Mutex stagingLock_;
    std::vector<std::unique_ptr<StagingBlock>> staging_;
    StagingBlock* filling_[2] = {};  // of the context's work, and of resources being made
    static constexpr VkDeviceSize STAGING_BLOCK = 4 << 20;
    std::atomic<ULONGLONG> stagedAt_ = 0;  // when a piece was last staged

    Mutex uploadLock_;
    Mutex sendLock_;
    std::atomic<uint64_t> earlySent_ = 0;       // early sends that were taken, under earlyLock_
    std::atomic<uint64_t> earlySubmitted_ = 0;  // and of those, the last that the queue has
    const VkDeviceSize cap_ = stagingCap();
    std::atomic<VkDeviceSize> staged_ = 0, waiting_ = 0, stagingLeft_ = 0, stagingMost_ = 0;
    std::atomic<VkDeviceSize> stuck_ = 0;     // of both, what submitting and waiting did not free
    VkDeviceSize beyondStuck(VkDeviceSize more) const {
        const VkDeviceSize pending = staged_ + waiting_, stuck = stuck_;
        return (pending > stuck ? pending - stuck : 0) + more;
    }
    std::atomic<VkDeviceSize> fresh_ = 0;     // new of both since the last submission
    std::atomic<VkDeviceSize> freshOwn_ = 0;  // staging of resources being made since the last early send
    std::atomic<VkDeviceSize> reserved_ = 0;
    std::atomic<uint32_t> gaveUp_ = 0;
    std::atomic<ULONGLONG> submittedAt_ = GetTickCount64();
    std::deque<uint64_t> roomSent_;  // the recording thread's
    std::atomic<bool> roomPending_ = false;

    size_t savedSize_ = 0;
};

// Room for staging that a resource being made is about to take, for as long as this is there.
class Room {
public:
    Room(Gpu& gpu, VkDeviceSize size) : gpu_(gpu), size_(size) {
        if (size_) gpu_.reserve(size_);
    }
    ~Room() {
        if (size_) gpu_.released(size_);
    }
    Room(const Room&) = delete;

private:
    Gpu& gpu_;
    const VkDeviceSize size_;
};

// The file for this program in the folder for shaders, or nothing where there is no such folder.
std::string keptPath(const char* ending);
std::vector<char> readWhole(const std::string& path);
// Written aside and then put in place: a game may be ended at any moment.
bool writeWhole(const std::string& path, const std::vector<char>& data);

constexpr VkBufferUsageFlags ALL_BUFFER_USES =
    VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_UNIFORM_TEXEL_BUFFER_BIT |
    VK_BUFFER_USAGE_STORAGE_TEXEL_BUFFER_BIT | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
    VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT;

template <class T>
constexpr T alignUp(T value, T to) {
    return (value + to - 1) / to * to;
}

}  // namespace gd
