#include "variant.h"

#include "renderer.h"

#include <bit>

namespace gd {

void Variants::find(ShaderCode& of) {
    places_ = numbersOf(of.words());
    std::erase_if(places_, [&](const Settled& s) {
        if (s.binding >= of.info.bindings.size()) return true;
        const Binding& b = of.info.bindings[s.binding];
        // Beyond the edge of a texture single texels are nothing, whatever colour it has.
        return b.kind != Binding::Kind::Constants && (b.kind != Binding::Kind::Texture || b.exact);
    });
    busy_.store(false, std::memory_order_release);
}

void Variants::make(ShaderCode& of, std::vector<Settled> numbers) {
    struct Done {
        std::atomic<bool>& busy;
        ~Done() { busy.store(false, std::memory_order_release); }
    } done{busy_};
    const std::vector<uint32_t> words = of.words();
    Cost now, best, tried;
    settled(words, {}, now);
    settled(words, numbers, best);
    // Another pipeline has to be worth it, next to those there are for the same numbers.
    const uint32_t n = made.load(std::memory_order_relaxed);
    uint32_t least = now.all();
    for (uint32_t k = 0; k < n; k++)
        if (std::all_of(all[k].settled.begin(), all[k].settled.end(), [&](const Settled& s) { return std::find(numbers.begin(), numbers.end(), s) != numbers.end(); }))
            least = std::min(least, all[k].cost);
    if (best.all() + std::max(least / 8, 2u) > least) return;
    // Those that nothing comes of are not to be looked at before every draw. Most of them are, so first many are
    // left out at a time.
    for (size_t step = std::bit_ceil(numbers.size()); step; step /= 2)
        for (size_t at = 0; at < numbers.size();) {
            std::vector<Settled> fewer = numbers;
            fewer.erase(fewer.begin() + ptrdiff_t(at), fewer.begin() + ptrdiff_t(std::min(at + step, fewer.size())));
            settled(words, fewer, tried);
            if (tried == best) numbers = std::move(fewer);
            else at += step;
        }
    // The game's own lie where the processor is slow to read.
    if (std::count_if(numbers.begin(), numbers.end(), [&](const Settled& s) { return of.info.bindings[s.binding].kind == Binding::Kind::Constants; }) > MOST_NUMBERS) return;
    std::stable_partition(numbers.begin(), numbers.end(), [&](const Settled& s) { return of.info.bindings[s.binding].kind == Binding::Kind::Texture; });
    // Its own is kept packed by now.
    Translated info = of.info;
    info.code = settled(words, numbers, tried);
    Ref<ShaderCode> code = new ShaderCode(of.gpu, std::move(info));
    if (!code->create()) return;
    for (auto& s : numbers) all[n].numbers.push_back({&of.info.bindings[s.binding], s.place * 4, s.bits});
    all[n].settled = std::move(numbers);
    all[n].cost = best.all();
    all[n].code = std::move(code);
    made.store(n + 1, std::memory_order_release);
}

// Whether there is anything but its own texels around a texture.
static bool edged(const auto& s, const Binding& b) {
    for (uint32_t left = b.samplers; left; left &= left - 1)
        if (const SamplerState* sampler = s.samplers[__builtin_ctz(left)].get())
            for (auto mode : {sampler->desc.AddressU, sampler->desc.AddressV, sampler->desc.AddressW})
                if (mode == D3D11_TEXTURE_ADDRESS_BORDER) return true;
    return false;
}

// A number of the game's as a pixel shader finds it now, or false when it is not known.
bool Renderer::valueOf(const StageState& s, const Binding& b, uint32_t at, uint32_t& bits) const {
    if (b.kind == Binding::Kind::Texture) {
        const Srv* view = s.views[b.slot].get();
        uint32_t colour[4];
        if (!view || !view->resource->image() || !view->resource->image()->oneColour(view->View::format, colour) || edged(s, b)) return false;
        bits = colour[at / 4];
        return true;
    }
    const Constants& c = s.constants[b.slot];
    const uint8_t* from = c.buffer && at + 4 <= uint64_t(c.count) * 16 ? c.buffer->known(uint64_t(c.first) * 16 + at, 4) : nullptr;
    if (from) memcpy(&bits, from, 4);
    return from != nullptr;
}

// As "numbers read+nothing+one+not known|binding=size+...", of what the pixel shader finds now.
std::string Renderer::foundNow() const {
    const StageState& s = stages_[int(Stage::Pixel)];
    const ShaderCode* code = s.code.get();
    if (!code) return "0+0+0+0|";
    uint32_t all = 0, nothing = 0, one = 0, unknown = 0;
    if (const auto* places = code->variants ? code->variants->places() : nullptr)
        for (const Settled& p : *places) {
            const Binding& b = code->info.bindings[p.binding];
            uint32_t bits;
            if (b.kind != Binding::Kind::Constants) continue;
            all++;
            if (!valueOf(s, b, p.place * 4, bits)) unknown++;
            else nothing += !(bits << 1), one += bits == 0x3F800000;
        }
    std::string text = std::to_string(all) + "+" + std::to_string(nothing) + "+" + std::to_string(one) + "+" + std::to_string(unknown) + "|";
    const size_t begins = text.size();
    for (size_t k = 0; k < code->info.bindings.size() && text.size() < begins + 140; k++) {
        const Binding& b = code->info.bindings[k];
        const View* v = b.kind == Binding::Kind::Texture ? s.views[b.slot].get() : nullptr;
        const Image* i = v ? v->resource->image() : nullptr;
        if (!i) continue;
        text += (text.size() > begins ? "+" : "") + std::to_string(k) + "=" + std::to_string(i->desc.width) + "x" + std::to_string(i->desc.height);
        if (i->desc.depth > 1) text += "x" + std::to_string(i->desc.depth);
    }
    return text;
}

// The pixel shader made for the numbers there are now, if there is one.
ShaderCode* Renderer::chooseVariant() {
    const StageState& s = stages_[int(Stage::Pixel)];
    ShaderCode* code = s.code.get();
    if (!code) return nullptr;
    if (!code->variants) code->variants = std::make_unique<Variants>();
    Variants& v = *code->variants;
    auto number = [&](const Binding& b, uint32_t at, uint32_t& bits) { return valueOf(s, b, at, bits); };
    const Variant* chosen = nullptr;
    for (uint32_t k = 0, n = v.made.load(std::memory_order_acquire); k < n; k++) {
        if (chosen && chosen->cost <= v.all[k].cost) continue;
        auto same = [&](const Variant::Number& is) {
            uint32_t bits;
            return number(*is.of, is.at, bits) && bits == is.bits;
        };
        if (std::all_of(v.all[k].numbers.begin(), v.all[k].numbers.end(), same)) chosen = &v.all[k];
    }
    if (++v.draws >= v.next) v.study(*code, pipelines_, number);
    return chosen ? chosen->code.get() : nullptr;
}

}  // namespace gd
