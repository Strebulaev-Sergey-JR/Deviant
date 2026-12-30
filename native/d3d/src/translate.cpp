#include "translate.h"

#include "spirv.h"

#include <algorithm>
#include <cstring>
#include <functional>
#include <set>

namespace gd {
namespace {

using spv::BuiltIn;
using spv::Capability;
using spv::Decoration;
using spv::StorageClass;
using O = spv::Op;

enum Kind : uint8_t { F, I, U, B };

struct Value {
    Id id = 0;
    Kind kind = F;
    int n = 1;
};

// Which components an instruction works on.
struct Lanes {
    int n = 0;
    uint8_t at[4] = {};
};

Lanes lanesOf(uint8_t mask) {
    Lanes out;
    for (uint8_t i = 0; i < 4; i++)
        if (mask >> i & 1) out.at[out.n++] = i;
    return out;
}
Lanes first(int n) { return lanesOf(uint8_t((1 << n) - 1)); }

struct Texture {
    Id variable = 0, imageType = 0;
    Dim dim = DIM_UNKNOWN;
    Kind kind = F;
    bool raw = false;            // a plain buffer of words
    uint32_t stride = 0;         // of a structured one
    uint8_t offsetIndex = 255;
    Id counter = 0;
    spv::ImageFormat format = spv::ImageFormat::Unknown;
};

struct Shared {
    Id variable = 0;
    uint32_t stride = 0;
};

int coordinates(Dim dim) {
    switch (dim) {
    case DIM_BUFFER: case DIM_1D: return 1;
    case DIM_2D: case DIM_2DMS: case DIM_1D_ARRAY: return 2;
    case DIM_3D: case DIM_CUBE: case DIM_2D_ARRAY: case DIM_2DMS_ARRAY: return 3;
    case DIM_CUBE_ARRAY: return 4;
    default: return 1;
    }
}
bool arrayed(Dim dim) { return dim == DIM_1D_ARRAY || dim == DIM_2D_ARRAY || dim == DIM_2DMS_ARRAY || dim == DIM_CUBE_ARRAY; }
bool multisampled(Dim dim) { return dim == DIM_2DMS || dim == DIM_2DMS_ARRAY; }
int offsets(Dim dim) { return dim == DIM_CUBE || dim == DIM_CUBE_ARRAY ? 0 : coordinates(dim) - arrayed(dim); }

// Places from the first on belong to the control points, so these are counted down from a later one.
// Both sides must come to the same, and neither knows how many places the other has taken.
uint32_t patchLocation(uint32_t reg) { return reg < 28 ? 27 - reg : reg; }

class Translator {
public:
    Translator(const Dxbc& in, const TranslateOptions& options, const StreamOutput* streams)
        : in_(in), options_(options), streams_(streams) {}

    bool run(Translated& out, std::string& error) {
        out.stage = in_.stage;
        out.inputs = in_.inputs;
        s.capability(Capability::Shader);
        scan(out);
        if (error_.empty()) declare(out);
        if (error_.empty()) functions(out);
        if (error_.empty() && labelled_.size() != subroutines_.size()) fail("a call of a subroutine that is not there");
        if (!error_.empty()) {
            error = error_;
            return false;
        }
        static const spv::ExecutionModel models[] = {
            spv::ExecutionModel::Vertex, spv::ExecutionModel::Fragment, spv::ExecutionModel::Geometry,
            spv::ExecutionModel::TessellationControl, spv::ExecutionModel::TessellationEvaluation, spv::ExecutionModel::GLCompute,
        };
        out.code = s.finish(models[int(in_.stage)], main_);
        return true;
    }

private:
    const Dxbc& in_;
    const TranslateOptions& options_;
    const StreamOutput* streams_;
    Spirv s;
    std::string error_;

    // ---- What the shader declares ----
    struct SystemInput { uint32_t reg; uint8_t mask; uint32_t value; };
    struct PixelInput { uint32_t reg; uint8_t mask; uint32_t mode; uint32_t value; };
    std::vector<SystemInput> systemInputs_, systemOutputs_, patchOutputs_;
    std::vector<PixelInput> pixelInputs_;
    uint32_t temps_ = 0, inputCount_ = 0, outputCount_ = 0, patchCount_ = 0;
    std::map<uint32_t, uint32_t> indexable_;
    std::vector<uint32_t> immediate_;
    uint8_t usedInputs_[64] = {};
    uint64_t usedRegisters_ = 0; // the same for every kind
    bool comparedTexture_[128] = {}, plainTexture_[128] = {}, exactTexture_[128] = {}, measuredTexture_[128] = {}, leveledTexture_[128] = {}, atomicUav_[64] = {}, loadedUav_[64] = {}, writtenUav_[64] = {}, countedUav_[64] = {};
    uint16_t lookedAt_[128] = {};
    uint32_t inputPoints_ = 0, outputPoints_ = 0, geometryVertices_ = 0, geometryInstances_ = 1;
    float maxTess_ = 64;
    bool hasControlPhase_ = false;
    bool earlyDepth_ = false;

    // ---- Variables ----
    std::vector<Id> tempVars_;
    std::map<uint32_t, Id> indexableVars_;
    Id inputVar_ = 0, outputVar_ = 0, patchVar_ = 0, immediateVar_ = 0, pushVar_ = 0;
    Id depthVar_ = 0, coverageVar_ = 0, stencilVar_ = 0, instanceVar_ = 0;
    std::map<uint32_t, Id> locationInputs_, vertexInputs_, vertexOutputs_, patchInputs_, plainOutputs_;
    std::map<uint32_t, Id> builtins_;
    Id positionIn_ = 0;
    std::map<uint32_t, std::pair<Id, uint32_t>> constants_;
    std::map<uint32_t, Id> samplers_;
    std::map<uint32_t, Texture> textures_, uavs_;
    std::map<uint32_t, Shared> shared_;
    std::vector<std::function<void(uint32_t)>> emitters_;
    Id main_ = 0;

    // ---- Where the translation is ----
    enum class Phase { Main, Control, Fork } phase_ = Phase::Main;
    struct Block {
        enum { If, Loop, Switch } kind;
        Id merge = 0, other = 0;
        bool hasElse = false;
        bool fresh = false;       // a switch no case of which was met yet
        size_t at = 0;            // where a switch's own instruction goes
        Id selector = 0, fallback = 0;
        std::vector<std::pair<uint32_t, Id>> cases;
        size_t lastLabel = 0;
    };
    std::vector<Block> blocks_;
    std::map<uint32_t, Id> subroutines_;
    std::set<uint32_t> labelled_;

    void fail(std::string why) {
        if (error_.empty()) error_ = std::move(why);
    }

    // ================ First pass ================

    void useOperand(const Operand& o) {
        usedRegisters_ |= 1ull << (o.type & 63);
        for (auto& i : o.index)
            if (i.relative) useOperand(*i.relative);
    }

    void scan(Translated& out) {
        for (auto& i : in_.code) {
            for (auto& o : i.operands) useOperand(o);
            auto reg = [&](int dim = 0) { return i.operands.empty() ? 0u : i.operands[0].index[dim].base; };
            auto slotOf = [&](size_t n) { return i.operands.size() > n ? i.operands[n].index[0].base & 127 : 0u; };
            switch (i.op) {
            case OP_DCL_TEMPS: temps_ = std::max(temps_, i.extra); break;
            case OP_DCL_INDEXABLE_TEMP: indexable_[i.extra] = std::max(indexable_[i.extra], i.extra2); break;
            case OP_DCL_GLOBAL_FLAGS: earlyDepth_ = i.control >> 13 & 1; break;
            case OP_CUSTOMDATA:
                if (i.control >> 11 == 3) immediate_.assign(i.tokens + 2, i.tokens + i.length);
                break;
            case OP_DCL_INPUT_SGV: case OP_DCL_INPUT_SIV:
                systemInputs_.push_back({i.operands[0].index[std::max(0, i.operands[0].dims - 1)].base, i.operands[0].mask, i.extra});
                [[fallthrough]];
            case OP_DCL_INPUT: {
                auto& o = i.operands[0];
                if (o.type == REG_INPUT || o.type == REG_INPUT_CONTROL_POINT) {
                    uint32_t r = o.index[std::max(0, o.dims - 1)].base;
                    if (r < 64) usedInputs_[r] |= o.mask;
                    inputCount_ = std::max(inputCount_, r + 1);
                }
                if (o.type == REG_PATCH_CONSTANT) patchCount_ = std::max(patchCount_, o.index[0].base + 1);
                break;
            }
            case OP_DCL_INPUT_PS: case OP_DCL_INPUT_PS_SGV: case OP_DCL_INPUT_PS_SIV:
                if (i.operands[0].type == REG_INPUT) {
                    // Without a mode of its own a system value is the same all over a triangle.
                    uint32_t mode = i.control >> 11 & 15;
                    pixelInputs_.push_back({reg(), i.operands[0].mask, mode, i.op == OP_DCL_INPUT_PS ? 0 : i.extra});
                    inputCount_ = std::max(inputCount_, reg() + 1);
                }
                break;
            case OP_HS_CONTROL_POINT_PHASE: phase_ = Phase::Control; hasControlPhase_ = true; break;
            case OP_HS_FORK_PHASE: case OP_HS_JOIN_PHASE: phase_ = Phase::Fork; break;
            case OP_DCL_OUTPUT_SGV: case OP_DCL_OUTPUT_SIV:
                (phase_ == Phase::Fork ? patchOutputs_ : systemOutputs_).push_back({reg(), i.operands[0].mask, i.extra});
                [[fallthrough]];
            case OP_DCL_OUTPUT:
                if (i.operands[0].type == REG_OUTPUT) {
                    auto& count = phase_ == Phase::Fork ? patchCount_ : outputCount_;
                    count = std::max(count, reg() + 1);
                }
                break;
            case OP_DCL_GS_INPUT_PRIMITIVE: {
                uint32_t p = i.control >> 11 & 63;
                out.geometryInput = uint8_t(p);
                inputPoints_ = p == 1 ? 1 : p == 2 ? 2 : p == 3 ? 3 : p == 6 ? 4 : p == 7 ? 6 : p >= 8 ? p - 7 : 1;
                s.mode(p == 1 ? spv::ExecutionMode::InputPoints : p == 2 ? spv::ExecutionMode::InputLines
                       : p == 6 ? spv::ExecutionMode::InputLinesAdjacency : p == 7 ? spv::ExecutionMode::InputTrianglesAdjacency
                                                                          : spv::ExecutionMode::Triangles);
                break;
            }
            case OP_DCL_GS_OUTPUT_TOPOLOGY: {
                uint32_t t = i.control >> 11 & 127;
                s.mode(t == 1 ? spv::ExecutionMode::OutputPoints : t == 3 ? spv::ExecutionMode::OutputLineStrip
                                                                          : spv::ExecutionMode::OutputTriangleStrip);
                break;
            }
            case OP_DCL_MAX_OUTPUT_VERTEX_COUNT: geometryVertices_ = i.extra; break;
            case OP_DCL_GS_INSTANCE_COUNT: geometryInstances_ = i.extra; break;
            case OP_DCL_INPUT_CONTROL_POINT_COUNT: inputPoints_ = i.control >> 11 & 63; break;
            case OP_DCL_OUTPUT_CONTROL_POINT_COUNT: outputPoints_ = i.control >> 11 & 63; break;
            case OP_DCL_TESS_DOMAIN:
                if (in_.stage == Stage::Domain) {
                    uint32_t d = i.control >> 11 & 3;
                    s.mode(d == 1 ? spv::ExecutionMode::Isolines : d == 2 ? spv::ExecutionMode::Triangles : spv::ExecutionMode::Quads);
                }
                break;
            case OP_DCL_TESS_PARTITIONING: {
                uint32_t p = i.control >> 11 & 7;
                s.mode(p == 3 ? spv::ExecutionMode::SpacingFractionalOdd : p == 4 ? spv::ExecutionMode::SpacingFractionalEven
                                                                                  : spv::ExecutionMode::SpacingEqual);
                break;
            }
            case OP_DCL_TESS_OUTPUT_PRIMITIVE: {
                uint32_t p = i.control >> 11 & 7;
                if (p == 1) s.mode(spv::ExecutionMode::PointMode);
                s.mode(p == 4 ? spv::ExecutionMode::VertexOrderCcw : spv::ExecutionMode::VertexOrderCw);
                break;
            }
            case OP_DCL_HS_MAX_TESSFACTOR: memcpy(&maxTess_, &i.extra, 4); break;
            case OP_DCL_THREAD_GROUP: s.mode(spv::ExecutionMode::LocalSize, {i.tokens[1], i.tokens[2], i.tokens[3]}); break;
            case OP_SAMPLE_C: case OP_SAMPLE_C_LZ: case OP_GATHER4_C:
                comparedTexture_[slotOf(2)] = true;
                lookedAt_[slotOf(2)] |= 1u << (slotOf(3) & 15);
                break;
            case OP_GATHER4_PO_C:
                comparedTexture_[slotOf(3)] = true;
                lookedAt_[slotOf(3)] |= 1u << (slotOf(4) & 15);
                break;
            case OP_SAMPLE: case OP_SAMPLE_L: case OP_SAMPLE_D: case OP_SAMPLE_B: case OP_GATHER4:
                plainTexture_[slotOf(2)] = true;
                leveledTexture_[slotOf(2)] |= i.op == OP_SAMPLE_L || i.op == OP_SAMPLE_B;
                lookedAt_[slotOf(2)] |= 1u << (slotOf(3) & 15);
                break;
            case OP_LD: case OP_LD_MS:
                plainTexture_[slotOf(2)] = true;
                exactTexture_[slotOf(2)] = true;
                break;
            case OP_GATHER4_PO:
                plainTexture_[slotOf(3)] = true;
                lookedAt_[slotOf(3)] |= 1u << (slotOf(4) & 15);
                break;
            case OP_RESINFO: case OP_LOD: measuredTexture_[slotOf(2)] = true; break;
            case OP_LD_UAV_TYPED: case OP_LD_RAW: loadedUav_[slotOf(2) & 63] |= i.operands[2].type == REG_UAV; break;
            case OP_LD_STRUCTURED: loadedUav_[slotOf(3) & 63] |= i.operands[3].type == REG_UAV; break;
            case OP_STORE_UAV_TYPED: case OP_STORE_RAW: case OP_STORE_STRUCTURED:
                if (i.operands[0].type == REG_UAV) writtenUav_[slotOf(0) & 63] = true;
                break;
            case OP_IMM_ATOMIC_ALLOC: case OP_IMM_ATOMIC_CONSUME: countedUav_[slotOf(1) & 63] = true; break;
            default:
                if (i.op >= OP_ATOMIC_AND && i.op <= OP_ATOMIC_UMIN && i.operands[0].type == REG_UAV) atomicUav_[slotOf(0) & 63] = true;
                if (i.op >= OP_IMM_ATOMIC_IADD && i.op <= OP_IMM_ATOMIC_UMIN && i.operands[1].type == REG_UAV) atomicUav_[slotOf(1) & 63] = true;
                break;
            }
        }
        phase_ = Phase::Main;
        for (auto& e : in_.inputs)
            if (e.reg < 64) inputCount_ = std::max(inputCount_, e.reg + 1);
        for (auto& e : in_.outputs)
            if (e.reg < 64) outputCount_ = std::max(outputCount_, e.reg + 1);
        for (auto& e : in_.patch)
            if (e.reg < 64) patchCount_ = std::max(patchCount_, e.reg + 1);
        // Between the stages before a pixel shader the position is known by its signature alone.
        auto position = [](const std::vector<SignatureElement>& from, std::vector<SystemInput>& to) {
            for (auto& e : from) {
                if (e.systemValue != SV_POSITION) continue;
                bool known = false;
                for (auto& k : to) known |= k.reg == e.reg && k.value == SV_POSITION;
                if (!known) to.push_back({e.reg, e.mask, SV_POSITION});
            }
        };
        if (in_.stage == Stage::Geometry || in_.stage == Stage::Hull || in_.stage == Stage::Domain) position(in_.inputs, systemInputs_);
        if (in_.stage != Stage::Pixel && in_.stage != Stage::Compute) position(in_.outputs, systemOutputs_);
        if (inputCount_ > 64 || outputCount_ > 64 || patchCount_ > 64) fail("too many registers");
    }

    // ================ Declarations ================

    Id tOf(Kind k, int n = 1) { return k == F ? s.tF32(n) : k == I ? s.tI32(n) : k == U ? s.tU32(n) : s.tBool(n); }
    Id tVec4() { return s.tF32(4); }

    void place(Id variable, uint32_t binding) {
        s.decorate(variable, Decoration::DescriptorSet, {in_.stage == Stage::Compute ? 0u : uint32_t(in_.stage)});
        s.decorate(variable, Decoration::Binding, {binding});
    }

    Id builtin(BuiltIn which, Id type, StorageClass where = StorageClass::Input) {
        auto& known = builtins_[uint32_t(which) << 1 | (where == StorageClass::Output)];
        if (!known) {
            known = s.variable(type, where);
            s.decorate(known, Decoration::BuiltIn, {uint32_t(which)});
            if (where == StorageClass::Input && in_.stage == Stage::Pixel && which != BuiltIn::FragCoord && which != BuiltIn::FrontFacing &&
                which != BuiltIn::SampleMask)
                s.decorate(known, Decoration::Flat);
        }
        return known;
    }

    Id wordBuffer(bool readOnly, uint32_t slotBinding, bool coherent) {
        Id words = s.ownType(O::OpTypeRuntimeArray, {s.tU32()});
        s.decorate(words, Decoration::ArrayStride, {4});
        Id block = s.ownType(O::OpTypeStruct, {words});
        s.decorate(block, Decoration::Block);
        s.decorateMember(block, 0, Decoration::Offset, {0});
        if (readOnly) s.decorateMember(block, 0, Decoration::NonWritable);
        Id variable = s.variable(block, StorageClass::StorageBuffer);
        if (coherent) s.decorate(variable, Decoration::Coherent);
        s.decorate(variable, Decoration::Aliased);
        place(variable, slotBinding);
        return variable;
    }

    Id imageType(Dim dim, Kind kind, uint32_t depth, bool storage, spv::ImageFormat format) {
        spv::Dim d = spv::Dim::Dim2D;
        switch (dim) {
        case DIM_BUFFER: d = spv::Dim::Buffer; s.capability(storage ? Capability::ImageBuffer : Capability::SampledBuffer); break;
        case DIM_1D: case DIM_1D_ARRAY: d = spv::Dim::Dim1D; s.capability(storage ? Capability::Image1D : Capability::Sampled1D); break;
        case DIM_3D: d = spv::Dim::Dim3D; break;
        case DIM_CUBE: d = spv::Dim::Cube; break;
        case DIM_CUBE_ARRAY: d = spv::Dim::Cube; s.capability(Capability::SampledCubeArray); break;
        default: break;
        }
        return s.type(O::OpTypeImage, {tOf(kind), uint32_t(d), depth, arrayed(dim), multisampled(dim), storage ? 2u : 1u, uint32_t(format)});
    }

    static Kind returned(uint32_t token) {
        uint32_t t = token & 15;
        return t == 3 ? I : t == 4 ? U : F;
    }

    void declare(Translated& out) {
        auto& list = out.bindings;
        uint8_t buffers = 0;
        auto start = [&](Binding& b) -> uint8_t {
            if (options_.storageAlignment > 4 && buffers < PUSH_BYTES_PER_STAGE) b.offsetIndex = buffers++;
            return b.offsetIndex;
        };
        for (auto& i : in_.code) {
            uint32_t slot = i.operands.empty() ? 0 : i.operands[0].index[0].base;
            uint32_t next = uint32_t(list.size());
            switch (i.op) {
            case OP_DCL_CONSTANT_BUFFER: {
                if (slot >= 14 || constants_.count(slot)) break;
                uint32_t size = i.operands[0].index[1].base;
                if (!size || size > 4096) size = 4096;
                Id rows = s.ownType(O::OpTypeArray, {tVec4(), s.u32(size)});
                s.decorate(rows, Decoration::ArrayStride, {16});
                Id block = s.ownType(O::OpTypeStruct, {rows});
                s.decorate(block, Decoration::Block);
                s.decorateMember(block, 0, Decoration::Offset, {0});
                Id variable = s.variable(block, StorageClass::Uniform);
                place(variable, next);
                constants_[slot] = {variable, size};
                list.push_back({.kind = Binding::Kind::Constants, .slot = uint8_t(slot), .size = size * 16});
                break;
            }
            case OP_DCL_SAMPLER: {
                if (slot >= 16 || samplers_.count(slot)) break;
                Id variable = s.variable(s.type(O::OpTypeSampler), StorageClass::UniformConstant);
                place(variable, next);
                samplers_[slot] = variable;
                list.push_back({.kind = Binding::Kind::Sampler, .slot = uint8_t(slot)});
                break;
            }
            case OP_DCL_RESOURCE: {
                if (slot >= 128 || textures_.count(slot)) break;
                Texture t;
                t.dim = Dim(i.control >> 11 & 31);
                t.kind = returned(i.extra);
                uint32_t depth = comparedTexture_[slot] ? plainTexture_[slot] ? 2 : 1 : 0;
                t.imageType = imageType(t.dim, t.kind, depth, false, spv::ImageFormat::Unknown);
                t.variable = s.variable(t.imageType, StorageClass::UniformConstant);
                place(t.variable, next);
                textures_[slot] = t;
                list.push_back({.kind = t.dim == DIM_BUFFER ? Binding::Kind::TypedBuffer : Binding::Kind::Texture, .slot = uint8_t(slot),
                                .dim = t.dim, .returnType = uint8_t(i.extra & 15), .exact = exactTexture_[slot], .measured = measuredTexture_[slot],
                                .leveled = leveledTexture_[slot], .samplers = lookedAt_[slot]});
                break;
            }
            case OP_DCL_RESOURCE_RAW: case OP_DCL_RESOURCE_STRUCTURED: {
                if (slot >= 128 || textures_.count(slot)) break;
                Texture t;
                t.dim = i.op == OP_DCL_RESOURCE_RAW ? DIM_RAW : DIM_STRUCTURED;
                t.raw = true;
                t.stride = i.op == OP_DCL_RESOURCE_RAW ? 0 : i.extra;
                t.variable = wordBuffer(true, next, false);
                Binding b{.kind = Binding::Kind::RawBuffer, .slot = uint8_t(slot), .dim = t.dim};
                t.offsetIndex = start(b);
                textures_[slot] = t;
                list.push_back(b);
                break;
            }
            case OP_DCL_UAV_TYPED: {
                if (slot >= 64 || uavs_.count(slot)) break;
                Texture t;
                t.dim = Dim(i.control >> 11 & 31);
                t.kind = returned(i.extra);
                // Only formats of one 32-bit number can be read or changed in place by every phone.
                bool named = atomicUav_[slot] || (loadedUav_[slot] && !options_.readAnyFormat);
                if (named) t.format = t.kind == I ? spv::ImageFormat::R32i : t.kind == U ? spv::ImageFormat::R32ui : spv::ImageFormat::R32f;
                else if (loadedUav_[slot]) s.capability(Capability::StorageImageReadWithoutFormat);
                if (!named && writtenUav_[slot]) s.capability(Capability::StorageImageWriteWithoutFormat);
                t.imageType = imageType(t.dim, t.kind, 0, true, t.format);
                t.variable = s.variable(t.imageType, StorageClass::UniformConstant);
                if (i.control >> 16 & 1) s.decorate(t.variable, Decoration::Coherent);
                if (!loadedUav_[slot] && !atomicUav_[slot]) s.decorate(t.variable, Decoration::NonReadable);
                place(t.variable, next);
                uavs_[slot] = t;
                list.push_back({.kind = t.dim == DIM_BUFFER ? Binding::Kind::RwTypedBuffer : Binding::Kind::RwTexture, .slot = uint8_t(slot),
                                .dim = t.dim, .returnType = uint8_t(i.extra & 15)});
                break;
            }
            case OP_DCL_UAV_RAW: case OP_DCL_UAV_STRUCTURED: {
                if (slot >= 64 || uavs_.count(slot)) break;
                Texture t;
                t.dim = i.op == OP_DCL_UAV_RAW ? DIM_RAW : DIM_STRUCTURED;
                t.raw = true;
                t.stride = i.op == OP_DCL_UAV_RAW ? 0 : i.extra;
                t.variable = wordBuffer(false, next, i.control >> 16 & 1);
                Binding b{.kind = Binding::Kind::RwRawBuffer, .slot = uint8_t(slot), .dim = t.dim};
                t.offsetIndex = start(b);
                list.push_back(b);
                if (countedUav_[slot]) {
                    t.counter = wordBuffer(false, next + 1, false);
                    list.push_back({.kind = Binding::Kind::Counter, .slot = uint8_t(slot)});
                }
                uavs_[slot] = t;
                break;
            }
            case OP_DCL_TGSM_RAW: case OP_DCL_TGSM_STRUCTURED: {
                Shared g;
                uint32_t bytes = i.op == OP_DCL_TGSM_RAW ? i.extra : i.extra * i.extra2;
                g.stride = i.op == OP_DCL_TGSM_RAW ? 0 : i.extra;
                g.variable = s.variable(s.array(s.tU32(), std::max(1u, bytes / 4)), StorageClass::Workgroup);
                shared_[slot] = g;
                break;
            }
            default: break;
            }
        }
        bool scaled = false;
        if (in_.stage == Stage::Pixel) {
            for (auto& e : pixelInputs_) scaled |= e.value == SV_POSITION;
            for (uint32_t i = 0; i < SCALED_TEXTURES; i++) scaled |= exactTexture_[i] || measuredTexture_[i];
        }
        if (buffers || scaled) {
            Id block = s.ownType(O::OpTypeStruct, scaled ? std::vector<uint32_t>{s.tU32(4), tVec4(), s.tU32()} : std::vector<uint32_t>{s.tU32(4)});
            s.decorate(block, Decoration::Block);
            s.decorateMember(block, 0, Decoration::Offset, {in_.stage == Stage::Compute ? 0 : uint32_t(in_.stage) * PUSH_BYTES_PER_STAGE});
            if (scaled) {
                s.decorateMember(block, 1, Decoration::Offset, {SCALES_AT});
                s.decorateMember(block, 2, Decoration::Offset, {SCALES_AT + uint32_t(offsetof(Scales, small))});
            }
            pushVar_ = s.variable(block, StorageClass::PushConstant);
        }
        for (auto& b : list) {
            bool uav = b.kind >= Binding::Kind::RwTexture;
            b.writes = uav && (writtenUav_[b.slot & 63] || atomicUav_[b.slot & 63] || b.kind == Binding::Kind::Counter);
            b.reads = !uav || loadedUav_[b.slot & 63] || atomicUav_[b.slot & 63] || b.kind == Binding::Kind::Counter;
        }

        for (uint32_t i = 0; i < temps_ && i < 4096; i++) tempVars_.push_back(s.variable(tVec4(), StorageClass::Private));
        for (auto& [number, size] : indexable_)
            indexableVars_[number] = s.variable(s.array(tVec4(), std::max(1u, size)), StorageClass::Private);
        if (immediate_.size() >= 4) {
            std::vector<Id> rows;
            for (size_t i = 0; i + 4 <= immediate_.size(); i += 4) {
                std::vector<Id> row;
                for (size_t j = 0; j < 4; j++) row.push_back(s.constant(s.tU32(), immediate_[i + j]));
                rows.push_back(s.composite(s.tU32(4), row));
            }
            Id type = s.array(s.tU32(4), uint32_t(rows.size()));
            immediateVar_ = s.variable(type, StorageClass::Private, s.composite(type, rows));
        }
        if (outputCount_) outputVar_ = s.variable(s.array(tVec4(), outputCount_), StorageClass::Private, s.null(s.array(tVec4(), outputCount_)));
        if (patchCount_) patchVar_ = s.variable(s.array(tVec4(), patchCount_), StorageClass::Private, s.null(s.array(tVec4(), patchCount_)));
        bool perVertex = in_.stage == Stage::Geometry || in_.stage == Stage::Hull || in_.stage == Stage::Domain;
        if (inputCount_ && !perVertex) inputVar_ = s.variable(s.array(tVec4(), inputCount_), StorageClass::Private);
        if (uses(REG_DEPTH) || uses(REG_DEPTH_GE) || uses(REG_DEPTH_LE)) depthVar_ = s.variable(s.tF32(), StorageClass::Private);
        if (uses(REG_COVERAGE)) coverageVar_ = s.variable(s.tF32(), StorageClass::Private);
        if (uses(REG_STENCIL_REF)) stencilVar_ = s.variable(s.tF32(), StorageClass::Private);
        if (in_.stage == Stage::Hull) instanceVar_ = s.variable(s.tU32(), StorageClass::Private);

        if (options_.preserveNan) {
            s.capability(Capability::SignedZeroInfNanPreserve);
            s.mode(spv::ExecutionMode::SignedZeroInfNanPreserve, {32});
        }
        if (options_.flushDenorms) {
            s.capability(Capability::DenormFlushToZero);
            s.mode(spv::ExecutionMode::DenormFlushToZero, {32});
        }
    }

    bool uses(OperandType t) const { return usedRegisters_ >> t & 1; }

    // ================ Reading and writing registers ================

    Id load(Id type, Id pointer) { return s.op(O::OpLoad, type, {pointer}); }
    Id chain(StorageClass where, Id type, Id base, const std::vector<Id>& path) {
        std::vector<Id> args{base};
        args.insert(args.end(), path.begin(), path.end());
        return s.op(O::OpAccessChain, s.pointer(where, type), args);
    }

    Value cast(Value v, Kind to) {
        if (v.kind == to) return v;
        if (to == B) {
            Id zero = s.splat(s.tU32(), s.u32(0), v.n);
            return {s.op(O::OpINotEqual, s.tBool(v.n), {cast(v, U).id, zero}), B, v.n};
        }
        if (v.kind == B) {
            Id yes = s.splat(s.tU32(), s.u32(~0u), v.n), no = s.splat(s.tU32(), s.u32(0), v.n);
            return cast({s.op(O::OpSelect, s.tU32(v.n), {v.id, yes, no}), U, v.n}, to);
        }
        return {s.op(O::OpBitcast, tOf(to, v.n), {v.id}), to, v.n};
    }

    // Some components of a vector of [size].
    Value pick(Value v, const Lanes& lanes) {
        if (v.n == 1) return spread(v, lanes.n);
        if (lanes.n == 1) return {s.op(O::OpCompositeExtract, tOf(v.kind), {v.id, lanes.at[0]}), v.kind, 1};
        bool same = lanes.n == v.n;
        for (int i = 0; i < lanes.n; i++) same &= lanes.at[i] == i;
        if (same) return v;
        std::vector<uint32_t> args{v.id, v.id};
        for (int i = 0; i < lanes.n; i++) args.push_back(lanes.at[i]);
        return {s.op(O::OpVectorShuffle, tOf(v.kind, lanes.n), args), v.kind, lanes.n};
    }
    Value spread(Value v, int n) {
        if (n == 1 || v.n == n) return v;
        return {s.op(O::OpCompositeConstruct, tOf(v.kind, n), std::vector<Id>(size_t(n), v.id)), v.kind, n};
    }
    Id part(Value v, int i) { return v.n == 1 ? v.id : s.op(O::OpCompositeExtract, tOf(v.kind), {v.id, uint32_t(i)}); }
    Value join(Kind kind, const std::vector<Id>& parts) {
        if (parts.size() == 1) return {parts[0], kind, 1};
        return {s.op(O::OpCompositeConstruct, tOf(kind, int(parts.size())), parts), kind, int(parts.size())};
    }

    Id index(const OperandIndex& i) {
        if (!i.relative) return s.u32(i.base);
        Id at = read(*i.relative, first(1), U).id;
        return i.base ? s.op(O::OpIAdd, s.tU32(), {at, s.u32(i.base)}) : at;
    }

    // A register of a vertex, from the previous stage.
    Value vertexInput(Id vertex, const OperandIndex& reg) {
        auto one = [&](uint32_t r) -> Id {
            bool position = false;
            for (auto& e : systemInputs_) position |= e.reg == r && e.value == SV_POSITION;
            if (position) {
                if (!positionIn_) positionIn_ = builtin(BuiltIn::Position, s.array(tVec4(), points()));
                return load(tVec4(), chain(StorageClass::Input, tVec4(), positionIn_, {vertex}));
            }
            auto& variable = vertexInputs_[r];
            if (!variable) {
                variable = s.variable(s.array(tVec4(), points()), StorageClass::Input);
                s.decorate(variable, Decoration::Location, {r});
            }
            return load(tVec4(), chain(StorageClass::Input, tVec4(), variable, {vertex}));
        };
        if (!reg.relative) return {one(reg.base), F, 4};
        Id wanted = index(reg);
        Id result = one(reg.base);
        for (uint32_t r = reg.base + 1; r < inputCount_; r++) {
            if (r < 64 && !usedInputs_[r]) continue;
            Id hit = spread({s.op(O::OpIEqual, s.tBool(), {wanted, s.u32(r)}), B, 1}, 4).id;
            result = s.op(O::OpSelect, tVec4(), {hit, one(r), result});
        }
        return {result, F, 4};
    }
    uint32_t points() const { return in_.stage == Stage::Geometry ? inputPoints_ : 32; }

    Value threadId(BuiltIn which) { return {load(s.tU32(3), builtin(which, s.tU32(3))), U, 3}; }

    // The register an operand names, before its swizzle.
    Value source(const Operand& o) {
        switch (o.type) {
        case REG_TEMP:
            if (o.index[0].base >= tempVars_.size()) break;
            return {load(tVec4(), tempVars_[o.index[0].base]), F, 4};
        case REG_INDEXABLE_TEMP: {
            auto at = indexableVars_.find(o.index[0].base);
            if (at == indexableVars_.end()) break;
            return {load(tVec4(), chain(StorageClass::Private, tVec4(), at->second, {index(o.index[1])})), F, 4};
        }
        case REG_INPUT:
            if (o.dims == 2) return vertexInput(index(o.index[0]), o.index[1]);
            if (!inputVar_) break;
            return {load(tVec4(), chain(StorageClass::Private, tVec4(), inputVar_, {index(o.index[0])})), F, 4};
        case REG_INPUT_CONTROL_POINT: return vertexInput(index(o.index[0]), o.index[1]);
        case REG_OUTPUT_CONTROL_POINT: {
            auto at = vertexOutputs_.find(o.index[1].base);
            if (at == vertexOutputs_.end()) break;
            return {load(tVec4(), chain(StorageClass::Output, tVec4(), at->second, {index(o.index[0])})), F, 4};
        }
        case REG_PATCH_CONSTANT:
        case REG_OUTPUT:
            if (o.type == REG_PATCH_CONSTANT || phase_ == Phase::Fork) {
                if (!patchVar_) break;
                return {load(tVec4(), chain(StorageClass::Private, tVec4(), patchVar_, {index(o.index[0])})), F, 4};
            }
            return {load(tVec4(), chain(StorageClass::Private, tVec4(), outputVar_, {index(o.index[0])})), F, 4};
        case REG_CONSTANT_BUFFER: {
            auto at = constants_.find(o.index[0].base);
            if (at == constants_.end()) break;
            return {load(tVec4(), chain(StorageClass::Uniform, tVec4(), at->second.first, {s.u32(0), index(o.index[1])})), F, 4};
        }
        case REG_IMMEDIATE_CONSTANT_BUFFER: {
            if (!immediateVar_) break;
            // Reading past the end gives zero.
            uint32_t rows = uint32_t(immediate_.size() / 4);
            Id row = index(o.index[0]);
            Id inside = s.op(O::OpULessThan, s.tBool(), {row, s.u32(rows)});
            Id safe = s.op(O::OpSelect, s.tU32(), {inside, row, s.u32(0)});
            Id value = load(s.tU32(4), chain(StorageClass::Private, s.tU32(4), immediateVar_, {safe}));
            return {s.op(O::OpSelect, s.tU32(4), {spread({inside, B, 1}, 4).id, value, s.splat(s.tU32(), s.u32(0), 4)}), U, 4};
        }
        case REG_PRIMITIVE_ID:
            if (in_.stage == Stage::Geometry) s.capability(Capability::Geometry);
            return {load(s.tU32(), builtin(BuiltIn::PrimitiveId, s.tU32())), U, 1};
        case REG_CONTROL_POINT_ID: return {load(s.tU32(), builtin(BuiltIn::InvocationId, s.tU32())), U, 1};
        case REG_GS_INSTANCE_ID: return {load(s.tU32(), builtin(BuiltIn::InvocationId, s.tU32())), U, 1};
        case REG_FORK_INSTANCE_ID: case REG_JOIN_INSTANCE_ID: return {load(s.tU32(), instanceVar_), U, 1};
        case REG_DOMAIN_POINT: {
            Id point = load(s.tF32(3), builtin(BuiltIn::TessCoord, s.tF32(3)));
            return {s.op(O::OpCompositeConstruct, tVec4(), {point, s.f32(0)}), F, 4};
        }
        case REG_THREAD_ID: return widen(threadId(BuiltIn::GlobalInvocationId));
        case REG_THREAD_GROUP_ID: return widen(threadId(BuiltIn::WorkgroupId));
        case REG_THREAD_ID_IN_GROUP: return widen(threadId(BuiltIn::LocalInvocationId));
        case REG_THREAD_INDEX: return {load(s.tU32(), builtin(BuiltIn::LocalInvocationIndex, s.tU32())), U, 1};
        case REG_INPUT_COVERAGE: {
            Id type = s.array(s.tI32(), 1);
            return {load(s.tI32(), chain(StorageClass::Input, s.tI32(), builtin(BuiltIn::SampleMask, type), {s.u32(0)})), I, 1};
        }
        case REG_DEPTH: case REG_DEPTH_GE: case REG_DEPTH_LE: return {load(s.tF32(), depthVar_), F, 1};
        default: break;
        }
        fail("register of kind " + std::to_string(o.type) + " cannot be read");
        return {s.splat(s.tF32(), s.f32(0), 4), F, 4};
    }
    Value widen(Value v) { return {s.op(O::OpCompositeConstruct, tOf(v.kind, 4), {v.id, s.u32(0)}), v.kind, 4}; }

    Value read(const Operand& o, const Lanes& lanes, Kind as) {
        Value v;
        if (o.type == REG_IMM32) {
            std::vector<Id> parts;
            for (int i = 0; i < lanes.n; i++) {
                uint32_t bits = o.imm[o.components == 1 ? 0 : lanes.at[i]];
                parts.push_back(s.constant(tOf(as == B ? U : as), bits));
            }
            Kind kind = as == B ? U : as;
            v = {lanes.n == 1 ? parts[0] : s.composite(tOf(kind, lanes.n), parts), kind, lanes.n};
        } else {
            Lanes from;
            from.n = lanes.n;
            for (int i = 0; i < lanes.n; i++) from.at[i] = o.components == 4 ? o.swizzle[lanes.at[i]] : 0;
            v = pick(source(o), from);
        }
        if (o.absolute || o.negate) {
            // On whole numbers only the sign can be changed.
            v = cast(v, as == F || as == B ? F : I);
            if (o.absolute) v.id = s.math(v.kind == F ? GLSLstd450FAbs : GLSLstd450SAbs, tOf(v.kind, v.n), {v.id});
            if (o.negate) v.id = s.op(v.kind == F ? O::OpFNegate : O::OpSNegate, tOf(v.kind, v.n), {v.id});
        }
        return cast(v, as);
    }
    Id one(const Operand& o, Kind as, int lane = 0) {
        Lanes l;
        l.n = 1;
        l.at[0] = uint8_t(lane);
        return read(o, l, as).id;
    }

    void write(const Operand& o, Value v, bool saturate = false) {
        if (o.type == REG_NULL) return;
        if (saturate && v.kind == F)
            v.id = s.math(GLSLstd450NClamp, tOf(F, v.n), {v.id, s.splat(s.tF32(), s.f32(0), v.n), s.splat(s.tF32(), s.f32(1), v.n)});
        v = cast(v, F);
        Id target = 0;
        switch (o.type) {
        case REG_TEMP:
            if (o.index[0].base < tempVars_.size()) target = tempVars_[o.index[0].base];
            break;
        case REG_INDEXABLE_TEMP: {
            auto at = indexableVars_.find(o.index[0].base);
            if (at != indexableVars_.end()) target = chain(StorageClass::Private, tVec4(), at->second, {index(o.index[1])});
            break;
        }
        case REG_OUTPUT: {
            Id file = phase_ == Phase::Fork ? patchVar_ : outputVar_;
            if (file) target = chain(StorageClass::Private, tVec4(), file, {index(o.index[0])});
            break;
        }
        case REG_DEPTH: case REG_DEPTH_GE: case REG_DEPTH_LE: s.run(O::OpStore, {depthVar_, part(v, 0)}); return;
        case REG_COVERAGE: s.run(O::OpStore, {coverageVar_, part(v, 0)}); return;
        case REG_STENCIL_REF: s.run(O::OpStore, {stencilVar_, part(v, 0)}); return;
        default: break;
        }
        if (!target) return fail("register of kind " + std::to_string(o.type) + " cannot be written");
        Lanes lanes = lanesOf(o.mask);
        v = spread(v, lanes.n);
        if (lanes.n < 4) {
            Id old = load(tVec4(), target);
            if (lanes.n == 1) {
                v.id = s.op(O::OpCompositeInsert, tVec4(), {v.id, old, lanes.at[0]});
            } else {
                uint32_t order[4] = {0, 1, 2, 3};
                for (int i = 0; i < lanes.n; i++) order[lanes.at[i]] = uint32_t(4 + i);
                v.id = s.op(O::OpVectorShuffle, tVec4(), {old, v.id, order[0], order[1], order[2], order[3]});
            }
        }
        s.run(O::OpStore, {target, v.id});
    }

    // ================ Inputs and outputs of the stage ================

    void putInput(uint32_t reg, uint8_t mask, Value v) {
        Operand o;
        Id target = chain(StorageClass::Private, tVec4(), inputVar_, {s.u32(reg)});
        Lanes lanes = lanesOf(mask);
        v = cast(v, F);
        if (v.n == 4 && mask == 15) {
            s.run(O::OpStore, {target, v.id});
            return;
        }
        for (int i = 0; i < lanes.n; i++) {
            Id component = chain(StorageClass::Private, s.tF32(), inputVar_, {s.u32(reg), s.u32(lanes.at[i])});
            s.run(O::OpStore, {component, v.n == 1 ? v.id : part(v, lanes.at[i])});
        }
    }

    void vertexPrologue() {
        for (auto& e : systemInputs_) {
            if (e.value != SV_VERTEX_ID && e.value != SV_INSTANCE_ID) continue;
            // Direct3D counts from zero whatever the draw starts at.
            s.capability(Capability::DrawParameters);
            bool vertex = e.value == SV_VERTEX_ID;
            Id at = load(s.tU32(), builtin(vertex ? BuiltIn::VertexIndex : BuiltIn::InstanceIndex, s.tU32()));
            Id base = load(s.tU32(), builtin(vertex ? BuiltIn::BaseVertex : BuiltIn::BaseInstance, s.tU32()));
            putInput(e.reg, e.mask, {s.op(O::OpISub, s.tU32(), {at, base}), U, 1});
        }
        for (auto& e : in_.inputs) {
            if (e.systemValue == SV_VERTEX_ID || e.systemValue == SV_INSTANCE_ID || e.reg >= 32 || !(usedInputs_[e.reg] & e.mask)) continue;
            auto& variable = locationInputs_[e.reg];
            Kind kind = e.componentType == 1 ? U : e.componentType == 2 ? I : F;
            if (!variable) {
                variable = s.variable(tOf(kind, 4), StorageClass::Input);
                s.decorate(variable, Decoration::Location, {e.reg});
            }
            putInput(e.reg, 15, {load(tOf(kind, 4), variable), kind, 4});
        }
    }

    void pixelPrologue(Translated& out) {
        for (auto& e : pixelInputs_) {
            switch (e.value) {
            case SV_POSITION: {
                Id coord = load(tVec4(), builtin(BuiltIn::FragCoord, tVec4()));
                coord = s.op(O::OpFMul, tVec4(), {coord, s.op(O::OpVectorShuffle, tVec4(), {scales(), s.splat(s.tF32(), s.f32(1), 4), 0, 1, 4, 5})});
                Id w = s.op(O::OpFDiv, s.tF32(), {s.f32(1), s.op(O::OpCompositeExtract, s.tF32(), {coord, 3})});
                putInput(e.reg, e.mask, {s.op(O::OpCompositeInsert, tVec4(), {w, coord, 3}), F, 4});
                continue;
            }
            case SV_FRONT_FACE: putInput(e.reg, e.mask, {load(s.tBool(), builtin(BuiltIn::FrontFacing, s.tBool())), B, 1}); continue;
            case SV_PRIMITIVE_ID:
                s.capability(Capability::Geometry);
                putInput(e.reg, e.mask, {load(s.tU32(), builtin(BuiltIn::PrimitiveId, s.tU32())), U, 1});
                continue;
            case SV_SAMPLE_INDEX:
                s.capability(Capability::SampleRateShading);
                out.perSample = true;
                putInput(e.reg, e.mask, {load(s.tU32(), builtin(BuiltIn::SampleId, s.tU32())), U, 1});
                continue;
            default: break;
            }
            auto& variable = locationInputs_[e.reg];
            if (!variable) {
                variable = s.variable(tVec4(), StorageClass::Input);
                s.decorate(variable, Decoration::Location, {e.reg});
                uint32_t mode = e.mode;
                if (mode <= 1) s.decorate(variable, Decoration::Flat);
                if (mode == 4 || mode == 5 || mode == 7) s.decorate(variable, Decoration::NoPerspective);
                if (mode == 3 || mode == 5) s.decorate(variable, Decoration::Centroid);
                if (mode >= 6) {
                    s.capability(Capability::SampleRateShading);
                    s.decorate(variable, Decoration::Sample);
                    out.perSample = true;
                }
            }
            Id value = load(tVec4(), variable);
            if (isColour(e.reg)) s.colour(value);
            putInput(e.reg, e.mask, {value, F, 4});
        }
    }
    // Whether the game itself calls all that comes in this register a colour.
    bool isColour(uint32_t reg) const {
        bool any = false;
        for (auto& e : in_.inputs) {
            if (e.reg != reg) continue;
            static constexpr std::string_view name = "color";
            if (e.componentType != 3 || e.name.size() != name.size()) return false;
            for (size_t i = 0; i < name.size(); i++)
                if ((e.name[i] | 32) != name[i]) return false;
            any = true;
        }
        return any;
    }

    const SystemInput* systemOutput(uint32_t reg, uint32_t value) const {
        for (auto& e : systemOutputs_)
            if (e.reg == reg && e.value == value) return &e;
        return nullptr;
    }

    // Prepares what copies the output registers to where the next stage finds them.
    void declareOutputs() {
        bool hull = in_.stage == Stage::Hull;
        auto make = [&](Id type, auto&& decorate) {
            Id variable = s.variable(hull ? s.array(type, outputPoints_) : type, StorageClass::Output);
            decorate(variable);
            return variable;
        };
        auto store = [this, hull](Id variable, Id type, Id value) {
            if (hull) variable = chain(StorageClass::Output, type, variable, {load(s.tU32(), builtin(BuiltIn::InvocationId, s.tU32()))});
            s.run(O::OpStore, {variable, value});
        };
        auto registerValue = [this](uint32_t reg) { return load(tVec4(), chain(StorageClass::Private, tVec4(), outputVar_, {s.u32(reg)})); };
        uint32_t drawn = streams_ ? streams_->rasterized : 0;

        uint32_t clips = 0, culls = 0;
        for (auto& e : systemOutputs_) {
            clips += e.value == SV_CLIP_DISTANCE ? uint32_t(std::popcount(e.mask)) : 0;
            culls += e.value == SV_CULL_DISTANCE ? uint32_t(std::popcount(e.mask)) : 0;
        }
        std::vector<bool> plain(outputCount_, false), known(outputCount_, false);
        for (auto& e : in_.outputs) {
            if (e.reg >= outputCount_ || (in_.stage == Stage::Geometry && drawn != ~0u && e.stream != drawn)) continue;
            known[e.reg] = true;
            if (!systemOutput(e.reg, SV_POSITION)) plain[e.reg] = true;
        }
        for (uint32_t r = 0; r < outputCount_; r++) {
            if (!known[r]) continue;
            if (systemOutput(r, SV_POSITION)) {
                Id variable = make(tVec4(), [&](Id v) {
                    s.decorate(v, Decoration::BuiltIn, {uint32_t(BuiltIn::Position)});
                    // Two shaders that compute the same position must agree to the last bit.
                    if (!hull) s.decorate(v, Decoration::Invariant);
                });
                vertexOutputs_[r] = variable;
                emitters_.push_back([=, this](uint32_t stream) {
                    if (stream == drawn) store(variable, tVec4(), registerValue(r));
                });
            } else if (plain[r] && r < 32) {
                Id variable = make(tVec4(), [&](Id v) { s.decorate(v, Decoration::Location, {r}); });
                vertexOutputs_[r] = variable;
                emitters_.push_back([=, this](uint32_t stream) {
                    if (stream == drawn) store(variable, tVec4(), registerValue(r));
                });
            }
        }
        if (hull) return;

        auto distances = [&](uint32_t value, uint32_t count, BuiltIn which, Capability capability) {
            if (!count) return;
            s.capability(capability);
            Id type = s.array(s.tF32(), count);
            Id variable = builtin(which, type, StorageClass::Output);
            uint32_t next = 0;
            std::vector<SystemInput> parts;
            for (auto& e : systemOutputs_)
                if (e.value == value) parts.push_back(e);
            std::sort(parts.begin(), parts.end(), [](auto& a, auto& b) { return a.reg != b.reg ? a.reg < b.reg : a.mask < b.mask; });
            for (auto& e : parts) {
                Lanes lanes = lanesOf(e.mask);
                for (int i = 0; i < lanes.n; i++, next++) {
                    uint32_t lane = lanes.at[i], slot = next, reg = e.reg;
                    emitters_.push_back([=, this](uint32_t stream) {
                        if (stream != drawn) return;
                        Id v = s.op(O::OpCompositeExtract, s.tF32(), {registerValue(reg), lane});
                        s.run(O::OpStore, {chain(StorageClass::Output, s.tF32(), variable, {s.u32(slot)}), v});
                    });
                }
            }
        };
        distances(SV_CLIP_DISTANCE, clips, BuiltIn::ClipDistance, Capability::ClipDistance);
        distances(SV_CULL_DISTANCE, culls, BuiltIn::CullDistance, Capability::CullDistance);

        for (auto& e : systemOutputs_) {
            BuiltIn which;
            if (e.value == SV_LAYER) which = BuiltIn::Layer;
            else if (e.value == SV_VIEWPORT) which = BuiltIn::ViewportIndex;
            else if (e.value == SV_PRIMITIVE_ID && in_.stage == Stage::Geometry) which = BuiltIn::PrimitiveId;
            else continue;
            if (in_.stage == Stage::Geometry) {
                if (e.value == SV_VIEWPORT) s.capability(Capability::MultiViewport);
            } else {
                s.capability(e.value == SV_LAYER ? Capability::ShaderLayer : Capability::ShaderViewportIndex);
            }
            Id variable = builtin(which, s.tU32(), StorageClass::Output);
            uint32_t reg = e.reg, lane = lanesOf(e.mask).at[0];
            emitters_.push_back([=, this](uint32_t stream) {
                if (stream != drawn) return;
                Id v = s.op(O::OpCompositeExtract, s.tF32(), {registerValue(reg), lane});
                s.run(O::OpStore, {variable, cast({v, F, 1}, U).id});
            });
        }
        if (options_.pointSize) {
            Id variable = builtin(BuiltIn::PointSize, s.tF32(), StorageClass::Output);
            if (in_.stage == Stage::Geometry) s.capability(Capability::GeometryPointSize);
            if (in_.stage == Stage::Domain) s.capability(Capability::TessellationPointSize);
            emitters_.push_back([=, this](uint32_t) { s.run(O::OpStore, {variable, s.f32(1)}); });
        }
        if (streams_ && !streams_->entries.empty()) declareStreams(registerValue);
    }

    template <class RegisterValue>
    void declareStreams(RegisterValue registerValue) {
        s.capability(Capability::TransformFeedback);
        s.mode(spv::ExecutionMode::Xfb);
        uint32_t location = outputCount_;
        bool several = false;
        for (auto& e : streams_->entries) several |= e.stream != 0;
        if (several) s.capability(Capability::GeometryStreams);
        for (auto& e : streams_->entries) {
            const SignatureElement* found = nullptr;
            for (auto& o : in_.outputs) {
                bool same = o.name.size() == e.name.size() && o.index == e.index && o.stream == e.stream;
                for (size_t i = 0; same && i < e.name.size(); i++) same = (o.name[i] | 32) == (e.name[i] | 32);
                if (same) found = &o;
            }
            if (!found) continue;
            Id type = s.tF32(e.count);
            Id variable = s.variable(type, StorageClass::Output);
            s.decorate(variable, Decoration::Location, {location++});
            s.decorate(variable, Decoration::XfbBuffer, {e.slot});
            s.decorate(variable, Decoration::XfbStride, {streams_->strides[e.slot]});
            s.decorate(variable, Decoration::Offset, {e.offset});
            if (several) s.decorate(variable, Decoration::Stream, {e.stream});
            Lanes from;
            from.n = e.count;
            // The first component is counted from where the value starts in its register.
            for (int i = 0; i < e.count; i++) from.at[i] = uint8_t(std::min(3, std::countr_zero(uint32_t(found->mask)) + e.start + i));
            uint32_t reg = found->reg, of = e.stream;
            emitters_.push_back([=, this](uint32_t stream) {
                if (stream == of) s.run(O::OpStore, {variable, pick({registerValue(reg), F, 4}, from).id});
            });
        }
    }

    void pixelOutputs(Translated& out) {
        uint32_t colors = 0;
        for (auto& e : in_.outputs) colors += e.reg < 8;
        out.dualSourceReady = colors == 2;
        for (auto& e : in_.outputs) {
            if (e.reg >= 8 || e.reg >= outputCount_ || plainOutputs_.count(e.reg)) continue;
            Kind kind = e.componentType == 1 ? U : e.componentType == 2 ? I : F;
            Id variable = s.variable(tOf(kind, 4), StorageClass::Output);
            bool second = options_.dualSource && e.reg == 1;
            s.decorate(variable, Decoration::Location, {second ? 0 : e.reg});
            if (options_.dualSource) s.decorate(variable, Decoration::Index, {second});
            plainOutputs_[e.reg] = variable;
            if (!second) out.outputMask |= 1u << e.reg;
            uint32_t reg = e.reg;
            emitters_.push_back([=, this](uint32_t) {
                Id v = load(tVec4(), chain(StorageClass::Private, tVec4(), outputVar_, {s.u32(reg)}));
                s.run(O::OpStore, {variable, cast({v, F, 4}, kind).id});
            });
        }
        if (depthVar_) {
            Id variable = builtin(BuiltIn::FragDepth, s.tF32(), StorageClass::Output);
            s.mode(spv::ExecutionMode::DepthReplacing);
            if (uses(REG_DEPTH_GE)) s.mode(spv::ExecutionMode::DepthGreater);
            if (uses(REG_DEPTH_LE)) s.mode(spv::ExecutionMode::DepthLess);
            emitters_.push_back([=, this](uint32_t) { s.run(O::OpStore, {variable, load(s.tF32(), depthVar_)}); });
        }
        if (coverageVar_) {
            Id variable = builtin(BuiltIn::SampleMask, s.array(s.tU32(), 1), StorageClass::Output);
            emitters_.push_back([=, this](uint32_t) {
                Id v = cast({load(s.tF32(), coverageVar_), F, 1}, U).id;
                s.run(O::OpStore, {chain(StorageClass::Output, s.tU32(), variable, {s.u32(0)}), v});
            });
        }
        if (stencilVar_) {
            s.capability(Capability::StencilExportEXT);
            s.extension("SPV_EXT_shader_stencil_export");
            s.mode(spv::ExecutionMode::StencilRefReplacingEXT);
            Id variable = builtin(BuiltIn::FragStencilRefEXT, s.tI32(), StorageClass::Output);
            emitters_.push_back([=, this](uint32_t) { s.run(O::OpStore, {variable, cast({load(s.tF32(), stencilVar_), F, 1}, I).id}); });
        }
    }

    void sendOutputs(uint32_t stream) {
        for (auto& emit : emitters_) emit(stream);
    }

    // ================ Functions ================

    // What a subroutine is called by, whether it has been met or not.
    Id subroutine(uint32_t number) {
        Id& id = subroutines_[number];
        if (!id) id = s.id();
        return id;
    }
    Id beginFunction(Id function = 0) {
        Id type = s.type(O::OpTypeFunction, {s.tVoid()});
        if (!function) function = s.id();
        s.run(O::OpFunction, {s.tVoid(), function, 0, type});
        s.label(s.id());
        return function;
    }
    void endFunction() {
        s.run(O::OpReturn);
        s.run(O::OpFunctionEnd);
    }
    void call(Id function) { s.op(O::OpFunctionCall, s.tVoid(), {function}); }

    void functions(Translated& out) {
        if (in_.stage == Stage::Hull) return hull(out);
        if (in_.stage == Stage::Pixel) {
            s.mode(spv::ExecutionMode::OriginUpperLeft);
            if (earlyDepth_) s.mode(spv::ExecutionMode::EarlyFragmentTests);
            pixelOutputs(out);
        } else if (in_.stage != Stage::Compute) {
            declareOutputs();
            out.streamOutput = streams_ && !streams_->entries.empty();
        }
        if (in_.stage == Stage::Geometry) {
            s.capability(Capability::Geometry);
            s.mode(spv::ExecutionMode::OutputVertices, {std::max(1u, geometryVertices_)});
            s.mode(spv::ExecutionMode::Invocations, {std::max(1u, geometryInstances_)});
        }
        if (in_.stage == Stage::Domain) s.capability(Capability::Tessellation);

        Id body = beginFunction();
        if (const std::vector<Look> looks = baseLooks(out); !looks.empty()) {
            out.simplified = true;
            simpleBody(looks);
            if (!error_.empty()) return;
        } else {
            for (auto& i : in_.code) {
                instruction(i);
                if (!error_.empty()) return;
            }
        }
        endFunction();

        main_ = beginFunction();
        if (in_.stage == Stage::Vertex) vertexPrologue();
        if (in_.stage == Stage::Pixel) pixelPrologue(out);
        if (in_.stage == Stage::Domain) {
            for (uint32_t r = 0; r < patchCount_ && r < 32; r++) {
                Id variable = s.variable(tVec4(), StorageClass::Input);
                s.decorate(variable, Decoration::Location, {patchLocation(r)});
                s.decorate(variable, Decoration::Patch);
                s.run(O::OpStore, {chain(StorageClass::Private, tVec4(), patchVar_, {s.u32(r)}), load(tVec4(), variable)});
            }
        }
        call(body);
        if (in_.stage != Stage::Geometry && in_.stage != Stage::Compute) sendOutputs(streams_ ? streams_->rasterized == ~0u ? 0 : streams_->rasterized : 0);
        endFunction();
    }

    // ================ Simple materials ================

    // The look at a texture that stands for a material, and what has to be worked out for the place it is at.
    struct Look {
        const Instruction* at = nullptr;
        std::vector<const Instruction*> first;
    };

    // What works out [lanes] of a register before the instruction [end], in the order the game has it, from what
    // comes from the vertices and the game's numbers alone. False when that takes more: another look, a way that
    // is not always gone, or a place on the screen.
    bool workedOut(size_t end, uint32_t reg, uint8_t lanes, std::vector<const Instruction*>& first) const {
        std::map<uint32_t, uint8_t> wanted{{reg, lanes}};
        std::vector<int> depth(end);
        int deep = 0;
        for (size_t n = 0; n < end; n++) {
            const Op op = in_.code[n].op;
            if (op == OP_ENDIF || op == OP_ENDLOOP || op == OP_ENDSWITCH) deep--;
            depth[n] = deep;
            if (op == OP_IF || op == OP_LOOP || op == OP_SWITCH) deep++;
        }
        for (size_t n = end; n-- && !wanted.empty();) {
            const Instruction& i = in_.code[n];
            const auto& a = i.operands;
            if (a.empty() || a[0].type != REG_TEMP) continue;
            auto at = wanted.find(a[0].index[0].base);
            if (at == wanted.end() || !(a[0].mask & at->second)) continue;
            // How many lanes of each source count: as many as of the result, but for a product of rows.
            const int row = i.op == OP_DP2 ? 2 : i.op == OP_DP3 ? 3 : i.op == OP_DP4 ? 4 : 0;
            switch (i.op) {
            case OP_MOV: case OP_MOVC: case OP_ADD: case OP_MUL: case OP_MAD: case OP_DIV: case OP_FRC: case OP_ROUND_NI:
            case OP_ROUND_NE: case OP_ROUND_PI: case OP_ROUND_Z: case OP_MAX: case OP_MIN: case OP_SQRT: case OP_RSQ:
            case OP_DP2: case OP_DP3: case OP_DP4: break;
            default: return false;
            }
            if (depth[n]) return false;
            const uint8_t made = a[0].mask & at->second;
            if (!(at->second &= ~a[0].mask)) wanted.erase(at);
            for (size_t k = 1; k < a.size(); k++) {
                const Operand& o = a[k];
                if (o.type == REG_IMM32) continue;
                for (auto& index : o.index)
                    if (index.relative) return false;
                if (o.type == REG_CONSTANT_BUFFER) continue;
                if (o.type == REG_INPUT) {
                    if (onScreen(o.index[0].base)) return false;
                    continue;
                }
                if (o.type != REG_TEMP) return false;
                for (int lane = 0; lane < 4; lane++)
                    if (row ? lane < row : made >> lane & 1) wanted[o.index[0].base] |= uint8_t(1 << (o.components == 4 ? o.swizzle[lane] : 0));
            }
            first.insert(first.begin(), &i);
        }
        return wanted.empty();
    }
    bool onScreen(uint32_t reg) const {
        for (auto& e : pixelInputs_)
            if (e.reg == reg && e.value == SV_POSITION) return true;
        return false;
    }

    // Where the shader of a material is long, the look it takes at what is most likely the surface's own
    // colour: at a flat texture, for three channels or more, at a place that comes from the vertices. One that
    // is looked at once or twice, not the many times of a shadow, and at a place that takes little to work out.
    std::vector<Look> baseLooks(Translated& out) {
        constexpr size_t LONG = 250;  // instructions, with what is declared
        if (!options_.simple || in_.stage != Stage::Pixel || in_.code.size() < LONG) return {};
        constexpr size_t MOST = 4;  // textures to choose among
        const auto keep = [&](const char* why) {
            out.kept = why;
            return std::vector<Look>();
        };
        // One picture of colours and nothing besides: else others count on what else it makes.
        if (!outputVar_ || in_.outputs.size() != 1 || in_.outputs[0].reg != 0 || in_.outputs[0].componentType != 3) return keep("-out");
        if (!uavs_.empty()) return keep("-uav");
        // A material is told where its surface is and which way it faces. What fills the screen is told less.
        size_t told = 0;
        for (auto& e : pixelInputs_) told += !e.value;
        if (told < 3) return keep("-few");
        std::map<uint32_t, int> looks;
        for (auto& i : in_.code)
            if ((i.op == OP_SAMPLE || i.op == OP_SAMPLE_B || i.op == OP_SAMPLE_L || i.op == OP_SAMPLE_D) && i.operands.size() > 2)
                looks[i.operands[2].index[0].base]++;
        std::vector<Look> found;
        std::set<uint32_t> taken;
        for (size_t n = 0; n < in_.code.size(); n++) {
            const Instruction& i = in_.code[n];
            const auto& a = i.operands;
            if ((i.op != OP_SAMPLE && i.op != OP_SAMPLE_B) || a.size() < 4) continue;
            if (lanesOf(a[0].mask).n < 3 || a[2].type != REG_RESOURCE || looks[a[2].index[0].base] > 2) continue;
            auto t = textures_.find(a[2].index[0].base);
            if (t == textures_.end() || t->second.raw || t->second.dim != DIM_2D || t->second.kind != F) continue;
            if (!samplers_.count(a[3].index[0].base) || a[1].index[0].relative) continue;
            Look one;
            one.at = &i;
            if (a[1].type == REG_INPUT) {
                if (onScreen(a[1].index[0].base)) continue;
            } else if (a[1].type != REG_TEMP ||
                       !workedOut(n, a[1].index[0].base, uint8_t(1 << a[1].swizzle[0] | 1 << a[1].swizzle[1]), one.first)) {
                continue;
            }
            // A place that was divided for is most likely one on the screen, worked out by the vertices.
            if (std::any_of(one.first.begin(), one.first.end(), [](auto* i) { return i->op == OP_DIV; })) continue;
            if (taken.insert(a[2].index[0].base).second) found.push_back(std::move(one));
        }
        if (found.empty()) return keep("-look");
        std::stable_sort(found.begin(), found.end(), [](auto& a, auto& b) { return a.first.size() < b.first.size(); });
        if (found.size() > MOST) found.resize(MOST);
        return found;
    }

    // The game's own number that the look is multiplied by, as its colour: where it first is.
    const Instruction* tinted(const Instruction& look, size_t& number) const {
        const uint32_t made = look.operands[0].index[0].base;
        if (look.operands[0].type != REG_TEMP) return nullptr;
        for (size_t n = size_t(&look - in_.code.data()) + 1; n < in_.code.size(); n++) {
            const Instruction& i = in_.code[n];
            const auto& a = i.operands;
            if (i.op == OP_MUL && a.size() == 3 && lanesOf(a[0].mask).n >= 3)
                for (size_t k = 1; k < 3; k++) {
                    const Operand& other = a[3 - k];
                    if (a[k].type == REG_TEMP && a[k].index[0].base == made && other.type == REG_CONSTANT_BUFFER && !other.index[0].relative && !other.index[1].relative) {
                        number = 3 - k;
                        return &i;
                    }
                }
            // Written over before that: what comes later is not the look any more.
            if (!a.empty() && a[0].type == REG_TEMP && a[0].index[0].base == made && (a[0].mask & 7)) return nullptr;
        }
        return nullptr;
    }

    // Which of the textures is the surface's own is told by their sizes, as the game has them bound: where it
    // has none for something it gives one of a single point, and the colour of a surface is mostly the largest.
    void simpleBody(const std::vector<Look>& looks) {
        Id colour = 0, most = 0, tint = 0;
        for (const Look& look : looks) {
            for (const Instruction* i : look.first) instruction(*i);
            const auto& a = look.at->operands;
            Texture* t = texture(a[2]);
            if (!t) return;
            Id image = sampled(*t, a[3]);
            Id seen = s.op(O::OpImageSampleImplicitLod, tVec4(), {image, read(a[1], first(2), F).id});
            // With the number that goes with this texture, a plain one gives the colour it stands for.
            Id by = s.composite(tVec4(), {s.f32(1), s.f32(1), s.f32(1), s.f32(1)});
            size_t number = 0;
            if (const Instruction* mul = tinted(*look.at, number)) {
                Value v = read(mul->operands[number], lanesOf(mul->operands[0].mask), F);
                Id parts[3], any = 0;
                for (uint32_t k = 0; k < 3; k++) {
                    parts[k] = s.math(GLSLstd450NClamp, s.tF32(), {part(v, int(k)), s.f32(0), s.f32(1)});
                    Id seenIt = s.op(O::OpFOrdGreaterThan, s.tBool(), {parts[k], s.f32(0.05f)});
                    any = any ? s.op(O::OpLogicalOr, s.tBool(), {any, seenIt}) : seenIt;
                }
                // One that is nothing is a glow that is switched off, not a colour.
                Id own = s.composite(tVec4(), {parts[0], parts[1], parts[2], s.f32(1)});
                by = s.op(O::OpSelect, tVec4(), {s.composite(s.tBool(4), {any, any, any, any}), own, by});
            }
            if (looks.size() == 1) {
                colour = seen, tint = by;
                break;
            }
            s.capability(Capability::ImageQuery);
            Id size = s.op(O::OpImageQuerySizeLod, s.tI32(2), {load(t->imageType, t->variable), s.i32(0)});
            Id area = s.op(O::OpIMul, s.tI32(), {s.op(O::OpCompositeExtract, s.tI32(), {size, 0}), s.op(O::OpCompositeExtract, s.tI32(), {size, 1})});
            if (!colour) {
                colour = seen, tint = by, most = area;
                continue;
            }
            Id larger = s.op(O::OpSGreaterThan, s.tBool(), {area, most});
            Id each = s.composite(s.tBool(4), {larger, larger, larger, larger});
            colour = s.op(O::OpSelect, tVec4(), {each, seen, colour});
            tint = s.op(O::OpSelect, tVec4(), {each, by, tint});
            most = s.op(O::OpSelect, s.tI32(), {larger, area, most});
        }
        colour = s.op(O::OpFMul, tVec4(), {colour, tint});
        // Leaves, fences and hair are cut out of flat pieces, by how opaque the texture says they are.
        if (std::any_of(in_.code.begin(), in_.code.end(), [](auto& i) { return i.op == OP_DISCARD; })) {
            s.capability(Capability::DemoteToHelperInvocation);
            Id opacity = s.op(O::OpCompositeExtract, s.tF32(), {colour, 3});
            Id clear = s.op(O::OpFOrdLessThan, s.tBool(), {opacity, s.f32(0.5f)});
            Id yes = s.id(), no = s.id();
            s.run(O::OpSelectionMerge, {no, 0});
            s.run(O::OpBranchConditional, {clear, yes, no});
            s.label(yes);
            s.run(O::OpDemoteToHelperInvocation);
            s.run(O::OpBranch, {no});
            s.label(no);
        }
        // Without the game's light the bare colour is brighter than the game means it to be.
        Id dim = s.composite(tVec4(), {s.f32(0.7f), s.f32(0.7f), s.f32(0.7f), s.f32(1)});
        s.run(O::OpStore, {chain(StorageClass::Private, tVec4(), outputVar_, {s.u32(0)}), s.op(O::OpFMul, tVec4(), {colour, dim})});
    }

    void hull(Translated& out) {
        s.capability(Capability::Tessellation);
        s.mode(spv::ExecutionMode::OutputVertices, {std::max(1u, outputPoints_)});
        out.patchSize = inputPoints_;
        if (!hasControlPhase_) {
            // Without a phase for them the control points go through as they are.
            outputCount_ = std::max(outputCount_, inputCount_);
            if (!outputVar_ && outputCount_)
                outputVar_ = s.variable(s.array(tVec4(), outputCount_), StorageClass::Private);
            systemOutputs_ = systemInputs_;
        }
        declareOutputs();

        std::vector<std::pair<Id, uint32_t>> forks;
        Id control = 0;
        bool open = false;
        uint32_t instances = 1;
        auto close = [&] {
            if (!open) return;
            endFunction();
            if (phase_ == Phase::Fork) forks.back().second = instances;
            open = false;
        };
        for (auto& i : in_.code) {
            if (i.op == OP_HS_CONTROL_POINT_PHASE || i.op == OP_HS_FORK_PHASE || i.op == OP_HS_JOIN_PHASE) {
                close();
                Id function = beginFunction();
                open = true;
                instances = 1;
                phase_ = i.op == OP_HS_CONTROL_POINT_PHASE ? Phase::Control : Phase::Fork;
                if (phase_ == Phase::Control) control = function;
                else forks.push_back({function, 1});
                continue;
            }
            if (i.op == OP_DCL_HS_FORK_INSTANCES || i.op == OP_DCL_HS_JOIN_INSTANCES) instances = std::max(1u, i.extra);
            if (open) instruction(i);
            if (!error_.empty()) return;
        }
        close();
        phase_ = Phase::Main;

        std::vector<Id> patchOut;
        for (uint32_t r = 0; r < patchCount_ && r < 32; r++) {
            Id variable = s.variable(tVec4(), StorageClass::Output);
            s.decorate(variable, Decoration::Location, {patchLocation(r)});
            s.decorate(variable, Decoration::Patch);
            patchOut.push_back(variable);
        }
        Id outer = builtin(BuiltIn::TessLevelOuter, s.array(s.tF32(), 4), StorageClass::Output);
        Id inner = builtin(BuiltIn::TessLevelInner, s.array(s.tF32(), 2), StorageClass::Output);
        s.decorate(outer, Decoration::Patch);
        s.decorate(inner, Decoration::Patch);

        main_ = beginFunction();
        if (control) {
            call(control);
        } else {
            Id self = load(s.tU32(), builtin(BuiltIn::InvocationId, s.tU32()));
            for (uint32_t r = 0; r < inputCount_; r++) {
                if (!usedInputs_[r]) continue;
                OperandIndex reg{r, nullptr};
                s.run(O::OpStore, {chain(StorageClass::Private, tVec4(), outputVar_, {s.u32(r)}), vertexInput(self, reg).id});
            }
        }
        sendOutputs(0);
        // The rest runs once a patch, after every control point is there.
        s.run(O::OpControlBarrier, {s.u32(uint32_t(spv::Scope::Workgroup)), s.u32(uint32_t(spv::Scope::Invocation)), s.u32(0)});
        Id self = load(s.tU32(), builtin(BuiltIn::InvocationId, s.tU32()));
        Id only = s.op(O::OpIEqual, s.tBool(), {self, s.u32(0)});
        Id work = s.id(), done = s.id();
        s.run(O::OpSelectionMerge, {done, 0});
        s.run(O::OpBranchConditional, {only, work, done});
        s.label(work);
        for (auto& [function, count] : forks) {
            for (uint32_t i = 0; i < count; i++) {
                s.run(O::OpStore, {instanceVar_, s.u32(i)});
                call(function);
            }
        }
        for (uint32_t r = 0; r < patchOut.size(); r++)
            s.run(O::OpStore, {patchOut[r], load(tVec4(), chain(StorageClass::Private, tVec4(), patchVar_, {s.u32(r)}))});
        for (auto& e : patchOutputs_) {
            struct { uint32_t value; bool inside; uint32_t at; } static const levels[] = {
                {SV_QUAD_U0, false, 0}, {SV_QUAD_V0, false, 1}, {SV_QUAD_U1, false, 2}, {SV_QUAD_V1, false, 3},
                {SV_QUAD_INSIDE_U, true, 0}, {SV_QUAD_INSIDE_V, true, 1}, {SV_TRI_U0, false, 0}, {SV_TRI_V0, false, 1},
                {SV_TRI_W0, false, 2}, {SV_TRI_INSIDE, true, 0}, {SV_LINE_DETAIL, false, 1}, {SV_LINE_DENSITY, false, 0},
            };
            for (auto& l : levels) {
                if (l.value != e.value) continue;
                Id from = chain(StorageClass::Private, s.tF32(), patchVar_, {s.u32(e.reg), s.u32(lanesOf(e.mask).at[0])});
                Id level = s.math(GLSLstd450NMin, s.tF32(), {load(s.tF32(), from), s.f32(maxTess_)});
                s.run(O::OpStore, {chain(StorageClass::Output, s.tF32(), l.inside ? inner : outer, {s.u32(l.at)}), level});
            }
        }
        s.run(O::OpBranch, {done});
        s.label(done);
        endFunction();
    }

    // ================ Instructions ================

    Value binary(O op, Value a, Value b, Kind result) { return {s.op(op, tOf(result, a.n), {a.id, b.id}), result, a.n}; }

    void exact(const Instruction& i, Id id) {
        if (i.control >> 19 & 15) s.decorate(id, Decoration::NoContraction);
    }

    Id shiftBy(const Operand& o, const Lanes& lanes) {
        Value v = read(o, lanes, U);
        // Only the low five bits of a distance count.
        return s.op(O::OpBitwiseAnd, s.tU32(v.n), {v.id, s.splat(s.tU32(), s.u32(31), v.n)});
    }

    void leave() { s.label(s.id()); }

    // The branch of a conditional break, continue, return or discard.
    template <class Then>
    void when(const Instruction& i, Then then) {
        Id value = one(i.operands[0], U);
        Id hit = s.op(i.testNonZero() ? O::OpINotEqual : O::OpIEqual, s.tBool(), {value, s.u32(0)});
        Id yes = s.id(), no = s.id();
        s.run(O::OpSelectionMerge, {no, 0});
        s.run(O::OpBranchConditional, {hit, yes, no});
        s.label(yes);
        then(no);
        s.label(no);
    }

    Id breakTarget() {
        for (size_t i = blocks_.size(); i--;)
            if (blocks_[i].kind != Block::If) return blocks_[i].merge;
        fail("break outside a loop");
        return 0;
    }
    Id continueTarget() {
        for (size_t i = blocks_.size(); i--;)
            if (blocks_[i].kind == Block::Loop) return blocks_[i].other;
        fail("continue outside a loop");
        return 0;
    }

    void startCase(std::optional<uint32_t> value) {
        if (blocks_.empty() || blocks_.back().kind != Block::Switch) return fail("case outside a switch");
        auto& b = blocks_.back();
        Id target;
        if (b.lastLabel == s.body.size() && !b.cases.empty()) target = b.cases.back().second;
        else if (b.lastLabel == s.body.size() && b.fallback) target = b.fallback;
        else {
            target = s.id();
            // Nothing comes between a switch and its first case.
            if (!b.fresh) s.run(O::OpBranch, {target});
            b.fresh = false;
            s.label(target);
        }
        if (value) b.cases.push_back({*value, target});
        else b.fallback = target;
        b.lastLabel = s.body.size();
    }

    void instruction(const Instruction& i) {
        const auto& a = i.operands;
        Lanes to = !a.empty() ? lanesOf(a[0].mask) : Lanes{};
        auto f1 = [&](auto make) {
            Value v = read(a[1], to, F);
            v.id = make(v);
            exact(i, v.id);
            write(a[0], v, i.saturate());
        };
        auto ext = [&](GLSLstd450 number) { f1([&](Value v) { return s.math(number, tOf(F, v.n), {v.id}); }); };
        auto f2 = [&](O op) {
            Value v = binary(op, read(a[1], to, F), read(a[2], to, F), F);
            exact(i, v.id);
            write(a[0], v, i.saturate());
        };
        auto ext2 = [&](GLSLstd450 number, Kind k) {
            Value x = read(a[1], to, k), y = read(a[2], to, k);
            write(a[0], {s.math(number, tOf(k, x.n), {x.id, y.id}), k, x.n}, i.saturate());
        };
        auto i2 = [&](O op, Kind k = U) { write(a[0], binary(op, read(a[1], to, k), read(a[2], to, k), k)); };
        auto compare = [&](O op, Kind k) { write(a[0], binary(op, read(a[1], to, k), read(a[2], to, k), B)); };
        auto perLane = [&](Kind k, auto make) {
            std::vector<Id> parts;
            for (int n = 0; n < to.n; n++) parts.push_back(make(to.at[n]));
            write(a[0], join(k, parts), i.saturate());
        };

        switch (i.op) {
        // ---- Moving ----
        case OP_MOV: write(a[0], read(a[1], to, F), i.saturate()); break;
        case OP_MOVC: {
            Value test = read(a[1], to, B), x = read(a[2], to, F), y = read(a[3], to, F);
            write(a[0], {s.op(O::OpSelect, tOf(F, x.n), {test.id, x.id, y.id}), F, x.n}, i.saturate());
            break;
        }
        case OP_SWAPC: {
            Lanes to2 = lanesOf(a[1].mask);
            Value t1 = read(a[2], to, B), x1 = read(a[3], to, F), y1 = read(a[4], to, F);
            Value t2 = read(a[2], to2, B), x2 = read(a[3], to2, F), y2 = read(a[4], to2, F);
            write(a[0], {s.op(O::OpSelect, tOf(F, x1.n), {t1.id, y1.id, x1.id}), F, x1.n}, i.saturate());
            write(a[1], {s.op(O::OpSelect, tOf(F, x2.n), {t2.id, x2.id, y2.id}), F, x2.n}, i.saturate());
            break;
        }

        // ---- Fractional numbers ----
        case OP_ADD: f2(O::OpFAdd); break;
        case OP_MUL: f2(O::OpFMul); break;
        case OP_DIV: f2(O::OpFDiv); break;
        case OP_MAD: {
            Value x = read(a[1], to, F), y = read(a[2], to, F), z = read(a[3], to, F);
            Value product = binary(O::OpFMul, x, y, F);
            exact(i, product.id);
            Value sum = binary(O::OpFAdd, product, z, F);
            exact(i, sum.id);
            write(a[0], sum, i.saturate());
            break;
        }
        case OP_MIN: ext2(GLSLstd450NMin, F); break;
        case OP_MAX: ext2(GLSLstd450NMax, F); break;
        case OP_DP2: case OP_DP3: case OP_DP4: {
            Lanes all = first(i.op == OP_DP2 ? 2 : i.op == OP_DP3 ? 3 : 4);
            Id v = s.op(O::OpDot, s.tF32(), {read(a[1], all, F).id, read(a[2], all, F).id});
            exact(i, v);
            write(a[0], {v, F, 1}, i.saturate());
            break;
        }
        case OP_EXP: ext(GLSLstd450Exp2); break;
        case OP_LOG: ext(GLSLstd450Log2); break;
        case OP_SQRT: ext(GLSLstd450Sqrt); break;
        case OP_RSQ: ext(GLSLstd450InverseSqrt); break;
        case OP_FRC: ext(GLSLstd450Fract); break;
        case OP_ROUND_NE: ext(GLSLstd450RoundEven); break;
        case OP_ROUND_NI: ext(GLSLstd450Floor); break;
        case OP_ROUND_PI: ext(GLSLstd450Ceil); break;
        case OP_ROUND_Z: ext(GLSLstd450Trunc); break;
        case OP_RCP: f1([&](Value v) { return s.op(O::OpFDiv, tOf(F, v.n), {s.splat(s.tF32(), s.f32(1), v.n), v.id}); }); break;
        case OP_SINCOS:
            for (int k = 0; k < 2; k++) {
                if (a[k].type == REG_NULL) continue;
                Value v = read(a[2], lanesOf(a[k].mask), F);
                // Both are read before either is written: the source may be one of the targets.
                v.id = s.math(k ? GLSLstd450Cos : GLSLstd450Sin, tOf(F, v.n), {v.id});
                if (k == 0 && a[1].type != REG_NULL) {
                    Value c = read(a[2], lanesOf(a[1].mask), F);
                    c.id = s.math(GLSLstd450Cos, tOf(F, c.n), {c.id});
                    write(a[0], v, i.saturate());
                    write(a[1], c, i.saturate());
                    break;
                }
                write(a[k], v, i.saturate());
            }
            break;
        case OP_DERIV_RTX: f1([&](Value v) { return s.op(O::OpDPdx, tOf(F, v.n), {v.id}); }); break;
        case OP_DERIV_RTY: f1([&](Value v) { return s.op(O::OpDPdy, tOf(F, v.n), {v.id}); }); break;
        case OP_DERIV_RTX_COARSE: case OP_DERIV_RTX_FINE: case OP_DERIV_RTY_COARSE: case OP_DERIV_RTY_FINE: {
            s.capability(Capability::DerivativeControl);
            O op = i.op == OP_DERIV_RTX_COARSE ? O::OpDPdxCoarse : i.op == OP_DERIV_RTX_FINE ? O::OpDPdxFine
                 : i.op == OP_DERIV_RTY_COARSE ? O::OpDPdyCoarse : O::OpDPdyFine;
            f1([&](Value v) { return s.op(op, tOf(F, v.n), {v.id}); });
            break;
        }
        case OP_EQ: compare(O::OpFOrdEqual, F); break;
        case OP_NE: compare(O::OpFUnordNotEqual, F); break;
        case OP_LT: compare(O::OpFOrdLessThan, F); break;
        case OP_GE: compare(O::OpFOrdGreaterThanEqual, F); break;

        // ---- Whole numbers ----
        case OP_IADD: i2(O::OpIAdd); break;
        case OP_AND: i2(O::OpBitwiseAnd); break;
        case OP_OR: i2(O::OpBitwiseOr); break;
        case OP_XOR: i2(O::OpBitwiseXor); break;
        case OP_NOT: { Value v = read(a[1], to, U); write(a[0], {s.op(O::OpNot, tOf(U, v.n), {v.id}), U, v.n}); break; }
        case OP_INEG: { Value v = read(a[1], to, I); write(a[0], {s.op(O::OpSNegate, tOf(I, v.n), {v.id}), I, v.n}); break; }
        case OP_IMAX: ext2(GLSLstd450SMax, I); break;
        case OP_IMIN: ext2(GLSLstd450SMin, I); break;
        case OP_UMAX: ext2(GLSLstd450UMax, U); break;
        case OP_UMIN: ext2(GLSLstd450UMin, U); break;
        case OP_IEQ: compare(O::OpIEqual, U); break;
        case OP_INE: compare(O::OpINotEqual, U); break;
        case OP_ILT: compare(O::OpSLessThan, I); break;
        case OP_IGE: compare(O::OpSGreaterThanEqual, I); break;
        case OP_ULT: compare(O::OpULessThan, U); break;
        case OP_UGE: compare(O::OpUGreaterThanEqual, U); break;
        case OP_ISHL: { Value v = read(a[1], to, U); write(a[0], {s.op(O::OpShiftLeftLogical, tOf(U, v.n), {v.id, shiftBy(a[2], to)}), U, v.n}); break; }
        case OP_USHR: { Value v = read(a[1], to, U); write(a[0], {s.op(O::OpShiftRightLogical, tOf(U, v.n), {v.id, shiftBy(a[2], to)}), U, v.n}); break; }
        case OP_ISHR: { Value v = read(a[1], to, I); write(a[0], {s.op(O::OpShiftRightArithmetic, tOf(I, v.n), {v.id, shiftBy(a[2], to)}), I, v.n}); break; }
        case OP_IMAD: case OP_UMAD: {
            Value product = binary(O::OpIMul, read(a[1], to, U), read(a[2], to, U), U);
            write(a[0], binary(O::OpIAdd, product, read(a[3], to, U), U));
            break;
        }
        case OP_IMUL: case OP_UMUL: {
            Kind k = i.op == OP_IMUL ? I : U;
            Lanes low = lanesOf(a[1].mask);
            Value lo, hi;
            if (a[1].type != REG_NULL) lo = binary(O::OpIMul, read(a[2], low, k), read(a[3], low, k), k);
            if (a[0].type != REG_NULL) {
                Value x = read(a[2], to, k), y = read(a[3], to, k);
                Id both = s.type(O::OpTypeStruct, {tOf(k, x.n), tOf(k, x.n)});
                Id r = s.op(k == I ? O::OpSMulExtended : O::OpUMulExtended, both, {x.id, y.id});
                hi = {s.op(O::OpCompositeExtract, tOf(k, x.n), {r, 1}), k, x.n};
                write(a[0], hi);
            }
            if (a[1].type != REG_NULL) write(a[1], lo);
            break;
        }
        case OP_UDIV: {
            Lanes second = lanesOf(a[1].mask);
            auto divide = [&](O op, const Lanes& l) {
                Value x = read(a[2], l, U), y = read(a[3], l, U);
                // Dividing by zero gives all ones.
                Value zero = {s.op(O::OpIEqual, s.tBool(y.n), {y.id, s.splat(s.tU32(), s.u32(0), y.n)}), B, y.n};
                Id safe = s.op(O::OpSelect, tOf(U, y.n), {zero.id, s.splat(s.tU32(), s.u32(1), y.n), y.id});
                Id r = s.op(op, tOf(U, x.n), {x.id, safe});
                return Value{s.op(O::OpSelect, tOf(U, x.n), {zero.id, s.splat(s.tU32(), s.u32(~0u), x.n), r}), U, x.n};
            };
            Value q, r;
            if (a[0].type != REG_NULL) q = divide(O::OpUDiv, to);
            if (a[1].type != REG_NULL) r = divide(O::OpUMod, second);
            if (a[0].type != REG_NULL) write(a[0], q);
            if (a[1].type != REG_NULL) write(a[1], r);
            break;
        }
        case OP_UADDC: case OP_USUBB: {
            Lanes& l = to;
            Value x = read(a[2], l, U), y = read(a[3], l, U);
            Id both = s.type(O::OpTypeStruct, {tOf(U, x.n), tOf(U, x.n)});
            Id r = s.op(i.op == OP_UADDC ? O::OpIAddCarry : O::OpISubBorrow, both, {x.id, y.id});
            write(a[0], {s.op(O::OpCompositeExtract, tOf(U, x.n), {r, 0}), U, x.n});
            write(a[1], {s.op(O::OpCompositeExtract, tOf(U, x.n), {r, 1}), U, x.n});
            break;
        }
        case OP_COUNTBITS: { Value v = read(a[1], to, U); write(a[0], {s.op(O::OpBitCount, tOf(U, v.n), {v.id}), U, v.n}); break; }
        case OP_BFREV: { Value v = read(a[1], to, U); write(a[0], {s.op(O::OpBitReverse, tOf(U, v.n), {v.id}), U, v.n}); break; }
        case OP_FIRSTBIT_LO: { Value v = read(a[1], to, U); write(a[0], {s.math(GLSLstd450FindILsb, tOf(U, v.n), {v.id}), U, v.n}); break; }
        case OP_FIRSTBIT_HI: case OP_FIRSTBIT_SHI: {
            Kind k = i.op == OP_FIRSTBIT_HI ? U : I;
            Value v = read(a[1], to, k);
            Id found = cast({s.math(k == U ? GLSLstd450FindUMsb : GLSLstd450FindSMsb, tOf(k, v.n), {v.id}), k, v.n}, U).id;
            // Direct3D counts from the top.
            Id none = s.op(O::OpIEqual, s.tBool(v.n), {found, s.splat(s.tU32(), s.u32(~0u), v.n)});
            Id from = s.op(O::OpISub, tOf(U, v.n), {s.splat(s.tU32(), s.u32(31), v.n), found});
            write(a[0], {s.op(O::OpSelect, tOf(U, v.n), {none, found, from}), U, v.n});
            break;
        }
        case OP_UBFE: case OP_IBFE: {
            Kind k = i.op == OP_UBFE ? U : I;
            perLane(k, [&](int l) {
                auto [offset, count] = field(a[2], a[1], l);
                return s.op(k == U ? O::OpBitFieldUExtract : O::OpBitFieldSExtract, tOf(k), {one(a[3], k, l), offset, count});
            });
            break;
        }
        case OP_BFI:
            perLane(U, [&](int l) {
                auto [offset, count] = field(a[2], a[1], l);
                return s.op(O::OpBitFieldInsert, s.tU32(), {one(a[4], U, l), one(a[3], U, l), offset, count});
            });
            break;

        // ---- Between the two ----
        case OP_FTOI: { Value v = read(a[1], to, F); write(a[0], {s.op(O::OpConvertFToS, tOf(I, v.n), {v.id}), I, v.n}); break; }
        case OP_FTOU: {
            Value v = read(a[1], to, F);
            Id safe = s.math(GLSLstd450NMax, tOf(F, v.n), {v.id, s.splat(s.tF32(), s.f32(0), v.n)});
            write(a[0], {s.op(O::OpConvertFToU, tOf(U, v.n), {safe}), U, v.n});
            break;
        }
        case OP_ITOF: { Value v = read(a[1], to, I); write(a[0], {s.op(O::OpConvertSToF, tOf(F, v.n), {v.id}), F, v.n}, i.saturate()); break; }
        case OP_UTOF: { Value v = read(a[1], to, U); write(a[0], {s.op(O::OpConvertUToF, tOf(F, v.n), {v.id}), F, v.n}, i.saturate()); break; }
        case OP_F32TOF16:
            perLane(U, [&](int l) {
                Id two = s.op(O::OpCompositeConstruct, s.tF32(2), {one(a[1], F, l), s.f32(0)});
                return s.math(GLSLstd450PackHalf2x16, s.tU32(), {two});
            });
            break;
        case OP_F16TOF32:
            perLane(F, [&](int l) {
                Id two = s.math(GLSLstd450UnpackHalf2x16, s.tF32(2), {one(a[1], U, l)});
                return s.op(O::OpCompositeExtract, s.tF32(), {two, 0});
            });
            break;

        // ---- Order of execution ----
        case OP_IF: {
            Id test = s.op(i.testNonZero() ? O::OpINotEqual : O::OpIEqual, s.tBool(), {one(a[0], U), s.u32(0)});
            Block b{Block::If};
            b.merge = s.id();
            b.other = s.id();
            Id then = s.id();
            s.run(O::OpSelectionMerge, {b.merge, 0});
            s.run(O::OpBranchConditional, {test, then, b.other});
            s.label(then);
            blocks_.push_back(b);
            break;
        }
        case OP_ELSE:
            if (blocks_.empty()) return fail("else without if");
            s.run(O::OpBranch, {blocks_.back().merge});
            s.label(blocks_.back().other);
            blocks_.back().hasElse = true;
            break;
        case OP_ENDIF: {
            if (blocks_.empty()) return fail("endif without if");
            Block b = blocks_.back();
            blocks_.pop_back();
            s.run(O::OpBranch, {b.merge});
            if (!b.hasElse) {
                s.label(b.other);
                s.run(O::OpBranch, {b.merge});
            }
            s.label(b.merge);
            break;
        }
        case OP_LOOP: {
            Block b{Block::Loop};
            b.merge = s.id();
            b.other = s.id();
            Id head = s.id(), body = s.id();
            b.selector = head;
            s.run(O::OpBranch, {head});
            s.label(head);
            s.run(O::OpLoopMerge, {b.merge, b.other, 0});
            s.run(O::OpBranch, {body});
            s.label(body);
            blocks_.push_back(b);
            break;
        }
        case OP_ENDLOOP: {
            if (blocks_.empty()) return fail("endloop without loop");
            Block b = blocks_.back();
            blocks_.pop_back();
            s.run(O::OpBranch, {b.other});
            s.label(b.other);
            s.run(O::OpBranch, {b.selector});
            s.label(b.merge);
            break;
        }
        case OP_SWITCH: {
            Block b{Block::Switch};
            b.selector = one(a[0], U);
            b.merge = s.id();
            b.at = s.body.size();
            blocks_.push_back(b);
            blocks_.back().fresh = true;
            break;
        }
        case OP_CASE: startCase(a[0].imm[0]); break;
        case OP_DEFAULT: startCase(std::nullopt); break;
        case OP_ENDSWITCH: {
            if (blocks_.empty()) return fail("endswitch without switch");
            Block b = blocks_.back();
            blocks_.pop_back();
            if (!b.fresh) s.run(O::OpBranch, {b.merge});
            std::vector<uint32_t> head;
            Spirv::put(head, O::OpSelectionMerge, {b.merge, 0});
            std::vector<uint32_t> words{b.selector, b.fallback ? b.fallback : b.merge};
            for (auto& [value, target] : b.cases) {
                words.push_back(value);
                words.push_back(target);
            }
            Spirv::put(head, O::OpSwitch, words);
            s.body.insert(s.body.begin() + ptrdiff_t(b.at), head.begin(), head.end());
            s.label(b.merge);
            break;
        }
        case OP_BREAK: s.run(O::OpBranch, {breakTarget()}); leave(); break;
        case OP_BREAKC: when(i, [&](Id) { s.run(O::OpBranch, {breakTarget()}); }); break;
        case OP_CONTINUE: s.run(O::OpBranch, {continueTarget()}); leave(); break;
        case OP_CONTINUEC: when(i, [&](Id) { s.run(O::OpBranch, {continueTarget()}); }); break;
        case OP_RET:
            if (&i != &in_.code.back()) {
                s.run(O::OpReturn);
                leave();
            }
            break;
        case OP_RETC: when(i, [&](Id) { s.run(O::OpReturn); }); break;
        case OP_DISCARD:
            s.capability(Capability::DemoteToHelperInvocation);
            when(i, [&](Id next) {
                s.run(O::OpDemoteToHelperInvocation);
                s.run(O::OpBranch, {next});
            });
            break;

        // ---- Geometry ----
        case OP_EMIT: case OP_EMITTHENCUT: case OP_CUT: case OP_EMIT_STREAM: case OP_EMITTHENCUT_STREAM: case OP_CUT_STREAM: {
            bool named = i.op >= OP_EMIT_STREAM && !a.empty();
            uint32_t stream = named ? a[0].index[0].base : 0;
            bool emit = i.op != OP_CUT && i.op != OP_CUT_STREAM, cut = i.op != OP_EMIT && i.op != OP_EMIT_STREAM;
            if (emit) {
                sendOutputs(stream);
                if (stream) s.run(O::OpEmitStreamVertex, {s.u32(stream)});
                else s.run(O::OpEmitVertex);
            }
            if (cut) {
                if (stream) s.run(O::OpEndStreamPrimitive, {s.u32(stream)});
                else s.run(O::OpEndPrimitive);
            }
            break;
        }

        // ---- Textures and buffers ----
        case OP_SAMPLE: case OP_SAMPLE_B: case OP_SAMPLE_L: case OP_SAMPLE_D: case OP_SAMPLE_C: case OP_SAMPLE_C_LZ: sample(i); break;
        case OP_GATHER4: case OP_GATHER4_C: case OP_GATHER4_PO: case OP_GATHER4_PO_C: gather(i); break;
        case OP_LD: case OP_LD_MS: fetch(i); break;
        case OP_LOD: {
            s.capability(Capability::ImageQuery);
            Texture* t = texture(a[2]);
            if (!t) break;
            Id coord = read(a[1], first(offsets(t->dim) ? offsets(t->dim) : 3), F).id;
            Id r = s.op(O::OpImageQueryLod, s.tF32(2), {sampled(*t, a[3]), coord});
            Id zero = s.f32(0);
            Value all = {s.op(O::OpCompositeConstruct, tVec4(), {r, zero, zero}), F, 4};
            write(a[0], pick(all, swizzled(a[2], to)), i.saturate());
            break;
        }
        case OP_RESINFO: resourceInfo(i); break;
        case OP_BUFINFO: bufferInfo(i); break;
        case OP_SAMPLE_INFO: {
            Id count = s.u32(1);
            if (a[1].type != REG_RASTERIZER) {
                Texture* t = texture(a[1]);
                if (!t) break;
                s.capability(Capability::ImageQuery);
                count = s.op(O::OpImageQuerySamples, s.tU32(), {load(t->imageType, t->variable)});
            }
            bool whole = i.control >> 11 & 1;
            Id v = whole ? cast({count, U, 1}, F).id : s.op(O::OpConvertUToF, s.tF32(), {count});
            Value all = {s.op(O::OpCompositeConstruct, tVec4(), {v, s.f32(0), s.f32(0), s.f32(0)}), F, 4};
            write(a[0], pick(all, swizzled(a[1], to)));
            break;
        }
        case OP_SAMPLE_POS: samplePosition(i); break;
        case OP_LD_UAV_TYPED: {
            Texture* t = texture(a[2]);
            if (!t) break;
            Id coord = read(a[1], first(coordinates(t->dim)), I).id;
            Value v = {s.op(O::OpImageRead, tOf(t->kind, 4), {load(t->imageType, t->variable), coord}), t->kind, 4};
            write(a[0], pick(v, swizzled(a[2], to)), i.saturate());
            break;
        }
        case OP_STORE_UAV_TYPED: {
            Texture* t = texture(a[0]);
            if (!t) break;
            Id coord = read(a[1], first(coordinates(t->dim)), I).id;
            s.run(O::OpImageWrite, {load(t->imageType, t->variable), coord, read(a[2], first(4), t->kind).id});
            break;
        }
        case OP_LD_RAW: case OP_LD_STRUCTURED: {
            bool structured = i.op == OP_LD_STRUCTURED;
            const Operand& from = a[structured ? 3 : 2];
            Lanes lanes = swizzled(from, to);
            Id at = wordAt(from, a[1], structured ? &a[2] : nullptr);
            std::vector<Id> parts;
            for (int n = 0; n < lanes.n; n++) parts.push_back(load(s.tU32(), word(from, at, lanes.at[n])));
            write(a[0], join(U, parts));
            break;
        }
        case OP_STORE_RAW: case OP_STORE_STRUCTURED: {
            bool structured = i.op == OP_STORE_STRUCTURED;
            Id at = wordAt(a[0], a[1], structured ? &a[2] : nullptr);
            Value v = read(a[structured ? 3 : 2], to, U);
            for (int n = 0; n < to.n; n++) s.run(O::OpStore, {word(a[0], at, to.at[n]), part(v, n)});
            break;
        }
        case OP_IMM_ATOMIC_ALLOC: case OP_IMM_ATOMIC_CONSUME: {
            Texture* t = texture(a[1]);
            if (!t || !t->counter) break;
            Id counter = chain(StorageClass::StorageBuffer, s.tU32(), t->counter, {s.u32(0), s.u32(0)});
            Id scope = s.u32(uint32_t(spv::Scope::Device)), relaxed = s.u32(0);
            bool add = i.op == OP_IMM_ATOMIC_ALLOC;
            Id v = s.op(add ? O::OpAtomicIAdd : O::OpAtomicISub, s.tU32(), {counter, scope, relaxed, s.u32(1)});
            if (!add) v = s.op(O::OpISub, s.tU32(), {v, s.u32(1)});
            write(a[0], {v, U, 1});
            break;
        }
        case OP_SYNC: barrier(i); break;
        case OP_EVAL_CENTROID: case OP_EVAL_SAMPLE_INDEX: case OP_EVAL_SNAPPED: evaluate(i); break;

        // ---- Subroutines ----
        // Each is a function of its own. The registers are the whole shader's, so nothing is handed over.
        case OP_LABEL: {
            if (!blocks_.empty()) return fail("a subroutine inside a block");
            const uint32_t number = a[0].index[0].base;
            if (!labelled_.insert(number).second) return fail("a subroutine that is there twice");
            endFunction();
            beginFunction(subroutine(number));
            break;
        }
        case OP_CALL: call(subroutine(a[0].index[0].base)); break;
        case OP_CALLC:
            when(i, [&](Id next) {
                call(subroutine(a[1].index[0].base));
                s.run(O::OpBranch, {next});
            });
            break;
        case OP_INTERFACE_CALL: fail("classes that are chosen when the shader is bound are not supported"); break;
        case OP_DADD: case OP_DMAX: case OP_DMIN: case OP_DMUL: case OP_DEQ: case OP_DGE: case OP_DLT: case OP_DNE:
        case OP_DMOV: case OP_DMOVC: case OP_DTOF: case OP_FTOD: fail("double precision is not supported"); break;
        default:
            if ((i.op >= OP_ATOMIC_AND && i.op <= OP_ATOMIC_UMIN) || (i.op >= OP_IMM_ATOMIC_IADD && i.op <= OP_IMM_ATOMIC_UMIN)) atomic(i);
            break;
        }
    }

    // The place of a bit field, kept inside the 32 bits there are.
    std::pair<Id, Id> field(const Operand& offsetFrom, const Operand& widthFrom, int lane) {
        Id offset = s.op(O::OpBitwiseAnd, s.tU32(), {one(offsetFrom, U, lane), s.u32(31)});
        Id width = s.op(O::OpBitwiseAnd, s.tU32(), {one(widthFrom, U, lane), s.u32(31)});
        Id room = s.op(O::OpISub, s.tU32(), {s.u32(32), offset});
        return {offset, s.math(GLSLstd450UMin, s.tU32(), {width, room})};
    }

    static Lanes swizzled(const Operand& o, const Lanes& to) {
        Lanes out;
        out.n = to.n;
        for (int i = 0; i < to.n; i++) out.at[i] = o.components == 4 ? o.swizzle[to.at[i]] : to.at[i];
        return out;
    }

    Texture* texture(const Operand& o) {
        auto& set = o.type == REG_UAV ? uavs_ : textures_;
        auto at = set.find(o.index[0].base);
        if (at == set.end() || (o.type != REG_UAV && o.type != REG_RESOURCE)) {
            fail("a texture that was not declared");
            return nullptr;
        }
        return &at->second;
    }

    Id sampled(const Texture& t, const Operand& sampler) {
        auto at = samplers_.find(sampler.index[0].base);
        if (at == samplers_.end()) {
            fail("a sampler that was not declared");
            return 0;
        }
        return s.op(O::OpSampledImage, s.type(O::OpTypeSampledImage, {t.imageType}),
                    {load(t.imageType, t.variable), load(s.type(O::OpTypeSampler), at->second)});
    }

    // The fixed offset an instruction carries, or 0.
    Id fixedOffset(const Instruction& i, Dim dim) {
        int n = offsets(dim);
        if (!n || (!i.offset[0] && !i.offset[1] && !i.offset[2])) return 0;
        std::vector<Id> parts;
        for (int k = 0; k < n; k++) parts.push_back(s.i32(i.offset[k]));
        return n == 1 ? parts[0] : s.composite(s.tI32(n), parts);
    }

    void sample(const Instruction& i) {
        const auto& a = i.operands;
        Texture* t = texture(a[2]);
        if (!t) return;
        Id image = sampled(*t, a[3]);
        Id coord = read(a[1], first(coordinates(t->dim)), F).id;
        bool compared = i.op == OP_SAMPLE_C || i.op == OP_SAMPLE_C_LZ;
        bool fixedLod = i.op == OP_SAMPLE_L || i.op == OP_SAMPLE_D || i.op == OP_SAMPLE_C_LZ;
        std::vector<uint32_t> args{image, coord}, more;
        if (compared) args.push_back(one(a[4], F));
        uint32_t mask = 0;
        if (i.op == OP_SAMPLE_B) {
            mask |= uint32_t(spv::ImageOperandsMask::Bias);
            more.push_back(one(a[4], F));
        }
        if (i.op == OP_SAMPLE_L || i.op == OP_SAMPLE_C_LZ) {
            mask |= uint32_t(spv::ImageOperandsMask::Lod);
            more.push_back(i.op == OP_SAMPLE_L ? one(a[4], F) : s.f32(0));
        }
        if (i.op == OP_SAMPLE_D) {
            int n = offsets(t->dim) ? offsets(t->dim) : 3;
            mask |= uint32_t(spv::ImageOperandsMask::Grad);
            more.push_back(read(a[4], first(n), F).id);
            more.push_back(read(a[5], first(n), F).id);
        }
        if (Id offset = fixedOffset(i, t->dim)) {
            mask |= uint32_t(spv::ImageOperandsMask::ConstOffset);
            more.push_back(offset);
        }
        if (mask) {
            args.push_back(mask);
            args.insert(args.end(), more.begin(), more.end());
        }
        O op = compared ? fixedLod ? O::OpImageSampleDrefExplicitLod : O::OpImageSampleDrefImplicitLod
                        : fixedLod ? O::OpImageSampleExplicitLod : O::OpImageSampleImplicitLod;
        Lanes to = lanesOf(a[0].mask);
        Value v = {s.op(op, compared ? s.tF32() : tOf(t->kind, 4), args), compared ? F : t->kind, compared ? 1 : 4};
        write(a[0], compared ? v : pick(v, swizzled(a[2], to)), i.saturate());
    }

    void gather(const Instruction& i) {
        const auto& a = i.operands;
        bool moved = i.op == OP_GATHER4_PO || i.op == OP_GATHER4_PO_C;
        bool compared = i.op == OP_GATHER4_C || i.op == OP_GATHER4_PO_C;
        size_t from = moved ? 3 : 2;
        Texture* t = texture(a[from]);
        if (!t) return;
        std::vector<uint32_t> args{sampled(*t, a[from + 1]), read(a[1], first(coordinates(t->dim)), F).id};
        args.push_back(compared ? one(a[from + 2], F) : s.u32(a[from + 1].swizzle[0]));
        if (moved) {
            s.capability(Capability::ImageGatherExtended);
            args.push_back(uint32_t(spv::ImageOperandsMask::Offset));
            args.push_back(read(a[2], first(offsets(t->dim)), I).id);
        } else if (Id offset = fixedOffset(i, t->dim)) {
            args.push_back(uint32_t(spv::ImageOperandsMask::ConstOffset));
            args.push_back(offset);
        }
        Value v = {s.op(compared ? O::OpImageDrefGather : O::OpImageGather, tOf(t->kind, 4), args), t->kind, 4};
        write(a[0], pick(v, swizzled(a[from], lanesOf(a[0].mask))), i.saturate());
    }

    void fetch(const Instruction& i) {
        const auto& a = i.operands;
        Texture* t = texture(a[2]);
        if (!t) return;
        std::vector<uint32_t> args{load(t->imageType, t->variable), read(a[1], first(coordinates(t->dim)), I).id}, more;
        if (Id small = smaller(a[2])) {
            // The middle of the texel the game means lies in the one that has it.
            const Id f = s.tF32(2);
            Id at = s.op(O::OpFAdd, f, {s.op(O::OpConvertSToF, f, {args[1]}), s.splat(s.tF32(), s.f32(0.5f), 2)});
            at = s.math(GLSLstd450Floor, f, {s.op(O::OpFMul, f, {at, s.op(O::OpVectorShuffle, f, {scales(), scales(), 2, 3})})});
            args[1] = s.op(O::OpSelect, s.tI32(2), {small, s.op(O::OpConvertFToS, s.tI32(2), {at}), args[1]});
        }
        uint32_t mask = 0;
        if (t->dim != DIM_BUFFER && !multisampled(t->dim)) {
            mask |= uint32_t(spv::ImageOperandsMask::Lod);
            more.push_back(one(a[1], I, 3));
        }
        if (Id offset = t->dim == DIM_BUFFER ? 0 : fixedOffset(i, t->dim)) {
            mask |= uint32_t(spv::ImageOperandsMask::ConstOffset);
            more.push_back(offset);
        }
        if (multisampled(t->dim)) {
            mask |= uint32_t(spv::ImageOperandsMask::Sample);
            more.push_back(i.op == OP_LD_MS ? one(a[3], I) : s.i32(0));
        }
        if (mask) {
            args.push_back(mask);
            args.insert(args.end(), more.begin(), more.end());
        }
        Value v = {s.op(O::OpImageFetch, tOf(t->kind, 4), args), t->kind, 4};
        write(a[0], pick(v, swizzled(a[2], lanesOf(a[0].mask))), i.saturate());
    }

    void resourceInfo(const Instruction& i) {
        const auto& a = i.operands;
        Texture* t = texture(a[2]);
        if (!t) return;
        s.capability(Capability::ImageQuery);
        Id image = load(t->imageType, t->variable);
        int n = coordinates(t->dim);
        if (t->dim == DIM_CUBE) n = 2;
        if (t->dim == DIM_CUBE_ARRAY) n = 3;
        bool levels = a[2].type != REG_UAV && !multisampled(t->dim) && t->dim != DIM_BUFFER;
        Id mips = levels ? s.op(O::OpImageQueryLevels, s.tU32(), {image}) : s.u32(1);
        Value size;
        Id lod = one(a[1], U);
        size = {levels ? s.op(O::OpImageQuerySizeLod, s.tU32(n), {image, lod}) : s.op(O::OpImageQuerySize, s.tU32(n), {image}), U, n};
        if (Id small = smaller(a[2])) {
            const Id f = s.tF32(2);
            Id known = s.op(O::OpFMul, f, {s.op(O::OpConvertUToF, f, {size.id}), s.op(O::OpVectorShuffle, f, {scales(), scales(), 0, 1})});
            known = s.op(O::OpConvertFToU, s.tU32(2), {s.op(O::OpFAdd, f, {known, s.splat(s.tF32(), s.f32(0.5f), 2)})});
            size.id = s.op(O::OpSelect, s.tU32(2), {small, known, size.id});
        }
        std::vector<Id> parts;
        for (int k = 0; k < 3; k++) {
            Id v = k < n ? part(size, k) : s.u32(0);
            // A level that is not there has no size.
            if (levels && k < n) v = s.op(O::OpSelect, s.tU32(), {s.op(O::OpULessThan, s.tBool(), {lod, mips}), v, s.u32(0)});
            parts.push_back(v);
        }
        parts.push_back(mips);
        uint32_t form = i.control >> 11 & 3;  // fractional, its reciprocal, whole
        Value all = join(U, parts);
        if (form != 2) {
            all = {s.op(O::OpConvertUToF, tVec4(), {all.id}), F, 4};
            if (form == 1) {
                Id inverse = s.op(O::OpFDiv, tVec4(), {s.splat(s.tF32(), s.f32(1), 4), all.id});
                // Neither the number of layers nor that of levels is turned over.
                bool layer = arrayed(t->dim);
                uint32_t last = uint32_t(n - 1);
                all.id = s.op(O::OpVectorShuffle, tVec4(), {inverse, all.id, layer && last == 0 ? 4u : 0u, layer && last == 1 ? 5u : 1u,
                                                            layer && last == 2 ? 6u : 2u, 7u});
            }
        }
        write(a[0], pick(all, swizzled(a[2], lanesOf(a[0].mask))));
    }

    void bufferInfo(const Instruction& i) {
        const auto& a = i.operands;
        Texture* t = texture(a[1]);
        if (!t) return;
        Id count;
        if (!t->raw) {
            s.capability(Capability::ImageQuery);
            count = s.op(O::OpImageQuerySize, s.tU32(), {load(t->imageType, t->variable)});
        } else {
            Id words = s.op(O::OpArrayLength, s.tU32(), {t->variable, 0});
            if (t->offsetIndex != 255) words = s.op(O::OpISub, s.tU32(), {words, startOf(*t)});
            count = t->stride ? s.op(O::OpUDiv, s.tU32(), {words, s.u32(std::max(1u, t->stride / 4))})
                              : s.op(O::OpShiftLeftLogical, s.tU32(), {words, s.u32(2)});
        }
        Value all = join(U, {count, s.u32(t->stride), s.u32(0), s.u32(0)});
        write(a[0], pick(all, swizzled(a[1], lanesOf(a[0].mask))));
    }

    // Where the samples of a pixel lie: fixed for each number of them.
    void samplePosition(const Instruction& i) {
        const auto& a = i.operands;
        static const int8_t places[][2] = {
            {0, 0}, {4, 4}, {-4, -4}, {-2, -6}, {6, -2}, {-6, 2}, {2, 6}, {1, -3}, {-1, 3}, {5, 1}, {-3, -5}, {-5, 5}, {-7, -1}, {3, 7}, {7, -7},
        };
        std::vector<Id> rows;
        for (auto& p : places) rows.push_back(s.composite(s.tF32(2), {s.f32(p[0] / 16.f), s.f32(p[1] / 16.f)}));
        Id type = s.array(s.tF32(2), uint32_t(rows.size()));
        static_assert(std::size(places) == 15);
        Id table = s.variable(type, StorageClass::Private, s.composite(type, rows));
        Id count = s.u32(1);
        if (a[1].type == REG_RESOURCE) {
            Texture* t = texture(a[1]);
            if (!t) return;
            s.capability(Capability::ImageQuery);
            count = s.op(O::OpImageQuerySamples, s.tU32(), {load(t->imageType, t->variable)});
        }
        // The patterns for 1, 2, 4 and 8 samples follow one another.
        Id at = s.op(O::OpIAdd, s.tU32(), {s.op(O::OpISub, s.tU32(), {count, s.u32(1)}), one(a[2], U)});
        at = s.math(GLSLstd450UMin, s.tU32(), {at, s.u32(14)});
        Id place = load(s.tF32(2), chain(StorageClass::Private, s.tF32(2), table, {at}));
        Value all = {s.op(O::OpCompositeConstruct, tVec4(), {place, s.f32(0), s.f32(0)}), F, 4};
        write(a[0], pick(all, swizzled(a[1], lanesOf(a[0].mask))));
    }

    // How much smaller things are than the game knows, see Scales.
    Id scales() { return load(tVec4(), s.op(O::OpAccessChain, s.pointer(StorageClass::PushConstant, tVec4()), {pushVar_, s.u32(1)})); }
    // Whether this texture is, or 0 for one that never is.
    Id smaller(const Operand& o) {
        const uint32_t slot = o.index[0].base;
        const Texture& t = *texture(o);
        if (in_.stage != Stage::Pixel || o.type != REG_RESOURCE || slot >= SCALED_TEXTURES || (t.dim != DIM_2D && t.dim != DIM_2DMS)) return 0;
        Id which = load(s.tU32(), s.op(O::OpAccessChain, s.pointer(StorageClass::PushConstant, s.tU32()), {pushVar_, s.u32(2)}));
        Id is = s.op(O::OpINotEqual, s.tBool(), {s.op(O::OpBitwiseAnd, s.tU32(), {which, s.u32(1u << slot)}), s.u32(0)});
        return s.op(O::OpCompositeConstruct, s.tBool(2), {is, is});
    }

    Id startOf(const Texture& t) {
        Id four = s.pointer(StorageClass::PushConstant, s.tU32());
        Id packed = load(s.tU32(), s.op(O::OpAccessChain, four, {pushVar_, s.u32(0), s.u32(t.offsetIndex / 4u)}));
        return s.op(O::OpBitFieldUExtract, s.tU32(), {packed, s.u32(t.offsetIndex % 4u * 8u), s.u32(8)});
    }

    // The first word an address of a plain buffer or of shared memory names.
    Id wordAt(const Operand& where, const Operand& address, const Operand* inside) {
        uint32_t stride = 0;
        Id start = 0;
        if (where.type == REG_TGSM) {
            stride = shared_[where.index[0].base].stride;
        } else if (Texture* t = texture(where)) {
            stride = t->stride;
            if (t->offsetIndex != 255) start = startOf(*t);
        }
        Id at;
        if (inside) {
            at = s.op(O::OpIMul, s.tU32(), {one(address, U), s.u32(stride / 4)});
            if (inside->type == REG_IMM32) {
                if (inside->imm[0]) at = s.op(O::OpIAdd, s.tU32(), {at, s.u32(inside->imm[0] / 4)});
            } else {
                at = s.op(O::OpIAdd, s.tU32(), {at, s.op(O::OpShiftRightLogical, s.tU32(), {one(*inside, U), s.u32(2)})});
            }
        } else {
            at = s.op(O::OpShiftRightLogical, s.tU32(), {one(address, U), s.u32(2)});
        }
        return start ? s.op(O::OpIAdd, s.tU32(), {at, start}) : at;
    }
    Id word(const Operand& where, Id at, uint32_t further) {
        if (further) at = s.op(O::OpIAdd, s.tU32(), {at, s.u32(further)});
        if (where.type == REG_TGSM) return chain(StorageClass::Workgroup, s.tU32(), shared_[where.index[0].base].variable, {at});
        Texture* t = texture(where);
        return t ? chain(StorageClass::StorageBuffer, s.tU32(), t->variable, {s.u32(0), at}) : 0;
    }

    void atomic(const Instruction& i) {
        const auto& a = i.operands;
        bool returns = i.op >= OP_IMM_ATOMIC_IADD;
        const Operand& target = a[returns ? 1 : 0];
        const Operand& address = a[returns ? 2 : 1];
        size_t rest = returns ? 3 : 2;
        Id pointer;
        Kind kind = U;
        if (target.type == REG_TGSM) {
            bool structured = shared_[target.index[0].base].stride != 0;
            Operand second = lane(address, 1);
            pointer = word(target, wordAt(target, address, structured ? &second : nullptr), 0);
        } else {
            Texture* t = texture(target);
            if (!t) return;
            if (t->raw) {
                Operand second = lane(address, 1);
                pointer = word(target, wordAt(target, address, t->stride ? &second : nullptr), 0);
            } else {
                kind = t->kind;
                Id coord = read(address, first(coordinates(t->dim)), I).id;
                pointer = s.op(O::OpImageTexelPointer, s.pointer(StorageClass::Image, tOf(kind)), {t->variable, coord, s.u32(0)});
            }
        }
        Id scope = s.u32(uint32_t(target.type == REG_TGSM ? spv::Scope::Workgroup : spv::Scope::Device)), relaxed = s.u32(0);
        O op;
        bool compare = false;
        switch (i.op) {
        case OP_ATOMIC_AND: case OP_IMM_ATOMIC_AND: op = O::OpAtomicAnd; break;
        case OP_ATOMIC_OR: case OP_IMM_ATOMIC_OR: op = O::OpAtomicOr; break;
        case OP_ATOMIC_XOR: case OP_IMM_ATOMIC_XOR: op = O::OpAtomicXor; break;
        case OP_ATOMIC_IADD: case OP_IMM_ATOMIC_IADD: op = O::OpAtomicIAdd; break;
        case OP_ATOMIC_IMAX: case OP_IMM_ATOMIC_IMAX: op = O::OpAtomicSMax; break;
        case OP_ATOMIC_IMIN: case OP_IMM_ATOMIC_IMIN: op = O::OpAtomicSMin; break;
        case OP_ATOMIC_UMAX: case OP_IMM_ATOMIC_UMAX: op = O::OpAtomicUMax; break;
        case OP_ATOMIC_UMIN: case OP_IMM_ATOMIC_UMIN: op = O::OpAtomicUMin; break;
        case OP_IMM_ATOMIC_EXCH: op = O::OpAtomicExchange; break;
        default: op = O::OpAtomicCompareExchange; compare = true; break;
        }
        Id v;
        if (compare) {
            Id wanted = one(a[rest], kind), value = one(a[rest + 1], kind);
            v = s.op(op, tOf(kind), {pointer, scope, relaxed, relaxed, value, wanted});
        } else {
            v = s.op(op, tOf(kind), {pointer, scope, relaxed, one(a[rest], kind)});
        }
        if (returns) write(a[0], {v, kind, 1});
    }
    static Operand lane(const Operand& o, int n) {
        Operand out = o;
        if (o.type == REG_IMM32) out.imm[0] = o.imm[n];
        else out.swizzle[0] = o.swizzle[n];
        return out;
    }

    void barrier(const Instruction& i) {
        using M = spv::MemorySemanticsMask;
        bool threads = i.control >> 11 & 1, shared = i.control >> 12 & 1, group = i.control >> 13 & 1, global = i.control >> 14 & 1;
        uint32_t semantics = 0;
        if (shared) semantics |= uint32_t(M::WorkgroupMemory);
        if (group || global) semantics |= uint32_t(M::UniformMemory) | uint32_t(M::ImageMemory);
        if (semantics) semantics |= uint32_t(M::AcquireRelease);
        Id scope = s.u32(uint32_t(global ? spv::Scope::Device : spv::Scope::Workgroup));
        if (threads) s.run(O::OpControlBarrier, {s.u32(uint32_t(spv::Scope::Workgroup)), scope, s.u32(semantics)});
        else if (semantics) s.run(O::OpMemoryBarrier, {scope, s.u32(semantics)});
    }

    void evaluate(const Instruction& i) {
        const auto& a = i.operands;
        s.capability(Capability::InterpolationFunction);
        uint32_t reg = a[1].index[0].base;
        // The variable exists only once the entry point is written, which comes after this.
        auto& variable = locationInputs_[reg];
        if (!variable) {
            variable = s.variable(tVec4(), StorageClass::Input);
            s.decorate(variable, Decoration::Location, {reg});
            for (auto& e : pixelInputs_)
                if (e.reg == reg && (e.mode == 4 || e.mode == 5 || e.mode == 7)) {
                    s.decorate(variable, Decoration::NoPerspective);
                    break;
                }
        }
        Id v;
        if (i.op == OP_EVAL_CENTROID) {
            v = s.math(GLSLstd450InterpolateAtCentroid, tVec4(), {variable});
        } else if (i.op == OP_EVAL_SAMPLE_INDEX) {
            v = s.math(GLSLstd450InterpolateAtSample, tVec4(), {variable, one(a[2], I)});
        } else {
            Id steps = s.op(O::OpConvertSToF, s.tF32(2), {read(a[2], first(2), I).id});
            v = s.math(GLSLstd450InterpolateAtOffset, tVec4(), {variable, s.op(O::OpVectorTimesScalar, s.tF32(2), {steps, s.f32(1 / 16.f)})});
        }
        write(a[0], pick({v, F, 4}, swizzled(a[1], lanesOf(a[0].mask))), i.saturate());
    }
};

}  // namespace

std::optional<Translated> translate(const Dxbc& shader, const TranslateOptions& options, const StreamOutput* streams, std::string& error) {
    Translated out;
    if (!Translator(shader, options, streams).run(out, error)) return std::nullopt;
    return out;
}

}  // namespace gd
