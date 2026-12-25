// A shader of Direct3D 9, or the lack of one, and what was made of it so far: other state is built into
// shaders, so there is one for every set of circumstances.
#pragma once
#include "../src/device.h"
#include "shader9.h"

namespace gd {

struct KeyHash9 {
    size_t operator()(const ShaderKey& k) const { return size_t(k.lo); }
};

class Program9 final : public Counted {
public:
    struct Code {
        Ref<ShaderCode> code;
        bool numbers = false, extra = false;   // which of the two buffers it reads
    };

    // [kind] tells whether [info] is a shader, or which of the two there are without one.
    Program9(Device& engine, Diary::Kind kind, Shader9 info);

    // The shader for one set of circumstances, made at once when it is not there yet.
    template <class Variant>
    const Code& with(const Variant& variant) {
        static_assert(std::has_unique_object_representations_v<Variant>);
        return with(std::string_view(reinterpret_cast<const char*>(&variant), sizeof variant));
    }
    // Has all that it was made into in earlier runs made again, when there is time. False when nothing is
    // known of any.
    bool begin();
    // Has the one for these circumstances made, when there is time.
    template <class Variant>
    void expect(const Variant& variant) {
        expect(std::string(reinterpret_cast<const char*>(&variant), sizeof variant));
    }

    const Shader9 info;

private:
    struct Made {
        Progress progress = Progress::None;
        bool asked = false;
        Code code;
    };
    const Code& with(std::string_view variant) {
        // The same as the last time, most of the time.
        if (last_ && last_->code.code && lastFor_ == variant) return last_->code;
        return seek(variant);
    }
    const Code& seek(std::string_view variant);
    void expect(std::string variant);
    Code make(std::string_view variant) const;
    // How this is called in every run.
    std::string entry(std::string_view variant) const;

    Device& engine_;
    const Diary::Kind kind_;
    const ShaderKey key_;
    Mutex lock_;
    CONDITION_VARIABLE ready_ = CONDITION_VARIABLE_INIT;
    std::unordered_map<ShaderKey, std::unique_ptr<Made>, KeyHash9> made_;
    // For the thread that draws.
    const Made* last_ = nullptr;
    std::string lastFor_;
};

}  // namespace gd
