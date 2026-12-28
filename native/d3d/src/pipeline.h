// Vulkan pipelines, made from what Direct3D sets piece by piece.
#pragma once
#include "diary.h"
#include "state.h"

#include <array>
#include <type_traits>
#include <unordered_map>

namespace gd {

enum class Haste : uint8_t {
    Now,    // somebody waits for it
    Soon,   // something works without it, but not as well
    Idle,   // may never be asked for
};

// Threads that make shaders and pipelines while the game goes on.
class Workers {
public:
    // [quiet] is called now and then after some work was done, when there is no more for the moment.
    explicit Workers(std::function<void()> quiet);
    ~Workers();
    void add(std::function<void()> work, Haste haste);
    // What has begun is finished, and the rest is left.
    void end();

private:
    static DWORD WINAPI thread(void* self);
    void loop();

    static constexpr DWORD QUIET_AFTER = 3'000;

    Mutex lock_;
    CONDITION_VARIABLE more_ = CONDITION_VARIABLE_INIT;
    std::deque<std::function<void()>> work_[3];
    const std::function<void()> quiet_;
    bool ending_ = false, worked_ = false;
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
    uint32_t textures;      // of the pixel shader, see Wanted

    enum : uint8_t { Wireframe = 1, NoDepthClip = 2 };
    bool operator==(const GraphicsKey& o) const { return !memcmp(this, &o, sizeof *this); }
};
static_assert(std::has_unique_object_representations_v<GraphicsKey>);

// What a pipeline is given and in what order. Sets stay bound for the next pipeline as far as both
// orders begin alike.
struct PipelineLayout {
    VkPipelineLayout handle = VK_NULL_HANDLE;
    std::array<VkDescriptorSetLayout, 5> sets = {};
    bool independent = false;  // it goes with halves of pipelines
};

struct Pipeline {
    // Put together in haste out of halves, until the one made as a whole is there.
    std::atomic<VkPipeline> handle = VK_NULL_HANDLE;
    const PipelineLayout* layout = nullptr;
    Progress whole = Progress::None;
    // For the recording thread: whether the game wanted it today, and whether there is none to be had.
    bool asked = false, refused = false;
};

// Whether a texture of this format holds colours and nothing else, none of them more than one and none that
// half a number would not keep. Those that may hold places, ways or depths are not.
bool holdsColours(VkFormat format);

class Pipelines {
public:
    Pipelines(Gpu& gpu, Device& device);
    ~Pipelines();

    // For the recording thread. Null when the driver refuses.
    Pipeline* graphics(const GraphicsKey& key);
    VkPipeline compute(ShaderCode& code);
    // For what there is something else for: null until it is ready, which it is made in the meantime.
    Pipeline* whenReady(const GraphicsKey& key);
    // Starts on what a new shader will need, before it is drawn with: on the pipelines it was in the last
    // times, or on its half of one.
    void prepare(ShaderCode& code);
    // Only the first. False when no earlier run had a pipeline with this shader.
    bool expects(ShaderCode& code);
    // The threads stop.
    void end() { workers_->end(); }

    // What was asked for in earlier runs.
    const std::shared_ptr<Diary> diary = Diary::open();
    // Work on shaders that nobody should wait for.
    void add(std::function<void()> work, Haste haste) { workers_->add(std::move(work), haste); }

private:
    struct Hash {
        size_t operator()(const GraphicsKey& k) const { return size_t(hashBytes(&k, sizeof k).lo); }
    };
    struct KeyHash {
        size_t operator()(const ShaderKey& k) const { return size_t(k.lo); }
    };
    struct Parts;
    // A pipeline of an earlier run, waiting for its shaders to be made.
    struct Expected {
        std::string entry;
        uint32_t missing;
    };
    const PipelineLayout* layout(ShaderCode* const stages[5], bool independent);
    VkPipeline whole(const GraphicsKey& key, VkPipelineLayout layout, bool& fromCache);
    VkPipeline link(const GraphicsKey& key, VkPipelineLayout layout);
    VkPipeline vertexInput(const GraphicsKey& key);
    VkPipeline output(const GraphicsKey& key);
    VkPipeline library(ShaderCode& code, uint8_t raster);
    VkPipeline beforePixels(const GraphicsKey& key);
    Pipeline* hurry(const GraphicsKey& key, Pipeline& p);
    void queueWhole(const GraphicsKey& key, Pipeline& p, Haste haste);
    void makeWhole(const GraphicsKey& key, Pipeline& p, bool known = false);
    void forgotten();
    void write(const GraphicsKey& key);
    bool readKey(const std::string& entry, GraphicsKey& key);
    void queueHalf(ShaderCode& code);
    // Writes down what there is to know for the next run.
    void keep();
    void makeLibrary(ShaderCode& code, uint8_t raster);
    void makeCompute(ShaderCode& code);
    bool linkable(const GraphicsKey& key) const;

    Gpu& gpu_;
    Device& device_;
    std::atomic<uint32_t> asked_ = 0, ready_ = 0, told_ = 0;
    std::unique_ptr<Workers> workers_;
    Mutex tableLock_;                    // of the pipelines and how far they are
    CONDITION_VARIABLE wholeReady_ = CONDITION_VARIABLE_INIT;
    std::unordered_map<GraphicsKey, std::unique_ptr<Pipeline>, Hash> graphics_;
    Mutex expectedLock_;
    std::vector<Expected> expected_;
    std::unordered_map<ShaderKey, std::vector<uint32_t>, KeyHash> expecting_;   // by shader, which of these
    std::unordered_map<ShaderKey, ShaderCode*, KeyHash> met_;                   // of those that are in one
    bool cold_ = false;                  // the driver has forgotten what it made of them
    Mutex layoutLock_;
    std::map<std::array<uint64_t, 6>, PipelineLayout> layouts_;
    VkDescriptorSetLayout empty_ = VK_NULL_HANDLE;
    std::map<std::vector<uint32_t>, VkPipeline> inputs_, outputs_;
    std::map<std::array<uint64_t, 5>, VkPipeline> before_;
    VkPipeline noPixels_ = VK_NULL_HANDLE;
};

}  // namespace gd
