// Turns a compiled Direct3D shader into SPIR-V.
#pragma once
#include "dxbc.h"

#include <optional>

namespace gd {

// What one shader stage reads and writes, and at which binding of the stage's descriptor set.
struct Binding {
    enum class Kind : uint8_t { Constants, Sampler, Texture, TypedBuffer, RawBuffer, RwTexture, RwTypedBuffer, RwRawBuffer, Counter };
    Kind kind;
    uint8_t slot;
    Dim dim = DIM_UNKNOWN;
    uint8_t returnType = 5;       // 3 int, 4 uint, 5 float and everything read as one
    uint8_t offsetIndex = 255;    // among the buffers whose start may lie between two aligned addresses
    uint8_t reads = 0, writes = 0;
    uint32_t size = 0;            // of constants, in bytes
    bool exact = false;           // of a texture: single texels of it are read,
    bool measured = false;        // or its size,
    bool leveled = false;         // or a mip of the shader's choosing,
    uint16_t samplers = 0;        // and with which samplers it is looked at
};

struct TranslateOptions {
    bool pointSize = true;        // the driver wants a point size from every shader that may draw points
    bool readAnyFormat = false;   // images can be read without naming their format
    bool preserveNan = false, flushDenorms = false;
    bool dualSource = false;      // o1 is the second input of blending
    uint32_t storageAlignment = 4;
    bool simple = false;          // long pixel shaders of materials give way to a look at one texture
};

struct StreamOutput {
    struct Entry {
        uint32_t stream;
        std::string name;
        uint32_t index;
        uint8_t start, count, slot;
        uint32_t offset;
    };
    std::vector<Entry> entries;
    uint32_t strides[4] = {};
    uint32_t rasterized = 0;      // the stream that is drawn; ~0 for none
};

struct Translated {
    Stage stage = Stage::Vertex;
    std::vector<uint32_t> code;
    std::vector<Binding> bindings;
    std::vector<SignatureElement> inputs;
    uint32_t outputMask = 0;      // render targets a pixel shader writes
    uint32_t patchSize = 0;       // control points a hull shader takes
    bool perSample = false;
    bool dualSourceReady = false; // writes exactly what blending with two inputs needs
    bool streamOutput = false;
    bool simplified = false;      // the shader is not the game's, see TranslateOptions::simple
    const char* kept = "";        // why a long one that was to be is the game's all the same
    uint8_t geometryInput = 0;
};

// Where each stage finds the starts of its buffers among the push constants.
constexpr uint32_t PUSH_BYTES_PER_STAGE = 16;

// Behind those, for pixels: what they have to know when what they are drawn into, or look at, is smaller
// than the game believes. A place in it times [wide] is the one the game knows, and one that the game names
// times [narrow] is where it really is. [small] are those of the first textures that are, a bit each.
struct Scales {
    float wide[2] = {1, 1}, narrow[2] = {1, 1};
    uint32_t small = 0;
};
constexpr uint32_t SCALES_AT = 5 * PUSH_BYTES_PER_STAGE, SCALED_TEXTURES = 32;

std::optional<Translated> translate(const Dxbc& shader, const TranslateOptions& options, const StreamOutput* streams, std::string& error);

}  // namespace gd
