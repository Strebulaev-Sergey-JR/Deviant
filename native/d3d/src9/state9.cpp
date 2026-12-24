#include "device9.h"

#include <algorithm>

namespace gd {

// ================ Vertex declarations ================

uint32_t fixedRegister(uint32_t usage, uint32_t index) {
    switch (usage) {
    case D3DDECLUSAGE_POSITION: case D3DDECLUSAGE_POSITIONT: return index ? NO_REGISTER : uint32_t(FIXED_POSITION);
    case D3DDECLUSAGE_NORMAL: return index ? NO_REGISTER : uint32_t(FIXED_NORMAL);
    case D3DDECLUSAGE_COLOR: return index < 2 ? FIXED_COLOR0 + index : NO_REGISTER;
    case D3DDECLUSAGE_PSIZE: return index ? NO_REGISTER : uint32_t(FIXED_PSIZE);
    case D3DDECLUSAGE_BLENDWEIGHT: return index ? NO_REGISTER : uint32_t(FIXED_WEIGHTS);
    case D3DDECLUSAGE_BLENDINDICES: return index ? NO_REGISTER : uint32_t(FIXED_INDICES);
    case D3DDECLUSAGE_TEXCOORD: return index < 8 ? FIXED_TEXCOORD0 + index : NO_REGISTER;
    default: return NO_REGISTER;
    }
}

Declaration9::Declaration9(Device9* device, std::vector<D3DVERTEXELEMENT9> given, DWORD fvf) : Object9(device), elements(std::move(given)), fvf(fvf) {
    for (auto& e : elements) {
        if (e.Usage == D3DDECLUSAGE_POSITIONT && !e.UsageIndex) transformed = true;
        if (e.Stream < 16) streams |= 1u << e.Stream;
        uint32_t reg = fixedRegister(e.Usage, e.UsageIndex);
        if (reg == NO_REGISTER) continue;
        has |= 1u << reg;
        if (e.Usage != D3DDECLUSAGE_TEXCOORD) continue;
        static const uint8_t counts[] = {1, 2, 3, 4, 4, 4, 2, 4, 4, 2, 4, 2, 4, 3, 3, 2, 4};
        texcoords |= uint32_t(e.Type < std::size(counts) ? counts[e.Type] : 4) << e.UsageIndex * 3;
    }
}

HRESULT Declaration9::GetDeclaration(D3DVERTEXELEMENT9* out, UINT* count) {
    if (!count) return D3DERR_INVALIDCALL;
    UINT room = *count;
    *count = UINT(elements.size()) + 1;
    if (!out) return D3D_OK;
    if (room < *count) return D3DERR_INVALIDCALL;
    std::copy(elements.begin(), elements.end(), out);
    out[elements.size()] = D3DDECL_END();
    return D3D_OK;
}

std::vector<D3DVERTEXELEMENT9> elementsOf(DWORD fvf) {
    std::vector<D3DVERTEXELEMENT9> out;
    WORD at = 0;
    auto add = [&](BYTE type, BYTE usage, BYTE index, WORD bytes) {
        out.push_back({0, at, type, D3DDECLMETHOD_DEFAULT, usage, index});
        at = WORD(at + bytes);
    };
    DWORD position = fvf & D3DFVF_POSITION_MASK;
    if (position == D3DFVF_XYZRHW) add(D3DDECLTYPE_FLOAT4, D3DDECLUSAGE_POSITIONT, 0, 16);
    else if (position == D3DFVF_XYZW) add(D3DDECLTYPE_FLOAT4, D3DDECLUSAGE_POSITION, 0, 16);
    else if (position) add(D3DDECLTYPE_FLOAT3, D3DDECLUSAGE_POSITION, 0, 12);
    if (position >= D3DFVF_XYZB1 && position <= D3DFVF_XYZB5) {
        DWORD betas = (position - D3DFVF_XYZB1) / 2 + 1;
        bool packed = fvf & D3DFVF_LASTBETA_UBYTE4, color = fvf & D3DFVF_LASTBETA_D3DCOLOR;
        DWORD weights = betas - (packed || color || betas == 5);
        if (weights) add(BYTE(D3DDECLTYPE_FLOAT1 + weights - 1), D3DDECLUSAGE_BLENDWEIGHT, 0, WORD(weights * 4));
        if (weights < betas) add(packed ? D3DDECLTYPE_UBYTE4 : color ? D3DDECLTYPE_D3DCOLOR : D3DDECLTYPE_FLOAT1, D3DDECLUSAGE_BLENDINDICES, 0, 4);
    }
    if (fvf & D3DFVF_NORMAL) add(D3DDECLTYPE_FLOAT3, D3DDECLUSAGE_NORMAL, 0, 12);
    if (fvf & D3DFVF_PSIZE) add(D3DDECLTYPE_FLOAT1, D3DDECLUSAGE_PSIZE, 0, 4);
    if (fvf & D3DFVF_DIFFUSE) add(D3DDECLTYPE_D3DCOLOR, D3DDECLUSAGE_COLOR, 0, 4);
    if (fvf & D3DFVF_SPECULAR) add(D3DDECLTYPE_D3DCOLOR, D3DDECLUSAGE_COLOR, 1, 4);
    DWORD count = std::min<DWORD>((fvf & D3DFVF_TEXCOUNT_MASK) >> D3DFVF_TEXCOUNT_SHIFT, 8);
    for (DWORD i = 0; i < count; i++) {
        // Two numbers are 0, three 1, four 2 and one 3.
        static const BYTE sizes[] = {2, 3, 4, 1};
        BYTE n = sizes[fvf >> (16 + i * 2) & 3];
        add(BYTE(D3DDECLTYPE_FLOAT1 + n - 1), D3DDECLUSAGE_TEXCOORD, BYTE(i), WORD(n * 4));
    }
    return out;
}

UINT sizeOf(DWORD fvf) {
    UINT size = 0;
    for (auto& e : elementsOf(fvf)) {
        static const uint8_t bytes[] = {4, 8, 12, 16, 4, 4};
        size = std::max<UINT>(size, e.Offset + (e.Type < std::size(bytes) ? bytes[e.Type] : 0));
    }
    return size;
}

// ================ What there is at first ================

int transformIndex(D3DTRANSFORMSTATETYPE type) {
    if (type == D3DTS_VIEW) return VIEW;
    if (type == D3DTS_PROJECTION) return PROJECTION;
    if (type >= D3DTS_TEXTURE0 && type <= D3DTS_TEXTURE7) return TEXTURE0 + int(type - D3DTS_TEXTURE0);
    if (type >= D3DTS_WORLD && type <= D3DTS_WORLDMATRIX(3)) return WORLD0 + int(type - D3DTS_WORLD);
    return -1;
}

int samplerIndex(DWORD sampler) {
    if (sampler < 16) return int(sampler);
    if (sampler >= D3DVERTEXTEXTURESAMPLER0 && sampler <= D3DVERTEXTEXTURESAMPLER3) return int(16 + sampler - D3DVERTEXTEXTURESAMPLER0);
    return -1;
}

State9::State9() { defaults(false, 0, 0); }

void State9::defaults(bool depth, UINT width, UINT height) {
    auto bits = [](float f) { return std::bit_cast<DWORD>(f); };
    memset(render, 0, sizeof render);
    memset(stage, 0, sizeof stage);
    memset(sampler, 0, sizeof sampler);
    auto& r = render;
    r[D3DRS_ZENABLE] = depth ? D3DZB_TRUE : D3DZB_FALSE;
    r[D3DRS_FILLMODE] = D3DFILL_SOLID;
    r[D3DRS_SHADEMODE] = D3DSHADE_GOURAUD;
    r[D3DRS_ZWRITEENABLE] = TRUE;
    r[D3DRS_LASTPIXEL] = TRUE;
    r[D3DRS_SRCBLEND] = D3DBLEND_ONE;
    r[D3DRS_DESTBLEND] = D3DBLEND_ZERO;
    r[D3DRS_CULLMODE] = D3DCULL_CCW;
    r[D3DRS_ZFUNC] = D3DCMP_LESSEQUAL;
    r[D3DRS_ALPHAFUNC] = D3DCMP_ALWAYS;
    r[D3DRS_FOGEND] = r[D3DRS_FOGDENSITY] = bits(1);
    r[D3DRS_STENCILFAIL] = r[D3DRS_STENCILZFAIL] = r[D3DRS_STENCILPASS] = D3DSTENCILOP_KEEP;
    r[D3DRS_STENCILFUNC] = D3DCMP_ALWAYS;
    r[D3DRS_STENCILMASK] = r[D3DRS_STENCILWRITEMASK] = r[D3DRS_TEXTUREFACTOR] = ~0u;
    r[D3DRS_CLIPPING] = r[D3DRS_LIGHTING] = r[D3DRS_COLORVERTEX] = r[D3DRS_LOCALVIEWER] = TRUE;
    r[D3DRS_DIFFUSEMATERIALSOURCE] = D3DMCS_COLOR1;
    r[D3DRS_SPECULARMATERIALSOURCE] = D3DMCS_COLOR2;
    r[D3DRS_POINTSIZE] = r[D3DRS_POINTSIZE_MIN] = r[D3DRS_POINTSCALE_A] = bits(1);
    r[D3DRS_POINTSIZE_MAX] = bits(64);
    r[D3DRS_MULTISAMPLEANTIALIAS] = TRUE;
    r[D3DRS_MULTISAMPLEMASK] = ~0u;
    r[D3DRS_COLORWRITEENABLE] = r[D3DRS_COLORWRITEENABLE1] = r[D3DRS_COLORWRITEENABLE2] = r[D3DRS_COLORWRITEENABLE3] = 15;
    r[D3DRS_BLENDOP] = r[D3DRS_BLENDOPALPHA] = D3DBLENDOP_ADD;
    r[D3DRS_POSITIONDEGREE] = D3DDEGREE_CUBIC;
    r[D3DRS_NORMALDEGREE] = D3DDEGREE_LINEAR;
    r[D3DRS_MINTESSELLATIONLEVEL] = r[D3DRS_MAXTESSELLATIONLEVEL] = r[D3DRS_ADAPTIVETESS_Z] = bits(1);
    r[D3DRS_CCW_STENCILFAIL] = r[D3DRS_CCW_STENCILZFAIL] = r[D3DRS_CCW_STENCILPASS] = D3DSTENCILOP_KEEP;
    r[D3DRS_CCW_STENCILFUNC] = D3DCMP_ALWAYS;
    r[D3DRS_BLENDFACTOR] = ~0u;
    r[D3DRS_SRCBLENDALPHA] = D3DBLEND_ONE;
    r[D3DRS_DESTBLENDALPHA] = D3DBLEND_ZERO;
    for (DWORD i = 0; i < 8; i++) {
        auto& s = stage[i];
        s[D3DTSS_COLOROP] = i ? D3DTOP_DISABLE : D3DTOP_MODULATE;
        s[D3DTSS_ALPHAOP] = i ? D3DTOP_DISABLE : D3DTOP_SELECTARG1;
        s[D3DTSS_COLORARG1] = s[D3DTSS_ALPHAARG1] = D3DTA_TEXTURE;
        s[D3DTSS_COLORARG2] = s[D3DTSS_ALPHAARG2] = s[D3DTSS_COLORARG0] = s[D3DTSS_ALPHAARG0] = s[D3DTSS_RESULTARG] = D3DTA_CURRENT;
        s[D3DTSS_TEXCOORDINDEX] = i;
    }
    for (auto& s : sampler) {
        s[D3DSAMP_ADDRESSU] = s[D3DSAMP_ADDRESSV] = s[D3DSAMP_ADDRESSW] = D3DTADDRESS_WRAP;
        s[D3DSAMP_MAGFILTER] = s[D3DSAMP_MINFILTER] = D3DTEXF_POINT;
        s[D3DSAMP_MIPFILTER] = D3DTEXF_NONE;
        s[D3DSAMP_MAXANISOTROPY] = 1;
    }
    for (auto& t : textures) t = nullptr;
    for (auto& s : streams) s = {};
    indices = nullptr;
    declaration = nullptr;
    vertexShader = nullptr;
    pixelShader = nullptr;
    viewport = {0, 0, width, height, 0, 1};
    scissor = {0, 0, LONG(width), LONG(height)};
    material = {};
    lights.clear();
    memset(clip, 0, sizeof clip);
    for (auto& t : transforms) {
        t = {};
        for (int i = 0; i < 4; i++) t.m[i][i] = 1;
    }
    vertex = {};
    pixel = {};
}

// ================ State blocks ================

Mask9 Mask9::of(D3DSTATEBLOCKTYPE type) {
    Mask9 m;
    static const uint8_t pixelStates[] = {
        D3DRS_ZENABLE, D3DRS_FILLMODE, D3DRS_SHADEMODE, D3DRS_ZWRITEENABLE, D3DRS_ALPHATESTENABLE, D3DRS_LASTPIXEL, D3DRS_SRCBLEND, D3DRS_DESTBLEND,
        D3DRS_ZFUNC, D3DRS_ALPHAREF, D3DRS_ALPHAFUNC, D3DRS_DITHERENABLE, D3DRS_FOGSTART, D3DRS_FOGEND, D3DRS_FOGDENSITY, D3DRS_ALPHABLENDENABLE,
        D3DRS_DEPTHBIAS, D3DRS_STENCILENABLE, D3DRS_STENCILFAIL, D3DRS_STENCILZFAIL, D3DRS_STENCILPASS, D3DRS_STENCILFUNC, D3DRS_STENCILREF,
        D3DRS_STENCILMASK, D3DRS_STENCILWRITEMASK, D3DRS_TEXTUREFACTOR, D3DRS_WRAP0, D3DRS_WRAP1, D3DRS_WRAP2, D3DRS_WRAP3, D3DRS_WRAP4, D3DRS_WRAP5,
        D3DRS_WRAP6, D3DRS_WRAP7, D3DRS_WRAP8, D3DRS_WRAP9, D3DRS_WRAP10, D3DRS_WRAP11, D3DRS_WRAP12, D3DRS_WRAP13, D3DRS_WRAP14, D3DRS_WRAP15,
        D3DRS_COLORWRITEENABLE, D3DRS_BLENDOP, D3DRS_SCISSORTESTENABLE, D3DRS_SLOPESCALEDEPTHBIAS, D3DRS_ANTIALIASEDLINEENABLE,
        D3DRS_TWOSIDEDSTENCILMODE, D3DRS_CCW_STENCILFAIL, D3DRS_CCW_STENCILZFAIL, D3DRS_CCW_STENCILPASS, D3DRS_CCW_STENCILFUNC,
        D3DRS_COLORWRITEENABLE1, D3DRS_COLORWRITEENABLE2, D3DRS_COLORWRITEENABLE3, D3DRS_BLENDFACTOR, D3DRS_SRGBWRITEENABLE,
        D3DRS_SEPARATEALPHABLENDENABLE, D3DRS_SRCBLENDALPHA, D3DRS_DESTBLENDALPHA, D3DRS_BLENDOPALPHA,
    };
    static const uint8_t vertexStates[] = {
        D3DRS_CULLMODE, D3DRS_FOGENABLE, D3DRS_FOGCOLOR, D3DRS_FOGTABLEMODE, D3DRS_FOGSTART, D3DRS_FOGEND, D3DRS_FOGDENSITY, D3DRS_RANGEFOGENABLE,
        D3DRS_AMBIENT, D3DRS_COLORVERTEX, D3DRS_FOGVERTEXMODE, D3DRS_CLIPPING, D3DRS_LIGHTING, D3DRS_LOCALVIEWER, D3DRS_EMISSIVEMATERIALSOURCE,
        D3DRS_AMBIENTMATERIALSOURCE, D3DRS_DIFFUSEMATERIALSOURCE, D3DRS_SPECULARMATERIALSOURCE, D3DRS_VERTEXBLEND, D3DRS_CLIPPLANEENABLE,
        D3DRS_POINTSIZE, D3DRS_POINTSIZE_MIN, D3DRS_POINTSPRITEENABLE, D3DRS_POINTSCALEENABLE, D3DRS_POINTSCALE_A, D3DRS_POINTSCALE_B,
        D3DRS_POINTSCALE_C, D3DRS_MULTISAMPLEANTIALIAS, D3DRS_MULTISAMPLEMASK, D3DRS_PATCHEDGESTYLE, D3DRS_POINTSIZE_MAX,
        D3DRS_INDEXEDVERTEXBLENDENABLE, D3DRS_TWEENFACTOR, D3DRS_POSITIONDEGREE, D3DRS_NORMALDEGREE, D3DRS_MINTESSELLATIONLEVEL,
        D3DRS_MAXTESSELLATIONLEVEL, D3DRS_ADAPTIVETESS_X, D3DRS_ADAPTIVETESS_Y, D3DRS_ADAPTIVETESS_Z, D3DRS_ADAPTIVETESS_W,
        D3DRS_ENABLEADAPTIVETESSELLATION, D3DRS_SHADEMODE, D3DRS_SPECULARENABLE, D3DRS_NORMALIZENORMALS,
    };
    bool pixel = type != D3DSBT_VERTEXSTATE, vertex = type != D3DSBT_PIXELSTATE;
    if (pixel) {
        for (auto r : pixelStates) m.render.set(r);
        for (auto& s : m.stage) s.setAll();
        for (UINT i = 0; i < SAMPLERS; i++)
            for (size_t k = D3DSAMP_ADDRESSU; k <= D3DSAMP_ELEMENTINDEX; k++) m.sampler[i].set(k);
        m.pixelShader = true;
        for (size_t i = 0; i < 224; i++) m.pixelFloats.set(i);
        m.pixelInts.setAll();
        m.pixelBools.setAll();
    }
    if (vertex) {
        for (auto r : vertexStates) m.render.set(r);
        for (auto& s : m.stage) {
            s.set(D3DTSS_TEXCOORDINDEX);
            s.set(D3DTSS_TEXTURETRANSFORMFLAGS);
        }
        for (auto& s : m.sampler) s.set(D3DSAMP_DMAPOFFSET);
        m.vertexShader = m.declaration = true;
        m.vertexFloats.setAll();
        m.vertexInts.setAll();
        m.vertexBools.setAll();
        m.frequencies.setAll();
        m.allLights = true;
    }
    if (type == D3DSBT_ALL) {
        m.textures.setAll();
        m.streams.setAll();
        m.clip.setAll();
        m.transforms.setAll();
        m.indices = m.viewport = m.scissor = m.material = true;
    }
    return m;
}

HRESULT StateBlock9::Capture() {
    auto entered = device()->enter();
    const State9& now = device()->state();
    mask.render.each([&](size_t i) { values.render[i] = now.render[i]; });
    for (size_t n = 0; n < 8; n++) mask.stage[n].each([&](size_t i) { values.stage[n][i] = now.stage[n][i]; });
    for (size_t n = 0; n < SAMPLERS; n++) mask.sampler[n].each([&](size_t i) { values.sampler[n][i] = now.sampler[n][i]; });
    mask.textures.each([&](size_t i) { values.textures[i] = now.textures[i]; });
    mask.streams.each([&](size_t i) {
        values.streams[i].buffer = now.streams[i].buffer;
        values.streams[i].offset = now.streams[i].offset;
        values.streams[i].stride = now.streams[i].stride;
    });
    mask.frequencies.each([&](size_t i) { values.streams[i].frequency = now.streams[i].frequency; });
    mask.clip.each([&](size_t i) { memcpy(values.clip[i], now.clip[i], 16); });
    mask.transforms.each([&](size_t i) { values.transforms[i] = now.transforms[i]; });
    mask.vertexFloats.each([&](size_t i) { memcpy(values.vertex.floats[i], now.vertex.floats[i], 16); });
    mask.pixelFloats.each([&](size_t i) { memcpy(values.pixel.floats[i], now.pixel.floats[i], 16); });
    mask.vertexInts.each([&](size_t i) { memcpy(values.vertex.ints[i], now.vertex.ints[i], 16); });
    mask.pixelInts.each([&](size_t i) { memcpy(values.pixel.ints[i], now.pixel.ints[i], 16); });
    uint32_t v = uint32_t(mask.vertexBools.words[0]), p = uint32_t(mask.pixelBools.words[0]);
    values.vertex.bools = (values.vertex.bools & ~v) | (now.vertex.bools & v);
    values.pixel.bools = (values.pixel.bools & ~p) | (now.pixel.bools & p);
    if (mask.indices) values.indices = now.indices;
    if (mask.declaration) values.declaration = now.declaration;
    if (mask.vertexShader) values.vertexShader = now.vertexShader;
    if (mask.pixelShader) values.pixelShader = now.pixelShader;
    if (mask.viewport) values.viewport = now.viewport;
    if (mask.scissor) values.scissor = now.scissor;
    if (mask.material) values.material = now.material;
    if (mask.allLights) {
        values.lights = now.lights;
    } else {
        for (DWORD i : mask.lights)
            if (auto at = now.lights.find(i); at != now.lights.end()) values.lights[i].light = at->second.light;
        for (DWORD i : mask.lightsOn)
            if (auto at = now.lights.find(i); at != now.lights.end()) values.lights[i].on = at->second.on;
    }
    return D3D_OK;
}

HRESULT StateBlock9::Apply() {
    Device9& d = *device();
    auto entered = d.enter();
    mask.render.each([&](size_t i) { d.SetRenderState(D3DRENDERSTATETYPE(i), values.render[i]); });
    for (DWORD n = 0; n < 8; n++) mask.stage[n].each([&](size_t i) { d.SetTextureStageState(n, D3DTEXTURESTAGESTATETYPE(i), values.stage[n][i]); });
    for (DWORD n = 0; n < SAMPLERS; n++)
        mask.sampler[n].each([&](size_t i) { d.SetSamplerState(n < 16 ? n : D3DVERTEXTEXTURESAMPLER0 + n - 16, D3DSAMPLERSTATETYPE(i), values.sampler[n][i]); });
    mask.textures.each([&](size_t i) { d.setTexture(UINT(i), values.textures[i].get()); });
    mask.streams.each([&](size_t i) { d.setStream(UINT(i), values.streams[i].buffer.get(), values.streams[i].offset, values.streams[i].stride); });
    mask.frequencies.each([&](size_t i) { d.SetStreamSourceFreq(UINT(i), values.streams[i].frequency); });
    mask.clip.each([&](size_t i) { d.SetClipPlane(DWORD(i), values.clip[i]); });
    mask.transforms.each([&](size_t i) { d.setTransform(uint32_t(i), values.transforms[i]); });
    // Neighbours go together.
    auto floats = [](const Bits<256>& bits, auto set) {
        for (UINT i = 0; i < 256; i++) {
            if (!bits.has(i)) continue;
            UINT end = i + 1;
            while (end < 256 && bits.has(end)) end++;
            set(i, end - i);
            i = end;
        }
    };
    floats(mask.vertexFloats, [&](UINT i, UINT n) { d.SetVertexShaderConstantF(i, values.vertex.floats[i], n); });
    floats(mask.pixelFloats, [&](UINT i, UINT n) { d.SetPixelShaderConstantF(i, values.pixel.floats[i], n); });
    mask.vertexInts.each([&](size_t i) { d.SetVertexShaderConstantI(UINT(i), values.vertex.ints[i], 1); });
    mask.pixelInts.each([&](size_t i) { d.SetPixelShaderConstantI(UINT(i), values.pixel.ints[i], 1); });
    mask.vertexBools.each([&](size_t i) {
        WINBOOL b = values.vertex.bools >> i & 1;
        d.SetVertexShaderConstantB(UINT(i), &b, 1);
    });
    mask.pixelBools.each([&](size_t i) {
        WINBOOL b = values.pixel.bools >> i & 1;
        d.SetPixelShaderConstantB(UINT(i), &b, 1);
    });
    if (mask.indices) d.SetIndices(values.indices.get());
    if (mask.declaration && values.declaration) d.SetVertexDeclaration(values.declaration.get());
    if (mask.vertexShader) d.SetVertexShader(values.vertexShader.get());
    if (mask.pixelShader) d.SetPixelShader(values.pixelShader.get());
    if (mask.viewport) d.SetViewport(&values.viewport);
    if (mask.scissor) d.SetScissorRect(&values.scissor);
    if (mask.material) d.SetMaterial(&values.material);
    if (mask.allLights) {
        d.setLights(values.lights);
    } else {
        for (DWORD i : mask.lights) d.SetLight(i, &values.lights[i].light);
        for (DWORD i : mask.lightsOn) d.LightEnable(i, values.lights[i].on);
    }
    return D3D_OK;
}

}  // namespace gd
