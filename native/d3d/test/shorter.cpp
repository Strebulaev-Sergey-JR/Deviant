// Every shader the tests make is worked through twice, as it was translated and as it was made shorter, by
// a small machine of the tests' own: no driver of a computer works anything out with half the bits, so
// there is no other way to see what that does to a picture.
#include "shorter.h"

#include "../src/cost.h"
#include "../src/optimise.h"
#include "../src/proof.h"
#include "../src/translate.h"
#include "../src9/shader9.h"

#include <array>
#include <bit>
#include <map>
#include <spirv/unified1/GLSL.std.450.h>
#include <spirv/unified1/spirv.hpp11>

namespace {

using O = spv::Op;
using spv::StorageClass;

uint32_t mixed(uint32_t a, uint32_t b) {
    uint64_t v = (uint64_t(a) << 32 | b) * 0x9E3779B97F4A7C15ull;
    v = (v ^ v >> 29) * 0xBF58476D1CE4E5B9ull;
    return uint32_t(v ^ v >> 32);
}
float fraction(uint32_t bits) { return float(bits >> 8) / 16777216.f; }
float asFloat(uint32_t v) { return std::bit_cast<float>(v); }
uint32_t asBits(float v) { return std::bit_cast<uint32_t>(v); }

// The nearest number of 16 bits.
float halved(float v) {
    if (v != v || v == 0) return v;
    if (std::fabs(v) >= 65520.f) return std::copysign(INFINITY, v);
    int exponent = std::max(std::ilogb(v), -14);
    float step = std::ldexp(1.f, exponent - 10);
    return std::nearbyint(v / step) * step;
}

struct Value {
    uint32_t w[64] = {};
};

struct Outcome {
    bool known = true;              // false when the machine does not know an instruction
    bool discarded = false;
    std::map<std::pair<uint32_t, uint32_t>, uint32_t> written;   // by place, or by buffer and word
    size_t instructions = 0, fractions = 0, halves = 0;   // worked out, of these with fractions, and of these with half the bits
};

class Machine {
public:
    explicit Machine(const std::vector<uint32_t>& code) : code_(code) {
        types_.resize(code[3]);
        values_.resize(code[3]);
        half_.resize(code[3]);
        for (size_t at = 5; at < code.size(); at += code[at] >> 16) {
            O op = O(code[at] & 0xFFFF);
            const uint32_t* a = &code[at + 1];
            uint32_t n = (code[at] >> 16) - 1;
            switch (op) {
            case O::OpEntryPoint: entry_ = a[1]; break;
            case O::OpDecorate:
                if (a[1] == uint32_t(spv::Decoration::Location)) places_[a[0]] = a[2];
                if (a[1] == uint32_t(spv::Decoration::BuiltIn)) places_[a[0]] = 1000 + a[2];
                if (a[1] == uint32_t(spv::Decoration::Index)) places_[a[0]] += a[2] * 100;
                if (a[1] == uint32_t(spv::Decoration::Binding)) places_[a[0]] = 2000 + a[2];
                if (a[1] == uint32_t(spv::Decoration::RelaxedPrecision)) half_[a[0]] = true;
                break;
            case O::OpTypeVoid: case O::OpTypeBool: case O::OpTypeFloat: case O::OpTypeInt: case O::OpTypeVector: case O::OpTypeArray:
            case O::OpTypeRuntimeArray: case O::OpTypeStruct: case O::OpTypePointer: case O::OpTypeImage: case O::OpTypeSampler:
            case O::OpTypeSampledImage: case O::OpTypeFunction: {
                Type t{op, {a + 1, a + n}, 1};
                if (op == O::OpTypeVector) t.size = a[2] * types_[a[1]].size;
                if (op == O::OpTypeArray) t.size = values_[a[2]].w[0] * types_[a[1]].size;
                if (op == O::OpTypeRuntimeArray) t.size = 1 << 20;
                if (op == O::OpTypeStruct) {
                    t.size = 0;
                    for (uint32_t k = 1; k < n; k++) t.size += types_[a[k]].size;
                }
                types_[a[0]] = t;
                break;
            }
            case O::OpConstant: values_[a[1]].w[0] = a[2]; break;
            case O::OpConstantTrue: values_[a[1]].w[0] = 1; break;
            case O::OpConstantComposite: {
                uint32_t to = 0;
                // Long tables stay where they are written: only variables begin with them.
                if (types_[a[0]].size > 64) {
                    tables_[a[1]] = {a + 2, a + n};
                    break;
                }
                for (uint32_t k = 2; k < n; k++) {
                    uint32_t size = types_[typeOf_[a[k]]].size;
                    std::copy_n(values_[a[k]].w, size, values_[a[1]].w + to);
                    to += size;
                }
                break;
            }
            case O::OpVariable:
                if (!inside_) globals_.push_back(at);
                break;
            case O::OpFunction:
                functions_[a[1]] = at;
                inside_ = true;
                break;
            case O::OpLabel: labels_[a[0]] = at; break;
            case O::OpFunctionEnd: inside_ = false; break;
            default: break;
            }
            if (n >= 2 && (op == O::OpConstant || op == O::OpConstantTrue || op == O::OpConstantFalse || op == O::OpConstantNull || op == O::OpConstantComposite || op == O::OpUndef || op == O::OpVariable))
                typeOf_[a[1]] = a[0];
        }
    }

    // [colours] are the places whose input is one. [way]: only what it says is so, and all else is as bad as can be.
    Outcome run(uint32_t seed, uint32_t colours, const gd::Way* way = nullptr,
                const std::vector<gd::Settled>* settled = nullptr) {
        out_ = {};
        way_ = way;
        settled_ = settled;
        seed_ = seed;
        colours_ = colours;
        steps_ = 0;
        memory_.clear();
        for (size_t at : globals_) begin(&code_[at + 1], (code_[at] >> 16) - 1);
        call(entry_);
        return out_;
    }

private:
    struct Type {
        O op = O::OpNop;
        std::vector<uint32_t> of;
        uint32_t size = 1;
    };

    void begin(const uint32_t* a, uint32_t n) {
        auto where = StorageClass(a[2]);
        typeOf_[a[1]] = a[0];
        values_[a[1]].w[0] = a[1];
        values_[a[1]].w[1] = 0;
        storage_[a[1]] = where;
        if (where != StorageClass::Private && where != StorageClass::Function && where != StorageClass::Output) return;
        auto& m = memory_[a[1]];
        m.assign(types_[types_[a[0]].of[1]].size, 0);
        if (n < 4) return;
        auto table = tables_.find(a[3]);
        if (table == tables_.end()) {
            std::copy_n(values_[a[3]].w, std::min<size_t>(m.size(), 64), m.begin());
            return;
        }
        size_t to = 0;
        for (uint32_t row : table->second) {
            uint32_t size = types_[typeOf_[row]].size;
            std::copy_n(values_[row].w, size, m.begin() + ptrdiff_t(to));
            to += size;
        }
    }

    uint32_t place(uint32_t variable) const {
        auto at = places_.find(variable);
        return at == places_.end() ? 3000 : at->second;
    }
    // What is in a buffer or comes in from outside, made up from where it is.
    uint32_t outside(uint32_t variable, uint32_t offset, bool fractional) {
        uint32_t from = place(variable), bits = mixed(mixed(seed_, from), offset);
        if (way_ && storage_[variable] == StorageClass::Uniform) return told(gd::Fact::Constant, from - 2000, offset, bits);
        if (way_ && storage_[variable] == StorageClass::Input && from < 1000 && fractional) return told(gd::Fact::Input, 0, from * 4 + offset, bits);
        if (settled_ && storage_[variable] == StorageClass::Uniform)
            for (auto& s : *settled_)
                if (s.binding + 2000u == from && s.place == offset) return s.bits;
        switch (storage_[variable]) {
        case StorageClass::Uniform: return asBits(fraction(bits) * 2);
        case StorageClass::Input:
            if (from == 1000 + uint32_t(spv::BuiltIn::FragCoord)) return asBits(offset == 3 ? 0.5f : std::floor(fraction(bits) * 64) + 0.5f);
            if (from == 1000 + uint32_t(spv::BuiltIn::FrontFacing)) return bits & 1;
            if (!fractional) return bits & 3;
            return asBits(from < 32 && colours_ >> from & 1 ? fraction(bits) : fraction(bits) * 4 - 2);
        case StorageClass::PushConstant: return 0;
        default: {
            auto at = out_.written.find({from, offset});
            return at != out_.written.end() ? at->second : bits & 7;
        }
        }
    }

    // One of the numbers a way is about.
    uint32_t told(gd::Fact::Of of, uint32_t binding, uint32_t at, uint32_t bits) const {
        bool tame = false;
        for (auto& f : *way_) {
            if (f.of != of || f.binding != binding || f.place != at) continue;
            if (f.ask == gd::Fact::Zero) return bits & 1 ? 0x80000000 : 0;
            if (f.ask == gd::Fact::One) return asBits(1);
            tame = true;
        }
        if (tame) return asBits(of == gd::Fact::Texel ? fraction(bits) : (fraction(bits) * 2 - 1) * 1024);
        const float bad[] = {NAN, INFINITY, -INFINITY, 1e38f, -1e38f, 1, 0, fraction(bits)};
        return asBits(bad[bits & 7]);
    }

    bool fail() {
        out_.known = false;
        return false;
    }

    bool call(uint32_t function) {
        size_t at = functions_[function];
        uint32_t block = 0, before = 0;
        auto jump = [&](uint32_t to) {
            before = block;
            at = labels_[to];
        };
        for (at += code_[at] >> 16;; ) {
            if (++steps_ > 200000) return fail();
            size_t next = at + (code_[at] >> 16);
            O op = O(code_[at] & 0xFFFF);
            const uint32_t* a = &code_[at + 1];
            uint32_t n = (code_[at] >> 16) - 1;
            out_.instructions += op != O::OpLabel;
            at = next;
            switch (op) {
            case O::OpLabel: {
                block = a[0];
                // All of these change at once.
                std::vector<std::pair<uint32_t, Value>> met;
                while (O(code_[at] & 0xFFFF) == O::OpPhi) {
                    const uint32_t* p = &code_[at + 1];
                    typeOf_[p[1]] = p[0];
                    for (uint32_t k = 2; k + 1 < (code_[at] >> 16) - 1 + 1u && k + 1 <= (code_[at] >> 16) - 2; k += 2)
                        if (p[k + 1] == before) met.push_back({p[1], values_[p[k]]});
                    at += code_[at] >> 16;
                }
                for (auto& [id, v] : met) values_[id] = v;
                break;
            }
            case O::OpBranch: jump(a[0]); break;
            case O::OpBranchConditional: jump(values_[a[0]].w[0] ? a[1] : a[2]); break;
            case O::OpSwitch: {
                uint32_t to = a[1];
                for (uint32_t k = 2; k + 1 < n; k += 2)
                    if (a[k] == values_[a[0]].w[0]) to = a[k + 1];
                jump(to);
                break;
            }
            case O::OpReturn: return true;
            case O::OpUnreachable: return fail();
            case O::OpSelectionMerge: case O::OpLoopMerge: case O::OpControlBarrier: case O::OpMemoryBarrier: break;
            case O::OpDemoteToHelperInvocation: out_.discarded = true; break;
            case O::OpVariable: begin(a, n); break;
            case O::OpFunctionCall:
                if (!call(a[2])) return false;
                break;
            case O::OpStore: store(values_[a[0]].w[0], values_[a[0]].w[1], values_[a[1]], types_[typeOf_[a[1]]].size); break;
            case O::OpImageWrite:
                for (int k = 0; k < 4; k++) out_.written[{place(images_[a[0]]), mixed(values_[a[1]].w[0], values_[a[1]].w[1]) + uint32_t(k)}] = values_[a[2]].w[k];
                break;
            default:
                if (n < 2) return fail();
                typeOf_[a[1]] = a[0];
                if (!work(op, a[0], a[1], a + 2, n - 2)) return fail();
                break;
            }
        }
    }

    void store(uint32_t variable, uint32_t offset, const Value& v, uint32_t size) {
        auto m = memory_.find(variable);
        for (uint32_t k = 0; k < size; k++) {
            if (m != memory_.end() && offset + k < m->second.size()) m->second[offset + k] = v.w[k];
            if (storage_[variable] != StorageClass::Private && storage_[variable] != StorageClass::Function) out_.written[{place(variable), offset + k}] = v.w[k];
        }
    }
    uint32_t loaded(uint32_t variable, uint32_t offset, bool fractional) {
        auto m = memory_.find(variable);
        if (m != memory_.end()) return offset < m->second.size() ? m->second[offset] : 0;
        return outside(variable, offset, fractional);
    }

    O kindOf(uint32_t type) const {
        const Type& t = types_[type];
        return t.op == O::OpTypeVector ? types_[t.of[0]].op : t.op;
    }

    // What a texture has at a place: another colour for any other place, so that not a bit of it may change.
    void look(const uint32_t* a, uint32_t coordinates, Value& out, bool whole, bool compared = false) {
        uint32_t hash = mixed(seed_, place(images_[a[0]]));
        uint32_t size = types_[typeOf_[a[1]]].size;
        if (settled_ && !whole && !compared) {
            uint32_t found = 0;
            for (auto& s : *settled_)
                if (s.binding + 2000u == place(images_[a[0]]) && s.place < 4) out.w[s.place] = s.bits, found++;
            if (found == 4) return;
        }
        for (uint32_t k = 0; k < coordinates && k < size; k++) hash = mixed(hash, values_[a[1]].w[k] << 1 ? values_[a[1]].w[k] : 0);
        for (uint32_t k = 0; k < 4; k++) {
            uint32_t bits = mixed(hash, k) & 255;
            out.w[k] = whole ? bits : way_ && !compared ? told(gd::Fact::Texel, place(images_[a[0]]) - 2000, 0, mixed(hash, k)) : asBits(float(bits) / 255);
        }
    }

    bool work(O op, uint32_t type, uint32_t id, const uint32_t* a, uint32_t n) {
        Value out;
        const Type& t = types_[type];
        uint32_t size = t.size;
        bool half = half_[id];
        bool fractional = kindOf(type) == O::OpTypeFloat;
        out_.fractions += fractional && (op == O::OpExtInst || (op >= O::OpFNegate && op <= O::OpDot) || op == O::OpSelect);
        out_.halves += half;
        auto word = [&](uint32_t k, uint32_t lane) {
            const Type& from = types_[typeOf_[a[k]]];
            return values_[a[k]].w[from.size == 1 ? 0 : lane];
        };
        auto f = [&](uint32_t k, uint32_t lane) { return half ? halved(asFloat(word(k, lane))) : asFloat(word(k, lane)); };
        auto each = [&](auto make) {
            for (uint32_t l = 0; l < size; l++) {
                auto v = make(l);
                if constexpr (std::is_same_v<decltype(v), float>) out.w[l] = asBits(half ? halved(v) : v);
                else out.w[l] = uint32_t(v);
            }
        };
        switch (op) {
        case O::OpUndef: break;
        case O::OpLoad: {
            uint32_t variable = values_[a[0]].w[0];
            if (storage_[variable] == StorageClass::UniformConstant) {
                images_[id] = variable;
                break;
            }
            if (size > 64) return false;
            for (uint32_t k = 0; k < size; k++) out.w[k] = loaded(variable, values_[a[0]].w[1] + k, fractional);
            break;
        }
        case O::OpAccessChain: {
            out = values_[a[0]];
            uint32_t at = types_[typeOf_[a[0]]].of[1];
            for (uint32_t k = 1; k < n; k++) {
                const Type& in = types_[at];
                uint32_t which = values_[a[k]].w[0];
                if (in.op == O::OpTypeStruct) {
                    for (uint32_t m = 0; m < which; m++) out.w[1] += types_[in.of[m]].size;
                    at = in.of[which];
                } else {
                    at = in.of[0];
                    out.w[1] += which * types_[at].size;
                }
            }
            break;
        }
        case O::OpArrayLength: out.w[0] = 64; break;
        case O::OpCompositeConstruct: {
            uint32_t to = 0;
            for (uint32_t k = 0; k < n; k++)
                for (uint32_t l = 0; l < types_[typeOf_[a[k]]].size && to < 64; l++) out.w[to++] = values_[a[k]].w[l];
            break;
        }
        case O::OpCompositeExtract: {
            const Type& from = types_[typeOf_[a[0]]];
            uint32_t begins = a[1] * (from.op == O::OpTypeStruct ? types_[from.of[0]].size : types_[from.of[0]].size);
            for (uint32_t l = 0; l < size; l++) out.w[l] = values_[a[0]].w[begins + l];
            break;
        }
        case O::OpCompositeInsert:
            out = values_[a[1]];
            out.w[a[2]] = values_[a[0]].w[0];
            break;
        case O::OpVectorShuffle: {
            uint32_t first = types_[typeOf_[a[0]]].size;
            for (uint32_t l = 0; l < size; l++) out.w[l] = a[2 + l] < first ? values_[a[0]].w[a[2 + l]] : values_[a[1]].w[a[2 + l] - first];
            break;
        }
        case O::OpSelect: each([&](uint32_t l) { return word(0, l) ? word(1, l) : word(2, l); }); break;
        case O::OpBitcast: each([&](uint32_t l) { return word(0, l); }); break;
        case O::OpFAdd: each([&](uint32_t l) { return f(0, l) + f(1, l); }); break;
        case O::OpFSub: each([&](uint32_t l) { return f(0, l) - f(1, l); }); break;
        case O::OpFMul: case O::OpVectorTimesScalar: each([&](uint32_t l) { return f(0, l) * f(1, l); }); break;
        case O::OpFDiv: each([&](uint32_t l) { return f(0, l) / f(1, l); }); break;
        case O::OpFNegate: each([&](uint32_t l) { return -f(0, l); }); break;
        case O::OpDot: {
            float sum = 0;
            for (uint32_t l = 0; l < types_[typeOf_[a[0]]].size; l++) {
                float one = f(0, l) * f(1, l);
                sum += half ? halved(one) : one;
                if (half) sum = halved(sum);
            }
            out.w[0] = asBits(sum);
            break;
        }
        // Slopes belong to four pixels, and there is one here. Made of what they are taken of, bit by bit.
        case O::OpDPdx: case O::OpDPdxFine: case O::OpDPdxCoarse: each([&](uint32_t l) { return f(0, l) * 0.01f; }); break;
        case O::OpDPdy: case O::OpDPdyFine: case O::OpDPdyCoarse: each([&](uint32_t l) { return f(0, l) * -0.02f; }); break;
        case O::OpFOrdEqual: each([&](uint32_t l) { return f(0, l) == f(1, l); }); break;
        case O::OpFUnordNotEqual: each([&](uint32_t l) { return !(f(0, l) == f(1, l)); }); break;
        case O::OpFOrdLessThan: each([&](uint32_t l) { return f(0, l) < f(1, l); }); break;
        case O::OpFOrdLessThanEqual: each([&](uint32_t l) { return f(0, l) <= f(1, l); }); break;
        case O::OpFOrdGreaterThan: each([&](uint32_t l) { return f(0, l) > f(1, l); }); break;
        case O::OpFOrdGreaterThanEqual: each([&](uint32_t l) { return f(0, l) >= f(1, l); }); break;
        case O::OpIAdd: each([&](uint32_t l) { return word(0, l) + word(1, l); }); break;
        case O::OpISub: each([&](uint32_t l) { return word(0, l) - word(1, l); }); break;
        case O::OpIMul: each([&](uint32_t l) { return word(0, l) * word(1, l); }); break;
        case O::OpUDiv: each([&](uint32_t l) { return word(1, l) ? word(0, l) / word(1, l) : 0; }); break;
        case O::OpUMod: each([&](uint32_t l) { return word(1, l) ? word(0, l) % word(1, l) : 0; }); break;
        case O::OpSNegate: each([&](uint32_t l) { return 0 - word(0, l); }); break;
        case O::OpNot: each([&](uint32_t l) { return ~word(0, l); }); break;
        case O::OpBitwiseAnd: each([&](uint32_t l) { return word(0, l) & word(1, l); }); break;
        case O::OpBitwiseOr: each([&](uint32_t l) { return word(0, l) | word(1, l); }); break;
        case O::OpBitwiseXor: each([&](uint32_t l) { return word(0, l) ^ word(1, l); }); break;
        case O::OpShiftLeftLogical: each([&](uint32_t l) { return word(0, l) << (word(1, l) & 31); }); break;
        case O::OpShiftRightLogical: each([&](uint32_t l) { return word(0, l) >> (word(1, l) & 31); }); break;
        case O::OpShiftRightArithmetic: each([&](uint32_t l) { return int32_t(word(0, l)) >> (word(1, l) & 31); }); break;
        case O::OpLogicalNot: each([&](uint32_t l) { return !word(0, l); }); break;
        case O::OpLogicalAnd: each([&](uint32_t l) { return word(0, l) && word(1, l); }); break;
        case O::OpLogicalOr: each([&](uint32_t l) { return word(0, l) || word(1, l); }); break;
        case O::OpIEqual: each([&](uint32_t l) { return word(0, l) == word(1, l); }); break;
        case O::OpINotEqual: each([&](uint32_t l) { return word(0, l) != word(1, l); }); break;
        case O::OpULessThan: each([&](uint32_t l) { return word(0, l) < word(1, l); }); break;
        case O::OpUGreaterThanEqual: each([&](uint32_t l) { return word(0, l) >= word(1, l); }); break;
        case O::OpSLessThan: each([&](uint32_t l) { return int32_t(word(0, l)) < int32_t(word(1, l)); }); break;
        case O::OpSGreaterThan: each([&](uint32_t l) { return int32_t(word(0, l)) > int32_t(word(1, l)); }); break;
        case O::OpSGreaterThanEqual: each([&](uint32_t l) { return int32_t(word(0, l)) >= int32_t(word(1, l)); }); break;
        case O::OpConvertSToF: each([&](uint32_t l) { return float(int32_t(word(0, l))); }); break;
        case O::OpConvertUToF: each([&](uint32_t l) { return float(word(0, l)); }); break;
        case O::OpConvertFToS: each([&](uint32_t l) { return uint32_t(int32_t(std::clamp(double(asFloat(word(0, l))), -2147483648., 2147483647.))); }); break;
        case O::OpConvertFToU: each([&](uint32_t l) { return uint32_t(std::clamp(double(asFloat(word(0, l))), 0., 4294967295.)); }); break;
        case O::OpBitCount: each([&](uint32_t l) { return uint32_t(std::popcount(word(0, l))); }); break;
        case O::OpBitReverse:
            each([&](uint32_t l) {
                uint32_t v = word(0, l), r = 0;
                for (int k = 0; k < 32; k++) r |= (v >> k & 1) << (31 - k);
                return r;
            });
            break;
        case O::OpUMulExtended: case O::OpSMulExtended: case O::OpIAddCarry: case O::OpISubBorrow: {
            uint32_t lanes = size / 2;
            for (uint32_t l = 0; l < lanes; l++) {
                uint32_t x = word(0, l), y = word(1, l);
                uint64_t both = op == O::OpUMulExtended ? uint64_t(x) * y : op == O::OpSMulExtended ? uint64_t(int64_t(int32_t(x)) * int32_t(y)) : uint64_t(x) + y;
                out.w[l] = op == O::OpISubBorrow ? x - y : uint32_t(both);
                out.w[lanes + l] = op == O::OpISubBorrow ? x < y : uint32_t(both >> 32);
            }
            break;
        }
        case O::OpBitFieldUExtract: case O::OpBitFieldSExtract:
            each([&](uint32_t l) {
                uint32_t at = values_[a[1]].w[0], count = values_[a[2]].w[0];
                if (!count) return 0u;
                uint32_t v = word(0, l) << (32 - at - count);
                return op == O::OpBitFieldUExtract ? v >> (32 - count) : uint32_t(int32_t(v) >> (32 - count));
            });
            break;
        case O::OpBitFieldInsert:
            each([&](uint32_t l) {
                uint32_t at = values_[a[2]].w[0], count = values_[a[3]].w[0], mask = (count == 32 ? ~0u : (1u << count) - 1) << at;
                return (word(0, l) & ~mask) | (word(1, l) << at & mask);
            });
            break;
        case O::OpSampledImage: images_[id] = images_[a[0]]; break;
        case O::OpImageSampleImplicitLod: case O::OpImageSampleExplicitLod: case O::OpImageFetch: case O::OpImageGather: case O::OpImageRead:
            look(a, 4, out, kindOf(type) != O::OpTypeFloat);
            break;
        case O::OpImageSampleDrefImplicitLod: case O::OpImageSampleDrefExplicitLod: case O::OpImageDrefGather: {
            look(a, 4, out, false, true);
            for (uint32_t l = 0; l < size; l++) out.w[l] = asBits(values_[a[2]].w[0] == asBits(asFloat(out.w[l])) ? 1.f : asFloat(out.w[l]));
            break;
        }
        case O::OpImageQuerySize: case O::OpImageQuerySizeLod: each([&](uint32_t) { return 64u; }); break;
        case O::OpImageQueryLevels: case O::OpImageQuerySamples: out.w[0] = 4; break;
        case O::OpImageQueryLod: break;
        case O::OpAtomicIAdd: case O::OpAtomicISub: case O::OpAtomicAnd: case O::OpAtomicOr: case O::OpAtomicXor: case O::OpAtomicUMax:
        case O::OpAtomicUMin: case O::OpAtomicSMax: case O::OpAtomicSMin: case O::OpAtomicExchange: {
            uint32_t variable = values_[a[0]].w[0], offset = values_[a[0]].w[1], with = values_[a[3]].w[0];
            uint32_t old = out.w[0] = loaded(variable, offset, false);
            Value v;
            v.w[0] = op == O::OpAtomicIAdd ? old + with : op == O::OpAtomicISub ? old - with : op == O::OpAtomicAnd ? old & with : op == O::OpAtomicOr ? old | with
                   : op == O::OpAtomicXor ? old ^ with : op == O::OpAtomicUMax ? std::max(old, with) : op == O::OpAtomicUMin ? std::min(old, with)
                   : op == O::OpAtomicSMax ? uint32_t(std::max(int32_t(old), int32_t(with))) : op == O::OpAtomicSMin ? uint32_t(std::min(int32_t(old), int32_t(with))) : with;
            store(variable, offset, v, 1);
            break;
        }
        case O::OpExtInst: {
            uint32_t which = a[1];
            a += 2;
            switch (which) {
            case GLSLstd450FAbs: each([&](uint32_t l) { return std::fabs(f(0, l)); }); break;
            case GLSLstd450SAbs: each([&](uint32_t l) { return uint32_t(std::abs(int64_t(int32_t(word(0, l))))); }); break;
            case GLSLstd450FSign: each([&](uint32_t l) { return f(0, l) > 0 ? 1.f : f(0, l) < 0 ? -1.f : 0.f; }); break;
            case GLSLstd450Floor: each([&](uint32_t l) { return std::floor(f(0, l)); }); break;
            case GLSLstd450Ceil: each([&](uint32_t l) { return std::ceil(f(0, l)); }); break;
            case GLSLstd450Trunc: each([&](uint32_t l) { return std::trunc(f(0, l)); }); break;
            case GLSLstd450RoundEven: each([&](uint32_t l) { return std::nearbyint(f(0, l)); }); break;
            case GLSLstd450Fract: each([&](uint32_t l) { return f(0, l) - std::floor(f(0, l)); }); break;
            case GLSLstd450Sqrt: each([&](uint32_t l) { return std::sqrt(f(0, l)); }); break;
            case GLSLstd450InverseSqrt: each([&](uint32_t l) { return 1 / std::sqrt(f(0, l)); }); break;
            case GLSLstd450Exp: each([&](uint32_t l) { return std::exp(f(0, l)); }); break;
            case GLSLstd450Exp2: each([&](uint32_t l) { return std::exp2(f(0, l)); }); break;
            case GLSLstd450Log2: each([&](uint32_t l) { return std::log2(f(0, l)); }); break;
            case GLSLstd450Sin: each([&](uint32_t l) { return std::sin(f(0, l)); }); break;
            case GLSLstd450Cos: each([&](uint32_t l) { return std::cos(f(0, l)); }); break;
            case GLSLstd450Pow: each([&](uint32_t l) { return std::pow(f(0, l), f(1, l)); }); break;
            case GLSLstd450NMin: each([&](uint32_t l) { return std::fmin(f(0, l), f(1, l)); }); break;
            case GLSLstd450NMax: each([&](uint32_t l) { return std::fmax(f(0, l), f(1, l)); }); break;
            case GLSLstd450NClamp: each([&](uint32_t l) { return std::fmin(std::fmax(f(0, l), f(1, l)), f(2, l)); }); break;
            case GLSLstd450FMix: each([&](uint32_t l) { return f(0, l) * (1 - f(2, l)) + f(1, l) * f(2, l); }); break;
            case GLSLstd450UMin: each([&](uint32_t l) { return std::min(word(0, l), word(1, l)); }); break;
            case GLSLstd450UMax: each([&](uint32_t l) { return std::max(word(0, l), word(1, l)); }); break;
            case GLSLstd450SMin: each([&](uint32_t l) { return std::min(int32_t(word(0, l)), int32_t(word(1, l))); }); break;
            case GLSLstd450SMax: each([&](uint32_t l) { return std::max(int32_t(word(0, l)), int32_t(word(1, l))); }); break;
            case GLSLstd450SClamp: each([&](uint32_t l) { return std::min(std::max(int32_t(word(0, l)), int32_t(word(1, l))), int32_t(word(2, l))); }); break;
            case GLSLstd450Cross:
                for (uint32_t l = 0; l < 3; l++) out.w[l] = asBits(f(0, (l + 1) % 3) * f(1, (l + 2) % 3) - f(1, (l + 1) % 3) * f(0, (l + 2) % 3));
                break;
            case GLSLstd450Length: {
                float sum = 0;
                for (uint32_t l = 0; l < types_[typeOf_[a[0]]].size; l++) sum += f(0, l) * f(0, l);
                out.w[0] = asBits(std::sqrt(sum));
                break;
            }
            default: return false;
            }
            break;
        }
        default: return false;
        }
        values_[id] = out;
        return true;
    }

    const std::vector<uint32_t> code_;
    std::vector<Type> types_;
    std::vector<Value> values_;
    std::vector<uint8_t> half_;
    std::map<uint32_t, uint32_t> typeOf_, places_, images_;
    std::map<uint32_t, std::vector<uint32_t>> tables_, memory_;
    std::map<uint32_t, StorageClass> storage_;
    std::map<uint32_t, size_t> functions_, labels_;
    std::vector<size_t> globals_;
    uint32_t entry_ = 0, seed_ = 0, colours_ = 0;
    const gd::Way* way_ = nullptr;
    const std::vector<gd::Settled>* settled_ = nullptr;
    size_t steps_ = 0;
    bool inside_ = false;
    Outcome out_;
};

size_t looked, unknown, before, after, fractions, halves, proven, proofs, fixed;
gd::Cost usual, least;

float shown(float v, bool light) {
    v = !(v > 0) ? 0 : std::min(v, 1.f);
    if (light) v = v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1 / 2.4f) - 0.055f;
    return v * 255;
}

// Whatever is said to make a number nothing, or one, does so with all else as bad as can be.
void provedRight(const char* name, const std::vector<uint32_t>& code, bool pixel, uint32_t colours) {
    const gd::Terms terms = gd::takenApart(code);
    Machine machine(code);
    for (auto& o : terms.outputs)
        for (uint32_t lane = 0; lane < 4; lane++)
            for (int one = 0; one < (pixel ? 2 : 1); one++) {
                // Blended like this only the number that is asked about counts, and what the shader is given is
                // what the one before it gives on. For one in front of the pixels there is one that gives on this.
                gd::Terms before, last;
                for (uint32_t at = 0; at < 32; at++) {
                    gd::Terms::Output given{at, {}};
                    for (uint32_t l = 0; l < 4; l++) {
                        given.lanes[l] = uint16_t(before.all.size());
                        before.all.push_back({.kind = gd::Term::Input, .place = at * 4 + l});
                    }
                    before.outputs.push_back(given);
                }
                last.all.push_back({.kind = gd::Term::Input, .place = o.location * 4 + lane});
                last.outputs.push_back({o.location, {1, 1, 1, 1}});
                const auto from = one ? VK_BLEND_FACTOR_DST_COLOR : VK_BLEND_FACTOR_ONE, to = one ? VK_BLEND_FACTOR_ZERO : VK_BLEND_FACTOR_ONE;
                const VkPipelineColorBlendAttachmentState blend = {VK_TRUE, from, to, VK_BLEND_OP_ADD, from, to, VK_BLEND_OP_ADD, 1u << lane};
                const auto ways = gd::waysInVain(pixel ? before : terms, pixel ? terms : last, {{o.location, blend, one ? gd::Reach::Above : gd::Reach::Any}}, false);
                proven += !ways.empty();
                for (auto& way : ways)
                    for (uint32_t seed = 1; seed <= 16; seed++) {
                        const Outcome is = machine.run(seed, colours, &way);
                        // With such numbers it may go round for ever.
                        if (!is.known) break;
                        auto at = is.written.find({o.location, lane});
                        if (at == is.written.end()) return FAIL("%s: nothing at %u, %u", name, o.location, lane);
                        proofs++;
                        if (asFloat(at->second) != float(one)) return FAIL("%s: %g at %u, %u is said to be %d", name, asFloat(at->second), o.location, lane, one);
                    }
            }
}

// What of a shader's numbers are texels: all of them of the same colour, for those with a single one.
std::vector<bool> texturesOf(const std::vector<uint32_t>& code) {
    std::vector<bool> out;
    std::map<uint32_t, uint32_t> at;
    for (size_t i = 5; i < code.size(); i += code[i] >> 16) {
        const O op = O(code[i] & 0xFFFF);
        if (op == O::OpDecorate && code[i + 2] == uint32_t(spv::Decoration::Binding)) at[code[i + 1]] = code[i + 3];
        if (op != O::OpVariable || !at.count(code[i + 2])) continue;
        const uint32_t binding = at[code[i + 2]];
        if (out.size() <= binding) out.resize(binding + 1);
        out[binding] = spv::StorageClass(code[i + 3]) == spv::StorageClass::UniformConstant;
    }
    return out;
}

// With some of its numbers written into it a shader gives what it gave with these numbers.
void settledRight(const char* name, const std::vector<uint32_t>& code, uint32_t colours) {
    const auto numbers = gd::numbersOf(code);
    if (numbers.empty()) return;
    const auto textures = texturesOf(code);
    Machine first(code);
    gd::Cost cost;
    for (uint32_t seed = 1; seed <= 12; seed++) {
        std::vector<gd::Settled> some;
        for (auto s : numbers) {
            if (textures[s.binding]) {
                const uint32_t colour = mixed(mixed(seed, s.binding), 77);
                s.bits = colour % 3 == 0 ? asBits(1) : asBits(float(mixed(colour, s.place) & 3) / 3);
                if (colour % 3 < 2) some.push_back(s);
                continue;
            }
            const uint32_t kind = mixed(mixed(seed, s.binding), s.place) & 7;
            if (kind > 5) continue;
            s.bits = kind < 3 ? 0 : kind < 5 ? asBits(1) : 2;
            some.push_back(s);
        }
        const auto shorter = gd::settled(code, some, cost);
        least.looks += cost.looks, least.work += cost.work;
        gd::settled(code, {}, cost);
        usual.looks += cost.looks, usual.work += cost.work;
        Machine second(shorter);
        const Outcome wanted = first.run(seed, colours, nullptr, &some), is = second.run(seed, colours, nullptr, &some);
        if (!wanted.known) continue;
        if (!is.known || is.discarded != wanted.discarded) return FAIL("%s, settled %u: %s", name, seed, is.known ? "left out here and not there" : "it cannot be run");
        fixed++;
        if (wanted.discarded) continue;
        for (auto& [where, bits] : wanted.written) {
            auto at = is.written.find(where);
            if (at == is.written.end()) return FAIL("%s, settled %u: nothing at %u, %u", name, seed, where.first, where.second);
            const float x = asFloat(bits), y = asFloat(at->second);
            // Where it came to no number at all, nothing times that is nothing now.
            if (bits == at->second || !(std::fabs(x) < 1e30f) || std::fabs(x - y) <= 1e-4f * std::max(1.f, std::fabs(x))) continue;
            return FAIL("%s, settled %u: %g and not %g at %u, %u", name, seed, y, x, where.first, where.second);
        }
    }
}

// The numbers with which games switch off parts of a few of the shaders below: nothing of it glows, and what
// colours it is white.
std::vector<gd::Settled> switchedOff(const std::string& name, const std::vector<uint32_t>& code) {
    static const std::map<std::string, std::map<uint32_t, float>> known = {
        {"ps_5_0 flat_lit", {{0, 1.f}, {1, 1.f}, {2, 1.f}, {3, 1.f}, {7, 0.f}, {8, 1.f}}},
        {"ps_5_0 graded", {{4, 1.f}, {5, 1.f}, {8, 0.f}, {9, 0.f}}},
        // Neither sharpened nor grained, and nothing glows: it is only graded, with darker edges.
        {"ps_5_0 finished", {{6, 0.f}, {7, 0.f}, {15, 0.f}, {21, 0.f}, {24, 1.f}, {30, 0.f}}},
    };
    std::vector<gd::Settled> out;
    auto at = known.find(name);
    if (at == known.end()) return out;
    const auto textures = texturesOf(code);
    for (auto s : gd::numbersOf(code))
        if (auto is = at->second.find(s.place); !textures[s.binding] && is != at->second.end()) out.push_back({s.binding, s.place, asBits(is->second)});
    return out;
}

// Leaves a pixel shader where test/host/compiled.cpp shows what the phone's driver makes of it: as it was
// translated, made shorter, made shorter for targets that hold pictures, and that with parts of it switched off.
void leave(const char* name, const std::vector<uint32_t>& code, const std::vector<uint32_t>& shorter, const std::vector<uint32_t>& picture) {
    static const char* const folder = getenv("GAMEDECK_TEST_SHADERS");
    static std::map<std::string, int> times;
    if (!folder) return;
    std::string path = name;
    std::replace(path.begin(), path.end(), ' ', '-');
    path = std::string(folder) + "/" + path + (times[path]++ ? "-" + std::to_string(times[path]) : "");
    std::vector<uint32_t> off;
    if (const auto numbers = switchedOff(name, shorter); !numbers.empty()) {
        gd::Cost cost;
        gd::Wanted pictures;
        for (auto& to : pictures.colours) to = gd::Colours::Picture;
        pictures.textures = ~0u;
        off = gd::fitted(gd::settled(shorter, numbers, cost), pictures);
    }
    const std::vector<uint32_t>* const all[] = {&code, &shorter, &picture, &off};
    for (int way = 0; way < (off.empty() ? 3 : 4); way++)
        if (FILE* f = fopen((path + "." + std::to_string(way) + ".spv").c_str(), "wb")) {
            fwrite(all[way]->data(), 4, all[way]->size(), f);
            fclose(f);
        }
}

// Runs [code] and what became of it over the same numbers.
void compared(const char* name, const std::vector<uint32_t>& code, bool pixel, uint32_t colours) {
    uint32_t reads;
    auto shorter = gd::optimise(code, reads);
    if (gd::unpacked(gd::packed(shorter)) != shorter) FAIL("%s: packed it is another", name);
    gd::Wanted exact, picture, light;
    for (int i = 0; i < 8; i++) picture.colours[i] = gd::Colours::Picture, light.colours[i] = gd::Colours::Light;
    exact.textures = picture.textures = light.textures = ~0u;
    const std::vector<uint32_t> made[] = {shorter, gd::fitted(shorter, exact), gd::fitted(shorter, light), gd::fitted(shorter, picture)};
    Machine first(code);
    std::vector<Machine> others(std::begin(made), std::end(made));
    for (uint32_t seed = 1; seed <= 24; seed++) {
        Outcome wanted = first.run(seed, colours);
        if (!wanted.known) {
            unknown++;
            return;
        }
        for (size_t k = 0; k < others.size(); k++) {
            if (k >= 2 && !pixel) continue;
            Outcome is = others[k].run(seed, colours);
            if (!is.known || is.discarded != wanted.discarded) return FAIL("%s, way %d: %s", name, int(k), is.known ? "left out here and not there" : "it cannot be run");
            if (seed == 1) {
                if (!k) before += wanted.instructions, after += is.instructions;
                if (k == 3) fractions += is.fractions, halves += is.halves;
            }
            if (wanted.discarded) continue;
            for (auto& [where, bits] : wanted.written) {
                auto at = is.written.find(where);
                if (at == is.written.end()) return FAIL("%s, way %d: nothing at %u, %u", name, int(k), where.first, where.second);
                float x = asFloat(bits), y = asFloat(at->second);
                if (bits == at->second || x == y || (x != x && y != y)) continue;
                bool target = pixel && where.first < 8;
                // A number that is nowhere near a colour has nothing to be compared by.
                if (k >= 2 && target && std::fabs(shown(x, k == 2) - shown(y, k == 2)) <= 1) continue;
                return FAIL("%s, way %d, numbers %u: %g and not %g at %u, %u", name, int(k), seed, y, x, where.first, where.second);
            }
        }
    }
    looked++;
    if (pixel) leave(name, code, shorter, made[3]);
    provedRight(name, shorter, pixel, colours);
    if (pixel) settledRight(name, shorter, colours);
}

}  // namespace

void lookShorter(const char* entry, const char* target, const void* data, size_t size) {
    std::string name = std::string(target) + " " + entry, error;
    if (target[0] != 'v' && target[0] != 'p' && target[0] != 'c') return;
    bool pixel = target[0] == 'p';
    if (target[3] >= '4') {
        gd::Dxbc shader;
        if (!shader.parse(data, size)) return FAIL("%s cannot be read", name.c_str());
        gd::TranslateOptions options;
        options.readAnyFormat = true;
        auto made = gd::translate(shader, options, nullptr, error);
        if (!made) return;
        uint32_t colours = 0;
        for (auto& e : shader.inputs)
            if (pixel && !_stricmp(e.name.c_str(), "color")) colours |= 1u << e.reg;
        compared(name.c_str(), made->code, pixel, colours);
        return;
    }
    gd::Shader9 shader;
    if (!shader.parse(static_cast<const DWORD*>(data))) return FAIL("%s cannot be read", name.c_str());
    gd::VertexVariant vertex;
    vertex.places = shader.writes;
    gd::PixelVariant plain;
    plain.outputs = 15;
    gd::PixelVariant foggy = plain;
    foggy.fog = gd::PixelVariant::LinearFog;
    foggy.alphaTest = 1;
    for (auto& variant : {plain, foggy}) {
        auto made = gd::translate9(shader, vertex, variant, error);
        if (made) compared(name.c_str(), made->code, pixel, 3);
        if (!pixel) break;
    }
}

// What games do to colours, and what has to stay as exact as it is.
static const char* const COLOURS = R"(
Texture2D<float4> one : register(t0); Texture2D<float4> two : register(t1); Texture2D<float> deep : register(t2);
SamplerState s : register(s0);
cbuffer all : register(b0) { float4 tint; float4 other; float4 numbers; float4 rows[8]; uint4 whole; };
struct In { float4 at : SV_Position; float4 color : COLOR; float2 uv : TEXCOORD0; float4 more : TEXCOORD1; float3 normal : TEXCOORD2; };
float4 sprite(In i) : SV_Target { float4 c = one.Sample(s, i.uv) * i.color; c.rgb *= c.a; return c * tint; }
float4 mixing(In i) : SV_Target { float4 a = one.Sample(s, i.uv), b = two.Sample(s, i.uv * 2 + numbers.xy); return lerp(a, b, b.a) * i.color; }
float4 blurred(In i) : SV_Target {
    float4 sum = 0;
    for (int k = -3; k <= 3; k++) sum += one.Sample(s, i.uv + numbers.xy * k) * (0.25 - abs(k) * 0.05);
    return sum;
}
float4 lit(In i) : SV_Target {
    float3 n = one.Sample(s, i.uv).xyz * 2 - 1;
    float3 l = normalize(i.more.xyz - i.normal * 3);
    float d = saturate(dot(normalize(n), l));
    float4 base = two.Sample(s, i.uv);
    float shine = pow(max(dot(normalize(l + float3(0, 0, 1)), n), 0.001), numbers.x * 8);
    return float4(base.rgb * tint.rgb * d + base.rgb * 0.1 + shine * base.a * 0.2, base.a);
}
float4 soft(In i) : SV_Target {
    float z = 1 / (deep.Sample(s, i.at.xy / 64) * numbers.x + numbers.y);
    return one.Sample(s, i.uv) * saturate((z - i.more.z) * numbers.z) * i.color;
}
float4 early(In i) : SV_Target {
    float4 a = one.Sample(s, i.uv);
    if (a.a < 0.3) return i.color * 0.5;
    if (a.r > 0.8) return a * a;
    if (whole.x & 1) { a = a.bgra; if (a.g > 0.5) a *= 0.5; } else a.rgb = 1 - a.rgb;
    return a * i.color;
}
float4 left(In i) : SV_Target { float4 a = one.Sample(s, i.uv); clip(a.a - 0.4); return a * two.Sample(s, a.rg); }
float4 chosen(In i) : SV_Target {
    float4 a = one.Sample(s, i.uv), b = 0;
    switch (whole.y & 3) { case 0: b = a * 0.5; break; case 1: b = a.gbra; break; case 2: b = a + i.color * 0.25; break; default: b = rows[whole.z & 7] * a; break; }
    [loop] for (uint k = 0; k < (whole.w & 3); k++) { b = b * 0.75 + a * 0.25; if (b.r > 0.9) break; }
    return b;
}
float4 kept(In i) : SV_Target { float4 e = frac(float4(1, 255, 65025, 16581375) * i.more.z); e -= e.yzww * float4(1 / 255., 1 / 255., 1 / 255., 0); return e; }
float4 back(In i) : SV_Target { float z = dot(one.Sample(s, i.uv), float4(1, 1 / 255., 1 / 65025., 1 / 16581375.)); return two.Sample(s, float2(z, z * 3)); }
float4 table(In i) : SV_Target {
    static const float4 colors[4] = { float4(1, 0, 0, 1), float4(0, 1, 0, 1), float4(0, 0, 1, 1), float4(1, 1, 0, 1) };
    float weights[4] = { i.color.x, i.color.y, i.color.z, i.color.w };
    return colors[whole.x & 3] * one.Sample(s, i.uv) * weights[whole.y & 3];
}
float4 tone(In i) : SV_Target { float3 c = one.Sample(s, i.uv).rgb * tint.rgb * 4; c = c * (c * 2.51 + 0.03) / (c * (c * 2.43 + 0.59) + 0.14); return float4(pow(c, 1 / 2.2), 1); }
float4 flat_lit(In i) : SV_Target {
    float4 c = one.Sample(s, i.uv) * i.color * tint;
    c.rgb = lerp(c.rgb, other.rgb, other.a) * numbers.x;
    c.rgb = c.rgb * i.more.rgb + c.rgb * rows[0].rgb;
    c.rgb *= c.a;
    return c;
}
float4 bumped(In i) : SV_Target {
    float4 c = one.Sample(s, i.uv) * i.color;
    float3 n; n.xy = two.Sample(s, i.uv).wy * 2 - 1; n.z = sqrt(1 - saturate(dot(n.xy, n.xy)));
    float3 way = rows[0].xyz - i.more.xyz * rows[0].w;
    float far = dot(way, way);
    float light = max(0, dot(n, way * rsqrt(far))) / (1 + far * rows[1].w);
    float3 all = c.rgb * rows[1].rgb * light + c.rgb * rows[2].rgb;
    return float4(all * c.a, c.a);
}
float4 foggy(In i) : SV_Target {
    float4 c = one.Sample(s, i.uv) * i.color;
    c.rgb = lerp(tint.rgb, c.rgb, saturate(i.more.x * numbers.z + numbers.w));
    c.a *= saturate(i.more.y);
    return c;
}
float4 graded(In i) : SV_Target {
    float3 c = one.Sample(s, i.uv).rgb + two.Sample(s, i.uv).rgb * numbers.x;
    float2 off = (i.uv - 0.5) * numbers.y;
    c *= lerp(tint.rgb, 1, pow(saturate(1 - dot(off, off)), numbers.z));
    float grey = dot(c, float3(0.22, 0.707, 0.071));
    c = lerp(grey.xxx, c, other.x);
    c = (c - 0.5) * other.y + 0.5;
    return float4(saturate(c), 1);
}
// All that games put over a finished picture, in one: sharpened, with a glow, graded by a table laid out flat, darker
// at the edges, and with grain.
float3 looked_up(float3 c) {
    c = saturate(c);
    float blue = c.b * 15, slice = floor(blue);
    float2 at = float2((c.r * 15 + 0.5) / 256 + slice / 16, (c.g * 15 + 0.5) / 16);
    return lerp(two.SampleLevel(s, at, 0).rgb, two.SampleLevel(s, at + float2(1 / 16., 0), 0).rgb, blue - slice);
}
float4 finished(In i) : SV_Target {
    float4 c = one.Sample(s, i.uv);
    float3 around = one.Sample(s, i.uv + numbers.xy * float2(1, 1)).rgb + one.Sample(s, i.uv + numbers.xy * float2(-1, 1)).rgb
                  + one.Sample(s, i.uv + numbers.xy * float2(1, -1)).rgb + one.Sample(s, i.uv + numbers.xy * float2(-1, -1)).rgb;
    c.rgb += clamp((c.rgb - around * 0.25) * other.z, -other.w, other.w);
    c.rgb += two.Sample(s, i.uv).rgb * rows[0].rgb * rows[0].w;
    float2 far = abs(i.uv - rows[1].xy) * rows[1].z;
    far.x *= lerp(1, rows[2].x, rows[2].y);
    float edge = pow(saturate(1 - dot(far, far)), rows[2].z);
    c.rgb *= lerp(tint.rgb, 1, edge);
    c.rgb = lerp(c.rgb, looked_up(c.rgb), rows[3].x);
    float grain = frac(sin(dot(i.uv + rows[4].xy, float2(12.9898, 78.233))) * 43758.5453) - 0.5;
    c.rgb += c.rgb * grain * rows[4].z;
    return float4(saturate(c.rgb), 1);
}
float4 spread(In i) : SV_Target {
    float4 c = one.Sample(s, i.uv) * 0.2270270270;
    c += (one.Sample(s, i.uv + numbers.xy) + one.Sample(s, i.uv - numbers.xy)) * 0.3162162162;
    c += (one.Sample(s, i.uv + numbers.zw) + one.Sample(s, i.uv - numbers.zw)) * 0.0702702703;
    return c * tint;
}
)";

TEST(shorter_shaders) {
    static const char* const names[] = {"sprite", "mixing", "blurred", "lit", "soft", "early", "left", "chosen", "kept", "back", "table", "tone", "flat_lit", "bumped", "foggy", "graded", "spread", "finished"};
    for (auto name : names) {
        size_t old[] = {before, after, fractions, halves};
        compile(COLOURS, name, "ps_5_0");
        printf("    %s: %zu instructions became %zu, %zu of %zu with half the bits\n", name, before - old[0], after - old[1], halves - old[3], fractions - old[2]);
    }
    printf("    %zu shaders were run both ways, %zu were not known; %zu instructions became %zu, %zu of %zu with half the bits\n", looked, unknown, before, after, halves, fractions);
    printf("    %zu numbers are nothing or one for a reason that is known, which held %zu times\n", proven, proofs);
    printf("    with some numbers written into them %zu times: %u looks at textures became %u, and %u numbers to work out %u\n", fixed, usual.looks, least.looks, usual.work, least.work);
    CHECK(looked >= std::size(names));
    CHECK(fixed >= 100 && least.looks < usual.looks && least.work < usual.work * 9 / 10);
    CHECK(proven >= 20 && proofs >= 1000);
    CHECK(after < before * 3 / 4);

    // What the report tells of a shader: the place of the second look is made of what the first has brought.
    auto outline = [&](const char* name) {
        auto from = compile(COLOURS, name, "ps_5_0");
        gd::Dxbc is;
        std::string wrong;
        if (!from || !is.parse(from->GetBufferPointer(), from->GetBufferSize())) return std::string();
        auto made = gd::translate(is, {}, nullptr, wrong);
        uint32_t reads;
        return made ? gd::outlineOf(gd::optimise(made->code, reads)) : std::string();
    };
    for (auto name : {"back", "graded", "spread", "finished", "chosen"}) {
        const std::string text = outline(name);
        printf("    %s: %s\n", name, text.c_str());
        CHECK(text.size() <= 440 && text.find(' ') == std::string::npos);
    }
    CHECK(outline("back").find("<in+") != std::string::npos);
    CHECK(outline("back").find("<#0") != std::string::npos);
    CHECK(outline("chosen").find("loop=1") != std::string::npos);
    CHECK(outline("spread").find("<in~,c*4") != std::string::npos);

    // The plainest thing of all: nothing of it needs every bit, and nothing of it is asked for but once.
    auto code = compile(COLOURS, "sprite", "ps_5_0");
    if (!code) return;
    gd::Dxbc shader;
    std::string error;
    CHECK(shader.parse(code->GetBufferPointer(), code->GetBufferSize()));
    auto made = gd::translate(shader, {}, nullptr, error);
    if (!made) return FAIL("%s", error.c_str());
    uint32_t reads;
    auto shorter = gd::optimise(made->code, reads);
    CHECK(reads == 6);   // the colour and the coordinates, and not the position
    gd::Wanted wanted;
    wanted.textures = ~0u;
    auto count = [&](gd::Colours how, O op, bool half) {
        wanted.colours[0] = how;
        auto words = gd::fitted(shorter, wanted);
        std::vector<bool> marked(words[3]);
        size_t n = 0;
        for (size_t at = 5; at < words.size(); at += words[at] >> 16) {
            O is = O(words[at] & 0xFFFF);
            if (is == O::OpDecorate && words[at + 2] == uint32_t(spv::Decoration::RelaxedPrecision)) marked[words[at + 1]] = true;
            n += is == op && (!half || marked[words[at + 2]]);
        }
        return n;
    };
    size_t all = count(gd::Colours::Exact, O::OpFMul, false);
    CHECK(all >= 3 && all <= 4);
    CHECK(count(gd::Colours::Exact, O::OpFMul, true) == 0);
    CHECK(count(gd::Colours::Light, O::OpFMul, true) == all);
    CHECK(count(gd::Colours::Picture, O::OpFMul, true) == all);
    // Of textures that may hold anything, nothing is halved.
    wanted.textures = 0;
    CHECK(count(gd::Colours::Picture, O::OpFMul, true) == 0);
    CHECK(count(gd::Colours::Exact, O::OpVariable, false) == 6);   // two textures' worth of things, the numbers, two inputs and an output
}
