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
    bool leaving = false;  // about to be emptied: nothing new goes here
    ULONGLONG emptySince = 0;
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

    // ---- Memory ----
    bool allocate(const VkMemoryRequirements& needs, Use use, bool alone, VkImage image, Memory& out);
    void release(const Memory& memory);
    // A piece that is mostly empty and holds only what is [ours], by how much of each piece that is. It
    // takes nothing new until this is asked again.
    Chunk* sparsest(const std::map<Chunk*, VkDeviceSize>& ours);
    bool createBuffer(VkDeviceSize size, VkBufferUsageFlags usage, Use use, VkBuffer& buffer, Memory& memory);
    // Of all devices in the program.
    static inline std::atomic<uint64_t> taken = 0;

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

    // What the memory is taken for, for the app's report.
    struct Account {
        VkDeviceSize images = 0, targets = 0, buffers = 0, staging = 0, loose = 0;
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
    VkDeviceSize pieceOf(uint32_t type, Use use) const;

    Mutex memoryLock_;
    std::vector<std::unique_ptr<Chunk>> chunks_;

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
