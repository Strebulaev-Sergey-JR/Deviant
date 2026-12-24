// Everything a game sets on a device of Direct3D 9, and which of it a state block keeps.
#pragma once
#include "resource9.h"
#include "shader9.h"

#include <array>
#include <bit>
#include <map>

namespace gd {

template <size_t N>
struct Bits {
    std::array<uint64_t, (N + 63) / 64> words = {};
    void set(size_t i) { words[i / 64] |= uint64_t(1) << i % 64; }
    void setAll() {
        for (size_t i = 0; i < N; i++) set(i);
    }
    bool has(size_t i) const { return words[i / 64] >> i % 64 & 1; }
    template <class F>
    void each(F f) const {
        for (size_t w = 0; w < words.size(); w++)
            for (uint64_t left = words[w]; left; left &= left - 1) f(w * 64 + size_t(__builtin_ctzll(left)));
    }
};

// A shader and what was made of it so far. Games make the same shader again and again.
struct Program9 : Counted {
    struct Code {
        Ref<ShaderCode> code;
        bool numbers = false, extra = false;   // which of the two buffers it reads
    };
    struct ForVertices {
        VertexVariant variant;
        Code code;
    };
    struct ForPixels {
        PixelVariant variant;
        Code code;
    };
    Shader9 info;
    std::vector<ForVertices> vertices;
    std::vector<ForPixels> pixels;
};

template <class Interface>
class Coded9 final : public Object9<Interface> {
public:
    Coded9(Device9* device, Ref<Program9> program) : Object9<Interface>(device), program(std::move(program)) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override { return answer<Interface>(this, iid, out); }
    HRESULT STDMETHODCALLTYPE GetFunction(void* data, UINT* size) override {
        if (!size) return D3DERR_INVALIDCALL;
        UINT needed = UINT(program->info.tokens.size() * 4);
        if (data) {
            if (*size < needed) return D3DERR_INVALIDCALL;
            memcpy(data, program->info.tokens.data(), needed);
        }
        *size = needed;
        return D3D_OK;
    }
    const Ref<Program9> program;
};
using VertexShader9 = Coded9<IDirect3DVertexShader9>;
using PixelShader9 = Coded9<IDirect3DPixelShader9>;

class Declaration9 final : public Object9<IDirect3DVertexDeclaration9> {
public:
    Declaration9(Device9* device, std::vector<D3DVERTEXELEMENT9> elements, DWORD fvf);
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override { return answer<IDirect3DVertexDeclaration9>(this, iid, out); }
    HRESULT STDMETHODCALLTYPE GetDeclaration(D3DVERTEXELEMENT9* out, UINT* count) override;

    const D3DVERTEXELEMENT9* find(uint32_t usage, uint32_t index) const {
        for (auto& e : elements)
            if (e.Usage == usage && e.UsageIndex == index) return &e;
        return nullptr;
    }
    const std::vector<D3DVERTEXELEMENT9> elements;  // without the end
    const DWORD fvf;
    bool transformed = false;    // positions are where they belong on the screen
    uint32_t streams = 0;        // a bit for each it reads
    uint32_t texcoords = 0;      // as in FixedVertexKey
    uint32_t has = 0;            // bits of the registers fixed vertices come in by
};
std::vector<D3DVERTEXELEMENT9> elementsOf(DWORD fvf);
// Where fixed vertices have what [usage] means; NO_REGISTER for what they do not look at.
constexpr uint32_t NO_REGISTER = 31;
uint32_t fixedRegister(uint32_t usage, uint32_t index);
UINT sizeOf(DWORD fvf);

// Where a transform is kept: view, projection, eight for textures, and four of the world.
enum : uint32_t { VIEW, PROJECTION, TEXTURE0, WORLD0 = 10, TRANSFORMS = 14 };
// -1 for those nobody uses.
int transformIndex(D3DTRANSFORMSTATETYPE type);

constexpr UINT SAMPLERS = 20;  // 16 of pixel shaders and 4 of vertex shaders
int samplerIndex(DWORD sampler);

struct Stream9 {
    Ref<Vertices9> buffer;
    UINT offset = 0, stride = 0, frequency = 1;
};
struct Light9 {
    D3DLIGHT9 light;
    bool on = false;
};
struct Numbers9 {
    float floats[256][4] = {};
    int ints[16][4] = {};
    uint32_t bools = 0;
};

struct State9 {
    State9();
    void defaults(bool depth, UINT width, UINT height);

    DWORD render[256];
    DWORD stage[8][33];
    DWORD sampler[SAMPLERS][14];
    Ref<Texels> textures[SAMPLERS];
    Stream9 streams[16];
    Ref<Indices9> indices;
    Ref<Declaration9> declaration;
    Ref<VertexShader9> vertexShader;
    Ref<PixelShader9> pixelShader;
    D3DVIEWPORT9 viewport = {};
    RECT scissor = {};
    D3DMATERIAL9 material = {};
    std::map<DWORD, Light9> lights;
    float clip[6][4] = {};
    D3DMATRIX transforms[TRANSFORMS];
    Numbers9 vertex, pixel;
};

struct Mask9 {
    Bits<256> render;
    Bits<33> stage[8];
    Bits<14> sampler[SAMPLERS];
    Bits<SAMPLERS> textures;
    Bits<16> streams, frequencies;
    Bits<6> clip;
    Bits<TRANSFORMS> transforms;
    Bits<256> vertexFloats, pixelFloats;
    Bits<16> vertexInts, pixelInts, vertexBools, pixelBools;
    bool indices = false, declaration = false, vertexShader = false, pixelShader = false, viewport = false, scissor = false, material = false;
    std::vector<DWORD> lights, lightsOn;
    bool allLights = false;

    static Mask9 of(D3DSTATEBLOCKTYPE type);
};

class StateBlock9 final : public Object9<IDirect3DStateBlock9> {
public:
    using Object9::Object9;
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override { return answer<IDirect3DStateBlock9>(this, iid, out); }
    HRESULT STDMETHODCALLTYPE Capture() override;
    HRESULT STDMETHODCALLTYPE Apply() override;

    State9 values;
    Mask9 mask;
};

}  // namespace gd
