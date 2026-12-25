// Keeps textures out of memory that nobody looks at, and the others small.
//
// Games load far more textures than any one picture shows, as large as a PC can take them. Each of
// them is read back once, when it has stopped changing, and put on the disk under a name made of its
// contents. From there it can be had again at any time, in this run and in the next. So one that was
// not drawn for a while leaves the memory, but for its smallest sizes, and comes back when it is
// drawn. Meanwhile a thread nobody waits for makes a smaller one of it in a format of phones, once
// and for all. What the game draws into and then leaves alone waits in plain memory, compressed.
#pragma once
#include "resource.h"

#include <atomic>
#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>

namespace gd {

class Renderer;

struct Digest {
    uint64_t a = 0x243F6A8885A308D3ull, b = 0x13198A2E03707344ull;
    void add(const void* data, size_t size);
    bool operator==(const Digest& o) const { return a == o.a && b == o.b; }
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
    uint64_t seenUse = 0;
    VkDeviceSize size = 0;  // when whole
    Digest digest;
    std::shared_ptr<std::vector<uint8_t>> bytes;  // of a target that is away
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
    // Makes the image from what is on the disk, if its contents are known. Any thread, before add().
    bool recognize(Image& image, const D3D11_SUBRESOURCE_DATA* data);

    // ---- The recording thread ----
    // Does a little of all that is to be done, as a part of the submission that is about to go out.
    void step(Renderer& renderer);
    // The image is about to be used, and it is not all there. True when its views have changed. If it is
    // still marked as altered after it was wanted exactly, there is no memory for it.
    bool bring(Image& image, Want want);

private:
    struct Head;
    struct Fresh {
        VkImage handle = VK_NULL_HANDLE;
        Memory memory;
        Staging staging;
        std::vector<VkBufferImageCopy> copies;
        uint32_t block = 0;
    };
    enum class Outcome : uint8_t { Good, NoRoom, Gone };
    struct Part {
        uint32_t mip, layer, y, rows, at;  // [at]: the row in the picture for decoding
    };
    struct Job;

    Store(Gpu& gpu, std::string folder);
    std::string pathOf(const Digest& digest) const;
    bool shrinks(const Image& image) const;
    Outcome load(const Image& image, const Digest& digest, bool whole, Fresh& out);
    Outcome fill(const Image& image, const std::vector<uint8_t>& bytes, Fresh& out);
    void put(Image& image, Fresh& fresh, Keep::State state);
    void discard(Fresh& fresh);
    void leave(Renderer& renderer, Image& image);

    void look(Renderer& renderer, ULONGLONG now);
    void start(Renderer& renderer, Image& image, ULONGLONG now);
    void startLoad(Image& image);
    bool advance(Renderer& renderer, Job& job);
    void tidy(Renderer& renderer);
    void readBack(Renderer& renderer, Job& job);
    void decode(Renderer& renderer, Job& job);
    // On a thread of its own:
    void examine(Job& job);
    void encode(Job& job);
    void finishSmall(Job& job);
    void choose(Job& job, const uint8_t* texels, uint32_t rowPitch, uint32_t width, uint32_t rows);
    bool write(Job& job);
    void clean();
    std::string state();
    void report(ULONGLONG now);

    void run(bool urgent, std::function<void()> work);
    static DWORD WINAPI worker(void* store);
    static DWORD WINAPI loader(void* store);
    void work(bool urgent);

    Gpu& gpu_;
    const std::string folder_;
    bool encodes_ = false;
    uint64_t most_ = 1ull << 30;
    VkDeviceSize least_ = 0;  // smaller ones are not worth the trouble
    ULONGLONG settle_ = 3000, idle_ = 45000;

    Mutex lock_;
    std::vector<Image*> images_;
    std::unordered_map<uint64_t, uint64_t> known_;  // what is on the disk: both halves of the names
    uint64_t onDisk_ = 0;

    std::vector<std::unique_ptr<Job>> jobs_;
    ULONGLONG lookedAt_ = 0, reportedAt_ = 0, tidiedAt_ = 0;
    uint32_t hurried_ = 0, patience_ = 1;
    VkDeviceSize loaded_ = 0;  // in this submission
    VkDeviceSize saved_ = 0;   // what the images would take beyond what they do
    uint32_t calm_ = 0, jobsBegun_ = 0;
    uint32_t counts_[3] = {}, left_ = 0;
    std::atomic<uint32_t> back_ = 0, shrunk_ = 0;

    Mutex workLock_;
    CONDITION_VARIABLE more_ = CONDITION_VARIABLE_INIT;
    std::deque<std::function<void()>> work_[2];
    std::atomic<bool> ending_ = false;
    std::vector<HANDLE> threads_;
};

}  // namespace gd
