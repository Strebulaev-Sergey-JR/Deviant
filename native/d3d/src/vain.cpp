#include "vain.h"

#include "meter.h"
#include "renderer.h"

#include <algorithm>
#include <cmath>

namespace gd {
namespace {

// What covers much of the picture has few vertices. Others are not looked at.
constexpr uint32_t MOST_CORNERS = 96;

// How the numbers of a vertex are written: how many there are, how long each is, and what of it counts for
// nothing, for one and for no more than a thousand. No length when they are of no use here.
struct Written {
    int count = 0;
    uint8_t bytes = 0;
    uint32_t mask = 0, one = 0, thousand = ~0u;
    bool turned = false;
};
Written writtenAs(VkFormat format) {
    auto whole = [](int count) { return Written{count, 4, 0x7FFFFFFF, 0x3F800000, 0x44800000}; };
    auto half = [](int count) { return Written{count, 2, 0x7FFF, 0x3C00, 0x6400}; };
    switch (format) {
    case VK_FORMAT_R32_SFLOAT: return whole(1);
    case VK_FORMAT_R32G32_SFLOAT: return whole(2);
    case VK_FORMAT_R32G32B32_SFLOAT: return whole(3);
    case VK_FORMAT_R32G32B32A32_SFLOAT: return whole(4);
    case VK_FORMAT_R16G16_SFLOAT: return half(2);
    case VK_FORMAT_R16G16B16A16_SFLOAT: return half(4);
    case VK_FORMAT_R8G8B8A8_UNORM: return {4, 1, 0xFF, 0xFF};
    case VK_FORMAT_B8G8R8A8_UNORM: return {4, 1, 0xFF, 0xFF, ~0u, true};
    case VK_FORMAT_R16G16_UNORM: return {2, 2, 0xFFFF, 0xFFFF};
    case VK_FORMAT_R16G16B16A16_UNORM: return {4, 2, 0xFFFF, 0xFFFF};
    case VK_FORMAT_R8G8B8A8_SNORM: return {4, 1, 0xFF, 0x7F};
    case VK_FORMAT_R16G16_SNORM: return {2, 2, 0xFFFF, 0x7FFF};
    case VK_FORMAT_R16G16B16A16_SNORM: return {4, 2, 0xFFFF, 0x7FFF};
    default: return {};
    }
}

// Whether a number that is always [v] is what is asked.
bool settled(float v, Fact::Ask ask) { return ask == Fact::Tame || v == (ask == Fact::One ? 1.f : 0.f); }

// Turns a way into what there is to look at. False when it cannot be.
bool looksFor(const Way& way, const ShaderCode& vertex, const ShaderCode& pixel, const InputLayout* layout, std::vector<Look>& out) {
    auto look = [&](const Fact& f, uint8_t stage, uint8_t slot, bool instanced, uint32_t at, const Written& w) {
        const uint32_t all = w.bytes == 4 ? ~0u : (1u << 8 * w.bytes) - 1;
        out.push_back({f.of, f.ask, stage, slot, w.bytes, instanced, at, f.ask == Fact::One ? all : w.mask,
                       f.ask == Fact::Zero ? 0 : f.ask == Fact::One ? w.one : w.thousand});
    };
    for (auto& f : way) {
        if (f.of != Fact::Input) {
            const ShaderCode& code = f.pixel ? pixel : vertex;
            if (f.binding >= code.info.bindings.size()) return false;
            const Binding& b = code.info.bindings[f.binding];
            if (b.kind != (f.of == Fact::Constant ? Binding::Kind::Constants : Binding::Kind::Texture)) return false;
            look(f, uint8_t(f.pixel ? Stage::Pixel : Stage::Vertex), b.slot, false, f.place * 4, writtenAs(VK_FORMAT_R32_SFLOAT));
            continue;
        }
        const VertexElement* element = nullptr;
        if (layout)
            for (auto& e : layout->elements)
                if (e.reg == f.place / 4 && !element) element = &e;
        uint32_t lane = f.place % 4;
        // What nobody gives comes from zeros.
        if (!element) {
            if (!settled(0, f.ask)) return false;
            continue;
        }
        const Written w = writtenAs(element->format);
        if (!w.bytes) return false;
        if (int(lane) >= w.count) {
            if (!settled(lane == 3 ? 1.f : 0.f, f.ask)) return false;
            continue;
        }
        if (f.ask == Fact::Tame && w.thousand == ~0u) continue;
        if (w.turned && lane != 3) lane = 2 - lane;
        look(f, uint8_t(Stage::Vertex), uint8_t(element->slot), element->instanced, element->offset + lane * w.bytes, w);
    }
    return true;
}

// Where these bytes are, as long as the game itself was the last to write into the buffer.
const uint8_t* written(const Buffer* b, uint64_t at, uint32_t bytes) {
    return b && b->renames() && !b->copied && b->slice.mapped && at + bytes <= b->desc.ByteWidth ? b->slice.mapped + at : nullptr;
}

}  // namespace

void Vain::find(ShaderCode& vertex, ShaderCode& pixel, const InputLayout* layout, const std::vector<Canvas>& canvases, bool several) {
    for (auto& way : waysInVain(vertex.terms(), pixel.terms(), canvases, several)) {
        std::vector<Look> looks;
        if (looksFor(way, vertex, pixel, layout, looks)) ways.push_back(std::move(looks));
    }
    // The game's few numbers are looked at sooner than its vertices.
    auto far = [](const std::vector<Look>& looks) { return !looks.empty() && looks.back().of == Fact::Input; };
    std::stable_partition(ways.begin(), ways.end(), [&](const std::vector<Look>& looks) { return !far(looks); });
    if (!ways.empty()) known.store(true, std::memory_order_release);
}

// What there is to know of draws with what is set now. Null when they do more than add to colours.
const Vain* Renderer::chooseVain() {
    ShaderCode *vertex = stages_[int(Stage::Vertex)].code.get(), *pixel = stages_[int(Stage::Pixel)].code.get();
    if (!vertex || !pixel || !blend_ || blend_->dualSource || vertex->opens || pixel->opens) return nullptr;
    for (Stage s : {Stage::Geometry, Stage::Hull, Stage::Domain})
        if (stages_[int(s)].code) return nullptr;
    if (depth_ && !depth_->readOnly) {
        const DepthState* d = depthState_.get();
        if (!d || (d->desc.DepthEnable && d->desc.DepthWriteMask == D3D11_DEPTH_WRITE_MASK_ALL)) return nullptr;
        for (auto& s : {d->front, d->back})
            if (d->desc.StencilEnable && s.writeMask && (s.failOp != VK_STENCIL_OP_KEEP || s.passOp != VK_STENCIL_OP_KEEP || s.depthFailOp != VK_STENCIL_OP_KEEP))
                return nullptr;
    }
    VainKey key = {{vertex, pixel, blend_.get(), layout_.get()}, 0};
    bool several = false;
    auto reach = [&](uint32_t i) { return reachOf(colors_[i]->View::format.vk); };
    auto takes = [&](uint32_t i) { return colors_[i] && blend_->targets[i].colorWriteMask; };
    for (uint32_t i = 0; i < 8; i++) {
        if (!takes(i)) continue;
        const Image* image = colors_[i]->View::resource->image();
        if (!image || !blend_->targets[i].blendEnable || colors_[i]->View::format.numbers != Format::Fraction) return nullptr;
        several |= image->desc.samples > 1;
        key.canvases |= uint64_t(int(reach(i)) + 1) << i * 2;
    }
    if (!key.canvases) return nullptr;
    key.canvases |= uint64_t(several) << 32;
    auto& found = vains_[key];
    if (!found) {
        found = std::make_shared<Vain>();
        std::vector<Canvas> canvases;
        for (uint32_t i = 0; i < 8; i++)
            if (takes(i)) canvases.push_back({i, blend_->targets[i], reach(i)});
        pipelines_.add([found, v = Ref<ShaderCode>(vertex), p = Ref<ShaderCode>(pixel), layout = layout_, canvases = std::move(canvases), several] {
            found->find(*v, *p, layout.get(), canvases, several);
        }, Haste::Soon);
    }
    return found.get();
}

bool Renderer::holds(const Look& look, const Corners& corners) const {
    auto right = [&](const uint8_t* from) {
        uint32_t bits = 0;
        if (from) memcpy(&bits, from, look.bytes);
        return from && look.holds(bits);
    };
    if (look.of == Fact::Constant) {
        const Constants& c = stages_[look.stage].constants[look.slot];
        // Where nothing is bound a shader reads zeros.
        if (!c.buffer) return look.holds(0);
        return look.at + look.bytes <= uint64_t(c.count) * 16 && right(written(c.buffer.get(), uint64_t(c.first) * 16 + look.at, look.bytes));
    }
    if (look.of == Fact::Texel) {
        const StageState& s = stages_[look.stage];
        const Srv* view = s.views[look.slot].get();
        if (view && reachOf(view->View::format.vk) == Reach::Any) return false;
        // Beyond its edge there may be whatever the game wants there.
        for (auto& b : s.code->info.bindings) {
            if (b.kind != Binding::Kind::Texture || b.slot != look.slot) continue;
            for (uint32_t left = b.samplers; left; left &= left - 1) {
                const SamplerState* sampler = s.samplers[__builtin_ctz(left)].get();
                if (!sampler) continue;
                const auto& d = sampler->desc;
                if (d.AddressU != D3D11_TEXTURE_ADDRESS_BORDER && d.AddressV != D3D11_TEXTURE_ADDRESS_BORDER && d.AddressW != D3D11_TEXTURE_ADDRESS_BORDER) continue;
                for (float v : d.BorderColor)
                    if (!(std::fabs(v) <= 1)) return false;
            }
        }
        return true;
    }
    const VertexBuffer& v = vertexBuffers_[look.slot];
    if (!v.buffer) return look.holds(0);
    auto at = [&](uint64_t number) { return written(v.buffer.get(), v.offset + number * v.stride + look.at, look.bytes); };
    if (look.instanced) return corners.instances == 1 && right(at(corners.firstInstance));
    if (corners.count > MOST_CORNERS) return false;
    if (!corners.indexed) {
        for (uint32_t i = 0; i < corners.count; i++)
            if (!right(at(uint64_t(corners.first) + i))) return false;
        return true;
    }
    const uint32_t unit = indexType_ == VK_INDEX_TYPE_UINT32 ? 4 : 2;
    const uint8_t* index = written(indexBuffer_.get(), indexOffset_ + uint64_t(corners.first) * unit, corners.count * unit);
    if (!index) return false;
    const bool strips = topology_ == D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP || topology_ == D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP;
    for (uint32_t i = 0; i < corners.count; i++, index += unit) {
        uint32_t number = 0;
        memcpy(&number, index, unit);
        // Where one strip ends and the next begins there is no corner.
        if (strips && number == (unit == 4 ? ~0u : 0xFFFFu)) continue;
        const int64_t corner = int64_t(number) + corners.base;
        if (corner < 0 || !right(at(uint64_t(corner)))) return false;
    }
    return true;
}

bool Renderer::inVain(const Corners& corners) {
    if (dirty_ & (PIPELINE | TARGETS | DEPTH)) vain_ = chooseVain();
    // Whoever counts pixels counts those as well that nobody sees.
    if (!vain_ || !vain_->known.load(std::memory_order_acquire) || !active_.empty()) return false;
    for (auto& way : vain_->ways) {
        if (!std::all_of(way.begin(), way.end(), [&](const Look& look) { return holds(look, corners); })) continue;
        meter::count(meter::Vain);
        return true;
    }
    return false;
}

}  // namespace gd
