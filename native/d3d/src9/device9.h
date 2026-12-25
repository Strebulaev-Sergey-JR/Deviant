// A device of Direct3D 9, on top of the engine that draws for Direct3D 11.
#pragma once
#include "state9.h"

#include <map>
#include <string>

namespace gd {

// What was made for a few words of state.
template <class T>
class Known9 {
public:
    using Key = std::array<uint32_t, 4>;
    // Null when there is none yet; whatever is put there stays.
    Ref<T>& operator[](const Key& key) {
        if (count_ * 2 >= places_.size()) grow();
        Place& p = find(places_, key);
        if (!std::exchange(p.taken, true)) {
            p.key = key;
            count_++;
        }
        return p.made;
    }

private:
    struct Place {
        Key key = {};
        bool taken = false;
        Ref<T> made;
    };
    static Place& find(std::vector<Place>& in, const Key& key) {
        uint64_t mixed = (key[0] | uint64_t(key[1]) << 32) * 0x9E3779B97F4A7C15 ^ (key[2] | uint64_t(key[3]) << 32) * 0xC2B2AE3D27D4EB4F;
        for (size_t i = size_t(mixed ^ mixed >> 32);; i++) {
            Place& p = in[i & (in.size() - 1)];
            if (!p.taken || p.key == key) return p;
        }
    }
    void grow() {
        std::vector<Place> more(std::max<size_t>(places_.size() * 2, 64));
        for (auto& p : places_)
            if (p.taken) find(more, p.key) = std::move(p);
        places_ = std::move(more);
    }
    std::vector<Place> places_;
    size_t count_ = 0;
};

class Direct3D9;
class SwapChain9;

class Device9 final : public IDirect3DDevice9Ex {
public:
    Device9(Direct3D9* parent, Device* engine, const D3DDEVICE_CREATION_PARAMETERS& made, bool extended);
    ~Device9();
    HRESULT create(D3DPRESENT_PARAMETERS* parameters);

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override;
    ULONG STDMETHODCALLTYPE AddRef() override { return refs_.fetch_add(1, std::memory_order_relaxed) + 1; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG n = refs_.fetch_sub(1, std::memory_order_acq_rel) - 1;
        if (n == 0) delete this;
        return n;
    }
    HRESULT STDMETHODCALLTYPE TestCooperativeLevel() override;
    UINT STDMETHODCALLTYPE GetAvailableTextureMem() override;
    HRESULT STDMETHODCALLTYPE EvictManagedResources() override;
    HRESULT STDMETHODCALLTYPE GetDirect3D(IDirect3D9** d3d9) override;
    HRESULT STDMETHODCALLTYPE GetDeviceCaps(D3DCAPS9* caps) override;
    HRESULT STDMETHODCALLTYPE GetDisplayMode(UINT swapchain_idx, D3DDISPLAYMODE* mode) override;
    HRESULT STDMETHODCALLTYPE GetCreationParameters(D3DDEVICE_CREATION_PARAMETERS* parameters) override;
    HRESULT STDMETHODCALLTYPE SetCursorProperties(UINT hotspot_x, UINT hotspot_y, IDirect3DSurface9* bitmap) override;
    void STDMETHODCALLTYPE SetCursorPosition(int x, int y, DWORD flags) override;
    WINBOOL STDMETHODCALLTYPE ShowCursor(WINBOOL show) override;
    HRESULT STDMETHODCALLTYPE CreateAdditionalSwapChain(D3DPRESENT_PARAMETERS* parameters, IDirect3DSwapChain9** swapchain) override;
    HRESULT STDMETHODCALLTYPE GetSwapChain(UINT swapchain_idx, IDirect3DSwapChain9** swapchain) override;
    UINT STDMETHODCALLTYPE GetNumberOfSwapChains() override;
    HRESULT STDMETHODCALLTYPE Reset(D3DPRESENT_PARAMETERS* parameters) override;
    HRESULT STDMETHODCALLTYPE Present(const RECT* src_rect, const RECT* dst_rect, HWND dst_window_override, const RGNDATA* dirty_region) override;
    HRESULT STDMETHODCALLTYPE GetBackBuffer(UINT swapchain_idx, UINT backbuffer_idx, D3DBACKBUFFER_TYPE backbuffer_type, IDirect3DSurface9** backbuffer) override;
    HRESULT STDMETHODCALLTYPE GetRasterStatus(UINT swapchain_idx, D3DRASTER_STATUS* raster_status) override;
    HRESULT STDMETHODCALLTYPE SetDialogBoxMode(WINBOOL enable) override;
    void STDMETHODCALLTYPE SetGammaRamp(UINT swapchain_idx, DWORD flags, const D3DGAMMARAMP* ramp) override;
    void STDMETHODCALLTYPE GetGammaRamp(UINT swapchain_idx, D3DGAMMARAMP* ramp) override;
    HRESULT STDMETHODCALLTYPE CreateTexture(UINT width, UINT height, UINT levels, DWORD usage, D3DFORMAT format, D3DPOOL pool, IDirect3DTexture9** texture, HANDLE* shared_handle) override;
    HRESULT STDMETHODCALLTYPE CreateVolumeTexture(UINT width, UINT height, UINT depth, UINT levels, DWORD usage, D3DFORMAT format, D3DPOOL pool, IDirect3DVolumeTexture9** texture, HANDLE* shared_handle) override;
    HRESULT STDMETHODCALLTYPE CreateCubeTexture(UINT edge_length, UINT levels, DWORD usage, D3DFORMAT format, D3DPOOL pool, IDirect3DCubeTexture9** texture, HANDLE* shared_handle) override;
    HRESULT STDMETHODCALLTYPE CreateVertexBuffer(UINT size, DWORD usage, DWORD fvf, D3DPOOL pool, IDirect3DVertexBuffer9** buffer, HANDLE* shared_handle) override;
    HRESULT STDMETHODCALLTYPE CreateIndexBuffer(UINT size, DWORD usage, D3DFORMAT format, D3DPOOL pool, IDirect3DIndexBuffer9** buffer, HANDLE* shared_handle) override;
    HRESULT STDMETHODCALLTYPE CreateRenderTarget(UINT width, UINT height, D3DFORMAT format, D3DMULTISAMPLE_TYPE multisample_type, DWORD multisample_quality, WINBOOL lockable, IDirect3DSurface9** surface, HANDLE* shared_handle) override;
    HRESULT STDMETHODCALLTYPE CreateDepthStencilSurface(UINT width, UINT height, D3DFORMAT format, D3DMULTISAMPLE_TYPE multisample_type, DWORD multisample_quality, WINBOOL discard, IDirect3DSurface9** surface, HANDLE* shared_handle) override;
    HRESULT STDMETHODCALLTYPE UpdateSurface(IDirect3DSurface9* src_surface, const RECT* src_rect, IDirect3DSurface9* dst_surface, const POINT* dst_point) override;
    HRESULT STDMETHODCALLTYPE UpdateTexture(IDirect3DBaseTexture9* src_texture, IDirect3DBaseTexture9* dst_texture) override;
    HRESULT STDMETHODCALLTYPE GetRenderTargetData(IDirect3DSurface9* render_target, IDirect3DSurface9* dst_surface) override;
    HRESULT STDMETHODCALLTYPE GetFrontBufferData(UINT swapchain_idx, IDirect3DSurface9* dst_surface) override;
    HRESULT STDMETHODCALLTYPE StretchRect(IDirect3DSurface9* src_surface, const RECT* src_rect, IDirect3DSurface9* dst_surface, const RECT* dst_rect, D3DTEXTUREFILTERTYPE filter) override;
    HRESULT STDMETHODCALLTYPE ColorFill(IDirect3DSurface9* surface, const RECT* rect, D3DCOLOR colour) override;
    HRESULT STDMETHODCALLTYPE CreateOffscreenPlainSurface(UINT width, UINT height, D3DFORMAT format, D3DPOOL pool, IDirect3DSurface9** surface, HANDLE* shared_handle) override;
    HRESULT STDMETHODCALLTYPE SetRenderTarget(DWORD idx, IDirect3DSurface9* surface) override;
    HRESULT STDMETHODCALLTYPE GetRenderTarget(DWORD idx, IDirect3DSurface9** surface) override;
    HRESULT STDMETHODCALLTYPE SetDepthStencilSurface(IDirect3DSurface9* depth_stencil) override;
    HRESULT STDMETHODCALLTYPE GetDepthStencilSurface(IDirect3DSurface9** depth_stencil) override;
    HRESULT STDMETHODCALLTYPE BeginScene() override;
    HRESULT STDMETHODCALLTYPE EndScene() override;
    HRESULT STDMETHODCALLTYPE Clear(DWORD rect_count, const D3DRECT* rects, DWORD flags, D3DCOLOR colour, float z, DWORD stencil) override;
    HRESULT STDMETHODCALLTYPE SetTransform(D3DTRANSFORMSTATETYPE state, const D3DMATRIX* matrix) override;
    HRESULT STDMETHODCALLTYPE GetTransform(D3DTRANSFORMSTATETYPE State, D3DMATRIX* matrix) override;
    HRESULT STDMETHODCALLTYPE MultiplyTransform(D3DTRANSFORMSTATETYPE state, const D3DMATRIX* matrix) override;
    HRESULT STDMETHODCALLTYPE SetViewport(const D3DVIEWPORT9* viewport) override;
    HRESULT STDMETHODCALLTYPE GetViewport(D3DVIEWPORT9* viewport) override;
    HRESULT STDMETHODCALLTYPE SetMaterial(const D3DMATERIAL9* material) override;
    HRESULT STDMETHODCALLTYPE GetMaterial(D3DMATERIAL9* material) override;
    HRESULT STDMETHODCALLTYPE SetLight(DWORD idx, const D3DLIGHT9* light) override;
    HRESULT STDMETHODCALLTYPE GetLight(DWORD idx, D3DLIGHT9* light) override;
    HRESULT STDMETHODCALLTYPE LightEnable(DWORD idx, WINBOOL enable) override;
    HRESULT STDMETHODCALLTYPE GetLightEnable(DWORD idx, WINBOOL* enable) override;
    HRESULT STDMETHODCALLTYPE SetClipPlane(DWORD idx, const float* plane) override;
    HRESULT STDMETHODCALLTYPE GetClipPlane(DWORD idx, float* plane) override;
    HRESULT STDMETHODCALLTYPE SetRenderState(D3DRENDERSTATETYPE state, DWORD value) override;
    HRESULT STDMETHODCALLTYPE GetRenderState(D3DRENDERSTATETYPE state, DWORD* value) override;
    HRESULT STDMETHODCALLTYPE CreateStateBlock(D3DSTATEBLOCKTYPE type, IDirect3DStateBlock9** stateblock) override;
    HRESULT STDMETHODCALLTYPE BeginStateBlock() override;
    HRESULT STDMETHODCALLTYPE EndStateBlock(IDirect3DStateBlock9** stateblock) override;
    HRESULT STDMETHODCALLTYPE SetClipStatus(const D3DCLIPSTATUS9* clip_status) override;
    HRESULT STDMETHODCALLTYPE GetClipStatus(D3DCLIPSTATUS9* clip_status) override;
    HRESULT STDMETHODCALLTYPE GetTexture(DWORD stage, IDirect3DBaseTexture9** texture) override;
    HRESULT STDMETHODCALLTYPE SetTexture(DWORD stage, IDirect3DBaseTexture9* texture) override;
    HRESULT STDMETHODCALLTYPE GetTextureStageState(DWORD stage, D3DTEXTURESTAGESTATETYPE state, DWORD* value) override;
    HRESULT STDMETHODCALLTYPE SetTextureStageState(DWORD stage, D3DTEXTURESTAGESTATETYPE state, DWORD value) override;
    HRESULT STDMETHODCALLTYPE GetSamplerState(DWORD sampler_idx, D3DSAMPLERSTATETYPE state, DWORD* value) override;
    HRESULT STDMETHODCALLTYPE SetSamplerState(DWORD sampler_idx, D3DSAMPLERSTATETYPE state, DWORD value) override;
    HRESULT STDMETHODCALLTYPE ValidateDevice(DWORD* pass_count) override;
    HRESULT STDMETHODCALLTYPE SetPaletteEntries(UINT palette_idx, const PALETTEENTRY* entries) override;
    HRESULT STDMETHODCALLTYPE GetPaletteEntries(UINT palette_idx, PALETTEENTRY* entries) override;
    HRESULT STDMETHODCALLTYPE SetCurrentTexturePalette(UINT palette_idx) override;
    HRESULT STDMETHODCALLTYPE GetCurrentTexturePalette(UINT* palette_idx) override;
    HRESULT STDMETHODCALLTYPE SetScissorRect(const RECT* rect) override;
    HRESULT STDMETHODCALLTYPE GetScissorRect(RECT* rect) override;
    HRESULT STDMETHODCALLTYPE SetSoftwareVertexProcessing(WINBOOL software) override;
    WINBOOL STDMETHODCALLTYPE GetSoftwareVertexProcessing() override;
    HRESULT STDMETHODCALLTYPE SetNPatchMode(float segment_count) override;
    float STDMETHODCALLTYPE GetNPatchMode() override;
    HRESULT STDMETHODCALLTYPE DrawPrimitive(D3DPRIMITIVETYPE primitive_type, UINT start_vertex, UINT primitive_count) override;
    HRESULT STDMETHODCALLTYPE DrawIndexedPrimitive(D3DPRIMITIVETYPE primitive_type, INT base_vertex_idx, UINT min_vertex_idx, UINT vertex_count, UINT start_idx, UINT primitive_count) override;
    HRESULT STDMETHODCALLTYPE DrawPrimitiveUP(D3DPRIMITIVETYPE primitive_type, UINT primitive_count, const void* data, UINT stride) override;
    HRESULT STDMETHODCALLTYPE DrawIndexedPrimitiveUP(D3DPRIMITIVETYPE primitive_type, UINT min_vertex_idx, UINT vertex_count, UINT primitive_count, const void* index_data, D3DFORMAT index_format, const void* data, UINT stride) override;
    HRESULT STDMETHODCALLTYPE ProcessVertices(UINT src_start_idx, UINT dst_idx, UINT vertex_count, IDirect3DVertexBuffer9* dst_buffer, IDirect3DVertexDeclaration9* declaration, DWORD flags) override;
    HRESULT STDMETHODCALLTYPE CreateVertexDeclaration(const D3DVERTEXELEMENT9* elements, IDirect3DVertexDeclaration9** declaration) override;
    HRESULT STDMETHODCALLTYPE SetVertexDeclaration(IDirect3DVertexDeclaration9* declaration) override;
    HRESULT STDMETHODCALLTYPE GetVertexDeclaration(IDirect3DVertexDeclaration9** declaration) override;
    HRESULT STDMETHODCALLTYPE SetFVF(DWORD fvf) override;
    HRESULT STDMETHODCALLTYPE GetFVF(DWORD* fvf) override;
    HRESULT STDMETHODCALLTYPE CreateVertexShader(const DWORD* byte_code, IDirect3DVertexShader9** shader) override;
    HRESULT STDMETHODCALLTYPE SetVertexShader(IDirect3DVertexShader9* shader) override;
    HRESULT STDMETHODCALLTYPE GetVertexShader(IDirect3DVertexShader9** shader) override;
    HRESULT STDMETHODCALLTYPE SetVertexShaderConstantF(UINT reg_idx, const float* data, UINT count) override;
    HRESULT STDMETHODCALLTYPE GetVertexShaderConstantF(UINT reg_idx, float* data, UINT count) override;
    HRESULT STDMETHODCALLTYPE SetVertexShaderConstantI(UINT reg_idx, const int* data, UINT count) override;
    HRESULT STDMETHODCALLTYPE GetVertexShaderConstantI(UINT reg_idx, int* data, UINT count) override;
    HRESULT STDMETHODCALLTYPE SetVertexShaderConstantB(UINT reg_idx, const WINBOOL* data, UINT count) override;
    HRESULT STDMETHODCALLTYPE GetVertexShaderConstantB(UINT reg_idx, WINBOOL* data, UINT count) override;
    HRESULT STDMETHODCALLTYPE SetStreamSource(UINT stream_idx, IDirect3DVertexBuffer9* buffer, UINT offset, UINT stride) override;
    HRESULT STDMETHODCALLTYPE GetStreamSource(UINT stream_idx, IDirect3DVertexBuffer9** buffer, UINT* offset, UINT* stride) override;
    HRESULT STDMETHODCALLTYPE SetStreamSourceFreq(UINT stream_idx, UINT frequency) override;
    HRESULT STDMETHODCALLTYPE GetStreamSourceFreq(UINT stream_idx, UINT* frequency) override;
    HRESULT STDMETHODCALLTYPE SetIndices(IDirect3DIndexBuffer9* buffer) override;
    HRESULT STDMETHODCALLTYPE GetIndices(IDirect3DIndexBuffer9** buffer) override;
    HRESULT STDMETHODCALLTYPE CreatePixelShader(const DWORD* byte_code, IDirect3DPixelShader9** shader) override;
    HRESULT STDMETHODCALLTYPE SetPixelShader(IDirect3DPixelShader9* shader) override;
    HRESULT STDMETHODCALLTYPE GetPixelShader(IDirect3DPixelShader9** shader) override;
    HRESULT STDMETHODCALLTYPE SetPixelShaderConstantF(UINT reg_idx, const float* data, UINT count) override;
    HRESULT STDMETHODCALLTYPE GetPixelShaderConstantF(UINT reg_idx, float* data, UINT count) override;
    HRESULT STDMETHODCALLTYPE SetPixelShaderConstantI(UINT reg_idx, const int* data, UINT count) override;
    HRESULT STDMETHODCALLTYPE GetPixelShaderConstantI(UINT reg_idx, int* data, UINT count) override;
    HRESULT STDMETHODCALLTYPE SetPixelShaderConstantB(UINT reg_idx, const WINBOOL* data, UINT count) override;
    HRESULT STDMETHODCALLTYPE GetPixelShaderConstantB(UINT reg_idx, WINBOOL* data, UINT count) override;
    HRESULT STDMETHODCALLTYPE DrawRectPatch(UINT handle, const float* segment_count, const D3DRECTPATCH_INFO* patch_info) override;
    HRESULT STDMETHODCALLTYPE DrawTriPatch(UINT handle, const float* segment_count, const D3DTRIPATCH_INFO* patch_info) override;
    HRESULT STDMETHODCALLTYPE DeletePatch(UINT handle) override;
    HRESULT STDMETHODCALLTYPE CreateQuery(D3DQUERYTYPE type, IDirect3DQuery9** query) override;
    HRESULT STDMETHODCALLTYPE SetConvolutionMonoKernel(UINT width, UINT height, float* rows, float* columns) override;
    HRESULT STDMETHODCALLTYPE ComposeRects(IDirect3DSurface9* src_surface, IDirect3DSurface9* dst_surface, IDirect3DVertexBuffer9* src_descs, UINT rect_count, IDirect3DVertexBuffer9* dst_descs, D3DCOMPOSERECTSOP operation, INT offset_x, INT offset_y) override;
    HRESULT STDMETHODCALLTYPE PresentEx(const RECT* src_rect, const RECT* dst_rect, HWND dst_window_override, const RGNDATA* dirty_region, DWORD flags) override;
    HRESULT STDMETHODCALLTYPE GetGPUThreadPriority(INT* priority) override;
    HRESULT STDMETHODCALLTYPE SetGPUThreadPriority(INT priority) override;
    HRESULT STDMETHODCALLTYPE WaitForVBlank(UINT swapchain_idx) override;
    HRESULT STDMETHODCALLTYPE CheckResourceResidency(IDirect3DResource9** resources, UINT32 resource_count) override;
    HRESULT STDMETHODCALLTYPE SetMaximumFrameLatency(UINT max_latency) override;
    HRESULT STDMETHODCALLTYPE GetMaximumFrameLatency(UINT* max_latency) override;
    HRESULT STDMETHODCALLTYPE CheckDeviceState(HWND dst_window) override;
    HRESULT STDMETHODCALLTYPE CreateRenderTargetEx(UINT width, UINT height, D3DFORMAT format, D3DMULTISAMPLE_TYPE multisample_type, DWORD multisample_quality, WINBOOL lockable, IDirect3DSurface9** surface, HANDLE* shared_handle, DWORD usage) override;
    HRESULT STDMETHODCALLTYPE CreateOffscreenPlainSurfaceEx(UINT width, UINT Height, D3DFORMAT format, D3DPOOL pool, IDirect3DSurface9** surface, HANDLE* shared_handle, DWORD usage) override;
    HRESULT STDMETHODCALLTYPE CreateDepthStencilSurfaceEx(UINT width, UINT height, D3DFORMAT format, D3DMULTISAMPLE_TYPE multisample_type, DWORD multisample_quality, WINBOOL discard, IDirect3DSurface9** surface, HANDLE* shared_handle, DWORD usage) override;
    HRESULT STDMETHODCALLTYPE ResetEx(D3DPRESENT_PARAMETERS* parameters, D3DDISPLAYMODEEX* mode) override;
    HRESULT STDMETHODCALLTYPE GetDisplayModeEx(UINT swapchain_idx, D3DDISPLAYMODEEX* mode, D3DDISPLAYROTATION* rotation) override;

    std::unique_ptr<Guise> guise;

    // ---- For the objects it has made ----
    Device& engine() { return *engine_.get(); }
    Context& context() { return engine_->immediate(); }
    Context::Entered enter() { return engine_->immediate().enter(); }
    const State9& state() const { return state_; }
    bool extended() const { return extended_; }
    const D3DDEVICE_CREATION_PARAMETERS& made() const { return made_; }
    // Something that may be bound has new contents, which it has to be asked for before the next draw.
    void changed(const Storage9& storage);
    void changed(const Bytes9& bytes);
    void textureChanged(Texels* texture);
    // The one sample a texel that stands for the several of [from], in a texture that is used again.
    Ref<Image> resolved(Storage9& from);
    HRESULT copy(Surface9& from, const RECT* fromRect, Surface9& to, const RECT* toRect, bool smooth);

    // The picture is done, and with it the depth of which the game said that it need not outlive it.
    void letGo();

    // As the methods of similar names, for state blocks.
    void setTexture(UINT slot, Texels* texture);
    void setStream(UINT slot, Vertices9* buffer, UINT offset, UINT stride);
    void setTransform(uint32_t index, const D3DMATRIX& matrix);
    void setLights(const Lights9& lights);

private:
    // What has to be looked at before the next draw.
    enum : uint32_t {
        TARGETS = 1, PROGRAMS = 2, LAYOUT = 4, INDICES = 16, BLEND = 32, DEPTH = 64, RASTER = 128, VIEWPORT = 256, SCISSOR = 512,
        VERTEX_FLOATS = 1024, PIXEL_FLOATS = 2048, VERTEX_EXTRA = 4096, PIXEL_EXTRA = 8192, FIXED_NUMBERS = 16384, ALL = 32767,
    };
    static constexpr uint32_t ALL_SAMPLERS = (1u << SAMPLERS) - 1, ALL_STREAMS = (1u << 16) - 1;

    void resetState();
    HRESULT makeDepth(const D3DPRESENT_PARAMETERS& parameters);
    HRESULT makeSurface(const StorageDesc& desc, IDirect3DSurface9** out);
    template <class T, class Interface>
    HRESULT makeTexture(StorageDesc desc, DWORD usage, D3DPOOL pool, D3DFORMAT format, Interface** out);
    HRESULT setNumbers(Numbers9& numbers, bool pixel, UINT start, const float* data, UINT count);
    template <class Interface>
    HRESULT makeShader(const DWORD* code, bool pixel, Interface** out);

    // ---- draw9.cpp ----
    void renderStateChanged(DWORD state);
    bool prepare(D3DPRIMITIVETYPE type, bool indexed);
    void applyTargets();
    bool applyPrograms();
    void applyLayout();
    void applyStreams();
    void applyBlend();
    void applyDepth();
    void applyRaster();
    void applyTextures(uint32_t slots);
    void applyNumbers();
    void fillFixed(FixedVertexConstants& out);
    void fillExtra(VertexExtra& out);
    void fillExtra(PixelExtra& out);
    void fillStages(FixedPixelKey& key, uint32_t& samplers) const;
    void fillVertex(FixedVertexKey& key) const;
    bool usesWFog() const;
    SamplerState* sampler(UINT slot);
    Srv* black(uint32_t dim);
    HRESULT draw(D3DPRIMITIVETYPE type, UINT count, bool indexed, INT base, UINT start);
    UINT instances(bool indexed) const;

    struct Ring {
        Ref<Buffer> buffer;
        UINT size = 0, at = 0;
    };
    // Room for [bytes] that nobody uses yet, null when memory has run out. True in [renewed] when all
    // that was put there before is gone.
    uint8_t* take(Ring& ring, UINT bytes, UINT alignment, UINT bind, UINT& offset, bool& renewed);

    std::atomic<ULONG> refs_ = 0;
    Com<IDirect3D9> parent_;
    Com<Device> engine_;
    const D3DDEVICE_CREATION_PARAMETERS made_;
    const bool extended_;
    bool software_ = false;
    float patches_ = 0;

    State9 state_;
    StateBlock9* recording_ = nullptr;
    Ref<StateBlock9> recordingHeld_;
    Ref<SwapChain9> chain_;
    struct Target {
        Ref<Surface9> surface;
        Ref<Counted> keeper;    // the texture it is a part of
        void set(Surface9* s) {
            surface = s;
            keeper = s ? s->keeper() : nullptr;
        }
    } targets_[4], depth_;
    Ref<Surface9> ownDepth_;
    std::vector<Ref<Storage9>> passing_;     // depth of this picture alone that something else has taken the place of

    // ---- What is prepared ----
    uint32_t dirty_ = ALL, samplersDirty_ = ALL_SAMPLERS, texturesDirty_ = ALL_SAMPLERS, streamsDirty_ = ALL_STREAMS;
    bool points_ = false;
    Ref<Program9> programs_[2];              // null for the fixed ones
    Program9::Code codes_[2];
    VertexVariant vertexVariant_;
    PixelVariant pixelVariant_;
    uint32_t samplersUsed_ = 0, compared_ = 0, targetsSet_ = 0;
    uint8_t dims_[SAMPLERS] = {};
    UINT floatsUp_[2] = {};                  // registers the chip has for each stage
    const Program9* overlaid_[2] = {};       // the shader whose own numbers are among them
    bool transformed_ = false;
    bool covers_ = false;                    // whether transparency becomes samples left out
    Ring numbers_, vertices_;
    // Vertices and indices that came with the call to draw.
    struct Given {
        Buffer* buffer = nullptr;
        UINT stride = 0, offset = 0;
        DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
    } givenVertices_, givenIndices_;
    std::unordered_map<ShaderKey, Ref<Program9>, KeyHash9> known_;
    Ref<Program9> fixedVertices_, fixedPixels_;
    std::unordered_map<ShaderKey, InputLayout*, KeyHash9> layouts_;
    std::map<DWORD, Ref<Declaration9>> fvfs_;
    Known9<BlendState> blends_;
    Known9<DepthState> depths_;
    Known9<RasterState> rasters_;
    Known9<SamplerState> samplers_;
    Ref<Storage9> black_[3];
    Ref<Image> resolved_;

    // ---- Kept for whoever asks ----
    D3DGAMMARAMP gamma_ = {};
    D3DCLIPSTATUS9 clipStatus_ = {};
    std::map<UINT, std::array<PALETTEENTRY, 256>> palettes_;
    UINT palette_ = 0;
    HCURSOR cursor_ = nullptr;
    bool cursorShown_ = false;
    INT priority_ = 0;
    friend class SwapChain9;
};

// ---- What every object says of its device ----
template <class Interface, class Base>
HRESULT STDMETHODCALLTYPE Object9<Interface, Base>::GetDevice(IDirect3DDevice9** out) {
    if (!out) return D3DERR_INVALIDCALL;
    *out = referenced<IDirect3DDevice9>(device_);
    return D3D_OK;
}
template <class Interface, class Base>
void Object9<Interface, Base>::deviceAddRef() {
    device_->AddRef();
}
template <class Interface, class Base>
void Object9<Interface, Base>::deviceRelease(Device9* device) {
    device->Release();
}

class SwapChain9 final : public Object9<IDirect3DSwapChain9Ex> {
public:
    using Object9::Object9;
    ~SwapChain9() override;
    HRESULT create(const D3DPRESENT_PARAMETERS& parameters);
    HRESULT reset(const D3DPRESENT_PARAMETERS& parameters);
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override;
    HRESULT STDMETHODCALLTYPE Present(const RECT* src_rect, const RECT* dst_rect, HWND dst_window_override, const RGNDATA* dirty_region, DWORD flags) override;
    HRESULT STDMETHODCALLTYPE GetFrontBufferData(IDirect3DSurface9* dst_surface) override;
    HRESULT STDMETHODCALLTYPE GetBackBuffer(UINT backbuffer_idx, D3DBACKBUFFER_TYPE backbuffer_type, IDirect3DSurface9** backbuffer) override;
    HRESULT STDMETHODCALLTYPE GetRasterStatus(D3DRASTER_STATUS* raster_status) override;
    HRESULT STDMETHODCALLTYPE GetDisplayMode(D3DDISPLAYMODE* mode) override;
    HRESULT STDMETHODCALLTYPE GetPresentParameters(D3DPRESENT_PARAMETERS* parameters) override;
    HRESULT STDMETHODCALLTYPE GetLastPresentCount(UINT* last_present_count) override;
    HRESULT STDMETHODCALLTYPE GetPresentStats(D3DPRESENTSTATS* stats) override;
    HRESULT STDMETHODCALLTYPE GetDisplayModeEx(D3DDISPLAYMODEEX* mode, D3DDISPLAYROTATION* rotation) override;

    Surface9* picture() { return picture_.get(); }
    const D3DPRESENT_PARAMETERS& parameters() const { return parameters_; }

private:
    HRESULT makePicture();
    void setMode(bool full);

    Com<IDXGISwapChain1> chain_;
    D3DPRESENT_PARAMETERS parameters_ = {};
    Ref<Surface9> picture_;
    std::vector<Ref<Surface9>> old_;
    HWND window_ = nullptr;
    UINT count_ = 0;
    bool mode_ = false;      // whether the screen was asked for another size
};

class Query9 final : public Object9<IDirect3DQuery9> {
public:
    Query9(Device9* device, D3DQUERYTYPE type, Com<ID3D11Query> query) : Object9(device), type_(type), query_(std::move(query)) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override { return answer<IDirect3DQuery9>(this, iid, out); }
    D3DQUERYTYPE STDMETHODCALLTYPE GetType() override { return type_; }
    DWORD STDMETHODCALLTYPE GetDataSize() override;
    HRESULT STDMETHODCALLTYPE Issue(DWORD flags) override;
    HRESULT STDMETHODCALLTYPE GetData(void* data, DWORD size, DWORD flags) override;

private:
    const D3DQUERYTYPE type_;
    Com<ID3D11Query> query_;   // null for what is known without the chip
    enum { New, Begun, Ended } stage_ = New;
};

class Direct3D9 final : public IDirect3D9Ex {
public:
    explicit Direct3D9(bool extended) : extended_(extended) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override;
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG n = --refs_;
        if (!n) delete this;
        return n;
    }
    HRESULT STDMETHODCALLTYPE RegisterSoftwareDevice(void* init) override;
    UINT STDMETHODCALLTYPE GetAdapterCount() override;
    HRESULT STDMETHODCALLTYPE GetAdapterIdentifier(UINT adapter_idx, DWORD flags, D3DADAPTER_IDENTIFIER9* identifier) override;
    UINT STDMETHODCALLTYPE GetAdapterModeCount(UINT adapter_idx, D3DFORMAT format) override;
    HRESULT STDMETHODCALLTYPE EnumAdapterModes(UINT adapter_idx, D3DFORMAT format, UINT mode_idx, D3DDISPLAYMODE* mode) override;
    HRESULT STDMETHODCALLTYPE GetAdapterDisplayMode(UINT adapter_idx, D3DDISPLAYMODE* mode) override;
    HRESULT STDMETHODCALLTYPE CheckDeviceType(UINT adapter_idx, D3DDEVTYPE device_type, D3DFORMAT display_format, D3DFORMAT backbuffer_format, WINBOOL windowed) override;
    HRESULT STDMETHODCALLTYPE CheckDeviceFormat(UINT adapter_idx, D3DDEVTYPE device_type, D3DFORMAT adapter_format, DWORD usage, D3DRESOURCETYPE resource_type, D3DFORMAT format) override;
    HRESULT STDMETHODCALLTYPE CheckDeviceMultiSampleType(UINT adapter_idx, D3DDEVTYPE device_type, D3DFORMAT surface_format, WINBOOL windowed, D3DMULTISAMPLE_TYPE multisample_type, DWORD* quality_levels) override;
    HRESULT STDMETHODCALLTYPE CheckDepthStencilMatch(UINT adapter_idx, D3DDEVTYPE device_type, D3DFORMAT adapter_format, D3DFORMAT rt_format, D3DFORMAT ds_format) override;
    HRESULT STDMETHODCALLTYPE CheckDeviceFormatConversion(UINT adapter_idx, D3DDEVTYPE device_type, D3DFORMAT src_format, D3DFORMAT dst_format) override;
    HRESULT STDMETHODCALLTYPE GetDeviceCaps(UINT adapter_idx, D3DDEVTYPE device_type, D3DCAPS9* caps) override;
    HMONITOR STDMETHODCALLTYPE GetAdapterMonitor(UINT adapter_idx) override;
    HRESULT STDMETHODCALLTYPE CreateDevice(UINT adapter_idx, D3DDEVTYPE device_type, HWND focus_window, DWORD flags, D3DPRESENT_PARAMETERS* parameters, IDirect3DDevice9** device) override;
    UINT STDMETHODCALLTYPE GetAdapterModeCountEx(UINT adapter_idx, const D3DDISPLAYMODEFILTER* filter) override;
    HRESULT STDMETHODCALLTYPE EnumAdapterModesEx(UINT adapter_idx, const D3DDISPLAYMODEFILTER* filter, UINT mode_idx, D3DDISPLAYMODEEX* mode) override;
    HRESULT STDMETHODCALLTYPE GetAdapterDisplayModeEx(UINT adapter_idx, D3DDISPLAYMODEEX* mode, D3DDISPLAYROTATION* rotation) override;
    HRESULT STDMETHODCALLTYPE CreateDeviceEx(UINT adapter_idx, D3DDEVTYPE device_type, HWND focus_window, DWORD flags, D3DPRESENT_PARAMETERS* parameters, D3DDISPLAYMODEEX* mode, IDirect3DDevice9Ex** device) override;
    HRESULT STDMETHODCALLTYPE GetAdapterLUID(UINT adapter_idx, LUID* luid) override;
    std::unique_ptr<Guise> guise;

private:
    HRESULT make(UINT adapter, D3DDEVTYPE type, HWND focus, DWORD flags, D3DPRESENT_PARAMETERS* parameters, bool extended, Device9** out);

    std::atomic<ULONG> refs_ = 0;
    const bool extended_;
};

void fillCaps(D3DCAPS9* out);
D3DFORMAT screenFormat();
D3DDISPLAYMODEEX screenMode();
// Where the samples of a surface are counted: what the game asked for and what it gets.
UINT samplesOf(D3DMULTISAMPLE_TYPE type, DWORD quality);

}  // namespace gd
