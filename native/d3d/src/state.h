// Blending, depth, rasterizer, sampler and vertex layout, and shaders.
#pragma once
#include "optimise.h"
#include "resource.h"
#include "translate.h"

namespace gd {

class BlendState final : public Child<ID3D11BlendState1> {
public:
    BlendState(Device* device, const D3D11_BLEND_DESC1& desc);
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override { return answer<ID3D11BlendState1, ID3D11BlendState, ID3D11DeviceChild>(this, iid, out); }
    void STDMETHODCALLTYPE GetDesc(D3D11_BLEND_DESC* out) override;
    void STDMETHODCALLTYPE GetDesc1(D3D11_BLEND_DESC1* out) override { *out = desc; }

    D3D11_BLEND_DESC1 desc;
    VkPipelineColorBlendAttachmentState targets[8] = {};
    bool dualSource = false;
};

class DepthState final : public Child<ID3D11DepthStencilState> {
public:
    DepthState(Device* device, const D3D11_DEPTH_STENCIL_DESC& desc);
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override { return answer<ID3D11DepthStencilState, ID3D11DeviceChild>(this, iid, out); }
    void STDMETHODCALLTYPE GetDesc(D3D11_DEPTH_STENCIL_DESC* out) override { *out = desc; }

    D3D11_DEPTH_STENCIL_DESC desc;
    VkCompareOp compare;
    VkStencilOpState front, back;
};

class RasterState final : public Child<ID3D11RasterizerState2> {
public:
    RasterState(Device* device, const D3D11_RASTERIZER_DESC2& desc) : Child(device), desc(desc) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        return answer<ID3D11RasterizerState2, ID3D11RasterizerState1, ID3D11RasterizerState, ID3D11DeviceChild>(this, iid, out);
    }
    void STDMETHODCALLTYPE GetDesc(D3D11_RASTERIZER_DESC* out) override { memcpy(out, &desc, sizeof *out); }
    void STDMETHODCALLTYPE GetDesc1(D3D11_RASTERIZER_DESC1* out) override { memcpy(out, &desc, sizeof *out); }
    void STDMETHODCALLTYPE GetDesc2(D3D11_RASTERIZER_DESC2* out) override { *out = desc; }

    D3D11_RASTERIZER_DESC2 desc;
};

class SamplerState final : public Child<ID3D11SamplerState> {
public:
    SamplerState(Device* device, Gpu& gpu, const D3D11_SAMPLER_DESC& desc) : Child(device), gpu(gpu), desc(desc) {}
    ~SamplerState() override;
    bool create();
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override { return answer<ID3D11SamplerState, ID3D11DeviceChild>(this, iid, out); }
    void STDMETHODCALLTYPE GetDesc(D3D11_SAMPLER_DESC* out) override { *out = desc; }

    Gpu& gpu;
    D3D11_SAMPLER_DESC desc;
    VkSampler handle = VK_NULL_HANDLE;
    // For textures that have a mip more than the game knows of: it is taken where at least two texels fall on a
    // pixel each way, and all others look the same as with the first. Null where it would not do.
    VkSampler halving = VK_NULL_HANDLE;
    const uint64_t serial = gpu.serial(), halvingSerial = gpu.serial();
};

struct VertexElement {
    uint32_t reg, slot, offset;
    VkFormat format;
    uint32_t divisor;  // 0: moves on with each vertex; 1 and more: with so many instances
    bool instanced;
    bool operator==(const VertexElement&) const = default;
};

// By number and not by name, so layouts for different shaders are often one.
std::string wordsOf(const std::vector<VertexElement>& elements);
bool elementsFrom(std::string_view words, std::vector<VertexElement>& out);

class InputLayout final : public Child<ID3D11InputLayout> {
public:
    InputLayout(Device* device, std::vector<VertexElement> elements) : Child(device), elements(std::move(elements)) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override { return answer<ID3D11InputLayout, ID3D11DeviceChild>(this, iid, out); }

    std::vector<VertexElement> elements;
};

class Variants;

enum class Progress : uint8_t { None, Queued, Working, Done };

// What Vulkan needs of a shader. One is kept for the life of the device: games make the same again.
class ShaderCode final : public Counted {
public:
    ShaderCode(Gpu& gpu, Translated translated);
    ~ShaderCode() override;
    bool create();
    // What the driver is given, and which places a pixel shader still reads. Made short the first time it
    // is asked for, which is work for a thread that has the time.
    std::vector<uint32_t> words(uint32_t* reads = nullptr);
    // What it is made of. Worked out the first time as well.
    const Terms& terms();
    // True when the caller has to make this library; otherwise it is there when this returns. What only
    // waits to be made is not waited for.
    bool begin(uint8_t library);

    Gpu& gpu;
    ShaderKey key;                 // the same in every run; nothing for those that cannot be told apart
    Translated info;               // but for the code, which is kept packed
    VkDescriptorSetLayout layout = VK_NULL_HANDLE;
    std::vector<uint8_t> constants;  // which of what it looks at are its numbers
    uint32_t moving = 0;             // the first so many of them are told where they are when they are bound
    std::vector<VkDescriptorType> kinds;
    bool opens = false;              // whether it has any that it can write to
    std::vector<uint8_t> bytes;    // the game's own, where a variant may be asked for
    Ref<ShaderCode> dualSource;    // writes both inputs of blending
    // Ready-made halves of pipelines: before the rasterizer one for each way it may be set.
    Mutex libraryLock;
    CONDITION_VARIABLE libraryReady = CONDITION_VARIABLE_INIT;
    VkPipeline libraries[4] = {};
    Progress libraryState[4] = {};
    std::unique_ptr<Variants> variants;   // of a pixel shader, once it is drawn with
    // Of a compute shader: the whole pipeline.
    VkPipelineLayout computeLayout = VK_NULL_HANDLE;

private:
    Mutex wordsLock_;
    std::vector<uint8_t> packed_;
    uint32_t reads_ = ~0u;
    Mutex termsLock_;
    std::unique_ptr<const Terms> terms_;
};

template <class Interface>
class Shader final : public Child<Interface> {
public:
    Shader(Device* device, Ref<ShaderCode> code) : Child<Interface>(device), code(std::move(code)) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override { return answer<Interface, ID3D11DeviceChild>(this, iid, out); }

    Ref<ShaderCode> code;
};

VkCompareOp compareOp(D3D11_COMPARISON_FUNC func);

}  // namespace gd
