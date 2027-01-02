#include "optimise.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <initializer_list>
#include <map>
#include <spirv/unified1/GLSL.std.450.h>
#include <spirv/unified1/spirv.hpp11>
#include <unordered_map>

namespace gd {
namespace {

using Id = uint32_t;
using O = spv::Op;
using spv::Decoration;
using spv::StorageClass;

constexpr uint32_t NONE = ~0u;

// Whether a type and a name come first.
enum class Form : uint8_t { Unknown, Plain, Named, Typed };

Form formOf(O op) {
    switch (op) {
    case O::OpStore: case O::OpBranch: case O::OpBranchConditional: case O::OpSwitch: case O::OpSelectionMerge: case O::OpLoopMerge:
    case O::OpReturn: case O::OpUnreachable: case O::OpFunctionEnd: case O::OpDemoteToHelperInvocation: case O::OpEmitVertex:
    case O::OpEndPrimitive: case O::OpEmitStreamVertex: case O::OpEndStreamPrimitive: case O::OpImageWrite: case O::OpControlBarrier:
    case O::OpMemoryBarrier: return Form::Plain;
    case O::OpLabel: case O::OpTypeVoid: case O::OpTypeBool: case O::OpTypeInt: case O::OpTypeFloat: case O::OpTypeVector:
    case O::OpTypeArray: case O::OpTypeRuntimeArray: case O::OpTypeStruct: case O::OpTypePointer: case O::OpTypeFunction:
    case O::OpTypeImage: case O::OpTypeSampler: case O::OpTypeSampledImage: return Form::Named;
    case O::OpConstant: case O::OpConstantComposite: case O::OpConstantNull: case O::OpConstantTrue: case O::OpConstantFalse:
    case O::OpUndef: case O::OpVariable: case O::OpFunction: case O::OpFunctionCall: case O::OpPhi: case O::OpLoad: case O::OpAccessChain:
    case O::OpArrayLength: case O::OpCompositeConstruct: case O::OpCompositeExtract: case O::OpCompositeInsert: case O::OpVectorShuffle:
    case O::OpSelect: case O::OpBitcast: case O::OpExtInst: case O::OpDot: case O::OpVectorTimesScalar:
    case O::OpFAdd: case O::OpFSub: case O::OpFMul: case O::OpFDiv: case O::OpFNegate:
    case O::OpIAdd: case O::OpISub: case O::OpIMul: case O::OpUDiv: case O::OpUMod: case O::OpSNegate: case O::OpIAddCarry:
    case O::OpISubBorrow: case O::OpUMulExtended: case O::OpSMulExtended:
    case O::OpBitwiseAnd: case O::OpBitwiseOr: case O::OpBitwiseXor: case O::OpNot: case O::OpShiftLeftLogical:
    case O::OpShiftRightLogical: case O::OpShiftRightArithmetic: case O::OpBitCount: case O::OpBitReverse:
    case O::OpBitFieldInsert: case O::OpBitFieldSExtract: case O::OpBitFieldUExtract:
    case O::OpLogicalAnd: case O::OpLogicalOr: case O::OpLogicalNot:
    case O::OpIEqual: case O::OpINotEqual: case O::OpSLessThan: case O::OpSGreaterThan: case O::OpSGreaterThanEqual: case O::OpULessThan:
    case O::OpUGreaterThanEqual: case O::OpFOrdEqual: case O::OpFUnordNotEqual: case O::OpFOrdLessThan: case O::OpFOrdLessThanEqual:
    case O::OpFOrdGreaterThan: case O::OpFOrdGreaterThanEqual:
    case O::OpConvertFToS: case O::OpConvertFToU: case O::OpConvertSToF: case O::OpConvertUToF:
    case O::OpDPdx: case O::OpDPdy: case O::OpDPdxFine: case O::OpDPdyFine: case O::OpDPdxCoarse: case O::OpDPdyCoarse:
    case O::OpSampledImage: case O::OpImageSampleImplicitLod: case O::OpImageSampleExplicitLod: case O::OpImageSampleDrefImplicitLod:
    case O::OpImageSampleDrefExplicitLod: case O::OpImageFetch: case O::OpImageGather: case O::OpImageDrefGather: case O::OpImageRead:
    case O::OpImageQuerySize: case O::OpImageQuerySizeLod: case O::OpImageQueryLod: case O::OpImageQueryLevels: case O::OpImageQuerySamples:
    case O::OpImageTexelPointer: case O::OpAtomicExchange: case O::OpAtomicCompareExchange: case O::OpAtomicIAdd: case O::OpAtomicISub:
    case O::OpAtomicSMin: case O::OpAtomicUMin: case O::OpAtomicSMax: case O::OpAtomicUMax: case O::OpAtomicAnd: case O::OpAtomicOr:
    case O::OpAtomicXor: return Form::Typed;
    default: return Form::Unknown;
    }
}

bool ends(O op) {
    return op == O::OpBranch || op == O::OpBranchConditional || op == O::OpSwitch || op == O::OpReturn || op == O::OpUnreachable;
}
bool atomic(O op) { return op >= O::OpAtomicLoad && op <= O::OpAtomicXor; }

// Whether the same words always give the same, and nothing happens on the way. Loads are looked at apart.
bool pure(O op) {
    if (formOf(op) != Form::Typed || atomic(op)) return false;
    switch (op) {
    case O::OpFunction: case O::OpFunctionCall: case O::OpVariable: case O::OpPhi: case O::OpLoad: case O::OpImageRead: case O::OpUndef:
    case O::OpImageTexelPointer: return false;
    default: return true;
    }
}

bool eitherWay(O op) {
    switch (op) {
    case O::OpFAdd: case O::OpFMul: case O::OpIAdd: case O::OpIMul: case O::OpBitwiseAnd: case O::OpBitwiseOr: case O::OpBitwiseXor:
    case O::OpLogicalAnd: case O::OpLogicalOr: case O::OpIEqual: case O::OpINotEqual: case O::OpFOrdEqual: case O::OpFUnordNotEqual:
    case O::OpDot: return true;
    default: return false;
    }
}

float number(uint32_t bits) { return std::bit_cast<float>(bits); }
uint32_t bitsOf(float v) { return std::bit_cast<uint32_t>(v); }
// Chips take the very smallest numbers for zero, and shaders move whole numbers about as if they were fractions.
bool regular(uint32_t bits) { return std::isnormal(number(bits)) || !(bits << 1); }

struct Ins {
    O op = O::OpNop;
    uint32_t count = 0;   // words after type and name
    uint32_t at = 0;      // where these begin
    Id type = 0, id = 0;
};

enum class Kind : uint8_t { Other, Float, Signed, Unsigned, Truth };
struct Shape {
    Kind kind = Kind::Other;
    int n = 1;
};

// One component of a value. From nowhere when nobody has ever written it.
struct Part {
    Id from = 0;
    int lane = 0;
    bool operator==(const Part&) const = default;
};

class Module {
public:
    bool read(const std::vector<uint32_t>& code);
    bool join();
    void values();
    void shorten();
    void leaveOut(uint32_t outputs);
    void sweep();
    void halve(const Colours* colours, uint32_t textures);
    void weigh();
    std::vector<uint32_t> write(bool named);
    Terms terms();
    void settle(const std::vector<Settled>& numbers);
    bool straighten();
    Cost cost() const;
    std::vector<Settled> numbers() const;
    // The locations something is still read from.
    uint32_t reads() const {
        uint32_t out = 0;
        for (auto& [id, location] : locations_)
            if (location < 32 && flags_[id] & LIVE && storage(id) == StorageClass::Input) out |= 1u << location;
        return out;
    }
    bool pixel() const { return model_ == uint32_t(spv::ExecutionModel::Fragment); }

private:
    struct Block {
        Id label = 0;
        std::vector<uint32_t> code;    // the last one ends it
        std::vector<uint32_t> before, after;
        uint32_t above = NONE;         // that every way here leads through
        uint32_t in = 0, out = 0;      // numbers that tell whether one is above another
        bool met = false;
    };
    struct Function {
        uint32_t head = NONE;
        std::vector<Block> blocks;
    };
    struct Note {
        O op;
        uint32_t at, count;            // the first word is what it is about
    };

    // ---- Words ----
    const uint32_t* w(const Ins& i) const { return words_.data() + i.at; }
    uint32_t* w(const Ins& i) { return words_.data() + i.at; }
    const Ins& def(Id id) const { return all_[def_[id]]; }
    Id fresh() {
        def_.push_back(NONE);
        alias_.push_back(0);
        flags_.push_back(0);
        return Id(def_.size() - 1);
    }
    uint32_t make(O op, Id type, Id id, const std::vector<uint32_t>& words) {
        Ins i{op, uint32_t(words.size()), uint32_t(words_.size()), type, id};
        words_.insert(words_.end(), words.begin(), words.end());
        all_.push_back(i);
        if (id) def_[id] = uint32_t(all_.size() - 1);
        return uint32_t(all_.size() - 1);
    }
    void become(uint32_t index, O op, const std::vector<uint32_t>& words) {
        Ins& i = all_[index];
        i.op = op;
        i.count = uint32_t(words.size());
        i.at = uint32_t(words_.size());
        words_.insert(words_.end(), words.begin(), words.end());
    }
    Id resolved(Id id) {
        while (Id next = alias_[id]) {
            if (Id further = alias_[next]) alias_[id] = further;
            id = next;
        }
        return id;
    }
    // Calls [f] with every word that names something, so that it may be changed.
    template <class F>
    void names(const Ins& i, F f);

    // ---- Types and constants ----
    Shape shape(Id type) const {
        const Ins& t = def(type);
        switch (t.op) {
        case O::OpTypeFloat: return {Kind::Float, 1};
        case O::OpTypeInt: return {w(t)[1] ? Kind::Signed : Kind::Unsigned, 1};
        case O::OpTypeBool: return {Kind::Truth, 1};
        case O::OpTypeVector: return {shape(w(t)[0]).kind, int(w(t)[1])};
        default: return {};
        }
    }
    Shape shapeOf(Id value) const { return shape(def(value).type); }
    Id scalar(Id type) const { return def(type).op == O::OpTypeVector ? w(def(type))[0] : type; }
    Id once(O op, Id type, const std::vector<uint32_t>& words) {
        std::vector<uint32_t> key{uint32_t(op), type};
        key.insert(key.end(), words.begin(), words.end());
        auto [at, isNew] = known_.try_emplace(key, 0);
        if (isNew) {
            at->second = fresh();
            globals_.push_back(make(op, type, at->second, words));
        }
        return at->second;
    }
    Id vectorOf(Id one, int n) { return n == 1 ? one : once(O::OpTypeVector, 0, {one, uint32_t(n)}); }
    Id truth(int n) { return vectorOf(once(O::OpTypeBool, 0, {}), n); }
    Id constant(Id type, const uint32_t* bits) {
        Shape s = shape(type);
        if (s.n > 1) {
            std::vector<uint32_t> parts;
            for (int i = 0; i < s.n; i++) parts.push_back(constant(scalar(type), bits + i));
            return once(O::OpConstantComposite, type, parts);
        }
        if (s.kind == Kind::Truth) return once(*bits ? O::OpConstantTrue : O::OpConstantFalse, type, {});
        return once(O::OpConstant, type, {*bits});
    }
    Id undefined(Id type) { return once(O::OpUndef, type, {}); }
    Part trace(Id v, int lane) const;
    bool constantPart(Id v, int lane, uint32_t& bits) const;
    bool allAre(Id v, uint32_t bits) const {
        uint32_t is;
        for (int i = 0, n = shapeOf(v).n; i < n; i++)
            if (!constantPart(v, i, is) || is != bits) return false;
        return true;
    }

    // ---- Ways through the shader ----
    void graph();
    bool above(uint32_t a, uint32_t b) const { return blocks_[a].in <= blocks_[b].in && blocks_[b].out <= blocks_[a].out; }
    StorageClass storage(Id pointer) const {
        const Ins* i = &def(pointer);
        while (i->op == O::OpAccessChain) i = &def(w(*i)[0]);
        return i->op == O::OpVariable ? StorageClass(w(*i)[0]) : StorageClass::Max;
    }
    Id root(Id pointer) const {
        while (def(pointer).op == O::OpAccessChain) pointer = w(def(pointer))[0];
        return pointer;
    }

    // ---- Shortening ----
    Id simpler(uint32_t index);
    Id gathered(uint32_t index);
    Id recast(uint32_t index);
    Id inType(Id v, Id type);
    Id assembled(Id type, const Part* parts);
    Id truths(Id v, bool strict, bool& turned);
    Id folded(const Ins& i);
    bool foldLane(const Ins& i, Kind kind, const uint32_t* a, uint32_t& out) const;
    Id sameAsBefore(uint32_t index);
    // An instruction in front of the one that is looked at.
    Id put(O op, Id type, const std::vector<uint32_t>& words);

    // ---- Half the bits ----
    struct Fact {
        float most = INFINITY;    // what it is taken to be at the most, whatever its sign
        bool plus = false;        // taken never to be below nothing
        bool colour = false;      // comes of a texture or of something as small, times whatever
    };
    enum Need : uint8_t { Unused, Shown, Lit, Whole };
    Fact fact(Id v, int lane) const;
    bool alongItself(Part one, Part length) const;
    void learn(const Ins& i);
    bool colourTexture(const Ins& i) const;
    bool tames(const Ins& i) const;
    void widen();
    bool demand(const Ins& i);
    void ask(Id v, int lane, Need need);
    void askAll(Id v, Need need) {
        for (int i = 0, n = shapeOf(v).n; i < n && i < 4; i++) ask(v, i, need);
    }

    // ---- The game's numbers ----
    // Whether what is loaded is of these, from a place that is always the same: the first of them is at [place].
    bool ofGame(const Ins& load, uint32_t& binding, uint32_t& place) const;
    // Whether it samples a texture, which gives the same wherever that is of a single colour.
    bool ofTexture(const Ins& i, uint32_t& binding) const;
    Id looser(uint32_t index);

    // ---- What a number is made of ----
    uint16_t add(const Term& t) {
        if (apart_.all.size() >= MOST_TERMS) return 0;
        apart_.all.push_back(t);
        return uint16_t(apart_.all.size() - 1);
    }
    uint16_t fixed(uint32_t bits) { return add({.kind = Term::Fixed, .bits = bits}); }
    uint16_t term(Id v, int lane);
    uint16_t taken(const Ins& i, int lane);

    // A shader that goes further than this is not looked into any deeper, so that it takes no longer than others.
    static constexpr size_t MOST_TERMS = 4096;
    static constexpr int DEEPEST = 100;
    static constexpr uint8_t PRECISE = 1, COLOUR = 2, LIVE = 4, HALF = 8, WIDE = 16;

    std::vector<uint32_t> words_;
    std::vector<Ins> all_;
    std::vector<uint32_t> def_;
    std::vector<Id> alias_;
    std::vector<uint8_t> flags_;
    std::vector<uint32_t> head_;                   // everything in front of the entry point, as it is
    std::vector<uint32_t> library_, name_;
    std::vector<Note> modes_, notes_;
    std::vector<uint32_t> globals_;
    std::map<std::vector<uint32_t>, Id> known_;
    std::unordered_map<Id, uint32_t> locations_, bindings_;
    std::vector<Function> functions_;
    std::vector<Block> blocks_;
    std::vector<uint32_t> order_;                  // blocks, each after those above it
    std::unordered_map<Id, uint32_t> blockAt_;
    std::vector<uint32_t> home_;                   // the block of each value
    std::unordered_map<uint64_t, std::vector<uint32_t>> before_;
    std::vector<uint32_t>* here_ = nullptr;
    uint32_t block_ = 0;
    std::vector<Fact> facts_;
    std::vector<uint8_t> needs_;
    const Colours* colours_ = nullptr;
    uint32_t textures_ = 0;
    Terms apart_;
    std::unordered_map<uint64_t, uint16_t> termOf_;
    int deep_ = 0;
    bool changed_ = false, feedback_ = false, loose_ = false;
    uint32_t version_ = 0, model_ = 0;
    Id entry_ = 0;
};

template <class F>
void Module::names(const Ins& i, F f) {
    uint32_t n = i.count;
    auto some = [&](uint32_t from, uint32_t to) {
        for (uint32_t k = from; k < std::min(to, n); k++) f(words_[i.at + k]);
    };
    // What follows the word that tells which operands there are.
    auto image = [&](uint32_t mask) {
        some(0, mask);
        some(mask + 1, n);
    };
    switch (i.op) {
    case O::OpTypeInt: case O::OpTypeFloat: case O::OpConstant: case O::OpConstantNull: case O::OpFunctionEnd: return;
    case O::OpTypeVector: case O::OpTypeImage: case O::OpCompositeExtract: case O::OpSelectionMerge: case O::OpArrayLength: return some(0, 1);
    case O::OpTypePointer: case O::OpVariable: case O::OpFunction: return some(1, 2);
    case O::OpCompositeInsert: case O::OpVectorShuffle: case O::OpLoopMerge: return some(0, 2);
    case O::OpBranchConditional: return some(0, 3);
    case O::OpExtInst: return image(1);
    case O::OpImageSampleImplicitLod: case O::OpImageSampleExplicitLod: case O::OpImageFetch: case O::OpImageRead: return image(2);
    case O::OpImageSampleDrefImplicitLod: case O::OpImageSampleDrefExplicitLod: case O::OpImageGather: case O::OpImageDrefGather:
    case O::OpImageWrite: return image(3);
    case O::OpSwitch:
        some(0, 2);
        for (uint32_t k = 3; k < n; k += 2) f(words_[i.at + k]);
        return;
    default: return some(0, n);
    }
}

// ================ Reading ================

bool Module::read(const std::vector<uint32_t>& code) {
    if (code.size() < 5 || code[0] != spv::MagicNumber) return false;
    version_ = code[1];
    def_.assign(code[3], NONE);
    alias_.assign(code[3], 0);
    flags_.assign(code[3], 0);
    words_.reserve(code.size() * 2);
    all_.reserve(code.size() / 3);
    // The word 0 of nothing: every id that is not there leads to it.
    all_.push_back({});
    std::fill(def_.begin(), def_.end(), 0u);
    bool inside = false;
    for (size_t at = 5; at < code.size();) {
        uint32_t count = code[at] >> 16;
        O op = O(code[at] & 0xFFFF);
        if (!count || at + count > code.size()) return false;
        const uint32_t* from = &code[at + 1];
        uint32_t n = count - 1;
        auto note = [&](std::vector<Note>& where) {
            where.push_back({op, uint32_t(words_.size()), n});
            words_.insert(words_.end(), from, from + n);
        };
        switch (op) {
        // Numbers of 64 bits take up two places where this follows one: such a shader stays as it is.
        case O::OpCapability:
            if (n && from[0] == uint32_t(spv::Capability::Float64)) return false;
            [[fallthrough]];
        case O::OpExtension: case O::OpMemoryModel:
            head_.insert(head_.end(), &code[at], &code[at] + count);
            // Instructions of others come between the extensions and the memory model.
            break;
        case O::OpExtInstImport: library_.assign(from, from + n); break;
        case O::OpEntryPoint: {
            if (n < 3 || entry_) return false;
            model_ = from[0];
            entry_ = from[1];
            uint32_t end = 2;
            while (end < n && from[end] >> 24) end++;
            name_.assign(from + 2, from + end + 1);
            break;
        }
        case O::OpExecutionMode:
            feedback_ |= n > 1 && from[1] == uint32_t(spv::ExecutionMode::Xfb);
            note(modes_);
            break;
        case O::OpName:
            if (from[0] >= def_.size()) return false;
            flags_[from[0]] |= COLOUR;
            break;
        case O::OpDecorate: case O::OpMemberDecorate:
            if (n < 2 || from[0] >= def_.size()) return false;
            if (op == O::OpDecorate && from[1] == uint32_t(Decoration::NoContraction)) flags_[from[0]] |= PRECISE;
            if (op == O::OpDecorate && from[1] == uint32_t(Decoration::Location)) locations_[from[0]] = from[2];
            if (op == O::OpDecorate && from[1] == uint32_t(Decoration::Binding)) bindings_[from[0]] = from[2];
            note(notes_);
            break;
        default: {
            Form form = formOf(op);
            uint32_t skip = form == Form::Typed ? 2 : form == Form::Named ? 1 : 0;
            if (form == Form::Unknown || n < skip) return false;
            Ins i{op, n - skip, uint32_t(words_.size()), form == Form::Typed ? from[0] : 0, form == Form::Typed ? from[1] : form == Form::Named ? from[0] : 0};
            if (i.id >= def_.size() || i.type >= def_.size()) return false;
            words_.insert(words_.end(), from + skip, from + n);
            all_.push_back(i);
            uint32_t index = uint32_t(all_.size() - 1);
            if (i.id) def_[i.id] = index;
            if (op == O::OpFunction) {
                inside = true;
                functions_.push_back({index, {}});
            } else if (op == O::OpFunctionEnd) {
                inside = false;
            } else if (!inside) {
                globals_.push_back(index);
                // Variables, and types that were made apart for their notes, stay as many as they are.
                if (op != O::OpVariable && op != O::OpTypeStruct && op != O::OpTypeRuntimeArray && op != O::OpTypeArray) {
                    std::vector<uint32_t> key{uint32_t(op), i.type};
                    key.insert(key.end(), from + skip, from + n);
                    known_.try_emplace(std::move(key), i.id);
                }
            } else if (op == O::OpLabel) {
                functions_.back().blocks.emplace_back().label = i.id;
            } else {
                auto& blocks = functions_.back().blocks;
                if (blocks.empty()) return false;
                blocks.back().code.push_back(index);
            }
            break;
        }
        }
        at += count;
    }
    if (!entry_ || library_.empty() || functions_.empty()) return false;
    // A name of something that is nowhere would lead astray later.
    bool whole = true;
    for (auto& i : all_) {
        if (i.type && !def_[i.type]) whole = false;
        names(i, [&](uint32_t& id) { whole &= id == library_[0] || (id < def_.size() && def_[id]); });
    }
    for (auto& f : functions_)
        for (auto& b : f.blocks) whole &= !b.code.empty() && ends(all_[b.code.back()].op);
    return whole;
}

// Puts the function that has the shader into the one that calls it.
bool Module::join() {
    if (functions_.size() == 1) {
        blocks_ = std::move(functions_[0].blocks);
        return true;
    }
    if (functions_.size() != 2) return false;
    Function &inner = functions_[0], &outer = functions_[1];
    if (all_[outer.head].id != entry_ || outer.blocks.size() != 1) return false;
    auto& line = outer.blocks[0].code;
    size_t call = NONE;
    for (size_t k = 0; k < line.size(); k++) {
        if (all_[line[k]].op != O::OpFunctionCall) continue;
        if (call != NONE) return false;
        call = k;
    }
    if (call == NONE) return false;
    std::vector<uint32_t> first(line.begin(), line.begin() + ptrdiff_t(call)), last(line.begin() + ptrdiff_t(call) + 1, line.end());

    // What nobody can come to only hides how the rest is built.
    std::unordered_map<Id, uint32_t> at;
    for (uint32_t k = 0; k < inner.blocks.size(); k++) at[inner.blocks[k].label] = k;
    std::vector<bool> met(inner.blocks.size());
    std::vector<uint32_t> open{0};
    met[0] = true;
    while (!open.empty()) {
        const Ins& end = all_[inner.blocks[open.back()].code.back()];
        open.pop_back();
        names(end, [&](uint32_t& id) {
            auto to = at.find(id);
            if (to == at.end() || met[to->second]) return;
            met[to->second] = true;
            open.push_back(to->second);
        });
    }

    // Returning early leaves everything that follows out. The branch that returns goes past it all then,
    // and what followed the branch becomes the other side of it.
    struct Open {
        uint32_t merge;     // the instruction that names where it ends
        O by;
    };
    std::vector<Open> nested;
    std::vector<Id> ending;
    std::vector<uint32_t> returns;
    uint32_t final = NONE;
    for (uint32_t k = 0; k < inner.blocks.size(); k++) {
        auto& b = inner.blocks[k];
        while (!nested.empty() && w(all_[nested.back().merge])[0] == b.label) nested.pop_back();
        if (b.code.size() > 1) {
            const Ins& m = all_[b.code[b.code.size() - 2]];
            if (m.op == O::OpSelectionMerge || m.op == O::OpLoopMerge)
                nested.push_back({b.code[b.code.size() - 2], m.op == O::OpLoopMerge ? O::OpLoopMerge : all_[b.code.back()].op});
        }
        if (all_[b.code.back()].op != O::OpReturn || !met[k]) continue;
        if (nested.empty()) {
            if (final != NONE) return false;
            final = k;
        } else {
            if (nested.size() > 1 || nested[0].by != O::OpBranchConditional) return false;
            returns.push_back(k);
        }
    }
    // Which of them hold a return, from the outside in. One may hold two.
    nested.clear();
    std::vector<uint32_t> holders;
    size_t next = 0;
    for (uint32_t k = 0; k < inner.blocks.size() && next < returns.size(); k++) {
        auto& b = inner.blocks[k];
        while (!nested.empty() && w(all_[nested.back().merge])[0] == b.label) nested.pop_back();
        if (b.code.size() > 1) {
            const Ins& m = all_[b.code[b.code.size() - 2]];
            if (m.op == O::OpSelectionMerge || m.op == O::OpLoopMerge) nested.push_back({b.code[b.code.size() - 2], m.op});
        }
        if (k != returns[next]) continue;
        next++;
        uint32_t holder = nested[0].merge;
        if (holders.empty() || holders.back() != holder) {
            holders.push_back(holder);
            Id end = fresh();
            make(O::OpLabel, 0, end, {});
            ending.push_back(end);
        }
        become(b.code.back(), O::OpBranch, {ending.back()});
    }
    for (size_t k = 0; k < holders.size(); k++) w(all_[holders[k]])[0] = ending[k];

    blocks_ = std::move(inner.blocks);
    auto& entry = blocks_[0];
    entry.label = outer.blocks[0].label;
    entry.code.insert(entry.code.begin(), first.begin(), first.end());
    if (ending.empty()) {
        if (final == NONE) return false;
        blocks_[final].code.pop_back();
        blocks_[final].code.insert(blocks_[final].code.end(), last.begin(), last.end());
    } else {
        if (final != NONE) become(blocks_[final].code.back(), O::OpBranch, {ending.back()});
        for (size_t k = ending.size(); k--;) {
            auto& b = blocks_.emplace_back();
            b.label = ending[k];
            if (k) b.code.push_back(make(O::OpBranch, 0, 0, {ending[k - 1]}));
            else b.code = last;
        }
    }
    functions_[0].head = outer.head;
    return true;
}

// Finds which block leads to which, and leaves out those nobody comes to.
void Module::graph() {
    auto look = [&] {
        blockAt_.clear();
        for (uint32_t k = 0; k < blocks_.size(); k++) {
            blockAt_[blocks_[k].label] = k;
            blocks_[k].before.clear();
            blocks_[k].after.clear();
        }
        for (auto& b : blocks_)
            names(all_[b.code.back()], [&](uint32_t& id) {
                auto to = blockAt_.find(id);
                if (to != blockAt_.end() && std::find(b.after.begin(), b.after.end(), to->second) == b.after.end()) b.after.push_back(to->second);
            });
    };
    auto walk = [&] {
        order_.clear();
        for (auto& b : blocks_) b.met = false;
        std::vector<std::pair<uint32_t, size_t>> path{{0, 0}};
        blocks_[0].met = true;
        while (!path.empty()) {
            auto& [k, n] = path.back();
            if (n < blocks_[k].after.size()) {
                uint32_t to = blocks_[k].after[n++];
                if (!blocks_[to].met) {
                    blocks_[to].met = true;
                    path.push_back({to, 0});
                }
            } else {
                order_.push_back(k);
                path.pop_back();
            }
        }
        std::reverse(order_.begin(), order_.end());
    };
    look();
    walk();
    if (order_.size() < blocks_.size()) {
        // Where a branch ends has to be there even when nobody arrives.
        std::unordered_map<Id, Id> kept;
        for (uint32_t k : order_) {
            auto& code = blocks_[k].code;
            if (code.size() < 2) continue;
            const Ins& m = all_[code[code.size() - 2]];
            if (m.op != O::OpSelectionMerge && m.op != O::OpLoopMerge) continue;
            kept.try_emplace(w(m)[0], 0);
            if (m.op == O::OpLoopMerge) kept[w(m)[1]] = blocks_[k].label;
        }
        std::vector<Block> left;
        for (auto& b : blocks_) {
            auto at = kept.find(b.label);
            if (!b.met && at == kept.end()) continue;
            if (!b.met) b.code = {at->second ? make(O::OpBranch, 0, 0, {at->second}) : make(O::OpUnreachable, 0, 0, {})};
            left.push_back(std::move(b));
        }
        blocks_ = std::move(left);
        look();
        walk();
    }
    for (uint32_t k = 0; k < blocks_.size(); k++)
        for (uint32_t to : blocks_[k].after) blocks_[to].before.push_back(k);

    // What is above what: where the ways from all that come before meet.
    std::vector<uint32_t> place(blocks_.size(), NONE);
    for (uint32_t k = 0; k < order_.size(); k++) place[order_[k]] = k;
    for (auto& b : blocks_) b.above = NONE;
    blocks_[0].above = 0;
    for (bool again = true; again;) {
        again = false;
        for (uint32_t k : order_) {
            if (!k) continue;
            uint32_t meet = NONE;
            for (uint32_t p : blocks_[k].before) {
                if (!blocks_[p].met || blocks_[p].above == NONE) continue;
                if (meet == NONE) {
                    meet = p;
                    continue;
                }
                uint32_t a = p;
                while (a != meet) {
                    while (place[a] > place[meet]) a = blocks_[a].above;
                    while (place[meet] > place[a]) meet = blocks_[meet].above;
                }
            }
            if (blocks_[k].above != meet) {
                blocks_[k].above = meet;
                again = true;
            }
        }
    }
    std::vector<std::vector<uint32_t>> under(blocks_.size());
    for (uint32_t k : order_)
        if (k) under[blocks_[k].above].push_back(k);
    uint32_t clock = 0;
    std::vector<std::pair<uint32_t, size_t>> path{{0, 0}};
    blocks_[0].in = clock++;
    while (!path.empty()) {
        auto& [k, n] = path.back();
        if (n < under[k].size()) {
            uint32_t to = under[k][n++];
            blocks_[to].in = clock++;
            path.push_back({to, 0});
        } else {
            blocks_[k].out = clock++;
            path.pop_back();
        }
    }
}

// ================ Registers become values ================

void Module::values() {
    graph();
    struct Slot {
        Id type, initial;
        uint32_t of;               // the variable
    };
    struct Place {
        uint32_t slot = NONE;
        int lane = -1;
    };
    std::vector<Slot> slots;
    std::vector<uint32_t> first(def_.size(), NONE);
    std::vector<uint32_t> count(def_.size(), 0);
    std::vector<bool> kept(def_.size(), false);
    auto consider = [&](const Ins v) {
        auto where = StorageClass(w(v)[0]);
        if (where != StorageClass::Private && where != StorageClass::Function) return;
        Id type = w(def(v.type))[1], initial = v.count > 1 ? w(v)[1] : 0, one = type;
        uint32_t n = 1;
        bool list = def(type).op == O::OpTypeArray;
        if (list) {
            one = w(def(type))[0];
            if (!constantPart(w(def(type))[1], 0, n) || n > 256) return;
        }
        if (shape(one).kind == Kind::Other) return;
        first[v.id] = uint32_t(slots.size());
        count[v.id] = list ? n : 0;
        for (uint32_t k = 0; k < n; k++) {
            Id begins = 0;
            if (!initial) {
                begins = undefined(one);
            } else if (def(initial).op == O::OpConstantComposite && list) {
                begins = w(def(initial))[k];
            } else if (def(initial).op == O::OpConstantNull && list) {
                begins = once(O::OpConstantNull, one, {});
            } else {
                begins = initial;
            }
            slots.push_back({one, begins, v.id});
        }
    };
    // More constants may turn up on the way.
    for (size_t k = 0, n = globals_.size(); k < n; k++)
        if (all_[globals_[k]].op == O::OpVariable) consider(all_[globals_[k]]);
    for (uint32_t index : blocks_[0].code)
        if (all_[index].op == O::OpVariable) consider(all_[index]);
    first.resize(def_.size(), NONE);
    count.resize(def_.size(), 0);
    kept.resize(def_.size(), false);
    std::vector<Place> places(def_.size());
    for (Id v = 0; v < first.size(); v++)
        if (first[v] != NONE && !count[v]) places[v] = {first[v], -1};

    // A register whose number is worked out has to stay in memory.
    auto keep = [&](Id id) {
        if (id >= first.size()) return;
        if (first[id] != NONE) kept[id] = true;
        else if (places[id].slot != NONE) kept[slots[places[id].slot].of] = true;
    };
    for (uint32_t k : order_)
        for (uint32_t index : blocks_[k].code) {
            const Ins i = all_[index];
            if (i.op == O::OpVariable) continue;
            if (i.op == O::OpAccessChain && first[w(i)[0]] != NONE) {
                Id v = w(i)[0];
                uint32_t row = 0, lane = NONE;
                bool list = count[v];
                bool plain = i.count == (list ? 2u : 1u) + 1 || (list && i.count == 2);
                if (plain && list) plain = constantPart(w(i)[1], 0, row) && row < count[v];
                if (plain && i.count == (list ? 3u : 2u)) plain = constantPart(w(i)[i.count - 1], 0, lane) && lane < 4;
                if (plain) places[i.id] = {first[v] + row, lane == NONE ? -1 : int(lane)};
                else kept[v] = true;
                continue;
            }
            uint32_t n = 0;
            names(i, [&](uint32_t& id) {
                bool pointer = n++ == 0 && (i.op == O::OpLoad || i.op == O::OpStore);
                if (!pointer || (id < first.size() && first[id] != NONE && count[id])) keep(id);
            });
        }
    auto slotOf = [&](Id pointer) -> Place {
        Place p = places[pointer];
        return p.slot == NONE || kept[slots[p.slot].of] ? Place{} : p;
    };

    // A value that comes by several ways needs a place where they meet.
    std::vector<std::vector<uint32_t>> frontier(blocks_.size());
    for (uint32_t k : order_) {
        if (blocks_[k].before.size() < 2) continue;
        for (uint32_t p : blocks_[k].before) {
            if (!blocks_[p].met) continue;
            for (uint32_t r = p; r != blocks_[k].above; r = blocks_[r].above) {
                if (frontier[r].empty() || frontier[r].back() != k) frontier[r].push_back(k);
                if (!r) break;
            }
        }
    }
    std::vector<std::vector<uint32_t>> writers(slots.size());
    std::vector<bool> needed(slots.size(), false);
    {
        std::vector<uint32_t> written(slots.size(), NONE);
        for (uint32_t k : order_)
            for (uint32_t index : blocks_[k].code) {
                const Ins& i = all_[index];
                if (i.op != O::OpLoad && i.op != O::OpStore) continue;
                Place p = slotOf(w(i)[0]);
                if (p.slot == NONE) continue;
                // Writing a part of it reads the rest.
                if ((i.op == O::OpLoad || p.lane >= 0) && written[p.slot] != k) needed[p.slot] = true;
                if (i.op == O::OpStore && written[p.slot] != k) {
                    written[p.slot] = k;
                    writers[p.slot].push_back(k);
                }
            }
    }
    std::vector<std::vector<std::pair<uint32_t, uint32_t>>> meetings(blocks_.size());   // slot and instruction
    std::vector<uint32_t> placed(blocks_.size(), NONE);
    for (uint32_t s = 0; s < slots.size(); s++) {
        if (!needed[s]) continue;
        auto open = writers[s];
        while (!open.empty()) {
            uint32_t from = open.back();
            open.pop_back();
            for (uint32_t k : frontier[from]) {
                if (placed[k] == s) continue;
                placed[k] = s;
                meetings[k].push_back({s, make(O::OpPhi, slots[s].type, fresh(), std::vector<uint32_t>(blocks_[k].before.size() * 2, 0))});
                open.push_back(k);
            }
        }
    }

    std::vector<std::vector<Id>> after(blocks_.size());
    for (uint32_t k : order_) {
        auto& b = blocks_[k];
        std::vector<Id> now;
        if (k) now = after[b.above];
        else
            for (auto& s : slots) now.push_back(s.initial);
        std::vector<uint32_t> code;
        for (auto& [slot, index] : meetings[k]) {
            now[slot] = all_[index].id;
            code.push_back(index);
        }
        for (uint32_t index : b.code) {
            const Ins i = all_[index];
            if (i.op == O::OpAccessChain && i.id < places.size() && slotOf(i.id).slot != NONE) continue;
            if (i.op == O::OpLoad || i.op == O::OpStore) {
                Place p = slotOf(w(i)[0]);
                if (p.slot != NONE) {
                    if (i.op == O::OpLoad) {
                        if (p.lane < 0) {
                            alias_[i.id] = now[p.slot];
                            continue;
                        }
                        become(index, O::OpCompositeExtract, {now[p.slot], uint32_t(p.lane)});
                        code.push_back(index);
                        continue;
                    }
                    Id value = resolved(w(i)[1]);
                    if (p.lane < 0) {
                        now[p.slot] = value;
                        continue;
                    }
                    Id whole = fresh();
                    code.push_back(make(O::OpCompositeInsert, slots[p.slot].type, whole, {value, now[p.slot], uint32_t(p.lane)}));
                    now[p.slot] = whole;
                    continue;
                }
            }
            names(i, [&](uint32_t& id) { id = resolved(id); });
            code.push_back(index);
        }
        b.code = std::move(code);
        after[k] = std::move(now);
    }
    for (uint32_t k : order_)
        for (auto& [slot, index] : meetings[k]) {
            uint32_t at = 0;
            for (uint32_t p : blocks_[k].before) {
                Id value = blocks_[p].met ? after[p][slot] : undefined(slots[slot].type);
                w(all_[index])[at++] = value;
                w(all_[index])[at++] = blocks_[p].label;
            }
        }
}

// ================ What is worked out twice, or not at all ================

Part Module::trace(Id v, int lane) const {
    for (;;) {
        const Ins& i = def(v);
        const uint32_t* a = w(i);
        switch (i.op) {
        case O::OpUndef: return {};
        case O::OpCompositeExtract:
            if (i.count != 2 || shapeOf(a[0]).kind == Kind::Other) return {v, lane};
            v = a[0];
            lane = int(a[1]);
            break;
        case O::OpCompositeConstruct: case O::OpConstantComposite: {
            if (shape(i.type).kind == Kind::Other) return {v, lane};
            uint32_t k = 0;
            for (; k < i.count; k++) {
                int n = shapeOf(a[k]).n;
                if (lane < n) break;
                lane -= n;
            }
            if (k == i.count) return {};
            v = a[k];
            break;
        }
        case O::OpCompositeInsert:
            if (i.count != 3 || shape(i.type).kind == Kind::Other) return {v, lane};
            if (int(a[2]) == lane) {
                v = a[0];
                lane = 0;
            } else {
                v = a[1];
            }
            break;
        case O::OpVectorShuffle: {
            uint32_t k = a[2 + lane];
            if (k == NONE) return {};
            uint32_t n = uint32_t(shapeOf(a[0]).n);
            v = a[k < n ? 0 : 1];
            lane = int(k < n ? k : k - n);
            break;
        }
        default: return {v, lane};
        }
    }
}

bool Module::constantPart(Id v, int lane, uint32_t& bits) const {
    Part p = trace(v, lane);
    if (!p.from) return false;
    const Ins& i = def(p.from);
    switch (i.op) {
    case O::OpConstant: bits = w(i)[0]; return true;
    case O::OpConstantNull: case O::OpConstantFalse: bits = 0; return shape(i.type).kind != Kind::Other;
    case O::OpConstantTrue: bits = 1; return true;
    default: return false;
    }
}

Id Module::put(O op, Id type, const std::vector<uint32_t>& words) {
    Id id = fresh();
    uint32_t index = make(op, type, id, words);
    home_.resize(def_.size(), NONE);
    home_[id] = block_;
    if (Id same = sameAsBefore(index)) return same;
    here_->push_back(index);
    return id;
}

// One value of several components, by the shortest way there is.
Id Module::assembled(Id type, const Part* parts) {
    int n = shape(type).n;
    Id vectors[2] = {};
    int found = 0, scalars = 0, known = 0;
    for (int i = 0; i < n; i++) {
        if (!parts[i].from) continue;
        known++;
        if (shapeOf(parts[i].from).n == 1) {
            scalars++;
            continue;
        }
        if (parts[i].from == vectors[0] || parts[i].from == vectors[1]) continue;
        if (found < 2) vectors[found] = parts[i].from;
        found++;
    }
    if (!known) return undefined(type);
    if (n == 1) return scalars ? parts[0].from : put(O::OpCompositeExtract, type, {parts[0].from, uint32_t(parts[0].lane)});
    if (!scalars && found <= 2) {
        bool same = found == 1 && shapeOf(vectors[0]).n == n;
        for (int i = 0; i < n; i++) same &= !parts[i].from || parts[i].lane == i;
        if (same) return vectors[0];
        Id other = found == 2 ? vectors[1] : vectors[0];
        uint32_t offset = uint32_t(shapeOf(vectors[0]).n);
        std::vector<uint32_t> words{vectors[0], other};
        for (int i = 0; i < n; i++)
            words.push_back(!parts[i].from ? 0 : uint32_t(parts[i].lane) + (parts[i].from == vectors[0] ? 0 : offset));
        return put(O::OpVectorShuffle, type, words);
    }
    std::vector<uint32_t> words;
    for (int i = 0; i < n; i++) {
        if (!parts[i].from) words.push_back(undefined(scalar(type)));
        else if (shapeOf(parts[i].from).n == 1) words.push_back(parts[i].from);
        else words.push_back(put(O::OpCompositeExtract, scalar(type), {parts[i].from, uint32_t(parts[i].lane)}));
    }
    return put(O::OpCompositeConstruct, type, words);
}

// Vectors made of parts of others.
Id Module::gathered(uint32_t index) {
    const Ins i = all_[index];
    Shape s = shape(i.type);
    if (s.kind == Kind::Other || s.n > 4) return 0;
    Part parts[4];
    uint32_t bits[4] = {};
    bool constants = true, any = false;
    int scalars = 0;
    Id vectors[2] = {};
    int found = 0;
    for (int k = 0; k < s.n; k++) {
        parts[k] = trace(i.id, k);
        if (!parts[k].from) continue;
        any = true;
        constants &= constantPart(i.id, k, bits[k]);
        if (shapeOf(parts[k].from).n == 1) {
            scalars++;
        } else if (parts[k].from != vectors[0] && parts[k].from != vectors[1]) {
            if (found < 2) vectors[found] = parts[k].from;
            found++;
        }
    }
    if (!any) return undefined(i.type);
    if (constants) return constant(i.type, bits);
    if (!scalars && found == 1 && shapeOf(vectors[0]).n == s.n) {
        bool same = true;
        for (int k = 0; k < s.n; k++) same &= !parts[k].from || parts[k].lane == k;
        if (same) return vectors[0];
    }
    if (!scalars && found <= 2) {
        Id other = found == 2 ? vectors[1] : vectors[0];
        uint32_t offset = uint32_t(shapeOf(vectors[0]).n);
        std::vector<uint32_t> words{vectors[0], other};
        for (int k = 0; k < s.n; k++)
            words.push_back(!parts[k].from ? 0 : uint32_t(parts[k].lane) + (parts[k].from == vectors[0] ? 0 : offset));
        become(index, O::OpVectorShuffle, words);
    } else if (!found) {
        std::vector<uint32_t> words;
        for (int k = 0; k < s.n; k++) words.push_back(parts[k].from ? parts[k].from : undefined(scalar(i.type)));
        become(index, O::OpCompositeConstruct, words);
    }
    return 0;
}

// [v] as [type] without a cast, when it was one before it was moved about, or 0.
Id Module::inType(Id v, Id type) {
    Id one = scalar(type);
    int n = shape(type).n;
    Part parts[4];
    uint32_t bits[4] = {};
    bool constants = true, any = false;
    for (int k = 0; k < n; k++) {
        constants &= constantPart(v, k, bits[k]);
        Part p = trace(v, k);
        while (p.from && scalar(def(p.from).type) != one) {
            if (def(p.from).op != O::OpBitcast) break;
            p = trace(w(def(p.from))[0], p.lane);
        }
        parts[k] = p;
        any |= p.from != 0;
    }
    if (constants) return constant(type, bits);
    if (!any) return undefined(type);
    for (int k = 0; k < n; k++)
        if (parts[k].from && scalar(def(parts[k].from).type) != one) return 0;
    return assembled(type, parts);
}

Id Module::recast(uint32_t index) {
    const Ins i = all_[index];
    Id from = w(i)[0];
    if (Id same = inType(from, i.type)) return same;
    const Ins f = def(from);
    if (f.op == O::OpBitcast) {
        become(index, O::OpBitcast, {w(f)[0]});
    } else if (f.op == O::OpSelect) {
        Id yes = inType(w(f)[1], i.type), no = yes ? inType(w(f)[2], i.type) : 0;
        if (no) become(index, O::OpSelect, {w(f)[0], yes, no});
    }
    return 0;
}

// The conditions behind a value that Direct3D keeps as all ones or nothing, or 0 when it is none.
// Unless [strict], any other number will do for the ones.
Id Module::truths(Id v, bool strict, bool& turned) {
    int n = shapeOf(v).n;
    Part parts[4];
    for (int k = 0; k < n; k++) {
        Part p = trace(v, k);
        while (p.from && def(p.from).op == O::OpBitcast) p = trace(w(def(p.from))[0], p.lane);
        if (!p.from || def(p.from).op != O::OpSelect) return 0;
        const uint32_t* a = w(def(p.from));
        uint32_t yes, no;
        if (!constantPart(a[1], p.lane, yes) || !constantPart(a[2], p.lane, no)) return 0;
        auto on = [&](uint32_t bits) { return strict ? bits == ~0u : bits != 0; };
        bool other = !yes && on(no);
        if (!other && !(on(yes) && !no)) return 0;
        if (k && other != turned) return 0;
        turned = other;
        parts[k] = trace(a[0], shapeOf(a[0]).n == 1 ? 0 : p.lane);
        if (!parts[k].from) return 0;
    }
    return assembled(truth(n), parts);
}

bool Module::foldLane(const Ins& i, Kind kind, const uint32_t* a, uint32_t& out) const {
    auto x = number(a[0]), y = number(a[1]);
    auto fraction = [&](float v) {
        out = bitsOf(v);
        return regular(out);
    };
    auto whole = [&](uint32_t v) {
        out = v;
        return true;
    };
    int32_t s = int32_t(a[0]), t = int32_t(a[1]);
    if (kind == Kind::Float) {
        for (uint32_t k = 0; k < 3; k++)
            if (!regular(a[k])) return false;
        switch (i.op) {
        case O::OpFAdd: return fraction(x + y);
        case O::OpFSub: return fraction(x - y);
        case O::OpFMul: case O::OpVectorTimesScalar: return fraction(x * y);
        case O::OpFDiv: return y != 0 && fraction(x / y);
        case O::OpFNegate: return fraction(-x);
        case O::OpFOrdEqual: return whole(x == y);
        case O::OpFUnordNotEqual: return whole(x != y);
        case O::OpFOrdLessThan: return whole(x < y);
        case O::OpFOrdLessThanEqual: return whole(x <= y);
        case O::OpFOrdGreaterThan: return whole(x > y);
        case O::OpFOrdGreaterThanEqual: return whole(x >= y);
        case O::OpExtInst:
            switch (w(i)[1]) {
            case GLSLstd450FAbs: return fraction(std::fabs(x));
            case GLSLstd450NMin: return fraction(std::fmin(x, y));
            case GLSLstd450NMax: return fraction(std::fmax(x, y));
            case GLSLstd450NClamp: return fraction(std::fmin(std::fmax(x, y), number(a[2])));
            default: return false;
            }
        default: return false;
        }
    }
    switch (i.op) {
    case O::OpIAdd: return whole(a[0] + a[1]);
    case O::OpISub: return whole(a[0] - a[1]);
    case O::OpIMul: return whole(a[0] * a[1]);
    case O::OpSNegate: return whole(0 - a[0]);
    case O::OpNot: return whole(~a[0]);
    case O::OpBitwiseAnd: return whole(a[0] & a[1]);
    case O::OpBitwiseOr: return whole(a[0] | a[1]);
    case O::OpBitwiseXor: return whole(a[0] ^ a[1]);
    case O::OpShiftLeftLogical: return a[1] < 32 && whole(a[0] << a[1]);
    case O::OpShiftRightLogical: return a[1] < 32 && whole(a[0] >> a[1]);
    case O::OpShiftRightArithmetic: return a[1] < 32 && whole(uint32_t(s >> a[1]));
    case O::OpIEqual: return whole(a[0] == a[1]);
    case O::OpINotEqual: return whole(a[0] != a[1]);
    case O::OpULessThan: return whole(a[0] < a[1]);
    case O::OpUGreaterThanEqual: return whole(a[0] >= a[1]);
    case O::OpSLessThan: return whole(s < t);
    case O::OpSGreaterThan: return whole(s > t);
    case O::OpSGreaterThanEqual: return whole(s >= t);
    case O::OpLogicalNot: return whole(!a[0]);
    case O::OpLogicalAnd: return whole(a[0] && a[1]);
    case O::OpLogicalOr: return whole(a[0] || a[1]);
    case O::OpConvertSToF: return fraction(float(s));
    case O::OpConvertUToF: return fraction(float(a[0]));
    case O::OpExtInst:
        switch (w(i)[1]) {
        case GLSLstd450UMin: return whole(std::min(a[0], a[1]));
        case GLSLstd450UMax: return whole(std::max(a[0], a[1]));
        case GLSLstd450SMin: return whole(uint32_t(std::min(s, t)));
        case GLSLstd450SMax: return whole(uint32_t(std::max(s, t)));
        case GLSLstd450SClamp: return whole(uint32_t(std::min(std::max(s, t), int32_t(a[2]))));
        default: return false;
        }
    default: return false;
    }
}

Id Module::folded(const Ins& i) {
    Shape to = shape(i.type);
    uint32_t first = i.op == O::OpExtInst ? 2 : 0, n = i.count - first;
    if (to.kind == Kind::Other || to.n > 4 || !n || n > 3) return 0;
    uint32_t out[4] = {};
    Shape from = shapeOf(w(i)[first]);
    for (int k = 0; k < to.n; k++) {
        uint32_t a[3] = {};
        for (uint32_t m = 0; m < n; m++) {
            Id v = w(i)[first + m];
            Shape s = shapeOf(v);
            if (s.kind == Kind::Other || (s.n != 1 && s.n != to.n) || !constantPart(v, s.n == 1 ? 0 : k, a[m])) return 0;
        }
        if (!foldLane(i, from.kind, a, out[k])) return 0;
    }
    return constant(i.type, out);
}

// Another value that is the same as this one, or 0. The instruction itself may become a shorter one.
Id Module::simpler(uint32_t index) {
    const Ins i = all_[index];
    if (formOf(i.op) != Form::Typed) return 0;
    // A copy: new constants may move the words.
    uint32_t a[6] = {};
    std::copy_n(w(i), std::min<uint32_t>(i.count, 6), a);
    if (loose_)
        if (Id other = looser(index)) return other;
    switch (i.op) {
    case O::OpPhi: {
        Id only = 0;
        for (uint32_t k = 0; k < i.count; k += 2) {
            Id v = resolved(w(i)[k]);
            if (v == i.id || def(v).op == O::OpUndef || v == only) continue;
            if (only) return 0;
            only = v;
        }
        if (!only) return undefined(i.type);
        // What was never written on one way may be taken for the other, if that is known here.
        uint32_t home = home_[only];
        return home == NONE || (home != block_ && above(home, block_)) ? only : 0;
    }
    case O::OpCompositeExtract: {
        if (i.count != 2 || shapeOf(a[0]).kind == Kind::Other) return 0;
        uint32_t bits;
        if (constantPart(a[0], int(a[1]), bits)) return constant(i.type, &bits);
        Part p = trace(a[0], int(a[1]));
        if (!p.from) return undefined(i.type);
        if (shapeOf(p.from).n == 1) return p.from;
        become(index, O::OpCompositeExtract, {p.from, uint32_t(p.lane)});
        return 0;
    }
    case O::OpCompositeConstruct: case O::OpCompositeInsert: case O::OpVectorShuffle: return gathered(index);
    case O::OpBitcast: return recast(index);
    case O::OpSelect: {
        if (a[1] == a[2]) return a[1];
        if (allAre(a[0], 1)) return a[1];
        if (allAre(a[0], 0)) return a[2];
        if (def(a[0]).op == O::OpLogicalNot) become(index, O::OpSelect, {w(def(a[0]))[0], a[2], a[1]});
        return 0;
    }
    case O::OpLogicalNot:
        if (def(a[0]).op == O::OpLogicalNot) return w(def(a[0]))[0];
        break;
    case O::OpINotEqual: case O::OpIEqual: {
        Id v = allAre(a[1], 0) ? a[0] : allAre(a[0], 0) ? a[1] : 0;
        bool turned = false;
        if (Id folds = folded(i)) return folds;
        Id truth = v ? truths(v, false, turned) : 0;
        if (!truth) return 0;
        if (turned == (i.op == O::OpIEqual)) return truth;
        become(index, O::OpLogicalNot, {truth});
        return 0;
    }
    case O::OpBitwiseAnd: case O::OpBitwiseOr: {
        if (Id folds = folded(i)) return folds;
        uint32_t nothing = i.op == O::OpBitwiseAnd ? ~0u : 0;
        if (allAre(a[1], nothing)) return a[0];
        if (allAre(a[0], nothing)) return a[1];
        bool turned[2] = {};
        Id sides[2] = {a[0], a[1]};
        Id truth[2] = {truths(sides[0], true, turned[0]), truths(sides[1], true, turned[1])};
        for (int k = 0; k < 2; k++)
            if (truth[k] && turned[k]) truth[k] = put(O::OpLogicalNot, def(truth[k]).type, {truth[k]});
        uint32_t ones[4] = {~0u, ~0u, ~0u, ~0u}, zeros[4] = {};
        if (truth[0] && truth[1]) {
            Id both = put(i.op == O::OpBitwiseAnd ? O::OpLogicalAnd : O::OpLogicalOr, def(truth[0]).type, {truth[0], truth[1]});
            Id yes = constant(i.type, ones), no = constant(i.type, zeros);
            become(index, O::OpSelect, {both, yes, no});
        } else if (i.op == O::OpBitwiseAnd && (truth[0] || truth[1])) {
            Id no = constant(i.type, zeros);
            become(index, O::OpSelect, {truth[0] ? truth[0] : truth[1], sides[truth[0] ? 1 : 0], no});
        }
        return 0;
    }
    case O::OpNot: {
        if (Id folds = folded(i)) return folds;
        bool turned = false;
        if (Id truth = truths(a[0], true, turned)) {
            uint32_t ones[4] = {~0u, ~0u, ~0u, ~0u}, zeros[4] = {};
            Id yes = constant(i.type, turned ? ones : zeros), no = constant(i.type, turned ? zeros : ones);
            become(index, O::OpSelect, {truth, yes, no});
        }
        return 0;
    }
    case O::OpFMul: case O::OpVectorTimesScalar: case O::OpFDiv:
        if (allAre(a[1], bitsOf(1))) return a[0];
        if (i.op == O::OpFMul && allAre(a[0], bitsOf(1))) return a[1];
        break;
    case O::OpIMul:
        if (allAre(a[1], 1)) return a[0];
        if (allAre(a[0], 1)) return a[1];
        break;
    case O::OpIAdd:
        if (allAre(a[0], 0)) return a[1];
        [[fallthrough]];
    case O::OpISub: case O::OpBitwiseXor: case O::OpShiftLeftLogical: case O::OpShiftRightLogical: case O::OpShiftRightArithmetic:
        if (allAre(a[1], 0)) return a[0];
        break;
    case O::OpFNegate:
        if (def(a[0]).op == O::OpFNegate) return w(def(a[0]))[0];
        break;
    case O::OpExtInst: {
        const Ins& inner = def(a[2]);
        bool alike = inner.op == O::OpExtInst && w(inner)[1] == a[1];
        if (a[1] == GLSLstd450FAbs) {
            if (alike) return a[2];
            if (inner.op == O::OpFNegate) become(index, O::OpExtInst, {a[0], a[1], w(inner)[0]});
        }
        if (a[1] == GLSLstd450NClamp && alike && w(inner)[3] == a[3] && w(inner)[4] == a[4]) return a[2];
        break;
    }
    default: break;
    }
    return folded(all_[index]);
}

// The same worked out where every way here has led through, or 0.
Id Module::sameAsBefore(uint32_t index) {
    Ins& i = all_[index];
    bool still = pure(i.op);
    if (i.op == O::OpLoad) {
        auto where = storage(w(i)[0]);
        still = where == StorageClass::Uniform || where == StorageClass::UniformConstant || where == StorageClass::Input || where == StorageClass::PushConstant;
    }
    if (!still) return 0;
    if (eitherWay(i.op) && w(i)[0] > w(i)[1]) std::swap(w(i)[0], w(i)[1]);
    uint64_t hash = uint64_t(i.op) * 0x9E3779B97F4A7C15ull ^ i.type;
    for (uint32_t k = 0; k < i.count; k++) hash = (hash ^ w(i)[k]) * 0x100000001B3ull;
    auto& alike = before_[hash];
    for (uint32_t other : alike) {
        const Ins& o = all_[other];
        if (o.op != i.op || o.type != i.type || o.count != i.count || memcmp(w(o), w(i), i.count * 4)) continue;
        if ((flags_[o.id] ^ flags_[i.id]) & PRECISE) continue;
        uint32_t home = home_[o.id];
        // A texture and its sampler have to be put together where they are used.
        if (i.op == O::OpSampledImage ? home != block_ : !above(home, block_)) continue;
        flags_[o.id] |= flags_[i.id] & COLOUR;
        return o.id;
    }
    alike.push_back(index);
    return 0;
}

void Module::shorten() {
    home_.assign(def_.size(), NONE);
    for (uint32_t k = 0; k < blocks_.size(); k++)
        for (uint32_t index : blocks_[k].code)
            if (Id id = all_[index].id) home_[id] = k;
    // What comes back round a loop is only known the second time.
    for (int round = 0; round < 2; round++) {
        before_.clear();
        for (uint32_t k : order_) {
            block_ = k;
            std::vector<uint32_t> code;
            here_ = &code;
            for (uint32_t index : blocks_[k].code) {
                names(all_[index], [&](uint32_t& id) {
                    if (id != library_[0]) id = resolved(id);
                });
                Id id = all_[index].id, same = simpler(index);
                // Constants and types may have been made on the way.
                home_.resize(def_.size(), NONE);
                if (!same) same = sameAsBefore(index);
                if (same) alias_[id] = same;
                else code.push_back(index);
            }
            blocks_[k].code = std::move(code);
        }
        here_ = nullptr;
        for (auto& b : blocks_)
            for (uint32_t index : b.code)
                if (all_[index].op == O::OpPhi) names(all_[index], [&](uint32_t& id) { id = resolved(id); });
    }
}

// Stores nobody will look at.
void Module::leaveOut(uint32_t outputs) {
    if (feedback_ || (model_ != uint32_t(spv::ExecutionModel::Vertex) && model_ != uint32_t(spv::ExecutionModel::TessellationEvaluation))) return;
    for (auto& b : blocks_)
        std::erase_if(b.code, [&](uint32_t index) {
            const Ins& i = all_[index];
            if (i.op != O::OpStore || storage(w(i)[0]) != StorageClass::Output) return false;
            auto at = locations_.find(root(w(i)[0]));
            return at != locations_.end() && at->second < 32 && !(outputs >> at->second & 1);
        });
}

void Module::sweep() {
    for (auto& f : flags_) f &= ~LIVE;
    std::vector<Id> open;
    auto want = [&](Id id) {
        if (flags_[id] & LIVE) return;
        flags_[id] |= LIVE;
        open.push_back(id);
    };
    auto follow = [&](const Ins& i) {
        if (i.type) want(i.type);
        names(i, [&](uint32_t& id) {
            if (id != library_[0]) want(id);
        });
    };
    auto acts = [&](const Ins& i) { return formOf(i.op) != Form::Typed || atomic(i.op) || i.op == O::OpFunctionCall; };
    follow(all_[functions_[0].head]);
    for (auto& b : blocks_)
        for (uint32_t index : b.code)
            if (acts(all_[index])) follow(all_[index]);
    while (!open.empty()) {
        Id id = open.back();
        open.pop_back();
        follow(def(id));
    }
    for (auto& b : blocks_)
        std::erase_if(b.code, [&](uint32_t index) {
            const Ins& i = all_[index];
            return !acts(i) && !(flags_[i.id] & LIVE);
        });
}

// ================ Half the bits ================
//
// Turnip works with 16 bits what is marked, at twice the speed and in half the registers. Such a number
// is off by a two-thousandth of itself at the most. Three questions are asked of everything that ends in
// a colour: how large it can be, whether an error stays a part of it, and what the target shows of it.
// Multiplying keeps an error a part of the result. Adding does too as long as nothing is taken away; but
// the difference of two large numbers may be nothing but error, so those are worked out in full, with all
// that leads to them. Large are, for all that is known here, numbers of the game's own and those that come
// from the vertices, unless the shader says they are colours. A texture that is known to hold colours gives
// small numbers; another may hold anything, and nothing that comes of it is touched, unless it is brought to
// between -1 and 1 on the way. Comparing with a depth gives a small number whatever the texture holds.
// Coordinates, depth, positions, comparisons and slopes are never touched.

namespace half {
constexpr float SMALL = 4;          // up to this a half number is within a quarter of a step of eight bits
constexpr float LARGEST = 1024;     // with room up to where half numbers end
}  // namespace half

Module::Fact Module::fact(Id v, int lane) const {
    uint32_t bits;
    if (constantPart(v, lane, bits)) {
        if (shapeOf(v).kind != Kind::Float) return {};
        float c = number(bits), size = std::fabs(c);
        // What half a number cannot hold is no better than unknown.
        if (size && !(size >= 1e-4f && size <= half::LARGEST)) return {};
        return {size, c >= 0, false};
    }
    return facts_[size_t(v) * 4 + size_t(lane)];
}

// Whether [length] is one by the length of a vector [one] is a part of: together they are one at the most,
// whatever the vector was.
bool Module::alongItself(Part one, Part length) const {
    if (!one.from || !length.from) return false;
    auto inside = [&](Id v, uint32_t which) {
        const Ins& i = def(v);
        return i.op == O::OpExtInst && w(i)[1] == which ? w(i)[2] : v;
    };
    Id root = inside(length.from, GLSLstd450NMin), square = inside(root, GLSLstd450InverseSqrt);
    if (square == root) return false;
    const Ins& dot = def(inside(square, GLSLstd450FAbs));
    if (dot.op != O::OpDot || w(dot)[0] != w(dot)[1]) return false;
    for (int k = 0, n = shapeOf(w(dot)[0]).n; k < n; k++)
        if (trace(w(dot)[0], k) == one) return true;
    return false;
}

void Module::learn(const Ins& i) {
    Shape s = shape(i.type);
    if (s.kind != Kind::Float || s.n > 4) return;
    const uint32_t* a = w(i);
    uint32_t bits;
    auto fixed = [&](Id v, int lane) { return constantPart(v, lane, bits); };
    for (int l = 0; l < s.n; l++) {
        Fact& out = facts_[size_t(i.id) * 4 + size_t(l)];
        out = {};
        if (flags_[i.id] & COLOUR) {
            out = {1, true, true};
            continue;
        }
        // Of a sum or a choice: made of colours alone, whatever constants there are.
        auto together = [&](Id x, int xl, Id y, int yl) {
            Fact p = fact(x, xl), q = fact(y, yl);
            return (p.colour || (fixed(x, xl) && p.most <= half::SMALL)) && (q.colour || (fixed(y, yl) && q.most <= half::SMALL)) && (p.colour || q.colour);
        };
        switch (i.op) {
        case O::OpImageSampleImplicitLod: case O::OpImageSampleExplicitLod: case O::OpImageFetch: case O::OpImageGather:
            if (colourTexture(i)) out = {1, true, true};
            break;
        case O::OpImageSampleDrefImplicitLod: case O::OpImageSampleDrefExplicitLod: case O::OpImageDrefGather: out = {1, true, true}; break;
        case O::OpFAdd: case O::OpFSub: {
            Fact p = fact(a[0], l), q = fact(a[1], l);
            out = {p.most + q.most, i.op == O::OpFAdd && p.plus && q.plus, together(a[0], l, a[1], l)};
            break;
        }
        case O::OpFMul: case O::OpVectorTimesScalar: {
            int other = i.op == O::OpFMul ? l : 0;
            Fact p = fact(a[0], l), q = fact(a[1], other);
            out.most = p.most == 0 || q.most == 0 ? 0 : p.most * q.most;
            out.plus = (p.plus && q.plus) || (a[0] == a[1] && l == other);
            out.colour = p.colour || q.colour;
            if (alongItself(trace(a[0], l), trace(a[1], other)) || alongItself(trace(a[1], other), trace(a[0], l))) out.most = 1;
            break;
        }
        case O::OpFDiv: out.plus = fact(a[0], l).plus && fact(a[1], l).plus; break;
        case O::OpDot: {
            out = {0, true, true};
            for (int k = 0, n = shapeOf(a[0]).n; k < n; k++) {
                Fact p = fact(a[0], k), q = fact(a[1], k);
                out.most += p.most == 0 || q.most == 0 ? 0 : p.most * q.most;
                out.plus &= (p.plus && q.plus) || a[0] == a[1];
                out.colour &= p.colour || q.colour;
            }
            break;
        }
        case O::OpFNegate:
            out = fact(a[0], l);
            out.plus = false;
            break;
        case O::OpSelect: {
            Fact p = fact(a[1], l), q = fact(a[2], l);
            out = {std::max(p.most, q.most), p.plus && q.plus, together(a[1], l, a[2], l)};
            break;
        }
        case O::OpPhi:
            out = {0, true, true};
            for (uint32_t k = 0; k < i.count; k += 2) {
                if (def(a[k]).op == O::OpUndef) continue;
                Fact p = fact(a[k], l);
                out.most = std::max(out.most, p.most);
                out.plus &= p.plus;
                out.colour &= p.colour || (fixed(a[k], l) && p.most <= half::SMALL);
            }
            break;
        case O::OpCompositeExtract: case O::OpCompositeConstruct: case O::OpCompositeInsert: case O::OpVectorShuffle: {
            Part p = trace(i.id, l);
            if (!p.from) out = {0, true, false};
            else if (p.from != i.id) out = fact(p.from, p.lane);
            break;
        }
        case O::OpConvertUToF: out.plus = true; break;
        case O::OpExtInst: {
            Fact p = i.count > 2 && shapeOf(a[2]).kind == Kind::Float && shapeOf(a[2]).n > l ? fact(a[2], l) : Fact{};
            Fact q = i.count > 3 && shapeOf(a[3]).kind == Kind::Float && shapeOf(a[3]).n > l ? fact(a[3], l) : Fact{};
            Fact r = i.count > 4 && shapeOf(a[4]).kind == Kind::Float && shapeOf(a[4]).n > l ? fact(a[4], l) : Fact{};
            switch (a[1]) {
            case GLSLstd450FAbs: out = {p.most, true, p.colour}; break;
            case GLSLstd450NMin: case GLSLstd450NMax: {
                bool least = a[1] == GLSLstd450NMin;
                out.plus = least ? p.plus && q.plus : p.plus || q.plus;
                out.most = least && out.plus ? std::min(p.most, q.most) : std::max(p.most, q.most);
                out.colour = together(a[2], l, a[3], l) || out.most <= 1;
                break;
            }
            case GLSLstd450NClamp:
                out.most = std::max(q.most, r.most);
                out.plus = q.plus;
                out.colour = out.most <= 1 || p.colour;
                break;
            case GLSLstd450FMix: out = {p.most + q.most, false, together(a[2], l, a[3], l)}; break;
            case GLSLstd450Sqrt: out = {std::sqrt(std::max(p.most, 1.f)), true, p.colour && p.most <= 1}; break;
            case GLSLstd450Sin: case GLSLstd450Cos: case GLSLstd450FSign: out.most = 1; break;
            case GLSLstd450Fract: out = {1, true, false}; break;
            case GLSLstd450Exp: case GLSLstd450Exp2: case GLSLstd450InverseSqrt: case GLSLstd450Pow: case GLSLstd450Length: out.plus = true; break;
            default: break;
            }
            break;
        }
        default: break;
        }
    }
}

// Whether what is looked at is one of the textures that are known to hold colours.
bool Module::colourTexture(const Ins& i) const {
    const Ins& given = def(w(i)[0]);
    const Ins& image = given.op == O::OpSampledImage ? def(w(given)[0]) : given;
    auto at = image.op == O::OpLoad ? bindings_.find(w(image)[0]) : bindings_.end();
    return at != bindings_.end() && at->second < 32 && (textures_ >> at->second & 1);
}

// Whether what [i] gives is small and as exact as half a number can be, whatever it is made of.
bool Module::tames(const Ins& i) const {
    const uint32_t* a = w(i);
    const int n = shape(i.type).n;
    if (i.op == O::OpFMul) {
        for (int l = 0; l < n; l++)
            if (!alongItself(trace(a[0], l), trace(a[1], l)) && !alongItself(trace(a[1], l), trace(a[0], l))) return false;
        return true;
    }
    if (i.op != O::OpExtInst) return false;
    switch (a[1]) {
    case GLSLstd450Sin: case GLSLstd450Cos: case GLSLstd450Fract: case GLSLstd450FSign: return true;
    case GLSLstd450NClamp:
        for (int l = 0; l < n; l++)
            if (!(fact(a[3], l).most <= 1 && fact(a[4], l).most <= 1)) return false;
        return true;
    default: return false;
    }
}

// Marks what comes of a texture that may hold anything, also round loops and by way of variables.
void Module::widen() {
    for (bool again = true; again;) {
        again = false;
        auto mark = [&](Id id) {
            if (flags_[id] & WIDE) return;
            flags_[id] |= WIDE;
            again = true;
        };
        for (uint32_t k : order_)
            for (uint32_t index : blocks_[k].code) {
                const Ins& i = all_[index];
                if (i.op == O::OpStore) {
                    if (flags_[w(i)[1]] & WIDE) mark(root(w(i)[0]));
                    continue;
                }
                if (!i.id || (flags_[i.id] & WIDE)) continue;
                bool wide = false;
                switch (i.op) {
                case O::OpImageSampleImplicitLod: case O::OpImageSampleExplicitLod: case O::OpImageFetch: case O::OpImageGather:
                    wide = !colourTexture(i);
                    break;
                case O::OpImageSampleDrefImplicitLod: case O::OpImageSampleDrefExplicitLod: case O::OpImageDrefGather: break;
                case O::OpImageRead: wide = true; break;
                default:
                    if (i.type && shape(i.type).kind == Kind::Truth) break;
                    names(i, [&](uint32_t& id) { wide |= id != library_[0] && (flags_[id] & WIDE); });
                    if (wide && tames(i)) wide = false;
                    break;
                }
                if (wide) mark(i.id);
            }
    }
}

void Module::ask(Id v, int lane, Need need) {
    if (home_[v] == NONE) return;
    uint8_t& now = needs_[size_t(v) * 4 + size_t(lane)];
    if (now >= need) return;
    now = need;
    changed_ = true;
}

// Passes on what is needed of a value to what it is made of. True when half the bits do for all of it.
bool Module::demand(const Ins& i) {
    const uint32_t* a = w(i);
    if (i.op == O::OpStore) {
        Need need = Whole;
        if (pixel() && storage(a[0]) == StorageClass::Output && shapeOf(a[1]).kind == Kind::Float) {
            auto at = locations_.find(root(a[0]));
            if (at != locations_.end() && at->second < 8 && colours_)
                need = colours_[at->second] == Colours::Picture ? Shown : colours_[at->second] == Colours::Light ? Lit : Whole;
        }
        askAll(a[1], need);
        askAll(a[0], Whole);
        return false;
    }
    Shape s = i.type ? shape(i.type) : Shape{};
    const uint8_t* mine = &needs_[size_t(i.id) * 4];
    if (s.kind != Kind::Float || s.n > 4) {
        bool used = formOf(i.op) != Form::Typed || atomic(i.op) || s.kind == Kind::Other || s.n > 4;
        for (int l = 0; !used && l < s.n; l++) used = mine[l];
        if (used)
            names(i, [&](uint32_t& id) {
                if (id != library_[0] && home_[id] != NONE && def(id).op != O::OpLabel) askAll(id, Whole);
            });
        return false;
    }

    auto handy = [](const Fact& f) { return f.most <= half::LARGEST || f.colour; };
    auto tame = [](const Fact& f) { return f.most <= half::SMALL || f.colour; };
    auto rough = [](const Fact& f) { return f.most > half::SMALL; };
    bool less = true, any = false;
    for (int l = 0; l < s.n; l++) {
        Need need = Need(mine[l]);
        if (!need) continue;
        any = true;
        bool enough = need != Whole && !(flags_[i.id] & (PRECISE | WIDE));
        switch (i.op) {
        case O::OpFMul: case O::OpVectorTimesScalar: {
            int other = i.op == O::OpFMul ? l : 0;
            Fact p = fact(a[0], l), q = fact(a[1], other);
            uint32_t bits;
            bool fixed = constantPart(a[0], l, bits) || constantPart(a[1], other, bits);
            // An error of a part of white grows with what it is multiplied by.
            ask(a[0], l, !enough ? Whole : need == Shown && rough(q) ? Lit : need);
            ask(a[1], other, !enough ? Whole : need == Shown && rough(p) ? Lit : need);
            enough &= fixed ? handy(p) && handy(q) : handy(p) || handy(q);
            break;
        }
        case O::OpFAdd: case O::OpFSub: {
            Fact p = fact(a[0], l), q = fact(a[1], l);
            enough &= handy(p) && handy(q) && ((i.op == O::OpFAdd && p.plus && q.plus) || (need == Shown && tame(p) && tame(q)));
            ask(a[0], l, enough ? need : Whole);
            ask(a[1], l, enough ? need : Whole);
            break;
        }
        case O::OpDot: {
            int n = shapeOf(a[0]).n;
            bool plus = true, small = true;
            for (int k = 0; k < n; k++) {
                Fact p = fact(a[0], k), q = fact(a[1], k);
                plus &= p.plus && q.plus && handy(p) && handy(q);
                small &= p.most <= half::SMALL && q.most <= half::SMALL;
            }
            enough &= plus || (need == Shown && small);
            for (int k = 0; k < n; k++) {
                Fact p = fact(a[0], k), q = fact(a[1], k);
                ask(a[0], k, !enough ? Whole : need == Shown && rough(q) ? Lit : need);
                ask(a[1], k, !enough ? Whole : need == Shown && rough(p) ? Lit : need);
            }
            break;
        }
        case O::OpFNegate:
            ask(a[0], l, enough ? need : Whole);
            enough &= handy(fact(a[0], l));
            break;
        case O::OpFDiv:
            ask(a[0], l, enough ? Lit : Whole);
            ask(a[1], l, Whole);
            enough = false;
            break;
        case O::OpSelect:
            ask(a[0], shapeOf(a[0]).n == 1 ? 0 : l, Whole);
            ask(a[1], l, need);
            ask(a[2], l, need);
            enough &= handy(fact(a[1], l)) && handy(fact(a[2], l));
            break;
        case O::OpPhi:
            for (uint32_t k = 0; k < i.count; k += 2) ask(a[k], l, need);
            enough = false;
            break;
        case O::OpCompositeExtract: case O::OpCompositeConstruct: case O::OpCompositeInsert: case O::OpVectorShuffle: {
            Part p = trace(i.id, l);
            if (p.from && p.from != i.id) ask(p.from, p.lane, need);
            else if (p.from) askAll(a[0], Whole);
            enough = false;
            break;
        }
        case O::OpExtInst:
            switch (a[1]) {
            case GLSLstd450FAbs: case GLSLstd450NClamp:
                ask(a[2], l, need);
                enough &= handy(fact(a[2], l));
                break;
            case GLSLstd450NMin: case GLSLstd450NMax:
                ask(a[2], l, need);
                ask(a[3], l, need);
                enough &= handy(fact(a[2], l)) && handy(fact(a[3], l));
                break;
            case GLSLstd450FMix: {
                enough &= need == Shown && tame(fact(a[2], l)) && tame(fact(a[3], l)) && fact(a[4], l).most <= half::SMALL;
                for (int k = 2; k < 5; k++) ask(a[k], l, enough ? need : Whole);
                break;
            }
            case GLSLstd450Sqrt:
                ask(a[2], l, enough ? Lit : Whole);
                enough &= handy(fact(a[2], l));
                break;
            default:
                for (uint32_t k = 2; k < i.count; k++)
                    if (shapeOf(a[k]).kind != Kind::Other) askAll(a[k], Whole);
                enough = false;
                break;
            }
            break;
        default:
            names(i, [&](uint32_t& id) {
                if (id != library_[0] && home_[id] != NONE) askAll(id, Whole);
            });
            // The driver asks a texture for half numbers by itself where nobody wants more.
            enough = false;
            break;
        }
        less &= enough;
    }
    return any && less;
}

void Module::halve(const Colours* colours, uint32_t textures) {
    colours_ = colours;
    textures_ = textures;
    if (blocks_.empty() || !pixel()) return;
    bool worth = false;
    for (int k = 0; k < 8; k++) worth |= colours[k] != Colours::Exact;
    if (!worth) return;
    home_.assign(def_.size(), NONE);
    for (uint32_t k = 0; k < blocks_.size(); k++)
        for (uint32_t index : blocks_[k].code)
            if (Id id = all_[index].id) home_[id] = k;
    facts_.assign(def_.size() * 4, {});
    needs_.assign(def_.size() * 4, Unused);
    widen();
    for (uint32_t k : order_)
        for (uint32_t index : blocks_[k].code)
            if (all_[index].id) learn(all_[index]);
    do {
        changed_ = false;
        for (size_t k = order_.size(); k--;) {
            auto& code = blocks_[order_[k]].code;
            for (size_t n = code.size(); n--;) {
                const Ins& i = all_[code[n]];
                bool half = demand(i);
                if (i.id) flags_[i.id] = uint8_t(half ? flags_[i.id] | HALF : flags_[i.id] & ~HALF);
            }
        }
    } while (changed_);
    weigh();
}

// Half the bits are no gain where numbers have to be turned from one kind into the other for them: that is
// work as well. A number of a texture or of the vertices comes in halves for nothing if all that use it want
// that, one of the game's always does, and a colour may leave as either. So what costs more than it saves is
// worked out in full after all, first one by one and then what hangs together.
void Module::weigh() {
    struct Use {
        Id of;            // what uses it, or the output it goes to
        uint32_t lane;    // of what is used
    };
    std::vector<std::vector<Use>> uses(def_.size());   // by what gives a number
    std::vector<std::vector<Id>> gives(def_.size());   // what each is made of; of an output, what goes there
    std::vector<uint8_t> output(def_.size(), 0);
    std::vector<Id> halves;
    auto half = [&](Id id) { return (flags_[id] & HALF) != 0; };
    // What a texture or the vertices give. The latter is known by its variable, as it comes whole or in halves.
    auto given = [&](Id id) {
        const Ins& i = def(id);
        return i.op == O::OpVariable || i.op == O::OpImageSampleImplicitLod || i.op == O::OpImageSampleExplicitLod || i.op == O::OpImageFetch || i.op == O::OpImageGather;
    };
    auto use = [&](Id user, Id v, int lane) {
        const Part p = trace(v, lane);
        if (!p.from || home_[p.from] == NONE || shapeOf(p.from).kind != Kind::Float) return;
        Id from = p.from;
        uint32_t at = uint32_t(p.lane);
        if (const Ins& i = def(from); i.op == O::OpLoad) {
            const StorageClass where = storage(w(i)[0]);
            if (where == StorageClass::Uniform) return;
            if (where == StorageClass::Input && locations_.count(root(w(i)[0]))) {
                from = root(w(i)[0]);
                if (from != w(i)[0]) at = 4;       // a part of it, whichever
            }
        }
        for (auto& u : uses[from])
            if (u.of == user && u.lane == at) return;
        uses[from].push_back({user, at});
        gives[user].push_back(from);
    };
    for (uint32_t k : order_)
        for (uint32_t index : blocks_[k].code) {
            const Ins& i = all_[index];
            const uint32_t* a = w(i);
            Id user = i.id;
            switch (i.op) {
            case O::OpCompositeExtract: case O::OpCompositeConstruct: case O::OpCompositeInsert: case O::OpVectorShuffle: continue;
            case O::OpStore: {
                user = root(a[0]);
                auto at = locations_.find(user);
                output[user] = storage(a[0]) == StorageClass::Output && at != locations_.end() && at->second < 8 && colours_[at->second] != Colours::Exact;
                break;
            }
            default: break;
            }
            // Those without a name want all they get in full.
            if (user && half(user)) halves.push_back(user);
            const bool each = half(user);
            names(i, [&](uint32_t& id) {
                if (id == library_[0] || home_[id] == NONE || shapeOf(id).kind != Kind::Float) return;
                const int n = shapeOf(id).n, mine = i.type ? shape(i.type).n : 0;
                for (int l = 0; l < n && l < 4; l++)
                    if (!each || n != mine || i.op == O::OpDot || needs_[size_t(i.id) * 4 + size_t(l)]) use(user, id, l);
            });
        }
    if (halves.empty()) return;

    // How many numbers are turned into the other kind on their way out of [from].
    auto turned = [&](Id from) {
        uint32_t whole = 0, some = 0;
        for (auto& u : uses[from]) {
            if (output[u.of]) continue;
            (half(u.of) ? some : whole) |= 1u << u.lane;
        }
        if (given(from) && !whole) return 0;
        return std::popcount(half(from) ? whole : some);
    };
    // The same on the way into an output.
    auto leaving = [&](Id to) {
        int whole = 0, some = 0;
        for (Id from : gives[to]) {
            bool may = half(from);
            if (given(from)) may = std::all_of(uses[from].begin(), uses[from].end(), [&](const Use& u) { return output[u.of] || half(u.of); });
            (may ? some : whole)++;
        }
        return std::min(whole, some);
    };
    auto saves = [&](Id id) { return shapeOf(id).n; };
    auto around = [&](Id id) {
        std::vector<Id> from = gives[id];
        from.push_back(id);
        std::sort(from.begin(), from.end());
        from.erase(std::unique(from.begin(), from.end()), from.end());
        return from;
    };
    for (bool again = true; again;) {
        again = false;
        for (Id id : halves) {
            if (!half(id)) continue;
            const auto from = around(id);
            std::vector<Id> to;
            for (Id f : from)
                for (auto& u : uses[f])
                    if (output[u.of] && std::find(to.begin(), to.end(), u.of) == to.end()) to.push_back(u.of);
            auto cost = [&] {
                int sum = 0;
                for (Id f : from) sum += turned(f);
                for (Id t : to) sum += leaving(t);
                return sum;
            };
            const int now = cost();
            flags_[id] &= uint8_t(~HALF);
            if (cost() * 2 + saves(id) < now * 2) again = true;
            else flags_[id] |= HALF;
        }
    }

    // What hangs together by a number that one gives and others use.
    std::vector<Id> top(def_.size());
    for (Id id = 0; id < top.size(); id++) top[id] = id;
    auto first = [&](Id id) {
        while (top[id] != id) id = top[id] = top[top[id]];
        return id;
    };
    std::vector<Id> touched;
    for (Id id : halves) {
        if (!half(id)) continue;
        for (Id f : around(id)) {
            top[first(f)] = first(id);
            touched.push_back(f);
            for (auto& u : uses[f])
                if (output[u.of]) top[first(u.of)] = first(id), touched.push_back(u.of);
        }
    }
    std::sort(touched.begin(), touched.end());
    touched.erase(std::unique(touched.begin(), touched.end()), touched.end());
    std::vector<int> balance(def_.size(), 0);
    for (Id id : touched) {
        balance[first(id)] -= 2 * (output[id] ? leaving(id) : turned(id));
        if (half(id)) balance[first(id)] += saves(id);
        // Where two ways meet the driver has all in full, and turns there and back what is not, on each of them.
        const bool meets = def(id).op == O::OpPhi || std::any_of(uses[id].begin(), uses[id].end(), [&](const Use& u) { return u.of && def(u.of).op == O::OpPhi; });
        if (meets) balance[first(id)] -= int(def_.size()) * 4;
    }
    for (Id id : halves)
        if (half(id) && balance[first(id)] <= 0) flags_[id] &= uint8_t(~HALF);

    // The driver has to be told of what is in halves from the start, and of what is to the end.
    for (Id id : touched) {
        if (output[id]) {
            int some = 0, all = int(gives[id].size());
            for (Id from : gives[id]) some += half(from);
            if (some * 2 > all) flags_[id] |= HALF;
        } else if (def(id).op == O::OpVariable && std::all_of(uses[id].begin(), uses[id].end(), [&](const Use& u) { return !output[u.of] && half(u.of); })) {
            flags_[id] |= HALF;
        }
    }
}

// ================ Writing ================

std::vector<uint32_t> Module::write(bool named) {
    std::vector<uint32_t> out;
    out.reserve(words_.size());
    std::vector<Id> numbers(def_.size(), 0);
    Id bound = 1;
    auto number = [&](Id id) {
        Id& n = numbers[id];
        if (!n) n = bound++;
        return n;
    };
    auto begin = [&](O op, uint32_t count) { out.push_back((count + 1) << 16 | uint32_t(op)); };
    auto put = [&](const Ins& i) {
        Form form = formOf(i.op);
        begin(i.op, i.count + (form == Form::Typed ? 2 : form == Form::Named ? 1 : 0));
        if (form == Form::Typed) out.push_back(number(i.type));
        if (form != Form::Plain) out.push_back(number(i.id));
        size_t at = out.size();
        out.insert(out.end(), w(i), w(i) + i.count);
        uint32_t from = i.at;
        names(i, [&](uint32_t& id) { out[at + size_t(&id - &words_[from])] = number(id); });
    };
    auto put2 = [&](const Note& n, bool wanted) {
        if (!wanted) return;
        begin(n.op, n.count);
        out.push_back(number(words_[n.at]));
        out.insert(out.end(), words_.begin() + n.at + 1, words_.begin() + n.at + n.count);
    };

    out.insert(out.end(), {spv::MagicNumber, version_, 0, 0, 0});
    // The memory model, which is the last of these, comes after the library.
    size_t model = head_.size() - 3;
    out.insert(out.end(), head_.begin(), head_.begin() + ptrdiff_t(model));
    begin(O::OpExtInstImport, uint32_t(library_.size()));
    out.push_back(number(library_[0]));
    out.insert(out.end(), library_.begin() + 1, library_.end());
    out.insert(out.end(), head_.begin() + ptrdiff_t(model), head_.end());

    std::vector<Id> variables;
    for (uint32_t index : globals_)
        if (all_[index].op == O::OpVariable && flags_[all_[index].id] & LIVE) variables.push_back(all_[index].id);
    begin(O::OpEntryPoint, uint32_t(2 + name_.size() + variables.size()));
    out.push_back(model_);
    out.push_back(number(entry_));
    out.insert(out.end(), name_.begin(), name_.end());
    for (Id v : variables) out.push_back(number(v));
    for (auto& m : modes_) put2(m, true);
    if (named)
        for (Id id = 0; id < flags_.size(); id++)
            if ((flags_[id] & (COLOUR | LIVE)) == (COLOUR | LIVE)) {
                begin(O::OpName, 2);
                out.push_back(number(id));
                out.push_back('c');
            }
    for (auto& n : notes_) put2(n, flags_[words_[n.at]] & LIVE);
    for (Id id = 0; id < flags_.size(); id++)
        if ((flags_[id] & (HALF | LIVE)) == (HALF | LIVE)) {
            begin(O::OpDecorate, 2);
            out.push_back(number(id));
            out.push_back(uint32_t(Decoration::RelaxedPrecision));
        }
    for (uint32_t index : globals_)
        if (flags_[all_[index].id] & LIVE) put(all_[index]);
    put(all_[functions_[0].head]);
    for (auto& b : blocks_) {
        begin(O::OpLabel, 1);
        out.push_back(number(b.label));
        for (uint32_t index : b.code) put(all_[index]);
    }
    begin(O::OpFunctionEnd, 0);
    out[3] = bound;
    return out;
}

// ================ Numbers that are nothing, or one ================

bool Module::ofGame(const Ins& load, uint32_t& binding, uint32_t& place) const {
    const Ins& chain = def(w(load)[0]);
    if (chain.op != O::OpAccessChain || storage(w(load)[0]) != StorageClass::Uniform) return false;
    // The only thing in such a buffer is a list of rows.
    auto at = bindings_.find(w(chain)[0]);
    uint32_t row, lane = 0;
    if (at == bindings_.end() || chain.count < 3 || chain.count > 4 || !constantPart(w(chain)[2], 0, row)) return false;
    if (chain.count == 4 && !constantPart(w(chain)[3], 0, lane)) return false;
    binding = at->second;
    place = row * 4 + lane;
    return row < 4096 && lane < 4;
}

bool Module::ofTexture(const Ins& i, uint32_t& binding) const {
    if ((i.op != O::OpImageSampleImplicitLod && i.op != O::OpImageSampleExplicitLod) || shape(i.type).kind != Kind::Float) return false;
    const Ins& given = def(w(i)[0]);
    const Ins& image = given.op == O::OpSampledImage ? def(w(given)[0]) : given;
    auto at = image.op == O::OpLoad ? bindings_.find(w(image)[0]) : bindings_.end();
    if (at == bindings_.end()) return false;
    binding = at->second;
    return true;
}

std::vector<Settled> Module::numbers() const {
    std::vector<Settled> out;
    for (auto& b : blocks_)
        for (uint32_t index : b.code) {
            uint32_t binding, place = 0;
            if (!ofTexture(all_[index], binding) && (all_[index].op != O::OpLoad || !ofGame(all_[index], binding, place))) continue;
            for (uint32_t l = 0; l < uint32_t(shape(all_[index].type).n); l++) out.push_back({uint16_t(binding), place + l, 0});
        }
    auto order = [](const Settled& s) { return uint64_t(s.binding) << 32 | s.place; };
    std::sort(out.begin(), out.end(), [&](const Settled& a, const Settled& b) { return order(a) < order(b); });
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

void Module::settle(const std::vector<Settled>& numbers) {
    loose_ = true;
    for (auto& b : blocks_) {
        std::vector<uint32_t> code;
        for (uint32_t index : b.code) {
            code.push_back(index);
            uint32_t binding, place;
            const Id type = all_[index].type, id = all_[index].id;
            if (ofTexture(all_[index], binding)) {
                uint32_t bits[4] = {}, found = 0;
                for (auto& s : numbers)
                    if (s.binding == binding && s.place < 4) bits[s.place] = s.bits, found |= 1u << s.place;
                if (found == 15) alias_[id] = constant(type, bits);
                continue;
            }
            if (all_[index].op != O::OpLoad || !ofGame(all_[index], binding, place)) continue;
            const uint32_t n = uint32_t(shape(type).n);
            std::vector<std::pair<uint32_t, Id>> known;
            for (auto& s : numbers)
                if (s.binding == binding && s.place >= place && s.place < place + n) known.push_back({s.place - place, constant(scalar(type), &s.bits)});
            if (known.empty()) continue;
            if (n == 1) {
                alias_[id] = known[0].second;
                continue;
            }
            // What was loaded gets another name, and its own goes to what it is once these are put in.
            Id last = fresh();
            all_[index].id = last;
            def_[last] = index;
            for (size_t k = 0; k < known.size(); k++) {
                const Id now = k + 1 < known.size() ? fresh() : id;
                code.push_back(make(O::OpCompositeInsert, type, now, {known[k].second, last, known[k].first}));
                last = now;
            }
        }
        b.code = std::move(code);
    }
}

// What becomes of an instruction one of whose sides is nothing, or one. Another value, or 0.
Id Module::looser(uint32_t index) {
    const Ins i = all_[index];
    if (flags_[i.id] & PRECISE) return 0;
    uint32_t a[5] = {};
    std::copy_n(w(i), std::min<uint32_t>(i.count, 5), a);
    const uint32_t zeros[4] = {}, ones[4] = {bitsOf(1), bitsOf(1), bitsOf(1), bitsOf(1)};
    auto zero = [&](Id v) { return allAre(v, 0) || allAre(v, 0x80000000); };
    auto one = [&](Id v) { return allAre(v, bitsOf(1)); };
    switch (i.op) {
    case O::OpFMul: case O::OpVectorTimesScalar: return zero(a[0]) || zero(a[1]) ? constant(i.type, zeros) : 0;
    case O::OpFDiv: return zero(a[0]) ? constant(i.type, zeros) : 0;
    case O::OpFSub: return zero(a[1]) ? a[0] : a[0] == a[1] ? constant(i.type, zeros) : 0;
    case O::OpFAdd:
        if (zero(a[0])) return a[1];
        if (zero(a[1])) return a[0];
        // All the way from one to the other.
        for (int k = 0; k < 2; k++)
            if (const Ins& way = def(a[k]); way.op == O::OpFSub && w(way)[1] == a[1 - k] && !(flags_[way.id] & PRECISE)) return w(way)[0];
        return 0;
    case O::OpDot:
        // One of several numbers is often chosen like this.
        for (int side = 0; side < 2; side++) {
            int chosen = -1;
            bool plain = true;
            for (int k = 0, n = shapeOf(a[side]).n; k < n && plain; k++) {
                uint32_t bits;
                plain = constantPart(a[side], k, bits) && (!(bits << 1) || (bits == bitsOf(1) && chosen < 0));
                if (plain && bits << 1) chosen = k;
            }
            if (plain) return chosen < 0 ? constant(i.type, zeros) : put(O::OpCompositeExtract, i.type, {a[1 - side], uint32_t(chosen)});
        }
        return 0;
    case O::OpExtInst: {
        const Ins& inner = def(a[2]);
        switch (a[1]) {
        case GLSLstd450Pow: return one(a[3]) ? a[2] : zero(a[3]) ? constant(i.type, ones) : 0;
        case GLSLstd450Exp2:
            if (zero(a[2])) return constant(i.type, ones);
            return inner.op == O::OpExtInst && w(inner)[1] == GLSLstd450Log2 ? w(inner)[2] : 0;
        case GLSLstd450FMix: return zero(a[4]) ? a[2] : one(a[4]) ? a[3] : 0;
        default: return 0;
        }
    }
    default: return 0;
    }
}

// Leaves out the ways nobody goes any more. False when there are none.
bool Module::straighten() {
    bool any = false;
    for (auto& b : blocks_) {
        if (b.code.size() < 2) continue;
        const uint32_t last = b.code.back(), before = b.code[b.code.size() - 2];
        uint32_t truth;
        if (all_[last].op != O::OpBranchConditional || all_[before].op != O::OpSelectionMerge || !constantPart(w(all_[last])[0], 0, truth)) continue;
        const Id to = w(all_[last])[truth ? 1 : 2];
        become(last, O::OpBranch, {to});
        b.code.erase(b.code.end() - 2);
        any = true;
    }
    if (!any) return false;
    graph();
    for (auto& b : blocks_)
        for (uint32_t index : b.code) {
            if (all_[index].op != O::OpPhi) continue;
            const Ins phi = all_[index];
            std::vector<uint32_t> left;
            for (uint32_t p : b.before) {
                Id value = 0;
                for (uint32_t k = 0; k < phi.count; k += 2)
                    if (blocks_[p].met && w(phi)[k + 1] == blocks_[p].label) value = w(phi)[k];
                left.push_back(value ? value : undefined(phi.type));
                left.push_back(blocks_[p].label);
            }
            become(index, O::OpPhi, left);
        }
    return true;
}

Cost Module::cost() const {
    Cost out;
    for (auto& b : blocks_)
        for (uint32_t index : b.code) {
            const Ins& i = all_[index];
            switch (i.op) {
            case O::OpImageSampleImplicitLod: case O::OpImageSampleExplicitLod: case O::OpImageSampleDrefImplicitLod: case O::OpImageSampleDrefExplicitLod:
            case O::OpImageFetch: case O::OpImageGather: case O::OpImageDrefGather: case O::OpImageRead: out.looks++; break;
            case O::OpCompositeConstruct: case O::OpCompositeExtract: case O::OpCompositeInsert: case O::OpVectorShuffle: case O::OpBitcast:
            case O::OpAccessChain: case O::OpSampledImage: break;
            default:
                if (pure(i.op)) out.work += uint32_t(shape(i.type).n);
            }
        }
    return out;
}

// ================ What a number is made of ================

uint16_t Module::term(Id v, int lane) {
    const Part p = trace(v, lane);
    if (!p.from || shapeOf(p.from).kind != Kind::Float) return 0;
    uint32_t bits;
    if (constantPart(p.from, p.lane, bits)) return fixed(bits);
    const uint64_t key = uint64_t(p.from) << 8 | uint32_t(p.lane);
    // What is being worked out just now leads round a loop, and is not known.
    if (auto [at, isNew] = termOf_.try_emplace(key, 0); !isNew) return at->second;
    if (deep_ == DEEPEST) return 0;
    deep_++;
    const uint16_t made = taken(def(p.from), p.lane);
    deep_--;
    return termOf_[key] = made;
}

uint16_t Module::taken(const Ins& i, int l) {
    const uint32_t* a = w(i);
    auto of = [&](Term::Kind kind, std::initializer_list<uint16_t> parts) -> uint16_t {
        Term t{.kind = kind};
        uint16_t* to[] = {&t.a, &t.b, &t.c};
        size_t n = 0;
        for (uint16_t part : parts) {
            // Only bounds make something known of what is not.
            if (!part && kind != Term::Least && kind != Term::Most && kind != Term::Kept) return 0;
            *to[n++] = part;
        }
        return add(t);
    };
    switch (i.op) {
    case O::OpFAdd: return of(Term::Sum, {term(a[0], l), term(a[1], l)});
    case O::OpFSub: return of(Term::Difference, {term(a[0], l), term(a[1], l)});
    case O::OpFMul: return of(Term::Product, {term(a[0], l), term(a[1], l)});
    case O::OpVectorTimesScalar: return of(Term::Product, {term(a[0], l), term(a[1], 0)});
    case O::OpFNegate: return of(Term::Opposite, {term(a[0], l)});
    case O::OpFDiv: {
        uint32_t bits;
        if (!constantPart(a[1], l, bits)) return 0;
        const float part = 1 / number(bits);
        return std::isnormal(number(bits)) && std::isnormal(part) ? of(Term::Product, {term(a[0], l), fixed(bitsOf(part))}) : 0;
    }
    case O::OpDot: {
        uint16_t sum = 0;
        for (int k = 0, n = shapeOf(a[0]).n; k < n; k++) {
            const uint16_t one = of(Term::Product, {term(a[0], k), term(a[1], k)});
            sum = k ? of(Term::Sum, {sum, one}) : one;
        }
        return sum;
    }
    case O::OpSelect: return of(Term::Either, {term(a[1], l), term(a[2], l)});
    case O::OpPhi: {
        uint16_t any = term(a[0], l);
        for (uint32_t k = 2; k < i.count && any; k += 2) any = of(Term::Either, {any, term(a[k], l)});
        return any;
    }
    case O::OpLoad: {
        const Id variable = root(a[0]);
        if (storage(a[0]) == StorageClass::Input) {
            auto at = locations_.find(variable);
            return at == locations_.end() || variable != a[0] ? 0 : add({.kind = Term::Input, .place = at->second * 4 + uint32_t(l)});
        }
        uint32_t binding, place;
        return ofGame(i, binding, place) ? add({.kind = Term::Constant, .binding = uint16_t(binding), .place = place + uint32_t(l)}) : 0;
    }
    // Some of the game's numbers are read as whole ones first.
    case O::OpBitcast: {
        const Part p = trace(a[0], l);
        const Ins* from = p.from ? &def(p.from) : nullptr;
        return from && from->op == O::OpLoad && storage(w(*from)[0]) == StorageClass::Uniform ? taken(*from, p.lane) : 0;
    }
    case O::OpImageSampleImplicitLod: case O::OpImageSampleExplicitLod: case O::OpImageFetch: case O::OpImageGather: {
        const Ins& given = def(a[0]);
        const Ins& image = given.op == O::OpSampledImage ? def(w(given)[0]) : given;
        if (image.op != O::OpLoad) return 0;
        auto at = bindings_.find(w(image)[0]);
        return at == bindings_.end() ? 0 : add({.kind = Term::Texel, .binding = uint16_t(at->second)});
    }
    // How much of it is nearer, whatever it was compared with.
    case O::OpImageSampleDrefImplicitLod: case O::OpImageSampleDrefExplicitLod: case O::OpImageDrefGather: return of(Term::Small, {fixed(0)});
    case O::OpExtInst: break;
    default: return 0;
    }
    auto bounded = [&](uint16_t x, uint16_t y, bool least) {
        if (apart_.all[x].kind == Term::Fixed) std::swap(x, y);
        const Term inner = apart_.all[x];
        if (apart_.all[y].kind != Term::Fixed || inner.kind != (least ? Term::Most : Term::Least) || apart_.all[inner.b].kind != Term::Fixed)
            return of(least ? Term::Least : Term::Most, {x, y});
        return of(Term::Kept, {inner.a, least ? inner.b : y, least ? y : inner.b});
    };
    switch (a[1]) {
    case GLSLstd450FAbs: return of(Term::Size, {term(a[2], l)});
    case GLSLstd450Floor: case GLSLstd450Ceil: case GLSLstd450Trunc: case GLSLstd450RoundEven: return of(Term::Rounded, {term(a[2], l)});
    case GLSLstd450Sin: case GLSLstd450Cos: case GLSLstd450Fract: case GLSLstd450FSign: return of(Term::Small, {term(a[2], l)});
    case GLSLstd450Sqrt: return of(Term::Root, {term(a[2], l)});
    case GLSLstd450NMin: case GLSLstd450NMax: {
        const uint16_t x = term(a[2], l), y = term(a[3], l);
        return bounded(x, y, a[1] == GLSLstd450NMin);
    }
    case GLSLstd450NClamp: {
        const uint16_t x = term(a[2], l), low = term(a[3], l), high = term(a[4], l);
        return bounded(bounded(x, low, false), high, true);
    }
    case GLSLstd450FMix: return of(Term::Mixed, {term(a[2], l), term(a[3], l), term(a[4], l)});
    case GLSLstd450Length: {
        uint16_t sum = 0;
        for (int k = 0, n = shapeOf(a[2]).n; k < n; k++) {
            const uint16_t x = term(a[2], k), one = of(Term::Product, {x, x});
            sum = k ? of(Term::Sum, {sum, one}) : one;
        }
        return of(Term::Root, {sum});
    }
    default: return 0;
    }
}

Terms Module::terms() {
    if (feedback_) return {};
    struct Given {
        uint32_t index, block;
        bool once;
    };
    std::map<Id, Given> given;
    for (uint32_t k = 0; k < blocks_.size(); k++)
        for (uint32_t index : blocks_[k].code) {
            const Ins& i = all_[index];
            if (i.op != O::OpStore || storage(w(i)[0]) != StorageClass::Output) continue;
            const Id variable = root(w(i)[0]);
            auto [at, isNew] = given.try_emplace(variable, Given{index, k, w(i)[0] == variable});
            at->second.once &= isNew;
        }
    for (auto& [variable, g] : given) {
        auto at = locations_.find(variable);
        const Id value = w(all_[g.index])[1];
        const Shape s = shapeOf(value);
        if (at == locations_.end() || !g.once || s.kind != Kind::Float || s.n != 4) continue;
        bool sure = true;
        for (uint32_t k = 0; k < blocks_.size(); k++) sure &= all_[blocks_[k].code.back()].op != O::OpReturn || above(g.block, k);
        if (!sure) continue;
        Terms::Output o{at->second, {}};
        for (int l = 0; l < 4; l++) o.lanes[size_t(l)] = term(value, l);
        apart_.outputs.push_back(o);
    }
    apart_.all.shrink_to_fit();
    return std::move(apart_);
}

}  // namespace

std::vector<uint32_t> optimise(const std::vector<uint32_t>& code, uint32_t& reads) {
    Module m;
    reads = ~0u;
    if (!m.read(code) || !m.join()) return code;
    m.values();
    m.shorten();
    m.sweep();
    reads = m.reads();
    return m.write(true);
}

std::vector<uint32_t> fitted(const std::vector<uint32_t>& code, const Wanted& wanted) {
    Module m;
    // What was not taken apart the first time is not to be the second time either.
    if (!m.read(code) || !m.join()) return code;
    m.values();
    if (wanted.outputs != ~0u) m.leaveOut(wanted.outputs);
    m.sweep();
    m.halve(wanted.colours, wanted.textures);
    return m.write(false);
}

std::vector<uint32_t> settled(const std::vector<uint32_t>& code, const std::vector<Settled>& numbers, Cost& cost) {
    Module m;
    cost = {};
    if (!m.read(code) || !m.join()) return code;
    m.values();
    m.settle(numbers);
    do m.shorten();
    while (m.straighten());
    m.sweep();
    cost = m.cost();
    return m.write(true);
}

std::vector<Settled> numbersOf(const std::vector<uint32_t>& code) {
    Module m;
    if (!m.read(code) || !m.join()) return {};
    m.values();
    return m.numbers();
}

Terms takenApart(const std::vector<uint32_t>& code) {
    Module m;
    if (!m.read(code) || !m.join()) return {};
    m.values();
    return m.terms();
}

// Most words of a shader are small numbers.
std::vector<uint8_t> packed(const std::vector<uint32_t>& words) {
    std::vector<uint8_t> out;
    out.reserve(words.size() * 2);
    for (uint32_t v : words) {
        for (; v > 127; v >>= 7) out.push_back(uint8_t(v | 128));
        out.push_back(uint8_t(v));
    }
    out.shrink_to_fit();
    return out;
}

std::vector<uint32_t> unpacked(const std::vector<uint8_t>& bytes) {
    std::vector<uint32_t> out;
    out.reserve(bytes.size() / 2 + 1);
    uint32_t v = 0, shift = 0;
    for (uint8_t b : bytes) {
        v |= uint32_t(b & 127) << shift;
        shift += 7;
        if (b & 128) continue;
        out.push_back(v);
        v = shift = 0;
    }
    return out;
}

}  // namespace gd
