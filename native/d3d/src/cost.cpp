#include "cost.h"

#include <algorithm>
#include <iterator>
#include <spirv/unified1/GLSL.std.450.h>
#include <spirv/unified1/spirv.hpp11>
#include <unordered_map>

namespace gd {

ShaderCost costOf(const std::vector<uint32_t>& words) {
    using O = spv::Op;
    ShaderCost cost;
    std::unordered_map<uint32_t, uint32_t> lanes;  // of vectors, by their type
    bool inside = false;
    for (size_t at = 5; at < words.size();) {
        const uint32_t length = words[at] >> 16;
        const O op = O(words[at] & 0xFFFF);
        if (!length || at + length > words.size()) break;
        const uint32_t* args = &words[at + 1];
        at += length;
        inside |= op == O::OpFunction;
        if (op == O::OpTypeVector) lanes[args[0]] = args[2];
        if (!inside) continue;
        switch (op) {
        // What only names, moves or joins things.
        case O::OpFunction: case O::OpFunctionParameter: case O::OpFunctionEnd: case O::OpVariable: case O::OpLabel: case O::OpLoad: case O::OpStore:
        case O::OpAccessChain: case O::OpInBoundsAccessChain: case O::OpCompositeConstruct: case O::OpCompositeExtract: case O::OpCompositeInsert:
        case O::OpVectorShuffle: case O::OpCopyObject: case O::OpBitcast: case O::OpUndef: case O::OpPhi: case O::OpSampledImage: case O::OpImage:
        case O::OpSelectionMerge: case O::OpLoopMerge: case O::OpBranch: case O::OpReturn: case O::OpUnreachable: case O::OpLine: case O::OpNoLine:
            break;
        case O::OpImageSampleImplicitLod: case O::OpImageSampleExplicitLod: case O::OpImageSampleDrefImplicitLod: case O::OpImageSampleDrefExplicitLod:
        case O::OpImageSampleProjImplicitLod: case O::OpImageSampleProjExplicitLod: case O::OpImageSampleProjDrefImplicitLod:
        case O::OpImageSampleProjDrefExplicitLod: case O::OpImageFetch: case O::OpImageGather: case O::OpImageDrefGather: case O::OpImageRead:
            cost.looks++;
            break;
        case O::OpBranchConditional: case O::OpSwitch: case O::OpKill: case O::OpImageWrite: case O::OpDemoteToHelperInvocation:
            cost.instructions++;
            break;
        default: {
            const auto vector = length > 1 ? lanes.find(args[0]) : lanes.end();
            cost.instructions += vector == lanes.end() ? 1 : vector->second;
        }
        }
    }
    return cost;
}

namespace {

std::string kindOf(uint32_t op) {
    using O = spv::Op;
    switch (O(op)) {
    case O::OpFAdd: case O::OpFSub: return "add";
    case O::OpFMul: case O::OpVectorTimesScalar: case O::OpMatrixTimesVector: case O::OpVectorTimesMatrix: return "mul";
    case O::OpFDiv: return "div";
    case O::OpFNegate: return "neg";
    case O::OpDot: return "dot";
    case O::OpSelect: return "select";
    case O::OpFOrdLessThan: case O::OpFOrdGreaterThan: case O::OpFOrdLessThanEqual: case O::OpFOrdGreaterThanEqual: case O::OpFOrdEqual: case O::OpFOrdNotEqual:
    case O::OpFUnordLessThan: case O::OpFUnordGreaterThan: case O::OpFUnordLessThanEqual: case O::OpFUnordGreaterThanEqual: case O::OpFUnordEqual: case O::OpFUnordNotEqual:
        return "compare";
    case O::OpBranchConditional: case O::OpSwitch: return "branch";
    case O::OpKill: case O::OpDemoteToHelperInvocation: return "discard";
    case O::OpDPdx: case O::OpDPdy: case O::OpDPdxCoarse: case O::OpDPdyCoarse: case O::OpDPdxFine: case O::OpDPdyFine: case O::OpFwidth: return "slope";
    default: return "op" + std::to_string(op);
    }
}
std::string kindOfLibrary(uint32_t which) {
    switch (which) {
    case GLSLstd450FAbs: return "abs";
    case GLSLstd450Floor: return "floor";
    case GLSLstd450Fract: return "fract";
    case GLSLstd450Sin: return "sin";
    case GLSLstd450Cos: return "cos";
    case GLSLstd450Pow: return "pow";
    case GLSLstd450Exp2: return "exp";
    case GLSLstd450Log2: return "log";
    case GLSLstd450Sqrt: return "sqrt";
    case GLSLstd450InverseSqrt: return "rsqrt";
    case GLSLstd450FMin: case GLSLstd450NMin: return "min";
    case GLSLstd450FMax: case GLSLstd450NMax: return "max";
    case GLSLstd450FClamp: case GLSLstd450NClamp: return "clamp";
    case GLSLstd450FMix: return "mix";
    case GLSLstd450Fma: return "mad";
    default: return "lib" + std::to_string(which);
    }
}

}  // namespace

std::string outlineOf(const std::vector<uint32_t>& words) {
    using O = spv::Op;
    // What a value is made of: a bit for each of the first looks, and these.
    constexpr uint64_t CORNERS = 1ull << 63, WORKED = 1ull << 62, NUMBERS = 1ull << 61;
    constexpr size_t LOOKS = 60;
    std::unordered_map<uint32_t, uint32_t> lanes, bindings, picture, behind;  // [behind] a pointer is this variable
    std::unordered_map<uint32_t, uint64_t> made;
    std::unordered_map<std::string, uint32_t> kinds;
    std::vector<std::pair<std::string, uint32_t>> looks;
    std::vector<uint32_t> after;   // where the loops end that this is in
    size_t count = 0;
    bool inside = false;
    for (size_t at = 5; at < words.size();) {
        const uint32_t length = words[at] >> 16;
        const O op = O(words[at] & 0xFFFF);
        if (!length || at + length > words.size()) break;
        const uint32_t* a = &words[at + 1];
        const uint32_t n = length - 1;
        at += length;
        inside |= op == O::OpFunction;
        if (op == O::OpTypeVector) lanes[a[0]] = a[2];
        if (op == O::OpDecorate && n >= 3 && spv::Decoration(a[1]) == spv::Decoration::Binding) bindings[a[0]] = a[2];
        if (op == O::OpVariable) {
            const auto where = spv::StorageClass(a[2]);
            made[a[1]] = where == spv::StorageClass::Input ? CORNERS : where == spv::StorageClass::Uniform || where == spv::StorageClass::PushConstant || where == spv::StorageClass::StorageBuffer ? NUMBERS : 0;
            behind[a[1]] = a[1];
        }
        if (!inside) continue;
        uint64_t of = 0;
        const auto from = [&](uint32_t first, uint32_t end) {
            for (uint32_t k = first; k < std::min(end, n); k++)
                if (auto is = made.find(a[k]); is != made.end()) of |= is->second;
        };
        const auto tell = [&](std::string kind) {
            const auto vector = n > 1 ? lanes.find(a[0]) : lanes.end();
            kinds[kind] += vector == lanes.end() ? 1 : vector->second;
        };
        switch (op) {
        case O::OpFunction: case O::OpFunctionParameter: case O::OpFunctionEnd: case O::OpVariable: case O::OpUndef: case O::OpSelectionMerge:
        case O::OpBranch: case O::OpReturn: case O::OpUnreachable: case O::OpLine: case O::OpNoLine: case O::OpImageWrite:
            continue;
        case O::OpLoopMerge:
            kinds["loop"]++;
            after.push_back(a[0]);
            continue;
        case O::OpLabel:
            if (!after.empty() && after.back() == a[0]) after.pop_back();
            continue;
        case O::OpStore:
            // One that is written in several ways is made of all of them.
            if (auto to = behind.find(a[0]); to != behind.end())
                if (auto is = made.find(a[1]); is != made.end()) made[to->second] |= is->second;
            continue;
        case O::OpAccessChain: case O::OpInBoundsAccessChain:
            from(2, n);
            if (auto to = behind.find(a[2]); to != behind.end()) behind[a[1]] = to->second;
            break;
        case O::OpLoad:
            if (auto is = bindings.find(a[2]); is != bindings.end()) picture[a[1]] = is->second;
            from(2, 3);
            if (auto to = behind.find(a[2]); to != behind.end()) of |= made[to->second];
            break;
        case O::OpSampledImage: case O::OpImage:
            if (auto is = picture.find(a[2]); is != picture.end()) picture[a[1]] = is->second;
            continue;
        case O::OpCompositeExtract: from(2, 3); break;
        case O::OpCompositeInsert: case O::OpVectorShuffle: from(2, 4); break;
        case O::OpCompositeConstruct: case O::OpCopyObject: case O::OpBitcast: case O::OpPhi: from(2, n); break;
        case O::OpImageSampleImplicitLod: case O::OpImageSampleExplicitLod: case O::OpImageSampleDrefImplicitLod: case O::OpImageSampleDrefExplicitLod:
        case O::OpImageFetch: case O::OpImageGather: case O::OpImageDrefGather: case O::OpImageRead: {
            from(3, 4);
            std::string look = (picture.contains(a[2]) ? std::to_string(picture[a[2]]) : "?") + "<";
            const size_t begins = look.size();
            const auto add = [&](const std::string& what) { look += (look.size() > begins ? "," : "") + what; };
            if (of & CORNERS) add(of & WORKED ? "in~" : "in");
            if (of & NUMBERS) add("c");
            for (size_t k = 0; k < LOOKS; k++)
                if (of >> k & 1) add("#" + std::to_string(k));
            if (look.size() == begins) add("fixed");
            if (!after.empty()) look += "@";
            if (!looks.empty() && looks.back().first == look) looks.back().second++;
            else looks.push_back({look, 1});
            // What it brings is a beginning of its own.
            made[a[1]] = count < LOOKS ? 1ull << count : 0;
            count++;
            continue;
        }
        case O::OpKill: case O::OpDemoteToHelperInvocation: case O::OpBranchConditional: case O::OpSwitch:
            kinds[kindOf(uint32_t(op))]++;
            continue;
        case O::OpExtInst:
            tell(kindOfLibrary(a[3]));
            from(4, n);
            of |= WORKED;
            break;
        default:
            if (n < 2) continue;
            tell(kindOf(uint32_t(op)));
            from(2, n);
            of |= WORKED;
        }
        made[a[1]] = of;
    }
    std::vector<std::pair<std::string, uint32_t>> all(kinds.begin(), kinds.end());
    std::sort(all.begin(), all.end(), [](auto& x, auto& y) { return x.second != y.second ? x.second > y.second : x.first < y.first; });
    std::string text;
    for (size_t k = 0; k < all.size() && text.size() < 200; k++) text += (k ? "+" : "") + all[k].first + "=" + std::to_string(all[k].second);
    text += "|";
    size_t told = 0;
    for (; told < looks.size() && text.size() < 400; told++) text += (told ? "+" : "") + looks[told].first + (looks[told].second > 1 ? "*" + std::to_string(looks[told].second) : "");
    if (told < looks.size()) text += "+...";
    return text;
}

std::string blendingOf(const VkPipelineColorBlendAttachmentState& b) {
    if (!(b.colorWriteMask & 15)) return "nothing";
    if (!b.blendEnable) return "over";
    const auto factor = [](VkBlendFactor f) -> std::string {
        static const char* const names[] = {"0", "1", "src", "1-src", "dst", "1-dst", "srca", "1-srca", "dsta", "1-dsta"};
        return uint32_t(f) < std::size(names) ? names[f] : "f" + std::to_string(uint32_t(f));
    };
    return factor(b.srcColorBlendFactor) + "/" + factor(b.dstColorBlendFactor) + (b.colorBlendOp == VK_BLEND_OP_ADD ? "" : "-op" + std::to_string(uint32_t(b.colorBlendOp)));
}

}  // namespace gd
