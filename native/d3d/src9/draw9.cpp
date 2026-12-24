// Brings what a game has set to the engine, just before something is drawn, and only what has changed.
#include "device9.h"

#include "../src/log.h"

#include <algorithm>
#include <cmath>

namespace gd {
namespace {

float number(DWORD bits) { return std::bit_cast<float>(bits); }
void color(float out[4], D3DCOLOR c) {
    out[0] = float(c >> 16 & 255) / 255;
    out[1] = float(c >> 8 & 255) / 255;
    out[2] = float(c & 255) / 255;
    out[3] = float(c >> 24) / 255;
}
constexpr DWORD name(char a, char b, char c, char d) { return DWORD(fourcc(a, b, c, d)); }

D3DMATRIX times(const D3DMATRIX& a, const D3DMATRIX& b) {
    D3DMATRIX out = {};
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 4; x++)
            for (int k = 0; k < 4; k++) out.m[y][x] += a.m[y][k] * b.m[k][x];
    return out;
}
// All of nothing when there is none.
D3DMATRIX inverted(const D3DMATRIX& given) {
    double a[4][8] = {};
    for (int y = 0; y < 4; y++) {
        for (int x = 0; x < 4; x++) a[y][x] = given.m[y][x];
        a[y][4 + y] = 1;
    }
    for (int n = 0; n < 4; n++) {
        int best = n;
        for (int y = n + 1; y < 4; y++)
            if (std::abs(a[y][n]) > std::abs(a[best][n])) best = y;
        if (a[best][n] == 0) return {};
        std::swap(a[n], a[best]);
        double by = 1 / a[n][n];
        for (double& v : a[n]) v *= by;
        for (int y = 0; y < 4; y++) {
            if (y == n) continue;
            double f = a[y][n];
            for (int x = 0; x < 8; x++) a[y][x] -= f * a[n][x];
        }
    }
    D3DMATRIX out;
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 4; x++) out.m[y][x] = float(a[y][4 + x]);
    return out;
}

// Which of its three arguments an operation looks at, a bit each.
uint32_t argumentsOf(DWORD op) {
    switch (op) {
    case D3DTOP_DISABLE: return 0;
    case D3DTOP_SELECTARG1: case D3DTOP_PREMODULATE: return 2;
    case D3DTOP_SELECTARG2: return 4;
    case D3DTOP_BUMPENVMAP: case D3DTOP_BUMPENVMAPLUMINANCE: return 0;
    case D3DTOP_MULTIPLYADD: case D3DTOP_LERP: return 7;
    default: return 6;
    }
}
bool readsTexture(DWORD op) {
    return op == D3DTOP_BLENDTEXTUREALPHA || op == D3DTOP_BLENDTEXTUREALPHAPM || op == D3DTOP_BUMPENVMAP || op == D3DTOP_BUMPENVMAPLUMINANCE;
}

uint8_t dimOf(const Texels& t) { return t.kind == D3DRTYPE_CUBETEXTURE ? 3 : t.kind == D3DRTYPE_VOLUMETEXTURE ? 4 : 2; }

VkFormat elementFormat(BYTE type) {
    switch (type) {
    case D3DDECLTYPE_FLOAT1: return VK_FORMAT_R32_SFLOAT;
    case D3DDECLTYPE_FLOAT2: return VK_FORMAT_R32G32_SFLOAT;
    case D3DDECLTYPE_FLOAT3: return VK_FORMAT_R32G32B32_SFLOAT;
    case D3DDECLTYPE_FLOAT4: return VK_FORMAT_R32G32B32A32_SFLOAT;
    case D3DDECLTYPE_D3DCOLOR: return VK_FORMAT_B8G8R8A8_UNORM;
    case D3DDECLTYPE_UBYTE4: return VK_FORMAT_R8G8B8A8_USCALED;
    case D3DDECLTYPE_SHORT2: return VK_FORMAT_R16G16_SSCALED;
    case D3DDECLTYPE_SHORT4: return VK_FORMAT_R16G16B16A16_SSCALED;
    case D3DDECLTYPE_UBYTE4N: return VK_FORMAT_R8G8B8A8_UNORM;
    case D3DDECLTYPE_SHORT2N: return VK_FORMAT_R16G16_SNORM;
    case D3DDECLTYPE_SHORT4N: return VK_FORMAT_R16G16B16A16_SNORM;
    case D3DDECLTYPE_USHORT2N: return VK_FORMAT_R16G16_UNORM;
    case D3DDECLTYPE_USHORT4N: return VK_FORMAT_R16G16B16A16_UNORM;
    case D3DDECLTYPE_UDEC3: return VK_FORMAT_A2B10G10R10_USCALED_PACK32;
    case D3DDECLTYPE_DEC3N: return VK_FORMAT_A2B10G10R10_SNORM_PACK32;
    case D3DDECLTYPE_FLOAT16_2: return VK_FORMAT_R16G16_SFLOAT;
    default: return VK_FORMAT_R16G16B16A16_SFLOAT;
    }
}

template <class T>
std::string bytesOf(const T& key) {
    return std::string(reinterpret_cast<const char*>(&key), sizeof key);
}

}  // namespace

// ================ What a change touches ================

void Device9::renderStateChanged(DWORD state) {
    DWORD value = state_.render[state];
    switch (state) {
    case D3DRS_ZWRITEENABLE:
        // Depth that is read as well may be bound for that only while nobody writes it.
        if (depth_.surface && depth_.surface->storage->desc.texture) dirty_ |= TARGETS;
        [[fallthrough]];
    case D3DRS_ZENABLE: case D3DRS_ZFUNC: case D3DRS_STENCILENABLE: case D3DRS_STENCILFAIL: case D3DRS_STENCILZFAIL: case D3DRS_STENCILPASS: case D3DRS_STENCILFUNC:
    case D3DRS_STENCILREF: case D3DRS_STENCILMASK: case D3DRS_STENCILWRITEMASK: case D3DRS_TWOSIDEDSTENCILMODE: case D3DRS_CCW_STENCILFAIL:
    case D3DRS_CCW_STENCILZFAIL: case D3DRS_CCW_STENCILPASS: case D3DRS_CCW_STENCILFUNC: dirty_ |= DEPTH; break;

    case D3DRS_FILLMODE: case D3DRS_CULLMODE: case D3DRS_SCISSORTESTENABLE: case D3DRS_DEPTHBIAS: case D3DRS_SLOPESCALEDEPTHBIAS: case D3DRS_MULTISAMPLEANTIALIAS:
    case D3DRS_ANTIALIASEDLINEENABLE: dirty_ |= RASTER; break;

    case D3DRS_SRCBLEND: case D3DRS_DESTBLEND: case D3DRS_ALPHABLENDENABLE:
        if (value >= D3DBLEND_SRCCOLOR2 || pixelVariant_.dualSource || state == D3DRS_ALPHABLENDENABLE) dirty_ |= PROGRAMS;
        [[fallthrough]];
    case D3DRS_BLENDOP: case D3DRS_SEPARATEALPHABLENDENABLE: case D3DRS_SRCBLENDALPHA: case D3DRS_DESTBLENDALPHA: case D3DRS_BLENDOPALPHA: case D3DRS_COLORWRITEENABLE:
    case D3DRS_COLORWRITEENABLE1: case D3DRS_COLORWRITEENABLE2: case D3DRS_COLORWRITEENABLE3: case D3DRS_BLENDFACTOR: case D3DRS_MULTISAMPLEMASK: dirty_ |= BLEND; break;

    case D3DRS_ADAPTIVETESS_Y: covers_ = value == name('A', 'T', 'O', 'C'); [[fallthrough]];
    case D3DRS_ALPHATESTENABLE: dirty_ |= PROGRAMS | BLEND; break;
    case D3DRS_ALPHAFUNC: dirty_ |= PROGRAMS | PIXEL_EXTRA; break;
    case D3DRS_ALPHAREF: case D3DRS_TEXTUREFACTOR: case D3DRS_FOGCOLOR: dirty_ |= PIXEL_EXTRA; break;

    case D3DRS_FOGENABLE: case D3DRS_FOGTABLEMODE: case D3DRS_FOGVERTEXMODE: dirty_ |= PROGRAMS | PIXEL_EXTRA | FIXED_NUMBERS; break;
    case D3DRS_FOGSTART: case D3DRS_FOGEND: case D3DRS_FOGDENSITY: dirty_ |= PIXEL_EXTRA | FIXED_NUMBERS; break;

    case D3DRS_SHADEMODE: case D3DRS_SPECULARENABLE: case D3DRS_LIGHTING: case D3DRS_COLORVERTEX: case D3DRS_LOCALVIEWER: case D3DRS_NORMALIZENORMALS:
    case D3DRS_DIFFUSEMATERIALSOURCE: case D3DRS_SPECULARMATERIALSOURCE: case D3DRS_AMBIENTMATERIALSOURCE: case D3DRS_EMISSIVEMATERIALSOURCE: case D3DRS_VERTEXBLEND:
    case D3DRS_RANGEFOGENABLE: case D3DRS_POINTSPRITEENABLE: case D3DRS_POINTSCALEENABLE: dirty_ |= PROGRAMS; break;
    case D3DRS_AMBIENT: case D3DRS_POINTSCALE_A: case D3DRS_POINTSCALE_B: case D3DRS_POINTSCALE_C: dirty_ |= FIXED_NUMBERS; break;

    case D3DRS_CLIPPLANEENABLE: dirty_ |= PROGRAMS | VERTEX_EXTRA; break;
    case D3DRS_POINTSIZE:
        // Sizes that are names switch on what the makers of graphics chips have added.
        if (value == name('A', '2', 'M', '1') || value == name('A', '2', 'M', '0')) {
            covers_ = value == name('A', '2', 'M', '1');
            dirty_ |= PROGRAMS | BLEND;
        }
        [[fallthrough]];
    case D3DRS_POINTSIZE_MIN: case D3DRS_POINTSIZE_MAX: dirty_ |= VERTEX_EXTRA; break;
    case D3DRS_SRGBWRITEENABLE: dirty_ |= TARGETS; break;
    default: break;
    }
}

// ================ Where to ================

void Device9::applyTargets() {
    dirty_ &= ~uint32_t(TARGETS);
    std::array<ID3D11RenderTargetView*, 4> views = {};
    uint32_t set = 0;
    for (UINT i = 0; i < 4; i++) {
        if (!targets_[i].surface) continue;
        auto& storage = *targets_[i].surface->storage;
        storage.ready();
        Rtv* view = storage.target(targets_[i].surface->sub, state_.render[D3DRS_SRGBWRITEENABLE]);
        views[i] = view;
        if (view) set |= 1u << i;
    }
    Dsv* depth = nullptr;
    if (depth_.surface) {
        auto& storage = *depth_.surface->storage;
        storage.ready();
        bool read = false;
        if (storage.desc.texture && !(state_.render[D3DRS_ZWRITEENABLE] && state_.render[D3DRS_ZENABLE]))
            for (auto& t : state_.textures) read |= t && t->storage == &storage;
        depth = storage.depthTarget(depth_.surface->sub, read);
    }
    context().OMSetRenderTargets(4, views.data(), depth);
    if (set != targetsSet_) dirty_ |= PROGRAMS;
    targetsSet_ = set;
    // What transparency, the bias and samples come to depends on the formats.
    dirty_ |= BLEND | RASTER;
    // A texture that was drawn into may be read again, or the other way round.
    texturesDirty_ = ALL_SAMPLERS;
}

// ================ Shaders ================

bool Device9::usesWFog() const {
    const D3DMATRIX& p = state_.transforms[PROJECTION];
    return p.m[0][3] != 0 || p.m[1][3] != 0 || p.m[2][3] != 0 || p.m[3][3] != 1;
}

Program9::Code Device9::finish(std::optional<Translated> made, const std::string& error) {
    if (!made) {
        GD_LOG_SOME("a shader was not understood: %s", error.c_str());
        return {};
    }
    Program9::Code out;
    for (auto& b : made->bindings) {
        if (b.kind != Binding::Kind::Constants) continue;
        (b.slot ? out.extra : out.numbers) = true;
    }
    out.code = engine_->adopt(std::move(*made));
    return out;
}
Program9::Code Device9::vertexCode(Program9& program, const VertexVariant& variant) {
    for (auto& known : program.vertices)
        if (known.variant == variant) return known.code;
    std::string error;
    auto made = translate9(program.info, variant, {}, error);
    program.vertices.push_back({variant, finish(std::move(made), error)});
    return program.vertices.back().code;
}
Program9::Code Device9::pixelCode(Program9& program, const PixelVariant& variant) {
    for (auto& known : program.pixels)
        if (known.variant == variant) return known.code;
    std::string error;
    auto made = translate9(program.info, {}, variant, error);
    program.pixels.push_back({variant, finish(std::move(made), error)});
    return program.pixels.back().code;
}

void Device9::fillStages(FixedPixelKey& key, uint32_t& samplers) const {
    bool ended = false;
    for (UINT i = 0; i < 8; i++) {
        auto& to = key.stages[i];
        auto& s = state_.stage[i];
        DWORD op = s[D3DTSS_COLOROP], alphaOp = op == D3DTOP_DOTPRODUCT3 ? DWORD(D3DTOP_DISABLE) : s[D3DTSS_ALPHAOP];
        uint32_t of = argumentsOf(op), alphaOf = argumentsOf(alphaOp);
        const DWORD args[] = {s[D3DTSS_COLORARG0], s[D3DTSS_COLORARG1], s[D3DTSS_COLORARG2]};
        const DWORD alphaArgs[] = {s[D3DTSS_ALPHAARG0], s[D3DTSS_ALPHAARG1], s[D3DTSS_ALPHAARG2]};
        bool reads = readsTexture(op) || readsTexture(alphaOp), colors = false;
        for (int n = 0; n < 3; n++) {
            bool mine = (of >> n & 1) && (args[n] & D3DTA_SELECTMASK) == D3DTA_TEXTURE;
            colors |= mine;
            reads |= mine || ((alphaOf >> n & 1) && (alphaArgs[n] & D3DTA_SELECTMASK) == D3DTA_TEXTURE);
        }
        const Texels* t = state_.textures[i].get();
        // A stage whose colour wants a texture that is not there ends it, as the end of all stages does.
        ended |= op == D3DTOP_DISABLE || (colors && !t);
        if (ended) {
            to.colorOp = D3DTOP_DISABLE;
            continue;
        }
        to.colorOp = op;
        to.alphaOp = alphaOp;
        if (of & 1) to.colorArg0 = args[0] & 63;
        if (of & 2) to.colorArg1 = args[1] & 63;
        if (of & 4) to.colorArg2 = args[2] & 63;
        if (alphaOf & 1) to.alphaArg0 = alphaArgs[0] & 63;
        if (alphaOf & 2) to.alphaArg1 = alphaArgs[1] & 63;
        if (alphaOf & 4) to.alphaArg2 = alphaArgs[2] & 63;
        to.toTemp = (s[D3DTSS_RESULTARG] & D3DTA_SELECTMASK) == D3DTA_TEMP;
        if (!reads) continue;
        to.textured = true;
        to.dim = t ? dimOf(*t) - 2 : 0;
        samplers |= 1u << i;
        if (s[D3DTSS_TEXTURETRANSFORMFLAGS] & D3DTTFF_PROJECTED) key.variant.projected |= uint16_t(1u << i);
    }
    key.specular = state_.render[D3DRS_SPECULARENABLE] != 0;
}

void Device9::fillVertex(FixedVertexKey& key) const {
    auto& r = state_.render;
    const Declaration9& d = *state_.declaration;
    key.transformed = d.transformed;
    key.color0 = d.has >> FIXED_COLOR0 & 1;
    key.color1 = d.has >> FIXED_COLOR1 & 1;
    key.texcoords = d.texcoords;
    if (!d.transformed) {
        key.normals = d.has >> FIXED_NORMAL & 1;
        key.normalize = key.normals && r[D3DRS_NORMALIZENORMALS];
        key.lighting = r[D3DRS_LIGHTING] != 0;
        if (key.lighting) {
            key.specular = r[D3DRS_SPECULARENABLE] != 0;
            key.localViewer = key.specular && r[D3DRS_LOCALVIEWER];
            key.colorVertex = r[D3DRS_COLORVERTEX] != 0;
            if (key.colorVertex) {
                key.diffuseSource = r[D3DRS_DIFFUSEMATERIALSOURCE] & 3;
                key.specularSource = r[D3DRS_SPECULARMATERIALSOURCE] & 3;
                key.ambientSource = r[D3DRS_AMBIENTMATERIALSOURCE] & 3;
                key.emissiveSource = r[D3DRS_EMISSIVEMATERIALSOURCE] & 3;
            }
            uint32_t n = 0;
            for (auto& [index, light] : state_.lights)
                if (light.on && n < 8) key.lights |= uint32_t(light.light.Type) << n++ * 4;
        }
        static const uint8_t kinds[] = {0, PixelVariant::ExpFog, PixelVariant::Exp2Fog, PixelVariant::LinearFog};
        if (r[D3DRS_FOGENABLE] && !r[D3DRS_FOGTABLEMODE]) key.fog = kinds[r[D3DRS_FOGVERTEXMODE] & 3];
        key.rangeFog = key.fog && r[D3DRS_RANGEFOGENABLE];
        DWORD blends = r[D3DRS_VERTEXBLEND];
        if (blends <= D3DVBF_3WEIGHTS && (d.has >> FIXED_WEIGHTS & 1)) key.blends = blends;
    }
    if (points_) {
        key.pointSize = d.has >> FIXED_PSIZE & 1;
        key.pointScale = !d.transformed && r[D3DRS_POINTSCALEENABLE];
    }
    for (UINT i = 0; i < 8; i++) {
        if (!(key.variant.places >> (PLACE_TEXCOORD0 + i) & 1)) continue;
        DWORD from = state_.stage[i][D3DTSS_TEXCOORDINDEX], flags = state_.stage[i][D3DTSS_TEXTURETRANSFORMFLAGS];
        key.coordIndex |= (from & 7) << i * 3;
        if (!d.transformed) {
            DWORD source = from >> 16;
            if (source == 4) key.sphere |= 1u << i;
            else key.coordSource |= (source & 3) << i * 2;
            key.transforms |= std::min<DWORD>(flags & 7, 4) << i * 3;
        }
        if (flags & D3DTTFF_PROJECTED) key.sphere |= 1u << (8 + i);
    }
}

bool Device9::applyPrograms() {
    auto& r = state_.render;
    const Declaration9& d = *state_.declaration;
    Program9* vertex = state_.vertexShader && !d.transformed ? state_.vertexShader->program.get() : nullptr;
    Program9* pixel = state_.pixelShader ? state_.pixelShader->program.get() : nullptr;
    if (d.transformed != transformed_) {
        transformed_ = d.transformed;
        dirty_ |= RASTER | VIEWPORT | VERTEX_EXTRA;
    }

    // ---- Pixels ----
    PixelVariant pv;
    bool older = !pixel || pixel->info.major < 3;
    if (older && r[D3DRS_FOGENABLE]) {
        static const uint8_t kinds[] = {PixelVariant::VertexFog, PixelVariant::ExpFog, PixelVariant::Exp2Fog, PixelVariant::LinearFog};
        pv.fog = kinds[r[D3DRS_FOGTABLEMODE] & 3];
        pv.fogByW = pv.fog != PixelVariant::VertexFog && usesWFog();
    }
    UINT samples = targets_[0].surface ? targets_[0].surface->storage->desc.samples : 1;
    pv.alphaTest = r[D3DRS_ALPHATESTENABLE] && r[D3DRS_ALPHAFUNC] != D3DCMP_ALWAYS && !(covers_ && samples > 1);
    pv.flat = r[D3DRS_SHADEMODE] == D3DSHADE_FLAT;
    pv.pointSprite = points_ && r[D3DRS_POINTSPRITEENABLE];
    pv.outputs = uint16_t(targetsSet_ & (pixel ? pixel->info.outputs : 1));
    auto second = [](DWORD b) { return b == D3DBLEND_SRCCOLOR2 || b == D3DBLEND_INVSRCCOLOR2; };
    bool dual = r[D3DRS_ALPHABLENDENABLE] && (second(r[D3DRS_SRCBLEND]) || second(r[D3DRS_DESTBLEND])) && pixel && (pixel->info.outputs & 3) == 3 &&
                engine_->gpu().caps.features.dualSrcBlend;
    if (dual) {
        pv.dualSource = 1;
        pv.outputs &= 1;
    }
    if (dual != (pixelVariant_.dualSource != 0)) dirty_ |= BLEND;

    FixedPixelKey pixelKey;
    memset(&pixelKey, 0, sizeof pixelKey);
    uint32_t used = 0;
    uint8_t dims[SAMPLERS] = {};
    if (pixel) {
        used = pixel->info.samplers;
        bool tells = pixel->info.major >= 2;
        for (uint32_t left = used; left; left &= left - 1) {
            uint32_t i = uint32_t(__builtin_ctz(left));
            const Texels* t = state_.textures[i].get();
            dims[i] = tells && pixel->info.dims[i] ? pixel->info.dims[i] : t ? dimOf(*t) : 2;
            if (!tells) {
                pv.dims |= uint32_t(dims[i] - 2) << i * 2;
                if (i < 8 && (state_.stage[i][D3DTSS_TEXTURETRANSFORMFLAGS] & D3DTTFF_PROJECTED)) pv.projected |= uint16_t(1u << i);
            }
        }
    } else {
        fillStages(pixelKey, used);
        pv.projected = pixelKey.variant.projected;
        for (UINT i = 0; i < 8; i++) dims[i] = uint8_t(pixelKey.stages[i].dim + 2);
    }
    for (uint32_t left = used; left; left &= left - 1) {
        uint32_t i = uint32_t(__builtin_ctz(left));
        const Texels* t = state_.textures[i].get();
        if (t && t->storage->format.compares && t->storage->image && dimOf(*t) == dims[i]) pv.compared |= uint16_t(1u << i);
    }
    Program9::Code pixelMade;
    uint32_t reads;
    if (pixel) {
        pixelMade = pixelCode(*pixel, pv);
        reads = pixel->info.reads;
        if (older && pv.fog != PixelVariant::VertexFog) reads &= ~(1u << PLACE_FOG);
    } else {
        pixelKey.variant = pv;
        reads = fixedPlaces(pixelKey);
        auto [at, fresh] = fixed_.try_emplace("p" + bytesOf(pixelKey));
        if (fresh) {
            std::string error;
            auto made = fixedPixel(pixelKey, error);
            at->second = finish(std::move(made), error);
        }
        pixelMade = at->second;
    }

    // ---- Vertices ----
    VertexVariant vv;
    vv.points = points_;
    if (!transformed_) vv.clipPlanes = uint8_t(__builtin_popcount(r[D3DRS_CLIPPLANEENABLE] & 63));
    Program9::Code vertexMade;
    if (vertex) {
        vv.places = vertex->info.writes | reads;
        used |= (vertex->info.samplers & 15) << 16;
        for (UINT i = 0; i < 4; i++) dims[16 + i] = vertex->info.dims[i] ? vertex->info.dims[i] : 2;
        vertexMade = vertexCode(*vertex, vv);
    } else {
        vv.places = reads;
        FixedVertexKey key;
        memset(&key, 0, sizeof key);
        key.variant = vv;
        fillVertex(key);
        auto [at, fresh] = fixed_.try_emplace("v" + bytesOf(key));
        if (fresh) {
            std::string error;
            auto made = fixedVertex(key, error);
            at->second = finish(std::move(made), error);
        }
        vertexMade = at->second;
    }
    pixelVariant_ = pv;
    vertexVariant_ = vv;

    // ---- What is new about them ----
    auto put = [&](Stage stage, Program9::Code& now, Program9::Code& made) {
        if (!(now.code == made.code.get())) context().emit([stage, code = made.code](Renderer& to) { to.setShader(stage, code.get()); });
        now = made;
    };
    if (!(programs_[0] == vertex) || !(codes_[0].code == vertexMade.code.get())) dirty_ |= LAYOUT;
    // Planes are given in different places with and without a shader.
    if (!vertex != !programs_[0]) dirty_ |= FIXED_NUMBERS | VERTEX_EXTRA;
    put(Stage::Vertex, codes_[0], vertexMade);
    put(Stage::Pixel, codes_[1], pixelMade);
    programs_[0] = vertex;
    programs_[1] = pixel;
    const uint32_t floats[] = {VERTEX_FLOATS, PIXEL_FLOATS};
    for (int i = 0; i < 2; i++) {
        const Program9* p = programs_[i].get();
        if (!p) continue;
        bool overlays = p->info.indexed && !p->info.defined.empty();
        if (p->info.floats > floatsUp_[i] || overlaid_[i] != (overlays ? p : nullptr)) dirty_ |= floats[i];
    }
    for (UINT i = 0; i < SAMPLERS; i++) {
        if (!(used >> i & 1) || dims_[i] == dims[i]) continue;
        dims_[i] = dims[i];
        texturesDirty_ |= 1u << i;
    }
    samplersDirty_ |= compared_ ^ pv.compared;
    compared_ = pv.compared;
    samplersUsed_ = used;
    return codes_[0].code && codes_[1].code;
}

// ================ Vertices ================

void Device9::applyLayout() {
    const Declaration9& d = *state_.declaration;
    std::vector<VertexElement> elements;
    auto add = [&](const D3DVERTEXELEMENT9& e, uint32_t reg) {
        UINT frequency = e.Stream < 16 ? state_.streams[e.Stream].frequency : 1;
        bool instanced = frequency & D3DSTREAMSOURCE_INSTANCEDATA;
        elements.push_back({reg, e.Stream, e.Offset, elementFormat(e.Type), instanced ? std::max(1u, frequency & 0x3FFFFFFF) : 0, instanced});
    };
    // What the declaration lacks is nothing, and one in the last place.
    auto lacks = [&](uint32_t reg) { elements.push_back({reg, 31, 0, VK_FORMAT_R32_SFLOAT, 1, true}); };
    if (const Program9* p = programs_[0].get()) {
        for (auto& i : p->info.inputs) {
            const D3DVERTEXELEMENT9* e = d.find(i.usage, i.index);
            if (!e && i.usage == D3DDECLUSAGE_POSITION) e = d.find(D3DDECLUSAGE_POSITIONT, i.index);
            if (e) add(*e, i.reg);
            else lacks(i.reg);
        }
    } else {
        for (auto& e : d.elements) {
            uint32_t reg = fixedRegister(e.Usage, e.UsageIndex);
            if (reg != NO_REGISTER) add(e, reg);
        }
        for (uint32_t reg = 0; reg < FIXED_INPUTS; reg++)
            if (!(d.has >> reg & 1)) lacks(reg);
    }
    std::string key;
    for (auto& e : elements) {
        const uint32_t words[] = {e.reg | e.slot << 8 | e.offset << 16, uint32_t(e.format), e.divisor << 1 | e.instanced};
        key.append(reinterpret_cast<const char*>(words), sizeof words);
    }
    auto& known = layouts_[key];
    if (!known) known = new InputLayout(engine_.get(), std::move(elements));
    context().IASetInputLayout(known.get());
}

void Device9::applyStreams() {
    for (uint32_t left = state_.declaration->streams; left; left &= left - 1) {
        UINT i = UINT(__builtin_ctz(left));
        auto& s = state_.streams[i];
        ID3D11Buffer* buffer = s.buffer ? s.buffer->ready() : nullptr;
        UINT stride = s.stride, offset = s.offset;
        if (!i && givenVertices_.buffer) {
            buffer = givenVertices_.buffer;
            stride = givenVertices_.stride;
            offset = 0;
        }
        context().IASetVertexBuffers(i, 1, &buffer, &stride, &offset);
    }
}

// ================ States ================

void Device9::applyBlend() {
    auto& r = state_.render;
    std::array<uint32_t, 4> key = {};
    static const D3DRENDERSTATETYPE masks[] = {D3DRS_COLORWRITEENABLE, D3DRS_COLORWRITEENABLE1, D3DRS_COLORWRITEENABLE2, D3DRS_COLORWRITEENABLE3};
    UINT samples = 1;
    uint32_t opaque = 0;
    for (UINT i = 0; i < 4; i++) {
        if (!(targetsSet_ >> i & 1)) continue;
        auto& storage = *targets_[i].surface->storage;
        samples = std::max(samples, storage.desc.samples);
        key[1] |= (r[masks[i]] & 15) << i * 4;
        if (!storage.format.alpha) opaque |= 1u << i;
    }
    bool covers = covers_ && samples > 1;
    key[1] |= uint32_t(covers) << 16;
    if (r[D3DRS_ALPHABLENDENABLE]) {
        DWORD from = r[D3DRS_SRCBLEND], to = r[D3DRS_DESTBLEND];
        // Both at once, which the first says for the two of them.
        if (from == D3DBLEND_BOTHSRCALPHA) from = D3DBLEND_SRCALPHA, to = D3DBLEND_INVSRCALPHA;
        if (from == D3DBLEND_BOTHINVSRCALPHA) from = D3DBLEND_INVSRCALPHA, to = D3DBLEND_SRCALPHA;
        if (!pixelVariant_.dualSource) {
            auto one = [](DWORD b) { return b == D3DBLEND_SRCCOLOR2 ? DWORD(D3DBLEND_SRCCOLOR) : b == D3DBLEND_INVSRCCOLOR2 ? DWORD(D3DBLEND_INVSRCCOLOR) : b; };
            from = one(from);
            to = one(to);
        }
        DWORD op = r[D3DRS_BLENDOP], alphaFrom = from, alphaTo = to, alphaOp = op;
        if (r[D3DRS_SEPARATEALPHABLENDENABLE]) {
            alphaFrom = r[D3DRS_SRCBLENDALPHA];
            alphaTo = r[D3DRS_DESTBLENDALPHA];
            alphaOp = r[D3DRS_BLENDOPALPHA];
            if (alphaFrom == D3DBLEND_BOTHSRCALPHA) alphaFrom = D3DBLEND_SRCALPHA, alphaTo = D3DBLEND_INVSRCALPHA;
            if (alphaFrom == D3DBLEND_BOTHINVSRCALPHA) alphaFrom = D3DBLEND_INVSRCALPHA, alphaTo = D3DBLEND_SRCALPHA;
        }
        key[0] = 1 | (from & 31) << 1 | (to & 31) << 6 | (op & 7) << 11 | (alphaFrom & 31) << 14 | (alphaTo & 31) << 19 | (alphaOp & 7) << 24;
        key[1] |= opaque << 20;
    }
    auto& known = blends_[key];
    if (!known) {
        D3D11_BLEND_DESC1 d = {};
        d.AlphaToCoverageEnable = covers;
        d.IndependentBlendEnable = TRUE;
        for (UINT i = 0; i < 8; i++) {
            auto& t = d.RenderTarget[i];
            t.RenderTargetWriteMask = i < 4 ? UINT8(key[1] >> i * 4 & 15) : 0;
            t.BlendEnable = key[0] & 1;
            // Where nothing is kept of transparency, everything there is as solid as can be.
            bool solid = i < 4 && (key[1] >> (20 + i) & 1);
            auto factor = [&](uint32_t b) {
                if (solid && b == D3DBLEND_DESTALPHA) return D3D11_BLEND_ONE;
                if (solid && b == D3DBLEND_INVDESTALPHA) return D3D11_BLEND_ZERO;
                return b ? D3D11_BLEND(b) : D3D11_BLEND_ZERO;
            };
            t.SrcBlend = factor(key[0] >> 1 & 31);
            t.DestBlend = factor(key[0] >> 6 & 31);
            t.BlendOp = D3D11_BLEND_OP(key[0] >> 11 & 7);
            t.SrcBlendAlpha = factor(key[0] >> 14 & 31);
            t.DestBlendAlpha = factor(key[0] >> 19 & 31);
            t.BlendOpAlpha = D3D11_BLEND_OP(key[0] >> 24 & 7);
        }
        known = new BlendState(engine_.get(), d);
    }
    float factor[4];
    color(factor, r[D3DRS_BLENDFACTOR]);
    bool maskable = samples > 1 && targets_[0].surface && targets_[0].surface->storage->desc.multisample != D3DMULTISAMPLE_NONMASKABLE;
    context().OMSetBlendState(known.get(), factor, maskable ? r[D3DRS_MULTISAMPLEMASK] : ~0u);
}

void Device9::applyDepth() {
    auto& r = state_.render;
    std::array<uint32_t, 4> key = {};
    if (r[D3DRS_ZENABLE]) key[0] = 1 | (r[D3DRS_ZWRITEENABLE] ? 2 : 0) | (r[D3DRS_ZFUNC] & 15) << 2;
    if (r[D3DRS_STENCILENABLE]) {
        key[0] |= 64;
        auto side = [&](D3DRENDERSTATETYPE fail, D3DRENDERSTATETYPE deep, D3DRENDERSTATETYPE pass, D3DRENDERSTATETYPE func) {
            return (r[fail] & 15) | (r[deep] & 15) << 4 | (r[pass] & 15) << 8 | (r[func] & 15) << 12;
        };
        uint32_t front = side(D3DRS_STENCILFAIL, D3DRS_STENCILZFAIL, D3DRS_STENCILPASS, D3DRS_STENCILFUNC), back = front;
        if (r[D3DRS_TWOSIDEDSTENCILMODE]) back = side(D3DRS_CCW_STENCILFAIL, D3DRS_CCW_STENCILZFAIL, D3DRS_CCW_STENCILPASS, D3DRS_CCW_STENCILFUNC);
        key[1] = front | back << 16;
        key[2] = (r[D3DRS_STENCILMASK] & 255) | (r[D3DRS_STENCILWRITEMASK] & 255) << 8;
    }
    auto& known = depths_[key];
    if (!known) {
        D3D11_DEPTH_STENCIL_DESC d = {};
        d.DepthEnable = key[0] & 1;
        d.DepthWriteMask = key[0] & 2 ? D3D11_DEPTH_WRITE_MASK_ALL : D3D11_DEPTH_WRITE_MASK_ZERO;
        d.DepthFunc = d.DepthEnable ? D3D11_COMPARISON_FUNC(key[0] >> 2 & 15) : D3D11_COMPARISON_ALWAYS;
        d.StencilEnable = key[0] >> 6 & 1;
        d.StencilReadMask = UINT8(key[2]);
        d.StencilWriteMask = UINT8(key[2] >> 8);
        auto side = [](uint32_t v) {
            auto op = [](uint32_t o) { return D3D11_STENCIL_OP(o >= 1 && o <= 8 ? o : 1); };
            uint32_t func = v >> 12 & 15;
            return D3D11_DEPTH_STENCILOP_DESC{op(v & 15), op(v >> 4 & 15), op(v >> 8 & 15), D3D11_COMPARISON_FUNC(func ? func : 8)};
        };
        d.FrontFace = side(key[1] & 0xFFFF);
        d.BackFace = side(key[1] >> 16);
        known = new DepthState(engine_.get(), d);
    }
    context().OMSetDepthStencilState(known.get(), r[D3DRS_STENCILREF] & 255);
}

void Device9::applyRaster() {
    auto& r = state_.render;
    std::array<uint32_t, 4> key = {};
    bool wires = r[D3DRS_FILLMODE] == D3DFILL_WIREFRAME || r[D3DRS_FILLMODE] == D3DFILL_POINT;
    DWORD cull = r[D3DRS_CULLMODE];
    key[0] = uint32_t(wires) | (cull >= D3DCULL_NONE && cull <= D3DCULL_CCW ? cull : 1) << 1 | uint32_t(r[D3DRS_SCISSORTESTENABLE] != 0) << 3 |
             uint32_t(r[D3DRS_MULTISAMPLEANTIALIAS] != 0) << 4 | uint32_t(r[D3DRS_ANTIALIASEDLINEENABLE] != 0) << 5 | uint32_t(!transformed_) << 6;
    if (depth_.surface) {
        // A bias is a part of all the depth there is; the engine counts it in steps.
        double steps = double(number(r[D3DRS_DEPTHBIAS])) * double(1u << depth_.surface->storage->format.bits);
        key[1] = uint32_t(int32_t(std::clamp(std::isfinite(steps) ? steps : 0., -2e9, 2e9)));
        float slope = number(r[D3DRS_SLOPESCALEDEPTHBIAS]);
        key[2] = std::bit_cast<uint32_t>(std::isfinite(slope) ? slope : 0.f);
    }
    auto& known = rasters_[key];
    if (!known) {
        D3D11_RASTERIZER_DESC2 d = {};
        d.FillMode = key[0] & 1 ? D3D11_FILL_WIREFRAME : D3D11_FILL_SOLID;
        d.CullMode = D3D11_CULL_MODE(key[0] >> 1 & 3);
        d.DepthBias = INT(key[1]);
        d.SlopeScaledDepthBias = std::bit_cast<float>(key[2]);
        d.ScissorEnable = key[0] >> 3 & 1;
        d.MultisampleEnable = key[0] >> 4 & 1;
        d.AntialiasedLineEnable = key[0] >> 5 & 1;
        d.DepthClipEnable = key[0] >> 6 & 1;
        known = new RasterState(engine_.get(), d);
    }
    context().RSSetState(known.get());
}

// ================ Textures ================

Srv* Device9::black(uint32_t dim) {
    dim = std::clamp(dim, 2u, 4u);
    auto& known = black_[dim - 2];
    if (!known) {
        StorageDesc d = {};
        d.width = d.height = 1;
        d.layers = dim == 3 ? 6 : 1;
        d.volume = dim == 4;
        d.format = D3DFMT_A8R8G8B8;
        d.pool = D3DPOOL_MANAGED;
        known = new Storage9(*this, d);
        if (FAILED(known->create())) {
            known = nullptr;
            return nullptr;
        }
        for (UINT i = 0; i < d.layers; i++) {
            D3DLOCKED_BOX locked;
            if (FAILED(known->lock(i, &locked, nullptr, 0))) continue;
            *static_cast<uint32_t*>(locked.pBits) = 0xFF000000;
            known->unlock(i);
        }
    }
    known->ready();
    return known->view(false, 0);
}

SamplerState* Device9::sampler(UINT slot) {
    auto& s = state_.sampler[slot];
    bool compares = compared_ >> slot & 1;
    auto address = [&](D3DSAMPLERSTATETYPE t) { return s[t] >= 1 && s[t] <= 5 ? s[t] : DWORD(D3DTADDRESS_WRAP); };
    DWORD u = address(D3DSAMP_ADDRESSU), v = address(D3DSAMP_ADDRESSV), w = address(D3DSAMP_ADDRESSW);
    DWORD most = std::clamp<DWORD>(s[D3DSAMP_MAXANISOTROPY], 1, 16);
    bool slanted = most > 1 && (s[D3DSAMP_MINFILTER] == D3DTEXF_ANISOTROPIC || s[D3DSAMP_MAGFILTER] == D3DTEXF_ANISOTROPIC);
    bool smaller = s[D3DSAMP_MINFILTER] >= D3DTEXF_LINEAR, larger = s[D3DSAMP_MAGFILTER] >= D3DTEXF_LINEAR;
    DWORD mips = std::min<DWORD>(s[D3DSAMP_MIPFILTER], 2);
    std::array<uint32_t, 4> key = {};
    key[0] = u | v << 3 | w << 6 | uint32_t(smaller) << 9 | uint32_t(larger) << 10 | mips << 11 | (slanted ? most : 0) << 13 | std::min<DWORD>(s[D3DSAMP_MAXMIPLEVEL], 15) << 18 |
             uint32_t(compares) << 22;
    float bias = number(s[D3DSAMP_MIPMAPLODBIAS]);
    if (mips && std::isfinite(bias)) key[1] = std::bit_cast<uint32_t>(bias);
    if (u == D3DTADDRESS_BORDER || v == D3DTADDRESS_BORDER || w == D3DTADDRESS_BORDER) key[2] = s[D3DSAMP_BORDERCOLOR];
    auto& known = samplers_[key];
    if (!known) {
        D3D11_SAMPLER_DESC d = {};
        uint32_t filter = (smaller || slanted ? 16 : 0) | (larger || slanted ? 4 : 0) | (mips == 2 ? 1 : 0) | (slanted ? 64 : 0) | (compares ? 128 : 0);
        d.Filter = D3D11_FILTER(filter);
        d.AddressU = D3D11_TEXTURE_ADDRESS_MODE(u);
        d.AddressV = D3D11_TEXTURE_ADDRESS_MODE(v);
        d.AddressW = D3D11_TEXTURE_ADDRESS_MODE(w);
        d.MipLODBias = std::bit_cast<float>(key[1]);
        d.MaxAnisotropy = slanted ? most : 1;
        d.ComparisonFunc = compares ? D3D11_COMPARISON_LESS_EQUAL : D3D11_COMPARISON_NEVER;
        color(d.BorderColor, key[2]);
        d.MinLOD = float(key[0] >> 18 & 15);
        // Without smaller levels only the largest is there; a little room is left for Vulkan to tell
        // whether a texture is made smaller or larger.
        d.MaxLOD = mips ? 1000 : d.MinLOD + 0.25f;
        Ref<SamplerState> made = new SamplerState(engine_.get(), engine_->gpu(), d);
        if (!made->create()) return nullptr;
        known = made;
    }
    return known.get();
}

void Device9::applyTextures(uint32_t slots) {
    uint32_t textures = texturesDirty_ & slots, samplers = samplersDirty_ & slots;
    texturesDirty_ &= ~textures;
    samplersDirty_ &= ~samplers;
    for (uint32_t left = textures; left; left &= left - 1) {
        UINT i = UINT(__builtin_ctz(left));
        Texels* t = state_.textures[i].get();
        Srv* view = nullptr;
        if (t && dimOf(*t) == dims_[i]) {
            t->storage->ready();
            view = t->storage->view(state_.sampler[i][D3DSAMP_SRGBTEXTURE], t->lod);
        }
        if (!view) view = black(dims_[i]);
        ID3D11ShaderResourceView* given = view;
        if (i < 16) context().PSSetShaderResources(i, 1, &given);
        else context().VSSetShaderResources(i - 16, 1, &given);
    }
    for (uint32_t left = samplers; left; left &= left - 1) {
        UINT i = UINT(__builtin_ctz(left));
        ID3D11SamplerState* given = sampler(i);
        if (i < 16) context().PSSetSamplers(i, 1, &given);
        else context().VSSetSamplers(i - 16, 1, &given);
    }
}

// ================ Numbers ================

uint8_t* Device9::take(Ring& ring, UINT bytes, UINT alignment, UINT bind, UINT& offset, bool& renewed) {
    renewed = false;
    if (!ring.buffer || bytes > ring.size) {
        UINT size = std::max(ring.size, 1u << 20);
        while (size < bytes && size < 1u << 31) size *= 2;
        D3D11_BUFFER_DESC d = {size, D3D11_USAGE_DYNAMIC, bind, D3D11_CPU_ACCESS_WRITE, 0, 0};
        Ref<Buffer> made = new Buffer(engine_.get(), engine_->gpu(), d);
        if (!made->create(nullptr)) return nullptr;
        ring = {made, size, 0};
        renewed = true;
    }
    UINT at = (ring.at + alignment - 1) / alignment * alignment;
    if (at > ring.size || bytes > ring.size - at) {
        D3D11_MAPPED_SUBRESOURCE m;
        if (FAILED(context().Map(ring.buffer.get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return nullptr;
        at = 0;
        renewed = true;
    }
    offset = at;
    ring.at = at + bytes;
    return ring.buffer->front.mapped + at;
}

void Device9::fillExtra(VertexExtra& out) {
    auto& r = state_.render;
    memcpy(out.ints, state_.vertex.ints, sizeof out.ints);
    out.bools[0] = state_.vertex.bools;
    if (vertexVariant_.clipPlanes) {
        // Without a shader planes are given in the world, and else where the shader puts its vertices.
        D3DMATRIX back = {};
        if (!programs_[0]) back = inverted(times(state_.transforms[VIEW], state_.transforms[PROJECTION]));
        uint32_t n = 0;
        for (uint32_t left = r[D3DRS_CLIPPLANEENABLE] & 63; left; left &= left - 1) {
            const float* plane = state_.clip[__builtin_ctz(left)];
            for (int i = 0; i < 4; i++) {
                float sum = 0;
                for (int k = 0; k < 4; k++) sum += back.m[i][k] * plane[k];
                out.clip[n][i] = programs_[0] ? plane[i] : sum;
            }
            n++;
        }
    }
    float size = number(r[D3DRS_POINTSIZE]), most = engine_->gpu().caps.properties.limits.pointSizeRange[1];
    // A name of something else is no size.
    out.point[0] = size >= 0 && size <= 65536 ? size : 1;
    out.point[1] = std::clamp(number(r[D3DRS_POINTSIZE_MIN]), 1.f, most);
    out.point[2] = std::clamp(number(r[D3DRS_POINTSIZE_MAX]), out.point[1], most);
    auto& v = state_.viewport;
    float w = 2 / float(std::max<DWORD>(v.Width, 1)), h = -2 / float(std::max<DWORD>(v.Height, 1));
    const float scale[] = {w, h, 1, 0}, offset[] = {-1 - float(v.X) * w, 1 - float(v.Y) * h, 0, 1};
    memcpy(out.screenScale, scale, sizeof scale);
    memcpy(out.screenOffset, offset, sizeof offset);
}

namespace {

// Linear fog is so much for each step away and so much to begin with.
void fogLine(const DWORD* r, float& scale, float& offset) {
    float start = number(r[D3DRS_FOGSTART]), end = number(r[D3DRS_FOGEND]), length = end - start;
    if (std::abs(length) < 1e-6f) length = 1e-6f;
    scale = -1 / length;
    offset = end / length;
}

}  // namespace

void Device9::fillExtra(PixelExtra& out) {
    auto& r = state_.render;
    memcpy(out.ints, state_.pixel.ints, sizeof out.ints);
    out.bools[0] = state_.pixel.bools;
    color(out.fogColor, r[D3DRS_FOGCOLOR]);
    fogLine(r, out.fog[0], out.fog[1]);
    out.fog[2] = number(r[D3DRS_FOGDENSITY]);
    out.alpha[0] = r[D3DRS_ALPHAREF] & 255;
    out.alpha[1] = r[D3DRS_ALPHAFUNC] - 1 & 7;
    color(out.factor, r[D3DRS_TEXTUREFACTOR]);
    for (int i = 0; i < 8; i++) {
        auto& s = state_.stage[i];
        color(out.constants[i], s[D3DTSS_CONSTANT]);
        const float bump[] = {number(s[D3DTSS_BUMPENVMAT00]), number(s[D3DTSS_BUMPENVMAT01]), number(s[D3DTSS_BUMPENVMAT10]), number(s[D3DTSS_BUMPENVMAT11])};
        memcpy(out.bump[i], bump, sizeof bump);
        out.luminance[i][0] = number(s[D3DTSS_BUMPENVLSCALE]);
        out.luminance[i][1] = number(s[D3DTSS_BUMPENVLOFFSET]);
    }
}

void Device9::fillFixed(FixedVertexConstants& out) {
    auto& r = state_.render;
    const D3DMATRIX& view = state_.transforms[VIEW];
    int count = 1 + (r[D3DRS_VERTEXBLEND] <= D3DVBF_3WEIGHTS ? int(r[D3DRS_VERTEXBLEND]) : 0);
    for (int i = 0; i < count; i++) {
        D3DMATRIX both = times(state_.transforms[WORLD0 + i], view);
        memcpy(out.worldView[i], both.m, sizeof both.m);
        // Normals stay upright on what is stretched.
        for (int k = 0; k < 3; k++) both.m[3][k] = both.m[k][3] = 0;
        both.m[3][3] = 1;
        D3DMATRIX turned = inverted(both);
        for (int y = 0; y < 3; y++)
            for (int x = 0; x < 3; x++) out.normal[i][y][x] = turned.m[x][y];
    }
    memcpy(out.projection, state_.transforms[PROJECTION].m, sizeof out.projection);
    for (int i = 0; i < 8; i++) memcpy(out.texture[i], state_.transforms[TEXTURE0 + i].m, sizeof out.texture[i]);
    int n = 0;
    for (auto& [index, known] : state_.lights) {
        if (!known.on || n == 8) continue;
        const D3DLIGHT9& from = known.light;
        auto& to = out.lights[n++];
        memcpy(to.diffuse, &from.Diffuse, 16);
        memcpy(to.specular, &from.Specular, 16);
        memcpy(to.ambient, &from.Ambient, 16);
        const float p[] = {from.Position.x, from.Position.y, from.Position.z}, d[] = {from.Direction.x, from.Direction.y, from.Direction.z};
        float length = 0;
        for (int x = 0; x < 3; x++) {
            to.position[x] = p[0] * view.m[0][x] + p[1] * view.m[1][x] + p[2] * view.m[2][x] + view.m[3][x];
            to.direction[x] = d[0] * view.m[0][x] + d[1] * view.m[1][x] + d[2] * view.m[2][x];
            length += to.direction[x] * to.direction[x];
        }
        if (length > 0)
            for (int x = 0; x < 3; x++) to.direction[x] /= std::sqrt(length);
        to.range[0] = from.Range;
        to.range[1] = from.Falloff;
        to.range[2] = std::cos(from.Theta / 2);
        to.range[3] = std::cos(from.Phi / 2);
        to.attenuation[0] = from.Attenuation0;
        to.attenuation[1] = from.Attenuation1;
        to.attenuation[2] = from.Attenuation2;
    }
    memcpy(out.materialDiffuse, &state_.material.Diffuse, 16);
    memcpy(out.materialAmbient, &state_.material.Ambient, 16);
    memcpy(out.materialSpecular, &state_.material.Specular, 16);
    memcpy(out.materialEmissive, &state_.material.Emissive, 16);
    color(out.ambient, r[D3DRS_AMBIENT]);
    out.misc[0] = state_.material.Power;
    fogLine(r, out.misc[1], out.misc[2]);
    out.misc[3] = number(r[D3DRS_FOGDENSITY]);
    out.pointScale[0] = number(r[D3DRS_POINTSCALE_A]);
    out.pointScale[1] = number(r[D3DRS_POINTSCALE_B]);
    out.pointScale[2] = number(r[D3DRS_POINTSCALE_C]);
    out.pointScale[3] = float(state_.viewport.Height);
}

void Device9::applyNumbers() {
    struct Part {
        uint32_t flag;
        bool wanted;
        UINT bytes;
    };
    const uint32_t first = programs_[0] ? uint32_t(VERTEX_FLOATS) : uint32_t(FIXED_NUMBERS);
    const Part parts[2][2] = {
        {{first, codes_[0].numbers, programs_[0] ? programs_[0]->info.floats * 16 : UINT(sizeof(FixedVertexConstants))}, {VERTEX_EXTRA, codes_[0].extra, sizeof(VertexExtra)}},
        {{PIXEL_FLOATS, codes_[1].numbers, programs_[1] ? programs_[1]->info.floats * 16 : 0}, {PIXEL_EXTRA, codes_[1].extra, sizeof(PixelExtra)}},
    };
    auto rounded = [](UINT bytes) { return (bytes + 255) & ~255u; };
    UINT needed = 0;
    for (auto& stage : parts)
        for (auto& p : stage)
            if (p.wanted && p.bytes && (dirty_ & p.flag)) needed += rounded(p.bytes);
    if (!needed) return;
    bool renewed;
    UINT at;
    if (!numbers_.buffer || needed > numbers_.size - std::min(numbers_.size, (numbers_.at + 255) & ~255u)) {
        // All that is bound goes with the old memory, and has to be put into the new.
        dirty_ |= VERTEX_FLOATS | PIXEL_FLOATS | VERTEX_EXTRA | PIXEL_EXTRA | FIXED_NUMBERS;
        needed = 0;
        for (auto& stage : parts)
            for (auto& p : stage)
                if (p.wanted && p.bytes) needed += rounded(p.bytes);
    }
    uint8_t* to = take(numbers_, needed, 256, D3D11_BIND_CONSTANT_BUFFER, at, renewed);
    if (!to) return;
    for (int stage = 0; stage < 2; stage++)
        for (int slot = 0; slot < 2; slot++) {
            auto& p = parts[stage][slot];
            if (!p.wanted || !p.bytes || !(dirty_ & p.flag)) continue;
            dirty_ &= ~p.flag;
            if (slot) {
                // Put together aside: the chip's memory is slow to go back to.
                if (stage) {
                    PixelExtra extra = {};
                    fillExtra(extra);
                    memcpy(to, &extra, sizeof extra);
                } else {
                    VertexExtra extra = {};
                    fillExtra(extra);
                    memcpy(to, &extra, sizeof extra);
                }
            } else if (const Program9* program = programs_[stage].get()) {
                memcpy(to, (stage ? state_.pixel : state_.vertex).floats, p.bytes);
                bool overlays = program->info.indexed && !program->info.defined.empty();
                if (overlays)
                    for (auto& d : program->info.defined)
                        if (d.reg < program->info.floats) memcpy(to + d.reg * 16, d.bits, 16);
                floatsUp_[stage] = program->info.floats;
                overlaid_[stage] = overlays ? program : nullptr;
            } else {
                FixedVertexConstants fixed = {};
                fillFixed(fixed);
                memcpy(to, &fixed, sizeof fixed);
                floatsUp_[0] = 0;
                overlaid_[0] = nullptr;
            }
            ID3D11Buffer* buffer = numbers_.buffer.get();
            UINT start = at / 16, registers = rounded(p.bytes) / 16;
            if (stage) context().PSSetConstantBuffers1(UINT(slot), 1, &buffer, &start, &registers);
            else context().VSSetConstantBuffers1(UINT(slot), 1, &buffer, &start, &registers);
            to += rounded(p.bytes);
            at += rounded(p.bytes);
        }
}

// ================ Drawing ================

bool Device9::prepare(D3DPRIMITIVETYPE type, bool indexed) {
    if (!state_.declaration || !state_.viewport.Width || !state_.viewport.Height) return false;
    bool points = type == D3DPT_POINTLIST;
    if (points != points_) {
        points_ = points;
        dirty_ |= PROGRAMS | VERTEX_EXTRA;
    }
    if (changes != seen_) {
        seen_ = changes;
        dirty_ |= STREAMS | INDICES;
        texturesDirty_ = ALL_SAMPLERS;
    }
    if (dirty_ & TARGETS) applyTargets();
    if (dirty_ & PROGRAMS) {
        dirty_ &= ~uint32_t(PROGRAMS);
        if (!applyPrograms()) {
            dirty_ |= PROGRAMS;
            return false;
        }
    }
    uint32_t now = dirty_;
    dirty_ &= ~uint32_t(LAYOUT | STREAMS | BLEND | DEPTH | RASTER | VIEWPORT | SCISSOR);
    if (now & LAYOUT) applyLayout();
    if (now & STREAMS) applyStreams();
    if (indexed && (now & INDICES)) {
        dirty_ &= ~uint32_t(INDICES);
        if (givenIndices_.buffer) context().IASetIndexBuffer(givenIndices_.buffer, givenIndices_.format, givenIndices_.offset);
        else if (state_.indices) context().IASetIndexBuffer(state_.indices->ready(), state_.indices->format == D3DFMT_INDEX32 ? DXGI_FORMAT_R32_UINT : DXGI_FORMAT_R16_UINT, 0);
    }
    if (now & BLEND) applyBlend();
    if (now & DEPTH) applyDepth();
    if (now & RASTER) applyRaster();
    if (now & VIEWPORT) {
        // Pixels are counted from their middle here and from their corner there.
        auto& v = state_.viewport;
        D3D11_VIEWPORT to = {float(v.X) + 0.5f, float(v.Y) + 0.5f, float(v.Width), float(v.Height), std::clamp(v.MinZ, 0.f, 1.f), std::clamp(v.MaxZ, 0.f, 1.f)};
        if (transformed_) to.MinDepth = 0, to.MaxDepth = 1;
        context().RSSetViewports(1, &to);
    }
    if (now & SCISSOR) context().RSSetScissorRects(1, &state_.scissor);
    if ((texturesDirty_ | samplersDirty_) & samplersUsed_) applyTextures(samplersUsed_);
    if (dirty_ & (VERTEX_FLOATS | PIXEL_FLOATS | VERTEX_EXTRA | PIXEL_EXTRA | FIXED_NUMBERS)) applyNumbers();
    return true;
}

UINT Device9::instances(bool indexed) const {
    UINT f = state_.streams[0].frequency;
    return indexed && (f & D3DSTREAMSOURCE_INDEXEDDATA) ? f & 0x3FFFFFFF : 1;
}

namespace {

UINT verticesOf(D3DPRIMITIVETYPE type, UINT count) {
    switch (type) {
    case D3DPT_POINTLIST: return count;
    case D3DPT_LINELIST: return count * 2;
    case D3DPT_LINESTRIP: return count + 1;
    case D3DPT_TRIANGLELIST: return count * 3;
    case D3DPT_TRIANGLESTRIP: case D3DPT_TRIANGLEFAN: return count + 2;
    default: return 0;
    }
}

}  // namespace

HRESULT Device9::draw(D3DPRIMITIVETYPE type, UINT count, bool indexed, INT base, UINT start) {
    if (!prepare(type, indexed)) return D3D_OK;
    // Both number them alike.
    context().IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY(type));
    UINT vertices = verticesOf(type, count);
    if (indexed) context().DrawIndexedInstanced(vertices, instances(true), start, base, 0);
    else context().DrawInstanced(vertices, 1, start, 0);
    return D3D_OK;
}

HRESULT Device9::DrawPrimitive(D3DPRIMITIVETYPE type, UINT start, UINT count) {
    if (!verticesOf(type, 1)) return D3DERR_INVALIDCALL;
    if (!count) return D3D_OK;
    auto entered = enter();
    if (!state_.declaration) return D3DERR_INVALIDCALL;
    return draw(type, count, false, 0, start);
}
HRESULT Device9::DrawIndexedPrimitive(D3DPRIMITIVETYPE type, INT base, UINT, UINT, UINT start, UINT count) {
    if (!verticesOf(type, 1)) return D3DERR_INVALIDCALL;
    if (!count) return D3D_OK;
    auto entered = enter();
    if (!state_.declaration || !state_.indices) return D3DERR_INVALIDCALL;
    return draw(type, count, true, base, start);
}

HRESULT Device9::DrawPrimitiveUP(D3DPRIMITIVETYPE type, UINT count, const void* data, UINT stride) {
    if (!data || !verticesOf(type, 1)) return D3DERR_INVALIDCALL;
    if (!count) return D3D_OK;
    auto entered = enter();
    if (!state_.declaration) return D3DERR_INVALIDCALL;
    UINT bytes = verticesOf(type, count) * stride, at;
    bool renewed;
    // Beginning at a whole vertex, the same buffer stays bound from one draw to the next.
    uint8_t* to = take(vertices_, std::max(bytes, 1u), std::max(stride, 4u), D3D11_BIND_VERTEX_BUFFER | D3D11_BIND_INDEX_BUFFER, at, renewed);
    if (!to) return E_OUTOFMEMORY;
    memcpy(to, data, bytes);
    givenVertices_ = {vertices_.buffer.get(), stride, 0, DXGI_FORMAT_UNKNOWN};
    dirty_ |= STREAMS;
    HRESULT hr = draw(type, count, false, 0, stride ? at / stride : 0);
    givenVertices_ = {};
    // Windows leaves nothing bound afterwards.
    state_.streams[0].buffer = nullptr;
    state_.streams[0].offset = state_.streams[0].stride = 0;
    dirty_ |= STREAMS;
    return hr;
}

HRESULT Device9::DrawIndexedPrimitiveUP(D3DPRIMITIVETYPE type, UINT least, UINT vertices, UINT count, const void* indices, D3DFORMAT format, const void* data, UINT stride) {
    if (!data || !indices || !verticesOf(type, 1) || (format != D3DFMT_INDEX16 && format != D3DFMT_INDEX32)) return D3DERR_INVALIDCALL;
    if (!count) return D3D_OK;
    auto entered = enter();
    if (!state_.declaration) return D3DERR_INVALIDCALL;
    UINT bytes = vertices * stride, each = format == D3DFMT_INDEX32 ? 4 : 2, more = verticesOf(type, count) * each, at;
    bool renewed;
    UINT between = (bytes + 3) & ~3u;
    // A stride that is no multiple of four would put the indices where none may begin.
    UINT alignment = std::max(stride, 4u) * (stride & 3 ? 4 : 1);
    uint8_t* to = take(vertices_, between + more, alignment, D3D11_BIND_VERTEX_BUFFER | D3D11_BIND_INDEX_BUFFER, at, renewed);
    if (!to) return E_OUTOFMEMORY;
    memcpy(to, static_cast<const uint8_t*>(data) + size_t(least) * stride, bytes);
    memcpy(to + between, indices, more);
    givenVertices_ = {vertices_.buffer.get(), stride, 0, DXGI_FORMAT_UNKNOWN};
    givenIndices_ = {vertices_.buffer.get(), 0, at + between, each == 4 ? DXGI_FORMAT_R32_UINT : DXGI_FORMAT_R16_UINT};
    dirty_ |= STREAMS | INDICES;
    HRESULT hr = draw(type, count, true, stride ? INT(at / stride) - INT(least) : 0, 0);
    givenVertices_ = givenIndices_ = {};
    state_.streams[0].buffer = nullptr;
    state_.streams[0].offset = state_.streams[0].stride = 0;
    state_.indices = nullptr;
    dirty_ |= STREAMS | INDICES;
    return hr;
}

HRESULT Device9::ProcessVertices(UINT, UINT, UINT, IDirect3DVertexBuffer9*, IDirect3DVertexDeclaration9*, DWORD) {
    GD_LOG_SOME("vertices are asked for without being drawn");
    return D3DERR_INVALIDCALL;
}
HRESULT Device9::DrawRectPatch(UINT, const float*, const D3DRECTPATCH_INFO*) { return D3DERR_INVALIDCALL; }
HRESULT Device9::DrawTriPatch(UINT, const float*, const D3DTRIPATCH_INFO*) { return D3DERR_INVALIDCALL; }
HRESULT Device9::DeletePatch(UINT) { return D3DERR_INVALIDCALL; }

}  // namespace gd
