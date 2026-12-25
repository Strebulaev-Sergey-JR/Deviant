// Records for Vulkan what Direct3D is asked to do. Everything here runs on one thread.
//
// Images stay in one layout, and what depends on what is followed by numbers instead: every resource
// remembers in which stretch between two barriers it was last read and written. A phone's graphics
// chip draws tile by tile, so a pass is left only when it has to be: clears wait for the pass they
// belong to, and updates of what the pass has not touched go ahead of it.
#pragma once
#include "pipeline.h"
#include "query.h"
#include "store.h"

namespace gd {

struct VertexBuffer {
    Ref<Buffer> buffer;
    uint32_t stride = 0, offset = 0;
    bool operator==(const VertexBuffer& o) const { return buffer == o.buffer.get() && stride == o.stride && offset == o.offset; }
};

struct Constants {
    Ref<Buffer> buffer;
    uint32_t first = 0, count = 4096;  // in registers
    bool operator==(const Constants& o) const { return buffer == o.buffer.get() && first == o.first && count == o.count; }
};

struct ImageRegion {
    uint32_t mip, layer, layers;
    VkOffset3D offset;
    VkExtent3D extent;
};

class Renderer {
public:
    Renderer(Gpu& gpu, Pipelines& pipelines, QueryPools& queries);
    ~Renderer();

    // ---- What is bound ----
    void reset();
    void setShader(Stage stage, ShaderCode* code);
    void setConstants(Stage stage, uint32_t slot, Constants c);
    void setView(Stage stage, uint32_t slot, Srv* view);
    void setSampler(Stage stage, uint32_t slot, SamplerState* sampler);
    void setUav(bool compute, uint32_t slot, Uav* view, uint32_t count);
    void setTargets(const std::array<Ref<Rtv>, 8>& colors, Ref<Dsv> depth);
    void setBlend(BlendState* state, const std::array<float, 4>& factor, uint32_t mask);
    void setDepth(DepthState* state, uint32_t reference);
    void setRaster(RasterState* state);
    void setViewports(uint32_t count, const std::array<D3D11_VIEWPORT, 16>& viewports);
    void setScissors(uint32_t count, const std::array<D3D11_RECT, 16>& rects);
    void setLayout(InputLayout* layout);
    void setVertexBuffer(uint32_t slot, VertexBuffer buffer);
    void setIndexBuffer(Ref<Buffer> buffer, VkIndexType type, uint32_t offset);
    void setTopology(D3D11_PRIMITIVE_TOPOLOGY topology);
    void setStreamTarget(uint32_t slot, Ref<Buffer> buffer, uint32_t offset);

    // ---- What is done ----
    void draw(uint32_t vertices, uint32_t instances, uint32_t firstVertex, uint32_t firstInstance);
    void drawIndexed(uint32_t indices, uint32_t instances, uint32_t firstIndex, int32_t base, uint32_t firstInstance);
    void drawIndirect(Buffer& arguments, uint32_t offset, bool indexed);
    void drawAuto();
    void dispatch(uint32_t x, uint32_t y, uint32_t z);
    void dispatchIndirect(Buffer& arguments, uint32_t offset);

    void rename(Buffer& buffer, const Slice& slice);
    void updateBuffer(Buffer& buffer, uint32_t offset, uint32_t size, const Staging& from);
    void updateImage(Image& image, const ImageRegion& to, const Staging& from, uint32_t rowPitch, uint32_t slicePitch);
    void copyBuffer(Buffer& to, uint32_t toOffset, Buffer& from, uint32_t fromOffset, uint32_t size);
    void copyImage(Image& to, uint32_t toMip, uint32_t toLayer, VkOffset3D at, Image& from, uint32_t fromMip, uint32_t fromLayer, VkOffset3D start, VkExtent3D size);
    void copyCount(Buffer& to, uint32_t offset, Uav& from);
    void resolve(Image& to, uint32_t toMip, uint32_t toLayer, Image& from, uint32_t fromMip, uint32_t fromLayer, VkFormat format);
    // With another size or format, which the chip changes on the way.
    void blit(Image& to, uint32_t toMip, uint32_t toLayer, const VkOffset3D at[2], Image& from, uint32_t fromMip, uint32_t fromLayer, const VkOffset3D of[2], bool smooth);
    void clearColor(Rtv& view, const std::array<float, 4>& color, const std::vector<VkRect2D>* rects);
    void clearDepth(Dsv& view, VkImageAspectFlags aspects, float depth, uint8_t stencil, const std::vector<VkRect2D>* rects);
    void clearUav(Uav& view, const std::array<uint32_t, 4>& bits, bool fraction);
    void generateMips(Srv& view);

    void beginQuery(Query& query);
    void endQuery(Query& query);

    // Sends off what was recorded. [wait] and [signal] are for the picture on the screen.
    void submit(VkSemaphore wait = VK_NULL_HANDLE, VkSemaphore signal = VK_NULL_HANDLE);
    // The same, unless there is nothing to send.
    void flush();
    // All of the game's frame has been sent off.
    void frameEnds();
    // For a swap chain: the commands, outside of any pass and after everything that writes [image].
    VkCommandBuffer forPresent(Image& image) { return prepareTransfer({&image}, {}); }

    Gpu& gpu;

private:
    friend class Store;
    static constexpr uint32_t GRAPHICS = 5;

    struct StageState {
        Ref<ShaderCode> code;
        Constants constants[14];
        Ref<Srv> views[128];
        Ref<SamplerState> samplers[16];
        bool dirty = true;
    };
    struct PendingClear {
        Ref<View> view;
        VkImageAspectFlags aspects;
        VkClearValue value;
    };

    VkCommandBuffer commands();
    void use(Resource& r, bool write);
    // Has the store bring back what is about to be used, and an image made anew for its latest views.
    void need(Resource& r, Want want);
    void remake(Image& image);
    void needTargets();
    // The same for a texture that a shader looks at.
    void needSampled(Resource& r, const StageState& s, const Binding& b, Stage stage);
    // Whether what is drawn now is drawn anew many times a second, so that nothing of it lasts.
    bool fleeting() const;
    bool conflicts(const Resource& r, bool write) const;
    // Makes everything done so far visible to what follows.
    void barrier();
    // Before work outside a pass that reads and writes these. Null when there is no memory for them.
    VkCommandBuffer prepareTransfer(std::initializer_list<Resource*> reads, std::initializer_list<Resource*> writes);
    VkCommandBuffer prepare(std::initializer_list<Resource*> reads, std::initializer_list<Resource*> writes);

    bool prepareDraw(bool indexed);
    bool prepareDispatch();
    // Looks at everything a stage has bound; true when a barrier must come first.
    bool stageConflicts(Stage stage, bool mark);
    bool drawConflicts(bool mark);
    void beginPass();
    void endPass();
    void flushClears(const Resource* only = nullptr);
    void clearAlone(const PendingClear& clear);
    bool attached(const View& view) const;
    Pipeline* choosePipeline();
    void bindDescriptors(Stage stage, VkPipelineLayout layout, uint32_t set, VkPipelineBindPoint point, VkShaderStageFlags push);
    VkDescriptorSet allocateSet(VkDescriptorSetLayout layout);
    void beginStreams();
    void endStreams();
    void startQueries();
    void stopQueries();
    void stopCount(size_t index);
    static VkClearColorValue clearValue(const Format& format, const std::array<float, 4>& color);
    void setState();
    VkImageView missingImage(Dim dim, uint8_t returnType);
    VkBufferView missingTexels(uint8_t returnType);
    void betweenCopies(VkCommandBuffer c);

    Pipelines& pipelines_;
    QueryPools& queryPools_;
    // How long the chip was at work on each submission, for the report.
    struct Work {
        uint64_t submission;
        QueryPools::Shared from, to;
    };
    std::deque<Work> work_;
    QueryPools::Shared workFrom_;
    uint64_t workEnd_ = 0;
    void measureWork();
    bool timeOf(const QueryPools::Shared& slot, uint64_t& ticks) const;
    // Every so often a frame is measured pass by pass. The chip empties itself before and after each
    // pass of such a frame, so this one frame takes a little longer.
    struct PassTime {
        std::string what;
        uint32_t draws = 0;
        bool depthUsed = false;
        QueryPools::Shared from, to;
    };
    std::vector<PassTime> timed_;
    uint64_t timedIn_ = 0;
    uint32_t timedPeriod_ = 0;
    bool timing_ = false;
    QueryPools::Shared stamp();
    void tellPasses();

    // ---- Recording ----
    std::deque<Gpu::CommandPool> pools_;
    VkCommandBuffer commands_ = VK_NULL_HANDLE;
    uint64_t stretch_ = 1, pass_ = 0;
    VkPipelineStageFlags2 doneStages_ = 0;
    uint32_t passes_ = 0;   // since the last submission
    bool submitting_ = false;

    // ---- What is bound ----
    StageState stages_[STAGES];
    Ref<Uav> uavs_[2][64];
    std::array<Ref<Rtv>, 8> colors_;
    Ref<Dsv> depth_;
    Ref<BlendState> blend_;
    std::array<float, 4> factor_ = {1, 1, 1, 1};
    uint32_t sampleMask_ = ~0u;
    Ref<DepthState> depthState_;
    uint32_t stencilReference_ = 0;
    Ref<RasterState> raster_;
    uint32_t viewportCount_ = 0, scissorCount_ = 0;
    std::array<D3D11_VIEWPORT, 16> viewports_ = {};
    std::array<D3D11_RECT, 16> scissors_ = {};
    Ref<InputLayout> layout_;
    VertexBuffer vertexBuffers_[32];
    Ref<Buffer> indexBuffer_;
    VkIndexType indexType_ = VK_INDEX_TYPE_UINT16;
    uint32_t indexOffset_ = 0;
    D3D11_PRIMITIVE_TOPOLOGY topology_ = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
    struct StreamTarget {
        Ref<Buffer> buffer;
        uint32_t offset = 0;
        bool fresh = false;   // starts at [offset] rather than where the last draw ended
    } streams_[4];

    // ---- What changed since the last draw ----
    enum : uint32_t {
        TARGETS = 1, PIPELINE = 2, VIEWPORTS = 4, RASTER = 8, DEPTH = 16, FACTOR = 32, VERTICES = 64, INDICES = 128, TOPOLOGY = 256,
        ALL = 511,
    };
    uint32_t dirty_ = ALL;
    bool look_ = true;             // whether resources have to be looked at again for conflicts
    bool inPass_ = false, streaming_ = false;
    bool depthActs_ = false;       // whether depth or stencil has a part in what is drawn
    // What the pass draws into, which outlasts a game's setting other targets and these again.
    std::array<Ref<Rtv>, 8> passColors_;
    Ref<Dsv> passDepth_;
    uint32_t passSamples_ = 1;
    Pipeline* pipeline_ = nullptr;
    VkPipeline bound_ = VK_NULL_HANDLE;
    VkPipelineLayout boundLayout_ = VK_NULL_HANDLE;
    bool computeBound_ = false;
    std::array<uint32_t, STAGES * 4> pushed_ = {};
    std::vector<PendingClear> clears_;

    std::vector<Ref<Query>> active_;
    // What the chip counts just now: Vulkan has only one count of a kind at a time.
    struct Count {
        QueryPools::Kind kind;
        uint32_t stream;
        QueryPools::Shared slot;
    };
    std::vector<Count> counts_;
    bool startCounts_ = false;

    // ---- Descriptors ----
    struct SetPool {
        VkDescriptorPool pool;
        uint64_t submission;
    };
    std::deque<SetPool> setPools_;
    VkDescriptorPool setPool_ = VK_NULL_HANDLE;

    // ---- In place of what a game leaves unbound ----
    VkBuffer zeros_ = VK_NULL_HANDLE;
    Memory zerosMemory_;
    static constexpr VkDeviceSize ZEROS = 65536;
    VkSampler plainSampler_ = VK_NULL_HANDLE;
    struct Missing {
        VkImage image = VK_NULL_HANDLE;
        Memory memory;
        VkImageView view = VK_NULL_HANDLE;
    };
    std::map<uint32_t, Missing> missing_;
    std::map<uint32_t, VkBufferView> missingTexels_;
};

}  // namespace gd
