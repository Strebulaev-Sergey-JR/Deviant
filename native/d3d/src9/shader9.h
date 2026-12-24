// Turns shaders of Direct3D 9, and what it does without any, into SPIR-V.
#pragma once
#include "../src/spirv.h"
#include "../src/translate.h"

#include <d3d9.h>

namespace gd {

// Vertex shaders hand values to pixel shaders by meaning. Every meaning has a place that is always
// the same, so that any two fit together.
uint32_t placeOf(uint32_t usage, uint32_t index);
enum : uint32_t { PLACE_COLOR0 = 0, PLACE_COLOR1 = 1, PLACE_FOG = 2, PLACE_TEXCOORD0 = 3, PLACES = 28 };

// What the constant buffer in slot 1 holds, next to the numbers of slot 0.
struct VertexExtra {
    int32_t ints[16][4];
    uint32_t bools[4];
    float clip[6][4];
    float point[4];            // size, smallest, largest
    float screenScale[4];      // from pixels to where Vulkan wants them
    float screenOffset[4];
};
struct PixelExtra {
    int32_t ints[16][4];
    uint32_t bools[4];
    float fogColor[4];
    float fog[4];              // scale, offset, density
    uint32_t alpha[4];         // reference out of 255; whether less, equal and greater pass, in three bits
    float factor[4];
    float constants[8][4];     // of each texture stage
    float bump[8][4];
    float luminance[8][4];
};

struct Shader9 {
    bool pixel = false;
    uint32_t major = 0, minor = 0;
    std::vector<uint32_t> tokens;

    struct Input {
        uint8_t usage, index, reg;
    };
    std::vector<Input> inputs;       // of a vertex shader: the registers and what they mean
    uint32_t reads = 0;              // of a pixel shader: the places it wants, a bit each
    uint32_t writes = 0;             // of a vertex shader: the places it fills
    uint32_t samplers = 0;           // that are used, a bit each
    uint8_t dims[16] = {};           // D3DSAMPLER_TEXTURE_TYPE >> 27, 0 where only the texture tells
    uint32_t floats = 0;             // how many of the constants may be read
    bool indexed = false;            // reads constants by a computed number
    uint32_t outputs = 0;            // colours a pixel shader writes
    bool pointSize = false;
    struct Constant {
        uint32_t reg;
        uint32_t bits[4];
    };
    std::vector<Constant> defined, definedInts, definedBools;

    // False when these are no tokens of a shader.
    bool parse(const DWORD* code);
    static size_t length(const DWORD* code);
};

// What depends on other state and is therefore built into the shader.
struct VertexVariant {
    uint32_t places = 0;             // that the pixel shader reads
    uint8_t clipPlanes = 0;          // how many
    uint8_t points = 0;              // whether points are drawn
    uint8_t unused[2] = {};
    bool operator==(const VertexVariant&) const = default;
};
struct PixelVariant {
    enum Fog : uint8_t { NoFog, VertexFog, LinearFog, ExpFog, Exp2Fog };
    uint8_t fog = NoFog;
    uint8_t fogByW = 0;
    uint8_t alphaTest = 0;
    uint8_t flat = 0;
    uint8_t pointSprite = 0;
    uint8_t dualSource = 0;
    uint16_t compared = 0;           // samplers whose texture has depth, which is compared
    uint32_t dims = 0;               // of shaders that do not say it: two bits a sampler, as D3DSTT - 2
    uint16_t projected = 0;          // the same: stages whose coordinates are divided
    uint16_t outputs = 1;            // render targets there are
    bool operator==(const PixelVariant&) const = default;
};

std::optional<Translated> translate9(const Shader9& shader, const VertexVariant& vertex, const PixelVariant& pixel, std::string& error);

// ---- Without shaders ----

struct FixedVertexKey {
    uint32_t transformed : 1, lighting : 1, normals : 1, normalize : 1, color0 : 1, color1 : 1, specular : 1, localViewer : 1;
    uint32_t diffuseSource : 2, specularSource : 2, ambientSource : 2, emissiveSource : 2;
    uint32_t fog : 3, rangeFog : 1, pointScale : 1, pointSize : 1, blends : 2;
    uint32_t indexedBlend : 1, colorVertex : 1, unused : 6;
    uint32_t lights;                 // four bits for each: 0 none, else D3DLIGHTTYPE
    uint32_t texcoords;              // how many numbers each input has: three bits for each
    uint32_t coordIndex;             // three bits for each stage
    uint32_t coordSource;            // two bits for each stage: given, or in front of the eye the normal, position or reflection
    uint32_t transforms;             // three bits for each stage: how many numbers come out
    uint32_t sphere;                 // stages with sphere maps, and from bit 8 those whose last number divides the others
    VertexVariant variant;
};
static_assert(sizeof(FixedVertexKey) == 36);

// The constant buffer of slot 0 when there is no vertex shader.
struct FixedVertexConstants {
    float worldView[4][4][4];
    float projection[4][4];
    float normal[4][3][4];
    float texture[8][4][4];
    struct Light {
        float diffuse[4], specular[4], ambient[4], position[4], direction[4];
        float range[4];              // range, falloff, cos of half theta, cos of half phi
        float attenuation[4];
    } lights[8];
    float materialDiffuse[4], materialAmbient[4], materialSpecular[4], materialEmissive[4];
    float ambient[4];
    float misc[4];                   // power, fog scale, fog offset, fog density
    float pointScale[4];             // a, b, c, height of the viewport
};

struct FixedPixelKey {
    struct Stage {
        uint32_t colorOp : 5, colorArg0 : 6, colorArg1 : 6, colorArg2 : 6, dim : 2, textured : 1, toTemp : 1, unused : 5;
        uint32_t alphaOp : 5, alphaArg0 : 6, alphaArg1 : 6, alphaArg2 : 6, unused2 : 9;
    } stages[8];
    uint32_t specular;               // whether it is added at the end
    PixelVariant variant;
};

std::optional<Translated> fixedVertex(const FixedVertexKey& key, std::string& error);
std::optional<Translated> fixedPixel(const FixedPixelKey& key, std::string& error);
// Which places a pixel shader made for this key reads.
uint32_t fixedPlaces(const FixedPixelKey& key);

// The registers fixed-function vertices come in by.
enum : uint8_t { FIXED_POSITION, FIXED_NORMAL, FIXED_COLOR0, FIXED_COLOR1, FIXED_PSIZE, FIXED_WEIGHTS, FIXED_INDICES, FIXED_TEXCOORD0, FIXED_INPUTS = 15 };

}  // namespace gd
