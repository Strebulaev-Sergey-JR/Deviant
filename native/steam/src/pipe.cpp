// What waits to be told to the game. A game asks once per picture whether there is anything, so
// that has to cost nothing when there is not.
#include "steam.h"

#include <deque>
#include <memory>
#include <mutex>
#include <unordered_map>

namespace {

struct Message {
    i32 id;
    // Kept in numbers of 64 bits, as a game reads such numbers out of it.
    std::vector<u64> data;
    int size;
};
using Shared = std::shared_ptr<const Message>;

struct Pipe {
    int number;
    std::deque<Shared> queue;
    Shared current;
};

struct Done {
    Shared message;
    bool failed;
};

// A game that never listens must not fill its memory, nor one that never fetches its results.
constexpr size_t LongestQueue = 4096;
constexpr size_t MostResults = 256;

std::recursive_mutex gate;
std::vector<std::unique_ptr<Pipe>> pipes;
std::atomic<u32> waiting = 0;
int lastPipe = 0;
std::atomic<u64> lastCall = 0;
std::unordered_map<u64, Done> results;
std::deque<u64> order;

Shared pack(i32 id, const void* data, size_t size) {
    auto message = std::make_shared<Message>();
    message->id = id;
    message->size = int(size);
    message->data.resize(size / 8 + 1);
    if (size) memcpy(message->data.data(), data, size);
    return message;
}

Pipe* find(int number) {
    for (auto& pipe : pipes)
        if (pipe->number == number) return pipe.get();
    return nullptr;
}

struct CallbackMessage {
    i32 user;
    i32 id;
    void* data;
    i32 size;
};

struct CallCompletedMessage {
    u64 call;
    i32 id;
    u32 size;
};

}  // namespace

int newPipe() {
    std::lock_guard hold(gate);
    pipes.push_back(std::make_unique<Pipe>());
    return pipes.back()->number = ++lastPipe;
}

bool openPipe(int pipe) {
    std::lock_guard hold(gate);
    return find(pipe);
}

bool closePipe(int number) {
    std::lock_guard hold(gate);
    for (size_t n = 0; n < pipes.size(); n++) {
        if (pipes[n]->number != number) continue;
        waiting -= u32(pipes[n]->queue.size());
        pipes.erase(pipes.begin() + n);
        return true;
    }
    return false;
}

void tell(i32 id, const void* data, size_t size) {
    const Shared message = pack(id, data, size);
    std::lock_guard hold(gate);
    for (auto& pipe : pipes) {
        if (pipe->queue.size() >= LongestQueue) {
            pipe->queue.pop_front();
            waiting--;
        }
        pipe->queue.push_back(message);
        waiting++;
    }
}

u64 newCall() {
    // Not from one: a game may take a small number for a mistake.
    return 0x1000 + ++lastCall;
}

void finish(u64 call, i32 id, bool failed, const void* data, size_t size) {
    {
        std::lock_guard hold(gate);
        results[call] = {pack(id, data, size), failed};
        order.push_back(call);
        if (order.size() > MostResults) {
            results.erase(order.front());
            order.pop_front();
        }
    }
    tell(CallCompleted, CallCompletedMessage{call, id, u32(size)});
}

bool callDone(u64 call, bool* failed) {
    std::lock_guard hold(gate);
    const auto found = results.find(call);
    if (failed) *failed = found != results.end() && found->second.failed;
    return found != results.end();
}

bool callResult(u64 call, void* into, int size, i32 id, bool* failed) {
    std::lock_guard hold(gate);
    const auto found = results.find(call);
    if (found == results.end()) return false;
    const Message& message = *found->second.message;
    if (message.id != id || size < 0) return false;
    if (failed) *failed = found->second.failed;
    if (into) {
        memset(into, 0, size_t(size));
        memcpy(into, message.data.data(), size_t(std::min(size, message.size)));
    }
    return true;
}

extern "C" {

bool Steam_BGetCallback(int number, CallbackMessage* into) {
    if (!waiting.load(std::memory_order_relaxed)) return false;
    std::lock_guard hold(gate);
    Pipe* pipe = find(number);
    if (!pipe || pipe->queue.empty()) return false;
    pipe->current = std::move(pipe->queue.front());
    pipe->queue.pop_front();
    waiting--;
    into->user = 1;
    into->id = pipe->current->id;
    into->data = const_cast<u64*>(pipe->current->data.data());
    into->size = pipe->current->size;
    return true;
}

void Steam_FreeLastCallback(int number) {
    std::lock_guard hold(gate);
    if (Pipe* pipe = find(number)) pipe->current.reset();
}

bool Steam_GetAPICallResult(int, u64 call, void* into, int size, int id, bool* failed) {
    return callResult(call, into, size, id, failed);
}
}
