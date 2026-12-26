#include "state.h"

#include "device.h"
#include "log.h"
#include "variant.h"

#include <algorithm>

namespace gd {

VkCompareOp compareOp(D3D11_COMPARISON_FUNC func) {
    // Both count never, less, equal, ... in the same order, one from 1 and the other from 0.
    return func >= D3D11_COMPARISON_NEVER && func <= D3D11_COMPARISON_ALWAYS ? VkCompareOp(func - 1) : VK_COMPARE_OP_ALWAYS;
}

namespace {

VkBlendFactor factor(D3D11_BLEND b, bool alpha) {
    switch (b) {
    case D3D11_BLEND_ZERO: return VK_BLEND_FACTOR_ZERO;
    case D3D11_BLEND_ONE: return VK_BLEND_FACTOR_ONE;
    case D3D11_BLEND_SRC_COLOR: return VK_BLEND_FACTOR_SRC_COLOR;
    case D3D11_BLEND_INV_SRC_COLOR: return VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
    case D3D11_BLEND_SRC_ALPHA: return VK_BLEND_FACTOR_SRC_ALPHA;
    case D3D11_BLEND_INV_SRC_ALPHA: return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    case D3D11_BLEND_DEST_ALPHA: return VK_BLEND_FACTOR_DST_ALPHA;
    case D3D11_BLEND_INV_DEST_ALPHA: return VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
    case D3D11_BLEND_DEST_COLOR: return VK_BLEND_FACTOR_DST_COLOR;
    case D3D11_BLEND_INV_DEST_COLOR: return VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR;
    case D3D11_BLEND_SRC_ALPHA_SAT: return VK_BLEND_FACTOR_SRC_ALPHA_SATURATE;
    case D3D11_BLEND_BLEND_FACTOR: return alpha ? VK_BLEND_FACTOR_CONSTANT_ALPHA : VK_BLEND_FACTOR_CONSTANT_COLOR;
    case D3D11_BLEND_INV_BLEND_FACTOR: return alpha ? VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_ALPHA : VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_COLOR;
    case D3D11_BLEND_SRC1_COLOR: return VK_BLEND_FACTOR_SRC1_COLOR;
    case D3D11_BLEND_INV_SRC1_COLOR: return VK_BLEND_FACTOR_ONE_MINUS_SRC1_COLOR;
    case D3D11_BLEND_SRC1_ALPHA: return VK_BLEND_FACTOR_SRC1_ALPHA;
    case D3D11_BLEND_INV_SRC1_ALPHA: return VK_BLEND_FACTOR_ONE_MINUS_SRC1_ALPHA;
    default: return VK_BLEND_FACTOR_ONE;
    }
}

VkStencilOpState stencil(const D3D11_DEPTH_STENCILOP_DESC& d, const D3D11_DEPTH_STENCIL_DESC& all) {
    // Keep, zero, replace, ... are counted alike too, but for the order of the last three.
    auto op = [](D3D11_STENCIL_OP o) {
        switch (o) {
        case D3D11_STENCIL_OP_ZERO: return VK_STENCIL_OP_ZERO;
        case D3D11_STENCIL_OP_REPLACE: return VK_STENCIL_OP_REPLACE;
        case D3D11_STENCIL_OP_INCR_SAT: return VK_STENCIL_OP_INCREMENT_AND_CLAMP;
        case D3D11_STENCIL_OP_DECR_SAT: return VK_STENCIL_OP_DECREMENT_AND_CLAMP;
        case D3D11_STENCIL_OP_INVERT: return VK_STENCIL_OP_INVERT;
        case D3D11_STENCIL_OP_INCR: return VK_STENCIL_OP_INCREMENT_AND_WRAP;
        case D3D11_STENCIL_OP_DECR: return VK_STENCIL_OP_DECREMENT_AND_WRAP;
        default: return VK_STENCIL_OP_KEEP;
        }
    };
    return {op(d.StencilFailOp), op(d.StencilPassOp), op(d.StencilDepthFailOp), compareOp(d.StencilFunc), all.StencilReadMask, all.StencilWriteMask, 0};
}

}  // namespace

BlendState::BlendState(Device* device, const D3D11_BLEND_DESC1& d) : Child(device), desc(d) {
    for (int i = 0; i < 8; i++) {
        auto& from = d.RenderTarget[d.IndependentBlendEnable ? i : 0];
        auto& to = targets[i];
        to.blendEnable = from.BlendEnable;
        to.colorWriteMask = from.RenderTargetWriteMask & 15;
        if (!from.BlendEnable) continue;
        to.srcColorBlendFactor = factor(from.SrcBlend, false);
        to.dstColorBlendFactor = factor(from.DestBlend, false);
        to.colorBlendOp = VkBlendOp(std::clamp<int>(from.BlendOp, 1, 5) - 1);
        to.srcAlphaBlendFactor = factor(from.SrcBlendAlpha, true);
        to.dstAlphaBlendFactor = factor(from.DestBlendAlpha, true);
        to.alphaBlendOp = VkBlendOp(std::clamp<int>(from.BlendOpAlpha, 1, 5) - 1);
        for (auto f : {to.srcColorBlendFactor, to.dstColorBlendFactor, to.srcAlphaBlendFactor, to.dstAlphaBlendFactor})
            if (i == 0) dualSource |= f >= VK_BLEND_FACTOR_SRC1_COLOR && f <= VK_BLEND_FACTOR_ONE_MINUS_SRC1_ALPHA;
    }
}

void BlendState::GetDesc(D3D11_BLEND_DESC* out) {
    out->AlphaToCoverageEnable = desc.AlphaToCoverageEnable;
    out->IndependentBlendEnable = desc.IndependentBlendEnable;
    for (int i = 0; i < 8; i++) {
        auto& t = desc.RenderTarget[i];
        out->RenderTarget[i] = {t.BlendEnable, t.SrcBlend, t.DestBlend, t.BlendOp, t.SrcBlendAlpha, t.DestBlendAlpha, t.BlendOpAlpha, t.RenderTargetWriteMask};
    }
}

DepthState::DepthState(Device* device, const D3D11_DEPTH_STENCIL_DESC& d) : Child(device), desc(d) {
    compare = compareOp(d.DepthFunc);
    front = stencil(d.FrontFace, d);
    back = stencil(d.BackFace, d);
}

SamplerState::~SamplerState() {
    if (handle)
        gpu.later([gpu = &gpu, handle = handle, halving = halving] {
            gpu->vk.DestroySampler(gpu->device, handle, nullptr);
            if (halving) gpu->vk.DestroySampler(gpu->device, halving, nullptr);
        });
}

bool SamplerState::create() {
    auto address = [&](D3D11_TEXTURE_ADDRESS_MODE m) {
        switch (m) {
        case D3D11_TEXTURE_ADDRESS_MIRROR: return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
        case D3D11_TEXTURE_ADDRESS_CLAMP: return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        case D3D11_TEXTURE_ADDRESS_BORDER: return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
        case D3D11_TEXTURE_ADDRESS_MIRROR_ONCE:
            return gpu.caps.mirrorClamp ? VK_SAMPLER_ADDRESS_MODE_MIRROR_CLAMP_TO_EDGE : VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
        default: return VK_SAMPLER_ADDRESS_MODE_REPEAT;
        }
    };
    uint32_t filter = desc.Filter;
    VkSamplerCreateInfo info = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    bool anisotropic = (filter & D3D11_ANISOTROPIC_FILTERING_BIT) && gpu.caps.features.samplerAnisotropy;
    info.minFilter = filter >> 4 & 1 ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
    info.magFilter = filter >> 2 & 1 ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
    info.mipmapMode = filter & 1 ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
    info.addressModeU = address(desc.AddressU);
    info.addressModeV = address(desc.AddressV);
    info.addressModeW = address(desc.AddressW);
    float bias = gpu.caps.properties.limits.maxSamplerLodBias;
    info.mipLodBias = std::clamp(desc.MipLODBias, -bias, bias);
    info.anisotropyEnable = anisotropic;
    info.maxAnisotropy = std::clamp(float(desc.MaxAnisotropy), 1.f, gpu.caps.properties.limits.maxSamplerAnisotropy);
    uint32_t reduction = filter >> 7 & 3;
    info.compareEnable = reduction == D3D11_FILTER_REDUCTION_TYPE_COMPARISON;
    info.compareOp = compareOp(desc.ComparisonFunc);
    info.minLod = desc.MinLOD;
    info.maxLod = std::max(desc.MaxLOD, desc.MinLOD);
    VkSamplerReductionModeCreateInfo mode = {VK_STRUCTURE_TYPE_SAMPLER_REDUCTION_MODE_CREATE_INFO};
    if (reduction >= 2 && gpu.caps.samplerMinMax) {
        mode.reductionMode = reduction == 2 ? VK_SAMPLER_REDUCTION_MODE_MIN : VK_SAMPLER_REDUCTION_MODE_MAX;
        info.pNext = &mode;
    }
    VkSamplerCustomBorderColorCreateInfoEXT border = {VK_STRUCTURE_TYPE_SAMPLER_CUSTOM_BORDER_COLOR_CREATE_INFO_EXT};
    const float* c = desc.BorderColor;
    bool bordered = false;
    for (auto m : {info.addressModeU, info.addressModeV, info.addressModeW}) bordered |= m == VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    if (bordered) {
        bool black = !c[0] && !c[1] && !c[2], white = c[0] == 1 && c[1] == 1 && c[2] == 1;
        if (black && c[3] == 0) info.borderColor = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
        else if (black && c[3] == 1) info.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK;
        else if (white && c[3] == 1) info.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;
        else if (gpu.caps.customBorder) {
            info.borderColor = VK_BORDER_COLOR_FLOAT_CUSTOM_EXT;
            memcpy(border.customBorderColor.float32, c, 16);
            border.pNext = info.pNext;
            info.pNext = &border;
        } else {
            info.borderColor = c[0] + c[1] + c[2] > 1.5f ? VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE
                               : c[3] < 0.5f ? VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK : VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK;
        }
    }
    if (gpu.vk.CreateSampler(gpu.device, &info, nullptr, &handle) != VK_SUCCESS) return false;
    if (info.minFilter == VK_FILTER_LINEAR && info.magFilter == VK_FILTER_LINEAR && !reduction && info.minLod <= 0) {
        info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        info.mipLodBias = -std::min(0.5f, bias);
        info.minLod = 0;
        info.maxLod = 1;
        if (gpu.vk.CreateSampler(gpu.device, &info, nullptr, &halving) != VK_SUCCESS) halving = VK_NULL_HANDLE;
    }
    return true;
}

// ================ Shaders ================

std::string wordsOf(const std::vector<VertexElement>& elements) {
    std::string out;
    for (auto& e : elements) {
        uint32_t words[] = {e.reg, e.slot, e.offset, uint32_t(e.format), e.divisor, e.instanced};
        out.append(reinterpret_cast<const char*>(words), sizeof words);
    }
    return out;
}

bool elementsFrom(std::string_view text, std::vector<VertexElement>& out) {
    uint32_t words[6];
    for (; text.size() >= sizeof words; text.remove_prefix(sizeof words)) {
        memcpy(words, text.data(), sizeof words);
        if (words[0] >= 32 || words[1] >= 32) return false;
        out.push_back({words[0], words[1], words[2], VkFormat(words[3]), words[4], words[5] != 0});
    }
    return text.empty();
}

ShaderCode::ShaderCode(Gpu& gpu, Translated translated) : gpu(gpu), info(std::move(translated)) {}

ShaderCode::~ShaderCode() {
    for (auto p : libraries)
        if (p) gpu.vk.DestroyPipeline(gpu.device, p, nullptr);
    if (computeLayout) gpu.vk.DestroyPipelineLayout(gpu.device, computeLayout, nullptr);
}

bool ShaderCode::create() {
    static const VkShaderStageFlagBits stages[] = {
        VK_SHADER_STAGE_VERTEX_BIT, VK_SHADER_STAGE_FRAGMENT_BIT, VK_SHADER_STAGE_GEOMETRY_BIT,
        VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT, VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT, VK_SHADER_STAGE_COMPUTE_BIT,
    };
    static const VkDescriptorType types[] = {
        VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, VK_DESCRIPTOR_TYPE_SAMPLER, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
        VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
        VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
    };
    // A chip knows only so many places that move, for all shaders of a pipeline together. Those that draw
    // most of what there is share them; the numbers a shader is given first are the ones that change.
    const uint32_t most = std::min(gpu.caps.properties.limits.maxDescriptorSetUniformBuffersDynamic, 16u) / 2;
    const bool moves = info.stage == Stage::Vertex || info.stage == Stage::Pixel || info.stage == Stage::Compute;
    for (auto& b : info.bindings) {
        kinds.push_back(types[int(b.kind)]);
        opens |= b.kind >= Binding::Kind::RwTexture;
        if (b.kind != Binding::Kind::Constants) continue;
        constants.push_back(uint8_t(kinds.size() - 1));
        if (moves && moving < most) kinds.back() = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, moving++;
    }
    layout = gpu.setLayout(VkShaderStageFlags(stages[int(info.stage)]), kinds);
    return layout;
}

bool ShaderCode::begin(uint8_t library) {
    Guard guard(libraryLock);
    auto& state = libraryState[library];
    while (state == Progress::Working) SleepConditionVariableSRW(&libraryReady, libraryLock.native(), INFINITE, 0);
    if (state == Progress::Done) return false;
    state = Progress::Working;
    return true;
}

std::vector<uint32_t> ShaderCode::words(uint32_t* reads) {
    Guard guard(wordsLock_);
    if (!info.code.empty()) {
        packed_ = packed(optimise(info.code, reads_));
        info.code = {};
    }
    if (reads) *reads = reads_;
    return unpacked(packed_);
}

const Terms& ShaderCode::terms() {
    Guard guard(termsLock_);
    if (!terms_) terms_ = std::make_unique<const Terms>(takenApart(words()));
    return *terms_;
}

}  // namespace gd
