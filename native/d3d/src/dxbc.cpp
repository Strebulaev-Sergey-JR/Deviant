#include "dxbc.h"

#include <algorithm>
#include <cstring>

namespace gd {
namespace {

constexpr uint32_t tag(const char (&s)[5]) {
    return uint32_t(uint8_t(s[0])) | uint32_t(uint8_t(s[1])) << 8 | uint32_t(uint8_t(s[2])) << 16 | uint32_t(uint8_t(s[3])) << 24;
}

struct Bytes {
    const uint8_t* data;
    size_t size;

    bool u32(size_t at, uint32_t& out) const {
        if (at > size || size - at < 4) return false;
        memcpy(&out, data + at, 4);
        return true;
    }
    std::string string(size_t at) const {
        std::string out;
        while (at < size && data[at]) out += char(data[at++]);
        return out;
    }
};

bool signature(Bytes chunk, uint32_t kind, std::vector<SignatureElement>& out) {
    uint32_t count, first;
    if (!chunk.u32(0, count) || !chunk.u32(4, first)) return false;
    // The later kinds put the stream in front and the precision behind.
    bool stream = kind == tag("OSG5") || kind == tag("ISG1") || kind == tag("OSG1") || kind == tag("PSG1");
    bool precision = stream && kind != tag("OSG5");
    size_t stride = 24 + (stream ? 4 : 0) + (precision ? 4 : 0);
    if (count > 4096) return false;
    for (uint32_t i = 0; i < count; i++) {
        size_t at = 8 + i * stride;
        SignatureElement e;
        uint32_t name, masks, value;
        if (stream) {
            if (!chunk.u32(at, value)) return false;
            e.stream = uint8_t(value);
            at += 4;
        }
        if (!chunk.u32(at, name) || !chunk.u32(at + 4, e.index) || !chunk.u32(at + 8, e.systemValue) ||
            !chunk.u32(at + 12, e.componentType) || !chunk.u32(at + 16, e.reg) || !chunk.u32(at + 20, masks))
            return false;
        e.name = chunk.string(name);
        e.mask = masks & 15;
        e.used = masks >> 8 & 15;
        out.push_back(std::move(e));
    }
    return true;
}

struct Tokens {
    const uint32_t* at;
    const uint32_t* end;
    bool failed = false;

    uint32_t next() {
        if (at >= end) {
            failed = true;
            return 0;
        }
        return *at++;
    }
};

Operand operand(Tokens& in, int depth = 0) {
    Operand out;
    uint32_t token = in.next();
    uint32_t kind = token & 3;
    out.components = kind == 0 ? 0 : kind == 1 ? 1 : 4;
    out.type = OperandType(token >> 12 & 255);
    if (kind == 1) {
        out.mask = 1;
        for (auto& s : out.swizzle) s = 0;
    }
    if (kind == 2) {
        switch (token >> 2 & 3) {
        case 0: out.mask = token >> 4 & 15; break;
        case 1:
            out.swizzled = true;
            out.mask = 15;
            for (int i = 0; i < 4; i++) out.swizzle[i] = token >> (4 + 2 * i) & 3;
            break;
        case 2:
            out.swizzled = true;
            out.mask = 1;
            for (auto& s : out.swizzle) s = token >> 4 & 3;
            break;
        }
    }
    for (bool more = token >> 31; more && !in.failed;) {
        uint32_t extension = in.next();
        more = extension >> 31;
        if ((extension & 63) == 1) {
            uint32_t modifier = extension >> 6 & 255;
            out.negate = modifier & 1;
            out.absolute = modifier & 2;
        }
    }
    out.dims = token >> 20 & 3;
    if (out.type == REG_IMM32) {
        for (uint32_t i = 0; i < out.components; i++) out.imm[i] = in.next();
        if (out.components == 1) out.imm[1] = out.imm[2] = out.imm[3] = out.imm[0];
        for (uint8_t i = 0; i < 4; i++) out.swizzle[i] = i;
        out.mask = 15;
        out.swizzled = true;
        return out;
    }
    if (out.type == REG_IMM64) {
        for (uint32_t i = 0; i < (out.components == 1 ? 2u : 4u); i++) out.imm[i] = in.next();
        return out;
    }
    for (int i = 0; i < out.dims; i++) {
        uint32_t form = token >> (22 + 3 * i) & 7;
        if (form == 0 || form == 3) out.index[i].base = in.next();
        if (form == 1 || form == 4) {
            in.next();
            out.index[i].base = in.next();
        }
        if (form >= 2) {
            if (depth > 4 || form > 4) {
                in.failed = true;
                return out;
            }
            out.index[i].relative = std::make_shared<Operand>(operand(in, depth + 1));
        }
    }
    return out;
}

// How many operands a declaration has before its own data; -1 for all the rest being operands.
int declared(Op op) {
    switch (op) {
    case OP_DCL_TEMPS: case OP_DCL_INDEXABLE_TEMP: case OP_DCL_GLOBAL_FLAGS: case OP_DCL_GS_OUTPUT_TOPOLOGY:
    case OP_DCL_GS_INPUT_PRIMITIVE: case OP_DCL_MAX_OUTPUT_VERTEX_COUNT: case OP_HS_DECLS: case OP_HS_CONTROL_POINT_PHASE:
    case OP_HS_FORK_PHASE: case OP_HS_JOIN_PHASE: case OP_DCL_INPUT_CONTROL_POINT_COUNT: case OP_DCL_OUTPUT_CONTROL_POINT_COUNT:
    case OP_DCL_TESS_DOMAIN: case OP_DCL_TESS_PARTITIONING: case OP_DCL_TESS_OUTPUT_PRIMITIVE: case OP_DCL_HS_MAX_TESSFACTOR:
    case OP_DCL_HS_FORK_INSTANCES: case OP_DCL_HS_JOIN_INSTANCES: case OP_DCL_THREAD_GROUP: case OP_DCL_GS_INSTANCE_COUNT:
    case OP_DCL_FUNCTION_BODY: case OP_DCL_FUNCTION_TABLE: case OP_DCL_INTERFACE:
        return 0;
    case OP_DCL_RESOURCE: case OP_DCL_CONSTANT_BUFFER: case OP_DCL_SAMPLER: case OP_DCL_INDEX_RANGE: case OP_DCL_INPUT:
    case OP_DCL_INPUT_SGV: case OP_DCL_INPUT_SIV: case OP_DCL_INPUT_PS: case OP_DCL_INPUT_PS_SGV: case OP_DCL_INPUT_PS_SIV:
    case OP_DCL_OUTPUT: case OP_DCL_OUTPUT_SGV: case OP_DCL_OUTPUT_SIV: case OP_DCL_STREAM: case OP_DCL_UAV_TYPED:
    case OP_DCL_UAV_RAW: case OP_DCL_UAV_STRUCTURED: case OP_DCL_TGSM_RAW: case OP_DCL_TGSM_STRUCTURED:
    case OP_DCL_RESOURCE_RAW: case OP_DCL_RESOURCE_STRUCTURED:
        return 1;
    default:
        return -1;
    }
}

}  // namespace

bool Dxbc::instructions(const uint32_t* tokens, uint32_t count) {
    if (count < 2) return false;
    uint32_t version = tokens[0];
    minor = version & 15;
    major = version >> 4 & 15;
    switch (version >> 16) {
    case 0: stage = Stage::Pixel; break;
    case 1: stage = Stage::Vertex; break;
    case 2: stage = Stage::Geometry; break;
    case 3: stage = Stage::Hull; break;
    case 4: stage = Stage::Domain; break;
    case 5: stage = Stage::Compute; break;
    default: return false;
    }
    if (major != 4 && major != 5) return false;
    const uint32_t* end = tokens + std::min(count, tokens[1]);
    for (const uint32_t* at = tokens + 2; at < end;) {
        Instruction in;
        in.tokens = at;
        in.control = *at;
        uint32_t number = *at & 0x7FF;
        if (number >= OP_COUNT) return false;
        in.op = Op(number);
        in.length = in.op == OP_CUSTOMDATA ? (at + 1 < end ? at[1] : 0) : *at >> 24 & 127;
        if (!in.length || in.length > size_t(end - at)) return false;
        Tokens rest{at + 1, at + in.length};
        at += in.length;
        if (in.op != OP_CUSTOMDATA) {
            for (bool more = in.control >> 31; more && !rest.failed;) {
                uint32_t extension = rest.next();
                more = extension >> 31;
                if ((extension & 63) == 1) {
                    for (int i = 0; i < 3; i++) in.offset[i] = int8_t(int32_t(extension << (19 - 4 * i)) >> 28);
                }
            }
            int operands = declared(in.op);
            while (!rest.failed && rest.at < rest.end && operands != 0) {
                in.operands.push_back(operand(rest));
                if (operands > 0) operands--;
            }
            if (rest.at < rest.end) in.extra = rest.next();
            if (rest.at < rest.end) in.extra2 = rest.next();
            if (rest.failed) return false;
        }
        code.push_back(std::move(in));
    }
    return true;
}

bool Dxbc::chunks(const void* data, size_t size, bool withCode) {
    Bytes all{static_cast<const uint8_t*>(data), size};
    uint32_t magic, count, total;
    if (!all.u32(0, magic) || magic != tag("DXBC") || !all.u32(24, total) || total > size || !all.u32(28, count)) return false;
    bool found = false;
    for (uint32_t i = 0; i < count; i++) {
        uint32_t at, kind, length;
        if (!all.u32(32 + size_t(i) * 4, at) || !all.u32(at, kind) || !all.u32(size_t(at) + 4, length)) return false;
        if (length > size - at - 8) return false;
        Bytes chunk{all.data + at + 8, length};
        if (kind == tag("ISGN") || kind == tag("ISG1")) {
            if (!signature(chunk, kind, inputs)) return false;
            if (!withCode) return true;
        } else if (!withCode) {
            continue;
        } else if (kind == tag("OSGN") || kind == tag("OSG5") || kind == tag("OSG1")) {
            if (!signature(chunk, kind, outputs)) return false;
        } else if (kind == tag("PCSG") || kind == tag("PSG1")) {
            if (!signature(chunk, kind, patch)) return false;
        } else if (kind == tag("SHDR") || kind == tag("SHEX")) {
            // Tokens are four bytes apart, but the game's copy may start anywhere.
            tokens_.resize(length / 4);
            memcpy(tokens_.data(), chunk.data, tokens_.size() * 4);
            found = true;
        }
    }
    return withCode ? found && instructions(tokens_.data(), uint32_t(tokens_.size())) : false;
}

bool Dxbc::parse(const void* data, size_t size) { return chunks(data, size, true); }
bool Dxbc::parseInputs(const void* data, size_t size) { return chunks(data, size, false); }

ShaderKey hashBytes(const void* data, size_t size) {
    // Two rounds of a multiplicative hash with different constants: only equality is asked of it.
    auto bytes = static_cast<const uint8_t*>(data);
    uint64_t a = 0x9E3779B97F4A7C15ull ^ size, b = 0xC2B2AE3D27D4EB4Full + size;
    auto mix = [&](uint64_t v) {
        a = (a ^ v) * 0xFF51AFD7ED558CCDull;
        a ^= a >> 32;
        b = (b + v) * 0xC4CEB9FE1A85EC53ull;
        b ^= b >> 29;
    };
    size_t i = 0;
    for (; i + 8 <= size; i += 8) {
        uint64_t v;
        memcpy(&v, bytes + i, 8);
        mix(v);
    }
    uint64_t last = 0;
    memcpy(&last, bytes + i, size - i);
    mix(last);
    mix(size);
    return {a, b};
}

}  // namespace gd
