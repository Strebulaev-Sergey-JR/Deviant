#include "stream.h"

#include "meter.h"

namespace gd {

CommandQueue::CommandQueue(Renderer& renderer) : renderer_(renderer) {
    thread_ = CreateThread(nullptr, 1 << 20, thread, this, 0, nullptr);
    if (!thread_) return;
    SetThreadPriority(thread_, THREAD_PRIORITY_ABOVE_NORMAL);
    SetThreadDescription(thread_, L"gd-record");
}

CommandQueue::~CommandQueue() {
    {
        Guard guard(lock_);
        ending_ = true;
    }
    WakeAllConditionVariable(&more_);
    WaitForSingleObject(thread_, INFINITE);
    CloseHandle(thread_);
}

std::unique_ptr<CommandChunk> CommandQueue::fresh() {
    {
        Guard guard(lock_);
        if (!spare_.empty()) {
            auto chunk = std::move(spare_.back());
            spare_.pop_back();
            return chunk;
        }
    }
    return std::make_unique<CommandChunk>();
}

uint64_t CommandQueue::send(std::unique_ptr<CommandChunk> chunk) {
    uint64_t ticket;
    {
        Guard guard(lock_);
        // A game far ahead of this thread would only fill memory and add delay.
        while (chunks_.size() >= 64) SleepConditionVariableSRW(&done_, lock_.native(), INFINITE, 0);
        ticket = chunk->ticket = ++sent_;
        chunks_.push_back(std::move(chunk));
    }
    WakeConditionVariable(&more_);
    return ticket;
}

void CommandQueue::wait(uint64_t ticket) {
    if (finished(ticket)) return;
    Guard guard(lock_);
    while (!finished(ticket)) SleepConditionVariableSRW(&done_, lock_.native(), INFINITE, 0);
}

DWORD WINAPI CommandQueue::thread(void* self) {
    static_cast<CommandQueue*>(self)->loop();
    return 0;
}

void CommandQueue::loop() {
    lock_.lock();
    while (true) {
        if (chunks_.empty() && !ending_) {
            const meter::Span span(meter::Idle);
            while (chunks_.empty() && !ending_) SleepConditionVariableSRW(&more_, lock_.native(), INFINITE, 0);
        }
        if (chunks_.empty()) break;
        auto chunk = std::move(chunks_.front());
        chunks_.pop_front();
        lock_.unlock();
        chunk->run(renderer_);
        chunk->clear();
        lock_.lock();
        finished_.store(chunk->ticket, std::memory_order_release);
        if (spare_.size() < 16) spare_.push_back(std::move(chunk));
        WakeAllConditionVariable(&done_);
    }
    lock_.unlock();
}

}  // namespace gd
