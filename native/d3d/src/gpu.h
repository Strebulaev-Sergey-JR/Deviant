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

struct StagingBlock {
    VkBuffer buffer = VK_NULL_HANDLE;
    Memory memory;
    VkDeviceSize size = 0, used = 0;
    std::atomic<uint32_t> held = 0;
    std::atomic<uint64_t> submission = 0;  // the last that may copy from it
    const std::atomic<uint64_t>* recording = nullptr;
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
        // Commands that go ahead of the rest may miss the submission that is just being sent.
        block_->submission = *block_->recording + 1;
        block_->held--;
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
    // Whether there are images that other devices see as well.
    std::atomic<bool> shares = false;
    // The phone has hardly any memory to spare, as the store of textures last found it.
    std::atomic<bool> tight = false;
    // What is in memory only until the chip has copied it.
    VkDeviceSize staged() {
        Guard guard(stagingLock_);
        VkDeviceSize all = 0;
        for (auto& b : staging_) all += b->size;
        return all;
    }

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
    bool wait(uint64_t submission);

    // Runs [free] once the chip has finished everything recorded until now.
    void later(std::function<void()> free);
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
    // The early commands so far, finished, or null; called when submitting.
    VkCommandBuffer takeEarly();
    Staging stage(VkDeviceSize size, VkDeviceSize alignment);

    // Of sets alike there is one layout, so that what one shader looks at stays bound for the next.
    VkDescriptorSetLayout setLayout(VkShaderStageFlags stages, const std::vector<VkDescriptorType>& types);

    // What the memory is taken for, for the app's report.
    struct Account {
        VkDeviceSize images = 0, targets = 0, buffers = 0, staging = 0, loose = 0;
        // Of what is loose: in pieces of textures, in pieces of buffers, and in places of one size.
        VkDeviceSize looseImages = 0, looseBuffers = 0, looseShelves = 0;
    };
    Account account();
    std::atomic<uint64_t> targets = 0;

    struct CommandPool {
        VkCommandPool pool = VK_NULL_HANDLE;
        VkCommandBuffer buffer = VK_NULL_HANDLE;
        uint64_t submission = 0;
    };
    // A command buffer that has begun; it is used again once its submission is over.
    VkCommandBuffer begin(std::deque<CommandPool>& pools);

    // Keeps what the driver has made of shaders for the next run. Takes a while: not for a thread that draws.
    void savePipelines();
    std::atomic<uint32_t> newPipelines = 0;

private:
    void loadPipelines();
    VkCommandBuffer earlyCommands();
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
    StagingBlock* filling_ = nullptr;
    static constexpr VkDeviceSize STAGING_BLOCK = 4 << 20;

    size_t savedSize_ = 0;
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
