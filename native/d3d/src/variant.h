// A pixel shader for as long as some of the game's numbers are nothing or one. Games write one shader for
// many looks and switch parts of it off with such numbers: the chip still looks at the textures of these
// parts and works out what nothing comes of. So a shader is watched for a while with the numbers it is drawn
// with. Where it would be much shorter were they fixed, another is made in which they are, and that one is
// drawn with whenever they are the same again. Nobody waits for it. Textures of a single colour are such
// numbers too: games give small white ones to shaders where they have no texture for them.
#pragma once
#include "pipeline.h"

#include <algorithm>
#include <atomic>

namespace gd {

struct Variant {
    struct Number {
        const Binding* of;
        uint32_t at, bits;       // in bytes from the first the shader sees
    };
    std::vector<Number> numbers;
    std::vector<Settled> settled;   // the same as the shaders know them
    uint32_t cost;
    Ref<ShaderCode> code;
};

class Variants {
public:
    static constexpr uint32_t MOST = 3, MOST_NUMBERS = 8, TRIES = 12, FIRST = 64;

    // For the recording thread, when it is time to look again: [value] gives a number of the game's, or
    // false when it is not known.
    template <class Value>
    void study(ShaderCode& of, Pipelines& pipelines, Value value);

    // Where the shader takes its numbers from, once that is known.
    const std::vector<Settled>* places() const { return found_ && !busy_.load(std::memory_order_acquire) ? &places_ : nullptr; }

    std::atomic<uint32_t> made = 0;       // how many of these there are
    Variant all[MOST];
    uint32_t draws = 0, next = FIRST;     // the recording thread's

private:
    void find(ShaderCode& of);
    void make(ShaderCode& of, std::vector<Settled> numbers);

    std::atomic<bool> busy_ = false;      // a worker has the rest
    bool found_ = false;
    std::vector<Settled> places_;         // where it takes its numbers from
    std::vector<std::vector<Settled>> tried_;
};

template <class Value>
void Variants::study(ShaderCode& of, Pipelines& pipelines, Value value) {
    if (busy_.load(std::memory_order_acquire)) return;
    next = draws;
    if (!found_) {
        found_ = busy_ = true;
        pipelines.add([this, of = Ref<ShaderCode>(&of)] { find(*of); }, Haste::Idle);
        return;
    }
    next = tried_.size() < TRIES && made < MOST && !places_.empty() && draws < 1u << 24 ? draws + std::max(FIRST, draws / 2) : ~0u;
    if (next == ~0u) return;
    std::vector<Settled> numbers;
    for (Settled s : places_) {
        const Binding& b = of.info.bindings[s.binding];
        if (!value(b, s.place * 4, s.bits)) continue;
        // Nothing, one, or a small whole number that says which of several ways to go. Of a texture anything will do.
        if (b.kind == Binding::Kind::Texture || s.bits <= 15 || s.bits == 0x3F800000) numbers.push_back(s);
    }
    if (numbers.empty() || std::find(tried_.begin(), tried_.end(), numbers) != tried_.end()) return;
    tried_.push_back(numbers);
    busy_ = true;
    pipelines.add([this, of = Ref<ShaderCode>(&of), numbers = std::move(numbers)] { make(*of, numbers); }, Haste::Idle);
}

}  // namespace gd
