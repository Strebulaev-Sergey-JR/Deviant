// The work by which the speed of a graphics chip is measured, see clock.h. It is apart from that so that a test
// can ask the phone's own driver what becomes of it.
#pragma once
#include "spirv.h"

namespace gd {

// Each of so many threads multiplies and adds four numbers so many times in a round. Four and not one, as a chip
// would have to wait for what the last step made of the one. The second part of the work has more rounds than the
// first and is like it in all else, so that what remains when the one is taken from the other is multiplying alone.
inline constexpr uint32_t THREADS = 128, GROUPS = 16, NUMBERS = 4, STEPS = 64, ROUNDS[2] = {4, 12};

struct Ticks {
    float by = 0.9999f, more = 0.5f;
    uint32_t rounds = 0;
};

inline std::vector<uint32_t> ticks() {
    using O = spv::Op;
    Spirv s;
    s.capability(spv::Capability::Shader);
    const Id f = s.tF32(), u = s.tU32(), four = s.vector(f, int(NUMBERS));
    Id number = s.variable(u, spv::StorageClass::Input);
    s.decorate(number, spv::Decoration::BuiltIn, {uint32_t(spv::BuiltIn::LocalInvocationIndex)});
    Id block = s.ownType(O::OpTypeStruct, {f, f, u});
    s.decorate(block, spv::Decoration::Block);
    for (uint32_t i = 0; i < 3; i++) s.decorateMember(block, i, spv::Decoration::Offset, {i * 4});
    Id push = s.variable(block, spv::StorageClass::PushConstant);
    Id kept = s.ownType(O::OpTypeStruct, {f});
    s.decorate(kept, spv::Decoration::Block);
    s.decorateMember(kept, 0, spv::Decoration::Offset, {0});
    Id nowhere = s.variable(kept, spv::StorageClass::StorageBuffer);
    s.decorate(nowhere, spv::Decoration::DescriptorSet, {0});
    s.decorate(nowhere, spv::Decoration::Binding, {0});
    Id entry = s.id();
    s.mode(spv::ExecutionMode::LocalSize, {THREADS, 1, 1});
    s.run(O::OpFunction, {s.tVoid(), entry, 0, s.type(O::OpTypeFunction, {s.tVoid()})});
    const Id start = s.id(), head = s.id(), body = s.id(), next = s.id(), done = s.id(), write = s.id(), end = s.id();
    s.label(start);
    Id value = s.op(O::OpVariable, s.pointer(spv::StorageClass::Function, four), {uint32_t(spv::StorageClass::Function)});
    Id round = s.op(O::OpVariable, s.pointer(spv::StorageClass::Function, u), {uint32_t(spv::StorageClass::Function)});
    const auto told = [&](Id type, uint32_t n) { return s.op(O::OpLoad, type, {s.op(O::OpAccessChain, s.pointer(spv::StorageClass::PushConstant, type), {push, s.u32(n)})}); };
    const Id by = told(f, 0), more = told(f, 1), rounds = told(u, 2), own = s.op(O::OpConvertUToF, f, {s.op(O::OpLoad, u, {number})});
    const Id most = s.op(O::OpCompositeConstruct, four, {more, more, more, more});
    // No two of the four are alike, or one would do for all.
    s.run(O::OpStore, {value, s.op(O::OpCompositeConstruct, four, {own, s.op(O::OpFAdd, f, {own, by}), s.op(O::OpFAdd, f, {own, more}), s.op(O::OpFMul, f, {own, more})})});
    s.run(O::OpStore, {round, s.u32(0)});
    s.run(O::OpBranch, {head});
    s.label(head);
    s.run(O::OpLoopMerge, {done, next, 0});
    s.run(O::OpBranch, {body});
    s.label(body);
    Id x = s.op(O::OpLoad, four, {value});
    for (uint32_t i = 0; i < STEPS; i++) x = s.op(O::OpFAdd, four, {s.op(O::OpVectorTimesScalar, four, {x, by}), most});
    s.run(O::OpStore, {value, x});
    s.run(O::OpBranch, {next});
    s.label(next);
    Id one = s.op(O::OpIAdd, u, {s.op(O::OpLoad, u, {round}), s.u32(1)});
    s.run(O::OpStore, {round, one});
    s.run(O::OpBranchConditional, {s.op(O::OpULessThan, s.tBool(), {one, rounds}), head, done});
    // It never comes to this number, but the driver cannot know that and leave all of it out.
    s.label(done);
    const Id last = s.op(O::OpDot, f, {s.op(O::OpLoad, four, {value}), most});
    const Id never = s.op(O::OpFOrdLessThan, s.tBool(), {last, s.f32(-1)});
    s.run(O::OpSelectionMerge, {end, 0});
    s.run(O::OpBranchConditional, {never, write, end});
    s.label(write);
    s.run(O::OpStore, {s.op(O::OpAccessChain, s.pointer(spv::StorageClass::StorageBuffer, f), {nowhere, s.u32(0)}), last});
    s.run(O::OpBranch, {end});
    s.label(end);
    s.run(O::OpReturn);
    s.run(O::OpFunctionEnd);
    return s.finish(spv::ExecutionModel::GLCompute, entry);
}

}  // namespace gd
