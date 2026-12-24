// Vulkan pipelines, made from what Direct3D sets piece by piece.
#pragma once
#include "state.h"

#include <array>
#include <type_traits>
#include <unordered_map>

namespace gd {

// Threads that make pipelines while the game goes on.
class Workers {
public:
    Workers();
    ~Workers();
    // [urgent] work goes before the rest.
    void add(std::function<void()> work, bool urgent);

private:
    static DWORD WINAPI thread(void* self);
    void loop();

    Mutex lock_;
    CONDITION_VARIABLE more_ = CONDITION_VARIABLE_INIT;
    std::deque<std::function<void()>> work_;
    bool ending_ = false;
    std::vector<HANDLE> threads_;
};

struct GraphicsKey {
    ShaderCode* stages[5];  // by Stage
    InputLayout* layout;
    BlendState* blend;
    uint32_t sampleMask;
    VkFormat colors[8];
    VkFormat depth;
    uint8_t samples;
    uint8_t topology;       // 0 points, 1 lines, 2 triangles, 3 patches
    uint8_t patchSize;
    uint8_t raster;         // bits below
    uint32_t unused;

    enum : uint8_t { Wireframe = 1, NoDepthClip = 2 };
    bool operator==(const GraphicsKey& o) const { return !memcmp(this, &o, sizeof *this); }
};
static_assert(std::has_unique_object_representations_v<GraphicsKey>);

struct Pipeline {
    std::atomic<VkPipeline> handle = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkPipeline linked = VK_NULL_HANDLE;  // put together in haste, used until the better one is there
};

class Pipelines {
public:
    explicit Pipelines(Gpu& gpu);
    ~Pipelines();

    // For the recording thread. Null when the driver refuses.
    Pipeline* graphics(const GraphicsKey& key);
    VkPipeline compute(ShaderCode& code);
    // Starts on what a new shader will need, before it is drawn with.
    void prepare(ShaderCode& code);

private:
    struct Hash {
        size_t operator()(const GraphicsKey& k) const { return size_t(hashBytes(&k, sizeof k).lo); }
    };
    struct Parts;
    VkPipelineLayout layout(ShaderCode* const stages[5], bool independent);
    VkPipeline whole(const GraphicsKey& key, VkPipelineLayout layout);
    VkPipeline link(const GraphicsKey& key, VkPipelineLayout layout);
    VkPipeline vertexInput(const GraphicsKey& key);
    VkPipeline output(const GraphicsKey& key);
    VkPipeline library(ShaderCode& code, uint8_t raster);
    void makeLibrary(ShaderCode& code, uint8_t raster);
    VkPipeline makeCompute(ShaderCode& code);
    bool linkable(const GraphicsKey& key) const;

    Gpu& gpu_;
    std::unique_ptr<Workers> workers_ = std::make_unique<Workers>();
    std::unordered_map<GraphicsKey, std::unique_ptr<Pipeline>, Hash> graphics_;
    Mutex layoutLock_;
    std::map<std::array<uint64_t, 6>, VkPipelineLayout> layouts_;
    VkDescriptorSetLayout empty_ = VK_NULL_HANDLE;
    std::map<std::vector<uint32_t>, VkPipeline> inputs_, outputs_;
    VkPipeline noPixels_ = VK_NULL_HANDLE;
};

}  // namespace gd
