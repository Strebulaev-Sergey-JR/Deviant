#include "proof.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <iterator>
#include <unordered_map>

namespace gd {
namespace {

constexpr float THOUSAND = 1024;
// Few are ever needed, and each is looked at before every draw it could be true of.
constexpr size_t MOST_WAYS = 8, MOST_FACTS = 24;

Ways always() { return Ways(1); }

bool has(const Way& way, Fact f, Fact::Ask ask) {
    f.ask = ask;
    return std::binary_search(way.begin(), way.end(), f);
}

// Whether all that [less] asks is so wherever [more] is. What is nothing or one is tame.
bool includes(const Way& more, const Way& less) {
    return std::all_of(less.begin(), less.end(), [&](const Fact& f) {
        return has(more, f, f.ask) || (f.ask == Fact::Tame && (has(more, f, Fact::Zero) || has(more, f, Fact::One)));
    });
}

void add(Ways& to, Way way) {
    if (way.size() > MOST_FACTS) return;
    // Another that asks for less will do in its place.
    for (auto& other : to)
        if (includes(way, other)) return;
    std::erase_if(to, [&](const Way& other) { return includes(other, way); });
    to.push_back(std::move(way));
    if (to.size() <= MOST_WAYS) return;
    // Nearly all numbers are tame. The more of them have to be a certain one, the less likely all are.
    auto unlikely = [](const Way& w) { return std::pair(std::count_if(w.begin(), w.end(), [](const Fact& f) { return f.ask != Fact::Tame; }), w.size()); };
    to.erase(std::max_element(to.begin(), to.end(), [&](const Way& a, const Way& b) { return unlikely(a) < unlikely(b); }));
}

Ways either(Ways a, const Ways& b) {
    for (auto& way : b) add(a, way);
    return a;
}

Ways both(const Ways& a, const Ways& b) {
    Ways out;
    for (auto& x : a)
        for (auto& y : b) {
            Way all;
            std::set_union(x.begin(), x.end(), y.begin(), y.end(), std::back_inserter(all));
            Way way;
            bool possible = true;
            for (auto& f : all) {
                possible &= f.ask != Fact::Zero || !has(all, f, Fact::One);
                if (f.ask != Fact::Tame || (!has(all, f, Fact::Zero) && !has(all, f, Fact::One))) way.push_back(f);
            }
            if (possible) add(out, std::move(way));
        }
    return out;
}

// When a number of a shader is what is asked. Every answer is worked out once.
class Proof {
public:
    Proof(const Terms& terms, bool pixel) : terms_(terms.all), pixel_(pixel) {}

    const Ways& when(uint16_t term, Fact::Ask ask) {
        const uint32_t key = uint32_t(term) << 2 | ask;
        if (auto at = known_.find(key); at != known_.end()) return at->second;
        Ways found = ask == Fact::Zero ? nothing(terms_[term]) : ask == Fact::One ? whole(terms_[term]) : sane(term);
        return known_.emplace(key, std::move(found)).first->second;
    }
    const Ways& zero(uint16_t term) { return when(term, Fact::Zero); }
    const Ways& one(uint16_t term) { return when(term, Fact::One); }
    const Ways& tame(uint16_t term) { return when(term, Fact::Tame); }

private:
    Ways fact(const Term& t, Fact::Ask ask) const {
        const Fact::Of of = t.kind == Term::Constant ? Fact::Constant : t.kind == Term::Texel ? Fact::Texel : Fact::Input;
        return Ways{Way{Fact{of, ask, pixel_, t.binding, t.place}}};
    }
    // Whether it is always the same number, and that one is right.
    template <class Right>
    bool fixed(uint16_t term, Right right) const {
        return terms_[term].kind == Term::Fixed && right(std::bit_cast<float>(terms_[term].bits));
    }
    // Whether [v] stays what it is between two bounds, or behind the only one.
    bool passes(const Term& t, float v) const {
        auto below = [&](float bound) { return bound <= v; };
        auto over = [&](float bound) { return bound >= v; };
        return t.kind == Term::Least ? fixed(t.b, over) : t.kind == Term::Most ? fixed(t.b, below) : fixed(t.b, below) && fixed(t.c, over);
    }

    Ways nothing(const Term& t) {
        switch (t.kind) {
        case Term::Fixed: return t.bits << 1 ? Ways() : always();
        case Term::Constant: case Term::Input: return fact(t, Fact::Zero);
        case Term::Sum: case Term::Either: return both(zero(t.a), zero(t.b));
        case Term::Difference: return either(both(zero(t.a), zero(t.b)), both(one(t.a), one(t.b)));
        // Nothing times what is no number is no number either.
        case Term::Product: return either(both(zero(t.a), tame(t.b)), both(zero(t.b), tame(t.a)));
        case Term::Least: case Term::Most: return passes(t, 0) ? zero(t.a) : both(zero(t.a), zero(t.b));
        case Term::Kept: return passes(t, 0) ? zero(t.a) : Ways();
        case Term::Mixed:
            return either(either(both(both(zero(t.a), zero(t.b)), tame(t.c)), both(both(zero(t.c), zero(t.a)), tame(t.b))),
                          both(both(one(t.c), zero(t.b)), tame(t.a)));
        case Term::Opposite: case Term::Size: case Term::Root: case Term::Rounded: return zero(t.a);
        default: return {};
        }
    }

    Ways whole(const Term& t) {
        switch (t.kind) {
        case Term::Fixed: return std::bit_cast<float>(t.bits) == 1 ? always() : Ways();
        case Term::Constant: return fact(t, Fact::One);
        // Between three times one there need not be one to the last bit; between nothing there is nothing.
        case Term::Input: return pixel_ ? Ways() : fact(t, Fact::One);
        case Term::Sum: return either(both(zero(t.a), one(t.b)), both(one(t.a), zero(t.b)));
        case Term::Difference: return both(one(t.a), zero(t.b));
        case Term::Product: case Term::Either: return both(one(t.a), one(t.b));
        case Term::Least: case Term::Most: return passes(t, 1) ? one(t.a) : both(one(t.a), one(t.b));
        case Term::Kept: return passes(t, 1) ? one(t.a) : Ways();
        // All of b may be a and what b is more than that, and a root one by another: neither is one to the last bit.
        case Term::Mixed: return both(both(zero(t.c), one(t.a)), tame(t.b));
        case Term::Size: case Term::Rounded: return one(t.a);
        default: return {};
        }
    }

    Ways sane(uint16_t term) {
        // What all the game's numbers together could make of it has to stay far from where numbers end.
        if (!(most(term) < 1e30f)) return {};
        const Term& t = terms_[term];
        switch (t.kind) {
        case Term::Constant: case Term::Texel: case Term::Input: return fact(t, Fact::Tame);
        case Term::Sum: case Term::Difference: case Term::Product: case Term::Least: case Term::Most: case Term::Either: return both(tame(t.a), tame(t.b));
        case Term::Mixed: return both(both(tame(t.a), tame(t.b)), tame(t.c));
        case Term::Opposite: case Term::Size: case Term::Root: case Term::Rounded: case Term::Small: return tame(t.a);
        default: return always();
        }
    }

    // How large it is at the most as long as what it is made of is tame.
    float most(uint16_t term) {
        if (auto at = sizes_.find(term); at != sizes_.end()) return at->second;
        const Term& t = terms_[term];
        float size = INFINITY;
        switch (t.kind) {
        case Term::Fixed: size = std::fabs(std::bit_cast<float>(t.bits)); break;
        case Term::Constant: case Term::Input: size = THOUSAND; break;
        case Term::Texel: case Term::Small: size = 1; break;
        case Term::Sum: case Term::Difference: size = most(t.a) + most(t.b); break;
        case Term::Product: size = most(t.a) * most(t.b); break;
        case Term::Least: case Term::Most: case Term::Either: size = std::max(most(t.a), most(t.b)); break;
        case Term::Kept: size = std::max(most(t.b), most(t.c)); break;
        case Term::Mixed: size = most(t.a) * (1 + most(t.c)) + most(t.b) * most(t.c); break;
        case Term::Opposite: case Term::Size: size = most(t.a); break;
        case Term::Rounded: size = most(t.a) + 1; break;
        case Term::Root: size = neverBelow(t.a, 8) ? most(t.a) + 1 : INFINITY; break;
        default: break;
        }
        // Nothing times infinity, and numbers that are none.
        if (!(size <= INFINITY)) size = INFINITY;
        return sizes_[term] = size;
    }
    // Whether it is known never to be below nothing. Looks no further than [steps].
    bool neverBelow(uint16_t term, int steps) const {
        const Term& t = terms_[term];
        auto part = [&](uint16_t of) { return steps && neverBelow(of, steps - 1); };
        switch (t.kind) {
        case Term::Fixed: return std::bit_cast<float>(t.bits) >= 0;
        case Term::Size: case Term::Root: return true;
        case Term::Product: return t.a == t.b || (part(t.a) && part(t.b));
        case Term::Sum: case Term::Least: case Term::Either: return part(t.a) && part(t.b);
        case Term::Most: return part(t.a) || part(t.b);
        case Term::Kept: return part(t.b) && part(t.c);
        default: return false;
        }
    }

    const std::vector<Term>& terms_;
    const bool pixel_;
    std::unordered_map<uint32_t, Ways> known_;
    std::unordered_map<uint16_t, float> sizes_;
};

// When one number of a picture stays as it is: [s] is what the shader gives for it, and [a] its opacity.
Ways stays(Proof& p, uint16_t s, uint16_t a, bool opacity, VkBlendFactor from, VkBlendFactor to, VkBlendOp op, Reach reach) {
    const bool narrow = reach != Reach::Any;
    // What goes into a picture of fractions is made one of these before it is blended, whatever it was.
    auto tame = [&](uint16_t term) { return narrow ? always() : p.tame(term); };
    if (op == VK_BLEND_OP_MAX) return reach == Reach::Above ? p.zero(s) : Ways();
    if (op == VK_BLEND_OP_MIN) return narrow ? p.one(s) : Ways();
    if (op != VK_BLEND_OP_ADD && op != VK_BLEND_OP_REVERSE_SUBTRACT) return {};
    Ways nothing, whole;
    switch (from) {
    case VK_BLEND_FACTOR_ZERO: nothing = tame(s); break;
    case VK_BLEND_FACTOR_ONE: case VK_BLEND_FACTOR_SRC_COLOR: nothing = p.zero(s); break;
    case VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR: nothing = either(p.zero(s), p.one(s)); break;
    case VK_BLEND_FACTOR_SRC_ALPHA: nothing = either(both(p.zero(s), tame(a)), both(p.zero(a), tame(s))); break;
    case VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA: nothing = either(both(p.zero(s), tame(a)), both(p.one(a), tame(s))); break;
    case VK_BLEND_FACTOR_SRC_ALPHA_SATURATE:
        if (opacity) nothing = p.zero(s);
        else if (narrow) nothing = either(p.zero(s), p.zero(a));
        break;
    case VK_BLEND_FACTOR_DST_COLOR: case VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR: case VK_BLEND_FACTOR_DST_ALPHA: case VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA:
        if (narrow) nothing = p.zero(s);
        break;
    default: break;
    }
    switch (to) {
    case VK_BLEND_FACTOR_ONE: whole = always(); break;
    case VK_BLEND_FACTOR_SRC_COLOR: whole = p.one(s); break;
    case VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR: whole = p.zero(s); break;
    case VK_BLEND_FACTOR_SRC_ALPHA: whole = p.one(a); break;
    case VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA: whole = p.zero(a); break;
    default: break;
    }
    Ways out = both(nothing, whole);
    // What is there times one, and nothing added to it.
    const bool itself = from == VK_BLEND_FACTOR_DST_COLOR || (opacity && from == VK_BLEND_FACTOR_DST_ALPHA);
    if (itself && to == VK_BLEND_FACTOR_ZERO && op == VK_BLEND_OP_ADD && narrow) out = either(std::move(out), p.one(s));
    return out;
}

const Terms::Output* outputAt(const Terms& terms, uint32_t location) {
    for (auto& o : terms.outputs)
        if (o.location == location) return &o;
    return nullptr;
}

}  // namespace

Reach reachOf(VkFormat format) {
    switch (format) {
    case VK_FORMAT_R8_UNORM: case VK_FORMAT_R8G8_UNORM: case VK_FORMAT_R8G8B8A8_UNORM: case VK_FORMAT_R8G8B8A8_SRGB:
    case VK_FORMAT_B8G8R8A8_UNORM: case VK_FORMAT_B8G8R8A8_SRGB: case VK_FORMAT_R16_UNORM: case VK_FORMAT_R16G16_UNORM:
    case VK_FORMAT_R16G16B16A16_UNORM: case VK_FORMAT_A2B10G10R10_UNORM_PACK32: case VK_FORMAT_A2R10G10B10_UNORM_PACK32:
    case VK_FORMAT_R5G6B5_UNORM_PACK16: case VK_FORMAT_A1R5G5B5_UNORM_PACK16: case VK_FORMAT_A4R4G4B4_UNORM_PACK16:
    case VK_FORMAT_BC1_RGBA_UNORM_BLOCK: case VK_FORMAT_BC1_RGBA_SRGB_BLOCK: case VK_FORMAT_BC2_UNORM_BLOCK: case VK_FORMAT_BC2_SRGB_BLOCK:
    case VK_FORMAT_BC3_UNORM_BLOCK: case VK_FORMAT_BC3_SRGB_BLOCK: case VK_FORMAT_BC4_UNORM_BLOCK: case VK_FORMAT_BC5_UNORM_BLOCK:
    case VK_FORMAT_BC7_UNORM_BLOCK: case VK_FORMAT_BC7_SRGB_BLOCK: return Reach::Above;
    case VK_FORMAT_R8_SNORM: case VK_FORMAT_R8G8_SNORM: case VK_FORMAT_R8G8B8A8_SNORM: case VK_FORMAT_R16_SNORM: case VK_FORMAT_R16G16_SNORM:
    case VK_FORMAT_R16G16B16A16_SNORM: case VK_FORMAT_BC4_SNORM_BLOCK: case VK_FORMAT_BC5_SNORM_BLOCK: return Reach::Around;
    default: return Reach::Any;
    }
}

Ways waysInVain(const Terms& vertex, const Terms& pixel, const std::vector<Canvas>& canvases, bool several) {
    Proof pixels(pixel, true), vertices(vertex, false);
    Ways ways = always();
    for (auto& c : canvases) {
        const auto& b = c.blend;
        if (!(b.colorWriteMask & 15)) continue;
        const Terms::Output* o = outputAt(pixel, c.location);
        if (!b.blendEnable || !o) return {};
        for (int l = 0; l < 4; l++) {
            if (!(b.colorWriteMask >> l & 1)) continue;
            const bool opacity = l == 3;
            ways = both(ways, stays(pixels, o->lanes[size_t(l)], o->lanes[3], opacity, opacity ? b.srcAlphaBlendFactor : b.srcColorBlendFactor,
                                    opacity ? b.dstAlphaBlendFactor : b.dstColorBlendFactor, opacity ? b.alphaBlendOp : b.colorBlendOp, c.reach));
            if (ways.empty()) return {};
        }
    }
    // What the pixel shader is given is what the other one gave for each corner.
    Ways out;
    for (auto& way : ways) {
        Ways all = always();
        for (auto& f : way) {
            if (f.of != Fact::Input) {
                all = both(all, Ways{Way{f}});
                continue;
            }
            const Terms::Output* o = outputAt(vertex, f.place / 4);
            // Pixels on the edge of a triangle look beyond it where there are several samples, and nobody
            // knows how far that goes. Nothing stays nothing there.
            if (!o || (several && f.ask == Fact::Tame)) all = {};
            else all = both(all, vertices.when(o->lanes[f.place % 4], f.ask));
        }
        out = either(std::move(out), all);
    }
    return out;
}

}  // namespace gd
