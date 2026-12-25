// What every shader made for Direct3D 9 has in common: its buffers, its textures and its ends.
#pragma once
#include "shader9.h"

#include <array>
#include <functional>
#include <map>

namespace gd {

using O = spv::Op;
using spv::BuiltIn;
using spv::Capability;
using spv::Decoration;
using spv::StorageClass;

class Emitter9 {
protected:
    Emitter9(Stage stage, const VertexVariant& vertex, const PixelVariant& pixel) : stage_(stage), vertex_(vertex), pixel_(pixel) {
        s.capability(Capability::Shader);
    }

    // ---- Numbers ----
    Id f(float v) { return s.f32(v); }
    Id tF(int n = 1) { return s.tF32(n); }
    Id v4() { return s.tF32(4); }
    Id all(float v, int n = 4) { return s.splat(s.tF32(), s.f32(v), n); }
    Id vec(float x, float y, float z, float w) { return s.composite(v4(), {f(x), f(y), f(z), f(w)}); }
    Id add(Id a, Id b, int n = 4) { return s.op(O::OpFAdd, tF(n), {a, b}); }
    Id sub(Id a, Id b, int n = 4) { return s.op(O::OpFSub, tF(n), {a, b}); }
    Id mul(Id a, Id b, int n = 4) { return s.op(O::OpFMul, tF(n), {a, b}); }
    Id div(Id a, Id b, int n = 4) { return s.op(O::OpFDiv, tF(n), {a, b}); }
    Id neg(Id a, int n = 4) { return s.op(O::OpFNegate, tF(n), {a}); }
    Id scale(Id a, Id by, int n = 4) { return n == 1 ? mul(a, by, 1) : s.op(O::OpVectorTimesScalar, tF(n), {a, by}); }
    Id dot(Id a, Id b) { return s.op(O::OpDot, tF(), {a, b}); }
    Id min(Id a, Id b, int n = 4) { return s.math(GLSLstd450NMin, tF(n), {a, b}); }
    Id max(Id a, Id b, int n = 4) { return s.math(GLSLstd450NMax, tF(n), {a, b}); }
    Id clamp01(Id a, int n = 4) { return s.math(GLSLstd450NClamp, tF(n), {a, all(0, n), all(1, n)}); }
    Id mix(Id a, Id b, Id t, int n = 4) { return s.math(GLSLstd450FMix, tF(n), {a, b, t}); }
    Id abs(Id a, int n = 4) { return s.math(GLSLstd450FAbs, tF(n), {a}); }
    // Results that would be infinite are the largest number there is, so that nothing times them is nothing.
    static constexpr float LARGEST = 3.402823466e38f;
    Id bounded(Id a) { return s.math(GLSLstd450NMin, tF(), {a, f(LARGEST)}); }
    Id inverse(Id a) { return s.math(GLSLstd450NClamp, tF(), {div(f(1), a, 1), f(-LARGEST), f(LARGEST)}); }
    Id inverseRoot(Id a) { return bounded(s.math(GLSLstd450InverseSqrt, tF(), {abs(a, 1)})); }
    Id normalize3(Id a) { return scale(a, inverseRoot(dot(a, a)), 3); }

    Id part(Id v, uint32_t i) { return s.op(O::OpCompositeExtract, tF(), {v, i}); }
    Id splat(Id x, int n = 4) { return n == 1 ? x : s.op(O::OpCompositeConstruct, tF(n), std::vector<uint32_t>(size_t(n), x)); }
    Id pick(Id v, std::initializer_list<uint32_t> lanes) {
        std::vector<uint32_t> words{v, v};
        words.insert(words.end(), lanes);
        return s.op(O::OpVectorShuffle, tF(int(lanes.size())), words);
    }
    Id first3(Id v) { return pick(v, {0, 1, 2}); }
    Id join(Id xyz, Id w) { return s.op(O::OpCompositeConstruct, v4(), {xyz, w}); }
    Id choose(Id condition, Id yes, Id no, int n = 4) { return s.op(O::OpSelect, tF(n), {condition, yes, no}); }
    Id bools(Id condition, int n) { return n == 1 ? condition : s.op(O::OpCompositeConstruct, s.tBool(n), std::vector<uint32_t>(size_t(n), condition)); }

    // ---- Variables ----
    Id load(Id type, Id pointer) { return s.op(O::OpLoad, type, {pointer}); }
    void store(Id pointer, Id value) { s.run(O::OpStore, {pointer, value}); }
    Id chain(StorageClass where, Id type, Id base, std::vector<uint32_t> at) {
        at.insert(at.begin(), base);
        return s.op(O::OpAccessChain, s.pointer(where, type), at);
    }

    // ---- What is bound ----
    void place(Id variable, const Binding& b) {
        s.decorate(variable, Decoration::DescriptorSet, {uint32_t(stage_)});
        s.decorate(variable, Decoration::Binding, {uint32_t(bindings_.size())});
        bindings_.push_back(b);
    }
    // A block of [bytes] in [slot] seen as rows of four numbers.
    Id rows(uint8_t slot, uint32_t bytes, Id row) {
        Id list = s.ownType(O::OpTypeArray, {row, s.u32((bytes + 15) / 16)});
        s.decorate(list, Decoration::ArrayStride, {16});
        Id block = s.ownType(O::OpTypeStruct, {list});
        s.decorate(block, Decoration::Block);
        s.decorateMember(block, 0, Decoration::Offset, {0});
        Id variable = s.variable(block, StorageClass::Uniform);
        place(variable, {.kind = Binding::Kind::Constants, .slot = slot, .size = (bytes + 15) / 16 * 16});
        return variable;
    }
    Id extraRow(size_t offset) {
        if (!extra_) extra_ = rows(1, stage_ == Stage::Vertex ? sizeof(VertexExtra) : sizeof(PixelExtra), s.tU32(4));
        return load(s.tU32(4), chain(StorageClass::Uniform, s.tU32(4), extra_, {s.u32(0), s.u32(uint32_t(offset / 16))}));
    }
    Id extra(size_t offset) { return s.op(O::OpBitcast, v4(), {extraRow(offset)}); }
    // The same for a colour: Direct3D keeps those in four bytes, so there is nothing below none or above one.
    Id extraColour(size_t offset) {
        Id v = extra(offset);
        s.colour(v);
        return v;
    }

    struct Sampler {
        Id texture = 0, sampler = 0, imageType = 0;
        uint8_t dim = 2;
        bool compared = false;
    };
    Sampler& sampler(uint32_t slot, uint8_t dim, bool compared) {
        Sampler& t = samplers_[slot];
        if (t.texture) return t;
        t.dim = dim;
        t.compared = compared && dim != 4;
        auto shape = dim == 3 ? spv::Dim::Cube : dim == 4 ? spv::Dim::Dim3D : spv::Dim::Dim2D;
        t.imageType = s.type(O::OpTypeImage, {tF(), uint32_t(shape), t.compared ? 1u : 0u, 0, 0, 1, uint32_t(spv::ImageFormat::Unknown)});
        t.texture = s.variable(t.imageType, StorageClass::UniformConstant);
        place(t.texture, {.kind = Binding::Kind::Texture, .slot = uint8_t(slot), .dim = dim == 3 ? DIM_CUBE : dim == 4 ? DIM_3D : DIM_2D,
                          .samplers = uint16_t(slot < 16 ? 1u << slot : 0)});
        t.sampler = s.variable(s.type(O::OpTypeSampler), StorageClass::UniformConstant);
        place(t.sampler, {.kind = Binding::Kind::Sampler, .slot = uint8_t(slot)});
        return t;
    }
    enum class How { Plain, Bias, Level, Slopes };
    // [at] has four numbers whatever the texture is; [extra] is the bias or the level.
    Id sample(Sampler& t, Id at, How how = How::Plain, Id extra = 0, Id dx = 0, Id dy = 0) {
        int n = t.dim == 2 ? 2 : 3;
        auto cut = [&](Id v) { return n == 2 ? pick(v, {0, 1}) : pick(v, {0, 1, 2}); };
        Id both = s.op(O::OpSampledImage, s.type(O::OpTypeSampledImage, {t.imageType}), {load(t.imageType, t.texture), load(s.type(O::OpTypeSampler), t.sampler)});
        std::vector<uint32_t> args{both, cut(at)};
        if (t.compared) args.push_back(clamp01(part(at, 2), 1));
        // Only pixels have slopes of their own.
        if (stage_ != Stage::Pixel && (how == How::Plain || how == How::Bias)) {
            how = How::Level;
            extra = f(0);
        }
        bool level = how == How::Level || how == How::Slopes;
        using M = spv::ImageOperandsMask;
        if (how == How::Bias) args.insert(args.end(), {uint32_t(M::Bias), extra});
        if (how == How::Level) args.insert(args.end(), {uint32_t(M::Lod), extra});
        if (how == How::Slopes) args.insert(args.end(), {uint32_t(M::Grad), cut(dx), cut(dy)});
        if (t.compared) return splat(s.op(level ? O::OpImageSampleDrefExplicitLod : O::OpImageSampleDrefImplicitLod, tF(), args));
        return s.op(level ? O::OpImageSampleExplicitLod : O::OpImageSampleImplicitLod, v4(), args);
    }

    // ---- Going in and out ----
    Id input(uint32_t location, bool flat = false) {
        Id v = s.variable(v4(), StorageClass::Input);
        s.decorate(v, Decoration::Location, {location});
        if (flat) s.decorate(v, Decoration::Flat);
        if (stage_ == Stage::Vertex) signature_.push_back({.componentType = 3, .reg = location, .mask = 15, .used = 15});
        return v;
    }
    Id colourInput(uint32_t place, bool flat) {
        Id v = load(v4(), input(place, flat));
        s.colour(v);
        return v;
    }
    Id builtin(BuiltIn which, Id type, StorageClass where) {
        Id& known = builtins_[uint32_t(which)];
        if (!known) {
            known = s.variable(type, where);
            s.decorate(known, Decoration::BuiltIn, {uint32_t(which)});
        }
        return known;
    }
    // Where in the picture a pixel is, as the game counts however small what it draws into may be.
    Id fragCoord() {
        if (!scales_) {
            Id block = s.ownType(O::OpTypeStruct, {v4()});
            s.decorate(block, Decoration::Block);
            s.decorateMember(block, 0, Decoration::Offset, {SCALES_AT});
            scales_ = s.variable(block, StorageClass::PushConstant);
        }
        Id wide = load(v4(), chain(StorageClass::PushConstant, v4(), scales_, {s.u32(0)}));
        return s.op(O::OpFMul, v4(), {load(v4(), builtin(BuiltIn::FragCoord, v4(), StorageClass::Input)), s.op(O::OpVectorShuffle, v4(), {wide, all(1), 0, 1, 4, 5})});
    }

    void begin() {
        Id type = s.type(O::OpTypeFunction, {s.tVoid()});
        entry_ = s.op(O::OpFunction, s.tVoid(), {0, type});
        s.label(s.id());
        // Variables come first, and more of them turn up as the shader is read.
        head_ = s.body.size();
    }
    Id local(Id type, Id initial = 0) {
        Id v = s.id();
        std::vector<uint32_t> words{s.pointer(StorageClass::Function, type), v, uint32_t(StorageClass::Function)};
        if (initial) words.push_back(initial);
        Spirv::put(locals_, O::OpVariable, words);
        return v;
    }
    Translated finish() {
        s.run(O::OpReturn);
        s.run(O::OpFunctionEnd);
        s.body.insert(s.body.begin() + ptrdiff_t(head_), locals_.begin(), locals_.end());
        Translated out;
        out.stage = stage_;
        if (stage_ == Stage::Pixel) s.mode(spv::ExecutionMode::OriginUpperLeft);
        out.code = s.finish(stage_ == Stage::Vertex ? spv::ExecutionModel::Vertex : spv::ExecutionModel::Fragment, entry_);
        out.bindings = std::move(bindings_);
        out.outputMask = outputMask_;
        out.inputs = std::move(signature_);
        return out;
    }

    // [value] gives what the shader has for a place, or 0 when it has nothing.
    void endVertex(Id position, Id pointSize, const std::function<Id(uint32_t)>& value) {
        Id at = builtin(BuiltIn::Position, v4(), StorageClass::Output);
        s.decorate(at, Decoration::Invariant);
        store(at, position);
        if (vertex_.points) {
            Id point = extra(offsetof(VertexExtra, point));
            Id size = pointSize ? pointSize : part(point, 0);
            store(builtin(BuiltIn::PointSize, tF(), StorageClass::Output), s.math(GLSLstd450NClamp, tF(), {size, part(point, 1), part(point, 2)}));
        }
        if (vertex_.clipPlanes) {
            s.capability(Capability::ClipDistance);
            Id type = s.array(tF(), vertex_.clipPlanes);
            Id distances = builtin(BuiltIn::ClipDistance, type, StorageClass::Output);
            for (uint32_t i = 0; i < vertex_.clipPlanes; i++)
                store(chain(StorageClass::Output, tF(), distances, {s.u32(i)}), dot(position, extra(offsetof(VertexExtra, clip) + i * 16)));
        }
        for (uint32_t i = 0; i < PLACES; i++) {
            if (!(vertex_.places >> i & 1)) continue;
            Id out = s.variable(v4(), StorageClass::Output);
            s.decorate(out, Decoration::Location, {i});
            Id v = value(i);
            // What a vertex shader leaves out is white for the first colour, no fog, and nothing else.
            store(out, v ? v : i == PLACE_COLOR0 || i == PLACE_FOG ? all(1) : all(0));
        }
    }

    Id fogged(Id color, const std::function<Id()>& fromVertex) {
        if (pixel_.fog == PixelVariant::NoFog) return color;
        Id numbers = extra(offsetof(PixelExtra, fog)), amount;
        if (pixel_.fog == PixelVariant::VertexFog) {
            amount = fromVertex();
        } else {
            Id at = fragCoord();
            Id depth = pixel_.fogByW ? div(f(1), part(at, 3), 1) : part(at, 2);
            amount = fogAmount(pixel_.fog, depth, part(numbers, 0), part(numbers, 1), part(numbers, 2));
        }
        Id fogColor = first3(extraColour(offsetof(PixelExtra, fogColor)));
        return join(mix(fogColor, first3(color), splat(clamp01(amount, 1), 3), 3), part(color, 3));
    }
    Id fogAmount(uint32_t kind, Id depth, Id scaleBy, Id offset, Id density) {
        if (kind == PixelVariant::LinearFog) return add(mul(depth, scaleBy, 1), offset, 1);
        Id d = mul(depth, density, 1);
        if (kind == PixelVariant::Exp2Fog) d = mul(d, d, 1);
        return s.math(GLSLstd450Exp, tF(), {neg(d, 1)});
    }

    // The last things done to colours. [colors] has 0 for what is not written.
    void endPixel(std::array<Id, 4> colors, Id depth, const std::function<Id()>& vertexFog) {
        if (pixel_.alphaTest && colors[0]) {
            Id alpha = extraRow(offsetof(PixelExtra, alpha));
            auto number = [&](uint32_t i) { return s.op(O::OpCompositeExtract, s.tU32(), {alpha, i}); };
            Id mine = s.math(GLSLstd450RoundEven, tF(), {mul(clamp01(part(colors[0], 3), 1), f(255), 1)});
            Id reference = s.op(O::OpConvertUToF, tF(), {number(0)});
            Id bit = s.op(O::OpSelect, s.tU32(),
                          {s.op(O::OpFOrdLessThan, s.tBool(), {mine, reference}), s.u32(1),
                           s.op(O::OpSelect, s.tU32(), {s.op(O::OpFOrdEqual, s.tBool(), {mine, reference}), s.u32(2), s.u32(4)})});
            Id fails = s.op(O::OpIEqual, s.tBool(), {s.op(O::OpBitwiseAnd, s.tU32(), {number(1), bit}), s.u32(0)});
            discard(fails);
        }
        if (colors[0]) colors[0] = fogged(colors[0], vertexFog);
        for (uint32_t i = 0; i < 4; i++) {
            if (!colors[i]) continue;
            bool second = pixel_.dualSource && i == 1;
            if (!second && !(pixel_.outputs >> i & 1)) continue;
            Id out = s.variable(v4(), StorageClass::Output);
            s.decorate(out, Decoration::Location, {second ? 0 : i});
            if (pixel_.dualSource) s.decorate(out, Decoration::Index, {second});
            if (!second) outputMask_ |= 1u << i;
            store(out, colors[i]);
        }
        if (depth) {
            store(builtin(BuiltIn::FragDepth, tF(), StorageClass::Output), depth);
            s.mode(spv::ExecutionMode::DepthReplacing);
        }
    }
    void discard(Id condition) {
        s.capability(Capability::DemoteToHelperInvocation);
        Id yes = s.id(), after = s.id();
        s.run(O::OpSelectionMerge, {after, 0});
        s.run(O::OpBranchConditional, {condition, yes, after});
        s.label(yes);
        s.run(O::OpDemoteToHelperInvocation);
        s.run(O::OpBranch, {after});
        s.label(after);
    }

    Spirv s;
    const Stage stage_;
    const VertexVariant vertex_;
    const PixelVariant pixel_;
    std::vector<Binding> bindings_;
    std::vector<SignatureElement> signature_;
    std::vector<uint32_t> locals_;
    Sampler samplers_[32];
    std::map<uint32_t, Id> builtins_;
    Id extra_ = 0, entry_ = 0, scales_ = 0;
    size_t head_ = 0;
    uint32_t outputMask_ = 0;
};

}  // namespace gd
