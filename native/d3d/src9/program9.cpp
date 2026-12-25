#include "program9.h"

#include "../src/log.h"

namespace gd {

Program9::Program9(Device& engine, Diary::Kind kind, Shader9 info)
    : info(std::move(info)), engine_(engine), kind_(kind), key_(hashBytes(this->info.tokens.data(), this->info.tokens.size() * 4)) {}

std::string Program9::entry(std::string_view variant) const {
    std::string out(reinterpret_cast<const char*>(&key_), sizeof key_);
    out += variant;
    return out;
}

const Program9::Code& Program9::seek(std::string_view variant) {
    ShaderKey key = hashBytes(variant.data(), variant.size());
    lock_.lock();
    auto& found = made_[key];
    if (!found) found = std::make_unique<Made>();
    Made& made = *found;
    bool isNew = !std::exchange(made.asked, true);
    while (made.progress == Progress::Working) SleepConditionVariableSRW(&ready_, lock_.native(), INFINITE, 0);
    bool mine = made.progress != Progress::Done;
    if (mine) made.progress = Progress::Working;
    lock_.unlock();
    if (mine) {
        made.code = make(variant);
        Guard guard(lock_);
        made.progress = Progress::Done;
    }
    if (isNew) engine_.pipelines().diary->note(kind_, entry(variant));
    last_ = &made;
    lastFor_ = variant;
    return made.code;
}

void Program9::expect(std::string variant) {
    {
        Guard guard(lock_);
        auto& found = made_[hashBytes(variant.data(), variant.size())];
        if (found) return;
        found = std::make_unique<Made>();
        found->progress = Progress::Queued;
    }
    engine_.pipelines().add([self = Ref<Program9>(this), variant = std::move(variant)] {
        Made* made;
        {
            Guard guard(self->lock_);
            made = self->made_[hashBytes(variant.data(), variant.size())].get();
            if (made->progress != Progress::Queued) return;
            made->progress = Progress::Working;
        }
        made->code = self->make(variant);
        {
            Guard guard(self->lock_);
            made->progress = Progress::Done;
        }
        WakeAllConditionVariable(&self->ready_);
    }, Haste::Soon);
}

bool Program9::begin() {
    auto known = engine_.pipelines().diary->all(kind_, entry({}));
    for (auto& variant : known) expect(std::move(variant));
    return !known.empty();
}

Program9::Code Program9::make(std::string_view variant) const {
    std::string error;
    std::optional<Translated> made;
    auto as = [&]<class Variant>(Variant v) {
        if (variant.size() == sizeof v) memcpy(&v, variant.data(), sizeof v);
        return v;
    };
    if (kind_ == Diary::FixedVertices) made = fixedVertex(as(FixedVertexKey{}), error);
    else if (kind_ == Diary::FixedPixels) made = fixedPixel(as(FixedPixelKey{}), error);
    else if (info.pixel) made = translate9(info, {}, as(PixelVariant{}), error);
    else made = translate9(info, as(VertexVariant{}), {}, error);
    if (!made) {
        GD_LOG_SOME("a shader was not understood: %s", error.c_str());
        return {};
    }
    Code out;
    for (auto& b : made->bindings) {
        if (b.kind != Binding::Kind::Constants) continue;
        (b.slot ? out.extra : out.numbers) = true;
    }
    std::string name = entry(variant);
    name += char(kind_);
    out.code = engine_.adopt(std::move(*made), hashBytes(name.data(), name.size()));
    return out;
}

}  // namespace gd
