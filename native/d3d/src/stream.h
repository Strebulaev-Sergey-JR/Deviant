// Carries what a game asks for to the thread that records it for Vulkan.
#pragma once
#include "gpu.h"

#include <new>

namespace gd {

class Renderer;

class Command {
public:
    virtual ~Command() = default;
    virtual void run(Renderer& r) = 0;
    Command* next = nullptr;
};

// A stretch of commands, one behind another in memory.
class CommandChunk {
public:
    CommandChunk() = default;
    CommandChunk(const CommandChunk&) = delete;
    ~CommandChunk() { clear(); }

    // False when it is full.
    template <class F>
    bool add(F&& f) {
        struct Holder final : Command {
            explicit Holder(F&& f) : f(std::forward<F>(f)) {}
            void run(Renderer& r) override { f(r); }
            std::decay_t<F> f;
        };
        static_assert(sizeof(Holder) <= SIZE);
        size_t at = alignUp(used_, alignof(Holder));
        if (at + sizeof(Holder) > SIZE) return false;
        Command* c = new (data_ + at) Holder(std::forward<F>(f));
        used_ = at + sizeof(Holder);
        (last_ ? last_->next : first_) = c;
        last_ = c;
        return true;
    }

    void run(Renderer& r) {
        for (Command* c = first_; c; c = c->next) c->run(r);
    }
    void clear() {
        for (Command* c = first_; c;) {
            Command* next = c->next;
            c->~Command();
            c = next;
        }
        first_ = last_ = nullptr;
        used_ = 0;
    }
    size_t used() const { return used_; }

    uint64_t ticket = 0;

private:
    static constexpr size_t SIZE = 32 << 10;
    alignas(16) uint8_t data_[SIZE];
    size_t used_ = 0;
    Command *first_ = nullptr, *last_ = nullptr;
};

// The recording thread and the way to it.
class CommandQueue {
public:
    explicit CommandQueue(Renderer& renderer);
    ~CommandQueue();

    std::unique_ptr<CommandChunk> fresh();
    // Returns the ticket by which to wait for it.
    uint64_t send(std::unique_ptr<CommandChunk> chunk);
    uint64_t lastSent() const { return sent_; }
    bool finished(uint64_t ticket) const { return finished_.load(std::memory_order_acquire) >= ticket; }
    void wait(uint64_t ticket);
    bool idle() const { return finished_.load(std::memory_order_relaxed) == sent_; }

private:
    static DWORD WINAPI thread(void* self);
    void loop();

    Renderer& renderer_;
    Mutex lock_;
    CONDITION_VARIABLE more_ = CONDITION_VARIABLE_INIT, done_ = CONDITION_VARIABLE_INIT;
    std::deque<std::unique_ptr<CommandChunk>> chunks_;
    std::vector<std::unique_ptr<CommandChunk>> spare_;
    uint64_t sent_ = 0;
    std::atomic<uint64_t> finished_ = 0;
    bool ending_ = false;
    HANDLE thread_ = nullptr;
};

}  // namespace gd
