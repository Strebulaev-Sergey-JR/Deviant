#include "cost.h"

#include <iterator>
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
