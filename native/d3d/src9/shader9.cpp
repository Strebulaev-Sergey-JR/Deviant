#include "shader9.h"

#include "emitter9.h"

#include <algorithm>

namespace gd {
namespace {

enum Op9 : uint32_t {
    NOP, MOV, ADD, SUB, MAD, MUL, RCP, RSQ, DP3, DP4, MIN, MAX, SLT, SGE, EXP, LOG, LIT, DST, LRP, FRC, M4X4, M4X3, M3X4, M3X3, M3X2,
    CALL, CALLNZ, LOOP, RET, ENDLOOP, LABEL, DCL, POW, CRS, SGN, ABS, NRM, SINCOS, REP, ENDREP, IF, IFC, ELSE, ENDIF, BREAK, BREAKC,
    MOVA, DEFB, DEFI,
    TEXCOORD = 64, TEXKILL, TEX, TEXBEM, TEXBEML, TEXREG2AR, TEXREG2GB, TEXM3X2PAD, TEXM3X2TEX, TEXM3X3PAD, TEXM3X3TEX, TEXM3X3DIFF,
    TEXM3X3SPEC, TEXM3X3VSPEC, EXPP, LOGP, CND, DEF, TEXREG2RGB, TEXDP3TEX, TEXM3X2DEPTH, TEXDP3, TEXM3X3, TEXDEPTH, CMP, BEM,
    DP2ADD, DSX, DSY, TEXLDD, SETP, TEXLDL, BREAKP,
    PHASE = 0xFFFD, COMMENT = 0xFFFE, END = 0xFFFF,
};
static_assert(DEFI == 48 && TEXLDL == 95 && BREAKP == 96 && DEF == 81);

enum Reg9 : uint32_t {
    R_TEMP, R_INPUT, R_CONST, R_ADDR, R_RASTOUT, R_ATTROUT, R_OUTPUT, R_CONSTINT, R_COLOROUT, R_DEPTHOUT, R_SAMPLER, R_CONST2, R_CONST3,
    R_CONST4, R_CONSTBOOL, R_LOOP, R_HALF, R_MISC, R_LABEL, R_PREDICATE,
};

struct Parameter {
    uint32_t token = 0, relative = 0;   // 0 for no other register
    uint32_t type() const { return (token >> 28 & 7) | (token >> 8 & 0x18); }
    uint32_t number() const { return token & 0x7FF; }
    bool indexed() const { return token >> 13 & 1; }
    uint32_t mask() const { return token >> 16 & 15; }
    uint32_t swizzle() const { return token >> 16 & 255; }
    uint32_t modifier() const { return token >> 24 & 15; }
};

struct Instruction9 {
    uint32_t token = 0, op = NOP;
    uint32_t declaration = 0;           // of dcl
    uint32_t numbers[4] = {};           // of def
    Parameter p[6];
    uint32_t count = 0;
    Parameter predicate;
    bool predicated = false, paired = false;
    uint32_t control() const { return token >> 16 & 255; }
};

// How many registers a matrix takes.
uint32_t matrixRows(uint32_t op) { return op == M4X4 || op == M3X4 ? 4 : op == M4X3 || op == M3X3 ? 3 : op == M3X2 ? 2 : 1; }

class Reader {
public:
    Reader(const std::vector<uint32_t>& tokens, uint32_t major) : t_(tokens), major_(major) {}

    // False at the end.
    bool next(Instruction9& i) {
        for (;;) {
            if (at_ >= t_.size()) return false;
            uint32_t token = t_[at_];
            i = {};
            i.token = token;
            i.op = token & 0xFFFF;
            if (i.op == END) return false;
            if (i.op == COMMENT) {
                at_ += 1 + (token >> 16 & 0x7FFF);
                continue;
            }
            at_++;
            if (i.op == PHASE || i.op == NOP) {
                if (i.op == PHASE) return true;
                continue;
            }
            size_t end = at_;
            if (major_ >= 2) end = at_ + (token >> 24 & 15);
            else if (i.op == DEF) end = at_ + 5;
            else
                while (end < t_.size() && t_[end] >> 31) end++;
            end = std::min(end, t_.size());
            i.predicated = token >> 28 & 1;
            i.paired = token >> 30 & 1;
            if (i.op == DCL) {
                if (at_ < end) i.declaration = t_[at_++];
                if (at_ < end) i.p[0].token = t_[at_], i.count = 1;
            } else if (i.op == DEF || i.op == DEFI || i.op == DEFB) {
                if (at_ < end) i.p[0].token = t_[at_++], i.count = 1;
                for (int n = 0; n < 4 && at_ < end; n++) i.numbers[n] = t_[at_++];
            } else {
                while (at_ < end && i.count < 6) {
                    Parameter p;
                    p.token = t_[at_++];
                    if (p.indexed()) {
                        // The first shaders have one address register and do not name it.
                        if (major_ >= 2 && at_ < end) p.relative = t_[at_++];
                        else p.relative = 0xB0000000;  // a0.x
                    }
                    // The predicate stands after the destination.
                    if (i.predicated && i.count == 1 && !i.predicate.token) i.predicate = p;
                    else i.p[i.count++] = p;
                }
            }
            at_ = end;
            return true;
        }
    }
    size_t at_ = 1;

private:
    const std::vector<uint32_t>& t_;
    uint32_t major_;
};

bool hasDestination(uint32_t op) {
    switch (op) {
    case CALL: case CALLNZ: case LOOP: case RET: case ENDLOOP: case LABEL: case REP: case ENDREP: case IF: case IFC: case ELSE:
    case ENDIF: case BREAK: case BREAKC: case BREAKP: case TEXKILL: case PHASE: return false;
    default: return true;
    }
}

uint32_t constantNumber(const Parameter& p) {
    uint32_t t = p.type();
    return p.number() + (t == R_CONST2 ? 2048 : t == R_CONST3 ? 4096 : t == R_CONST4 ? 6144 : 0);
}
bool isConstant(uint32_t type) { return type == R_CONST || type == R_CONST2 || type == R_CONST3 || type == R_CONST4; }

}  // namespace

uint32_t placeOf(uint32_t usage, uint32_t index) {
    switch (usage) {
    case D3DDECLUSAGE_COLOR: if (index < 2) return PLACE_COLOR0 + index; break;
    case D3DDECLUSAGE_FOG: if (!index) return PLACE_FOG; break;
    case D3DDECLUSAGE_TEXCOORD: if (index < 16) return PLACE_TEXCOORD0 + index; break;
    case D3DDECLUSAGE_NORMAL: if (!index) return 19; break;
    case D3DDECLUSAGE_TANGENT: if (!index) return 20; break;
    case D3DDECLUSAGE_BINORMAL: if (!index) return 21; break;
    case D3DDECLUSAGE_POSITION: if (!index) return 22; break;
    case D3DDECLUSAGE_BLENDWEIGHT: if (!index) return 23; break;
    default: break;
    }
    return 24 + (usage * 3 + index) % 4;
}

size_t Shader9::length(const DWORD* code) {
    // Only the end is looked for: each instruction is passed over by its length.
    uint32_t major = code[0] >> 8 & 255;
    size_t at = 1;
    while (at < 1u << 20) {
        uint32_t token = code[at], op = token & 0xFFFF;
        if (op == END) return at + 1;
        at++;
        if (op == COMMENT) at += token >> 16 & 0x7FFF;
        else if (op == PHASE) continue;
        else if (major >= 2) at += token >> 24 & 15;
        else if (op == DEF) at += 5;
        else
            while (code[at] >> 31) at++;
    }
    return 0;
}

bool Shader9::parse(const DWORD* code) {
    if (!code || (code[0] >> 16 != 0xFFFF && code[0] >> 16 != 0xFFFE)) return false;
    pixel = code[0] >> 16 == 0xFFFF;
    major = code[0] >> 8 & 255;
    minor = code[0] & 255;
    if (major < 1 || major > 3) return false;
    size_t size = length(code);
    if (!size) return false;
    tokens.assign(code, code + size);

    Reader reader(tokens, major);
    Instruction9 i;
    if (pixel && major < 2) outputs = 1;
    while (reader.next(i)) {
        if (i.op == DCL) {
            uint32_t usage = i.declaration & 31, index = i.declaration >> 16 & 15, reg = i.p[0].number(), type = i.p[0].type();
            if (type == R_SAMPLER) {
                if (reg < 16) dims[reg] = uint8_t(i.declaration >> 27 & 15);
            } else if (type == R_INPUT && !pixel) {
                inputs.push_back({uint8_t(usage), uint8_t(index), uint8_t(reg)});
            } else if (type == R_INPUT && major >= 3) {
                reads |= 1u << placeOf(usage, index);
            } else if (type == R_OUTPUT && !pixel) {
                if (usage == D3DDECLUSAGE_PSIZE) pointSize = true;
                else if ((usage != D3DDECLUSAGE_POSITION && usage != D3DDECLUSAGE_POSITIONT) || index) writes |= 1u << placeOf(usage, index);
            }
            continue;
        }
        if (i.op == DEF) {
            defined.push_back({constantNumber(i.p[0]), {i.numbers[0], i.numbers[1], i.numbers[2], i.numbers[3]}});
            continue;
        }
        if (i.op == DEFI || i.op == DEFB) {
            (i.op == DEFI ? definedInts : definedBools).push_back({i.p[0].number(), {i.numbers[0], i.numbers[1], i.numbers[2], i.numbers[3]}});
            continue;
        }
        for (uint32_t n = 0; n < i.count; n++) {
            const auto& p = i.p[n];
            uint32_t type = p.type();
            if (isConstant(type)) {
                indexed |= p.indexed();
                uint32_t rows = n == 2 ? matrixRows(i.op) : 1;
                floats = std::max(floats, p.indexed() ? 256 : constantNumber(p) + rows);
            }
            if (type == R_SAMPLER && p.number() < 16) samplers |= 1u << p.number();
            if (pixel && major < 3) {
                if (type == R_INPUT) reads |= 1u << (PLACE_COLOR0 + (p.number() & 1));
                if (type == R_ADDR) reads |= 1u << (PLACE_TEXCOORD0 + (p.number() & 7));
            }
            if (n == 0 && hasDestination(i.op)) {
                if (pixel && type == R_COLOROUT) outputs |= 1u << (p.number() & 3);
                if (!pixel && major < 3) {
                    if (type == R_ATTROUT) writes |= 1u << (PLACE_COLOR0 + (p.number() & 1));
                    if (type == R_OUTPUT) writes |= 1u << (PLACE_TEXCOORD0 + (p.number() & 7));
                    if (type == R_RASTOUT && p.number() == 1) writes |= 1u << PLACE_FOG;
                    if (type == R_RASTOUT && p.number() == 2) pointSize = true;
                }
            }
        }
        if (pixel && major < 2 && i.op >= TEXCOORD && i.op != CND && i.op != CMP && i.op != BEM && i.count) {
            uint32_t slot = i.p[0].number() & 7;
            reads |= 1u << (PLACE_TEXCOORD0 + slot);
            if (i.op != TEXCOORD && i.op != TEXKILL && i.op != TEXM3X2PAD && i.op != TEXM3X3PAD && i.op != TEXDP3 && i.op != TEXM3X3 && i.op != TEXDEPTH &&
                i.op != TEXM3X2DEPTH && i.op != EXPP && i.op != LOGP)
                samplers |= 1u << slot;
        }
    }
    if (pixel && major < 3) reads |= 1u << PLACE_FOG;
    floats = std::min(floats, 256u);
    return true;
}

namespace {

class Translator9 : Emitter9 {
public:
    Translator9(const Shader9& shader, const VertexVariant& vertex, const PixelVariant& pixel)
        : Emitter9(shader.pixel ? Stage::Pixel : Stage::Vertex, vertex, pixel), in_(shader) {}

    std::optional<Translated> run(std::string& error) {
        begin();
        if (in_.pixel) startPixel();
        else startVertex();
        findLabels();

        Reader reader(in_.tokens, in_.major);
        body(reader);
        if (error_.empty() && !blocks_.empty()) error_ = "a block that does not end";
        if (!error_.empty()) {
            error = error_;
            return std::nullopt;
        }
        if (in_.pixel) finishPixel();
        else finishVertex();
        Translated out = finish();
        return out;
    }

private:
    // ================ Registers ================

    Id temp(uint32_t n) {
        Id& v = temps_[n & 63];
        if (!v) v = local(v4(), s.null(v4()));
        return v;
    }
    Id output(uint32_t n) {
        Id& v = outputs_[n & 15];
        if (!v) v = local(v4(), s.null(v4()));
        return v;
    }
    Id keep(Id& v, Id type, Id initial) {
        if (!v) v = local(type, initial);
        return v;
    }
    Id address() { return keep(address_, s.tI32(4), s.null(s.tI32(4))); }
    Id loopCounter() { return keep(loop_, s.tI32(), s.i32(0)); }
    Id predicate() { return keep(predicate_, s.tBool(4), s.null(s.tBool(4))); }

    void startVertex() {
        for (auto& i : in_.inputs) attributes_[i.reg & 15] = load(v4(), input(i.reg));
    }
    void startPixel() {
        // The registers a pixel shader reads its inputs from may be written in the first versions, so they are copies.
        if (in_.major >= 3) return;
        for (uint32_t i = 0; i < 2; i++) {
            if (!(in_.reads >> i & 1)) continue;
            pixelInputs_[i] = colourInput(i, pixel_.flat);
        }
        for (uint32_t i = 0; i < 8; i++) {
            if (!(in_.reads >> (PLACE_TEXCOORD0 + i) & 1)) continue;
            texcoords_[i] = pixel_.pointSprite ? pointCoordinate() : load(v4(), input(PLACE_TEXCOORD0 + i));
            textures_[i] = local(v4());
            store(textures_[i], texcoords_[i]);
        }
    }
    Id pointCoordinate() {
        Id at = load(tF(2), builtin(BuiltIn::PointCoord, tF(2), StorageClass::Input));
        return s.op(O::OpCompositeConstruct, v4(), {at, f(0), f(1)});
    }

    Id constantFloat(const Parameter& p) {
        uint32_t n = constantNumber(p);
        if (!p.indexed()) {
            for (auto& d : in_.defined)
                if (d.reg == n) return s.composite(v4(), {s.constant(tF(), d.bits[0]), s.constant(tF(), d.bits[1]), s.constant(tF(), d.bits[2]), s.constant(tF(), d.bits[3])});
            if (n >= in_.floats) return all(0);
        }
        if (!floats_) floats_ = rows(0, in_.floats * 16, v4());
        Id at = s.u32(n);
        if (p.indexed()) {
            // Beyond the last register there is nothing, and nobody may look.
            Id sum = s.op(O::OpIAdd, s.tI32(), {relative(p), s.i32(int32_t(n))});
            at = s.op(O::OpBitcast, s.tU32(), {s.math(GLSLstd450SClamp, s.tI32(), {sum, s.i32(0), s.i32(int32_t(in_.floats) - 1)})});
        }
        return load(v4(), chain(StorageClass::Uniform, v4(), floats_, {s.u32(0), at}));
    }
    Id relative(const Parameter& p) {
        Parameter r;
        r.token = p.relative;
        if (r.type() == R_LOOP) return load(s.tI32(), loopCounter());
        return s.op(O::OpCompositeExtract, s.tI32(), {load(s.tI32(4), address()), r.swizzle() & 3});
    }
    Id constantInt(uint32_t n) {
        for (auto& d : in_.definedInts)
            if (d.reg == n) return s.composite(s.tI32(4), {s.constant(s.tI32(), d.bits[0]), s.constant(s.tI32(), d.bits[1]), s.constant(s.tI32(), d.bits[2]), s.constant(s.tI32(), d.bits[3])});
        return s.op(O::OpBitcast, s.tI32(4), {extraRow((n & 15) * 16)});
    }
    Id constantBool(uint32_t n) {
        for (auto& d : in_.definedBools)
            if (d.reg == n) return s.op(O::OpINotEqual, s.tBool(), {s.u32(d.bits[0]), s.u32(0)});
        Id all = s.op(O::OpCompositeExtract, s.tU32(), {extraRow(offsetof(VertexExtra, bools)), 0});
        static_assert(offsetof(VertexExtra, bools) == offsetof(PixelExtra, bools));
        return s.op(O::OpINotEqual, s.tBool(), {s.op(O::OpBitwiseAnd, s.tU32(), {all, s.u32(1u << (n & 15))}), s.u32(0)});
    }

    Id registerValue(const Parameter& p) {
        uint32_t n = p.number();
        switch (p.type()) {
        case R_TEMP: return load(v4(), temp(n));
        case R_HALF: return load(v4(), temp(n));
        case R_CONST: case R_CONST2: case R_CONST3: case R_CONST4: return constantFloat(p);
        case R_INPUT: {
            if (!in_.pixel) return attributes_[n & 15] ? attributes_[n & 15] : vec(0, 0, 0, 1);
            if (in_.major < 3) return pixelInputs_[n & 1] ? pixelInputs_[n & 1] : all(0);
            if (p.indexed()) return indexedInput(p);
            return pixelInputs_[n & 15] ? pixelInputs_[n & 15] : all(0);
        }
        case R_ADDR:
            if (!in_.pixel) return s.op(O::OpConvertSToF, v4(), {load(s.tI32(4), address())});
            return textures_[n & 7] ? load(v4(), textures_[n & 7]) : all(0);
        case R_CONSTINT: return s.op(O::OpConvertSToF, v4(), {constantInt(n)});
        case R_CONSTBOOL: return splat(choose(constantBool(n), f(1), f(0), 1));
        case R_LOOP: return splat(s.op(O::OpConvertSToF, tF(), {load(s.tI32(), loopCounter())}));
        case R_MISC: {
            if (n == 1) return splat(choose(load(s.tBool(), builtin(BuiltIn::FrontFacing, s.tBool(), StorageClass::Input)), f(1), f(-1), 1));
            // Here the middle of a pixel is a whole number.
            Id at = fragCoord();
            return s.op(O::OpCompositeConstruct, v4(), {s.math(GLSLstd450Floor, tF(2), {pick(at, {0, 1})}), f(0), f(0)});
        }
        case R_PREDICATE: return choose(load(s.tBool(4), predicate()), all(1), all(0));
        case R_OUTPUT: case R_COLOROUT: return load(v4(), output(n));
        default: return all(0);
        }
    }
    Id indexedInput(const Parameter& p) {
        Id type = s.array(v4(), 16);
        if (!inputList_) {
            inputList_ = local(type);
            std::vector<Id> values;
            for (int i = 0; i < 16; i++) values.push_back(pixelInputs_[i] ? pixelInputs_[i] : all(0));
            store(inputList_, s.op(O::OpCompositeConstruct, type, values));
        }
        Id at = s.op(O::OpIAdd, s.tI32(), {relative(p), s.i32(int32_t(p.number()))});
        at = s.math(GLSLstd450SClamp, s.tI32(), {at, s.i32(0), s.i32(15)});
        return load(v4(), chain(StorageClass::Function, v4(), inputList_, {at}));
    }

    Id modified(Id v, uint32_t modifier) {
        switch (modifier) {
        case 1: return neg(v);
        case 2: return sub(v, all(0.5f));
        case 3: return sub(all(0.5f), v);
        case 4: return add(scale(v, f(2)), all(-1));
        case 5: return sub(all(1), scale(v, f(2)));
        case 6: return sub(all(1), v);
        case 7: return scale(v, f(2));
        case 8: return scale(v, f(-2));
        case 9: return scale(v, inverse(part(v, 2)));
        case 10: return scale(v, inverse(part(v, 3)));
        case 11: return abs(v);
        case 12: return neg(abs(v));
        default: return v;
        }
    }
    Id swizzled(Id v, uint32_t swizzle) {
        if (swizzle == 0xE4) return v;
        return pick(v, {swizzle & 3, swizzle >> 2 & 3, swizzle >> 4 & 3, swizzle >> 6 & 3});
    }
    Id read(const Parameter& p) {
        Id v = registerValue(p);
        uint32_t m = p.modifier();
        // Dividing by a component means one of the register, before others are picked.
        if (m == 9 || m == 10) return swizzled(modified(v, m), p.swizzle());
        return modified(swizzled(v, p.swizzle()), m);
    }
    Id scalar(const Parameter& p) { return part(read(p), 0); }

    Id merged(Id old, Id fresh, uint32_t mask) {
        if (mask == 15) return fresh;
        return pick2(old, fresh, {mask & 1 ? 4u : 0u, mask & 2 ? 5u : 1u, mask & 4 ? 6u : 2u, mask & 8 ? 7u : 3u});
    }
    Id pick2(Id a, Id b, std::initializer_list<uint32_t> lanes) {
        std::vector<uint32_t> words{a, b};
        words.insert(words.end(), lanes);
        return s.op(O::OpVectorShuffle, tF(int(lanes.size())), words);
    }

    void write(const Instruction9& i, Id v) {
        const Parameter& d = i.p[0];
        int shift = int(d.token << 4) >> 28;
        if (shift) v = scale(v, f(shift > 0 ? float(1 << shift) : 1.f / float(1 << -shift)));
        if (d.token >> 20 & 1) v = clamp01(v);
        uint32_t mask = d.mask(), n = d.number();
        if (!mask) mask = 15;
        Id to = 0;
        switch (d.type()) {
        case R_TEMP: case R_HALF: to = temp(n); break;
        case R_ADDR:
            if (in_.pixel) {
                Id& t = textures_[n & 7];
                if (!t) t = local(v4(), s.null(v4()));
                to = t;
                break;
            }
            // Rounded down by the first shaders, to the nearest by the others.
            writeAddress(i, s.op(O::OpConvertFToS, s.tI32(4), {s.math(i.op == MOVA ? GLSLstd450RoundEven : GLSLstd450Floor, v4(), {v})}), mask);
            return;
        case R_RASTOUT:
            to = keep(raster_[n % 3], v4(), n == 1 ? all(1) : s.null(v4()));
            // Fog and the size of points are one number, whatever part of the register is named.
            if (n) {
                uint32_t lane = mask & 1 ? 0 : mask & 2 ? 1 : mask & 4 ? 2 : 3;
                v = splat(part(v, lane));
                mask = 15;
            }
            break;
        case R_ATTROUT: to = keep(colors_[n & 1], v4(), n & 1 ? all(0) : all(1)); break;
        case R_OUTPUT: if (d.indexed()) return writeIndexed(d, v, mask); to = output(n); break;
        case R_COLOROUT: to = output(n); written_ |= 1u << (n & 3); break;
        case R_DEPTHOUT: to = keep(depth_, v4(), s.null(v4())); break;
        case R_PREDICATE: return;
        default: return;
        }
        // Two instructions side by side both read what was there before them, and may write parts of one register.
        if (waiting_) return held_.push_back({to, v, mask});
        if (i.predicated || mask != 15) {
            Id old = load(v4(), to);
            v = merged(old, v, mask);
            if (i.predicated) v = choose(predicateOf(i), v, old);
        }
        store(to, v);
    }
    void writeAddress(const Instruction9& i, Id v, uint32_t mask) {
        Id old = load(s.tI32(4), address());
        if (mask != 15)
            v = s.op(O::OpVectorShuffle, s.tI32(4), {old, v, mask & 1 ? 4u : 0u, mask & 2 ? 5u : 1u, mask & 4 ? 6u : 2u, mask & 8 ? 7u : 3u});
        if (i.predicated) v = s.op(O::OpSelect, s.tI32(4), {predicateOf(i), v, old});
        store(address(), v);
    }
    void writeIndexed(const Parameter& d, Id v, uint32_t mask) {
        // Each output is asked whether it is the one.
        Id at = s.op(O::OpIAdd, s.tI32(), {relative(d), s.i32(int32_t(d.number()))});
        for (uint32_t n = 0; n < 12; n++) {
            if (!outputDeclared_[n]) continue;
            Id old = load(v4(), output(n));
            Id mine = s.op(O::OpIEqual, s.tBool(), {at, s.i32(int32_t(n))});
            store(output(n), choose(bools(mine, 4), merged(old, v, mask), old));
        }
    }
    Id predicateOf(const Instruction9& i) {
        Id v = load(s.tBool(4), predicate());
        uint32_t w = i.predicate.swizzle();
        if (w != 0xE4) v = s.op(O::OpVectorShuffle, s.tBool(4), {v, v, w & 3, w >> 2 & 3, w >> 4 & 3, w >> 6 & 3});
        if (i.predicate.modifier() == 13) v = s.op(O::OpLogicalNot, s.tBool(4), {v});
        return v;
    }

    // ================ Flow ================

    struct Block {
        enum Kind { If, Loop, Rep } kind;
        Id merge, other = 0, header = 0, next = 0, counter = 0, step = 0, saved = 0;
        bool hasElse = false;
    };
    void branchIf(Id condition) {
        Block b{Block::If, s.id(), s.id()};
        Id yes = s.id();
        s.run(O::OpSelectionMerge, {b.merge, 0});
        s.run(O::OpBranchConditional, {condition, yes, b.other});
        s.label(yes);
        blocks_.push_back(b);
    }
    void beginLoop(bool counted, Id numbers) {
        auto number = [&](uint32_t n) { return s.op(O::OpCompositeExtract, s.tI32(), {numbers, n}); };
        Block b{counted ? Block::Loop : Block::Rep, s.id()};
        b.header = s.id();
        b.next = s.id();
        b.counter = local(s.tI32());
        store(b.counter, number(0));
        if (counted) {
            b.saved = load(s.tI32(), loopCounter());
            store(loopCounter(), number(1));
            b.step = number(2);
        }
        s.run(O::OpBranch, {b.header});
        s.label(b.header);
        Id test = s.id(), inside = s.id();
        s.run(O::OpLoopMerge, {b.merge, b.next, 0});
        s.run(O::OpBranch, {test});
        s.label(test);
        s.run(O::OpBranchConditional, {s.op(O::OpSGreaterThan, s.tBool(), {load(s.tI32(), b.counter), s.i32(0)}), inside, b.merge});
        s.label(inside);
        blocks_.push_back(b);
    }
    void endLoop() {
        Block b = blocks_.back();
        blocks_.pop_back();
        s.run(O::OpBranch, {b.next});
        s.label(b.next);
        store(b.counter, s.op(O::OpISub, s.tI32(), {load(s.tI32(), b.counter), s.i32(1)}));
        if (b.kind == Block::Loop) store(loopCounter(), s.op(O::OpIAdd, s.tI32(), {load(s.tI32(), loopCounter()), b.step}));
        s.run(O::OpBranch, {b.header});
        s.label(b.merge);
        if (b.kind == Block::Loop) store(loopCounter(), b.saved);
    }
    void breakIf(Id condition) {
        for (size_t n = blocks_.size(); n--;) {
            if (blocks_[n].kind == Block::If) continue;
            Id after = s.id();
            if (condition) {
                Id yes = s.id();
                s.run(O::OpSelectionMerge, {after, 0});
                s.run(O::OpBranchConditional, {condition, yes, after});
                s.label(yes);
            }
            s.run(O::OpBranch, {blocks_[n].merge});
            s.label(after);
            return;
        }
        error_ = "a break outside a loop";
    }
    Id compared(uint32_t how, Id a, Id b, int n) {
        // 1 greater, 2 equal, 4 less, and what they add up to
        static const O ops[] = {O::OpNop, O::OpFOrdGreaterThan, O::OpFOrdEqual, O::OpFOrdGreaterThanEqual, O::OpFOrdLessThan, O::OpFUnordNotEqual, O::OpFOrdLessThanEqual, O::OpNop};
        O op = ops[how & 7];
        if (op == O::OpNop) return bools(s.op(O::OpIEqual, s.tBool(), {s.u32(how & 7), s.u32(7)}), n);
        return s.op(op, s.tBool(n), {a, b});
    }

    void findLabels() {
        Reader reader(in_.tokens, in_.major);
        Instruction9 i;
        while (reader.next(i))
            if (i.op == LABEL) labels_[i.p[0].number()] = reader.at_;
    }
    void call(uint32_t label) {
        auto at = labels_.find(label);
        if (at == labels_.end() || depth9_ > 8) {
            error_ = "a call of nothing";
            return;
        }
        Reader reader(in_.tokens, in_.major);
        reader.at_ = at->second;
        depth9_++;
        body(reader);
        depth9_--;
    }
    void body(Reader& reader) {
        Instruction9 i;
        size_t outer = blocks_.size();
        bool more = reader.next(i);
        while (more && error_.empty()) {
            // Everything ends at the return on the outermost level; functions come after it.
            if (i.op == RET && blocks_.size() == outer) return;
            if (i.op == LABEL) return;
            Instruction9 following;
            size_t before = reader.at_;
            more = reader.next(following);
            waiting_ = more && following.paired && in_.pixel && in_.major < 2;
            if (i.op == CALL || i.op == CALLNZ) reader.at_ = before;
            instruction(i);
            if (!waiting_) {
                for (auto& h : held_) store(h.to, h.mask == 15 ? h.value : merged(load(v4(), h.to), h.value, h.mask));
                held_.clear();
            }
            if (i.op == CALL || i.op == CALLNZ) more = reader.next(following);
            i = following;
        }
    }

    // ================ Instructions ================

    Id matrix(const Instruction9& i, uint32_t rows, bool four) {
        Id v = read(i.p[1]);
        std::vector<Id> parts;
        for (uint32_t n = 0; n < 4; n++) {
            if (n >= rows) {
                parts.push_back(f(0));
                continue;
            }
            Parameter row = i.p[2];
            row.token += n;
            Id r = read(row);
            parts.push_back(four ? dot(v, r) : dot(first3(v), first3(r)));
        }
        return s.op(O::OpCompositeConstruct, v4(), parts);
    }
    Id construct(Id x, Id y, Id z, Id w) { return s.op(O::OpCompositeConstruct, v4(), {x, y, z, w}); }
    Id log2Of(Id x) { return s.math(GLSLstd450NMax, tF(), {s.math(GLSLstd450Log2, tF(), {abs(x, 1)}), f(-LARGEST)}); }
    Id power(Id x, Id y) {
        // Anything to the zeroth is one.
        Id p = s.math(GLSLstd450Pow, tF(), {abs(x, 1), y});
        return choose(s.op(O::OpFOrdEqual, s.tBool(), {y, f(0)}), f(1), p, 1);
    }
    uint8_t dimOf(uint32_t slot) const {
        if (in_.dims[slot & 15]) return in_.dims[slot & 15];
        return in_.pixel ? uint8_t(2 + (pixel_.dims >> (slot & 15) * 2 & 3)) : 2;
    }
    Id look(uint32_t slot, Id at, How how = How::Plain, Id extra = 0, Id dx = 0, Id dy = 0) {
        return sample(sampler(slot & 15, dimOf(slot), in_.pixel && (pixel_.compared >> (slot & 15) & 1)), at, how, extra, dx, dy);
    }
    Id projected(Id at) { return scale(at, inverse(part(at, 3))); }

    // The bend that [stage]'s matrix gives to a pair of numbers.
    Id bent(uint32_t stage, Id by) {
        Id m = extra(offsetof(PixelExtra, bump) + (stage & 7) * 16);
        Id x = part(by, 0), y = part(by, 1);
        return construct(add(mul(part(m, 0), x, 1), mul(part(m, 2), y, 1), 1), add(mul(part(m, 1), x, 1), mul(part(m, 3), y, 1), 1), f(0), f(0));
    }
    Id texcoord(uint32_t n) { return texcoords_[n & 7] ? texcoords_[n & 7] : all(0); }

    void oldTexture(const Instruction9& i) {
        uint32_t n = i.p[0].number() & 7;
        Id source = i.count > 1 ? read(i.p[1]) : 0;
        Id row = source ? dot(first3(texcoord(n)), first3(source)) : 0;
        switch (i.op) {
        case TEXCOORD: {
            if (in_.minor >= 4) return write(i, source);
            Id at = clamp01(texcoord(n));
            return write(i, join(first3(at), f(1)));
        }
        case TEX: {
            if (in_.minor >= 4) return write(i, look(n, source));
            Id at = texcoord(n);
            if (pixel_.projected >> n & 1) at = projected(at);
            return write(i, look(n, at));
        }
        case TEXBEM: case TEXBEML: {
            Id color = look(n, add(pixel_.projected >> n & 1 ? projected(texcoord(n)) : texcoord(n), bent(n, source)));
            if (i.op == TEXBEML) {
                Id l = extra(offsetof(PixelExtra, luminance) + n * 16);
                color = scale(color, clamp01(add(mul(part(source, 2), part(l, 0), 1), part(l, 1), 1), 1));
            }
            return write(i, color);
        }
        case BEM: return write(i, add(source, bent(n, read(i.p[2]))));
        case TEXREG2AR: return write(i, look(n, pick(source, {3, 0, 0, 0})));
        case TEXREG2GB: return write(i, look(n, pick(source, {1, 2, 2, 2})));
        case TEXREG2RGB: return write(i, look(n, source));
        case TEXDP3: return write(i, splat(row));
        case TEXDP3TEX: return write(i, look(n, construct(row, f(0), f(0), f(0))));
        case TEXM3X2PAD: case TEXM3X3PAD: rows_[rowCount_++ & 1] = row; return;
        case TEXM3X2TEX: rowCount_ = 0; return write(i, look(n, construct(rows_[0], row, f(0), f(0))));
        case TEXM3X2DEPTH: {
            rowCount_ = 0;
            Id z = clamp01(div(rows_[0], row, 1), 1);
            store(keep(depth_, v4(), s.null(v4())), splat(choose(s.op(O::OpFOrdEqual, s.tBool(), {row, f(0)}), f(1), z, 1)));
            return;
        }
        case TEXM3X3: rowCount_ = 0; return write(i, construct(rows_[0], rows_[1], row, f(1)));
        case TEXM3X3TEX: case TEXM3X3DIFF: rowCount_ = 0; return write(i, look(n, construct(rows_[0], rows_[1], row, f(0))));
        case TEXM3X3SPEC: case TEXM3X3VSPEC: {
            rowCount_ = 0;
            Id normal = s.op(O::OpCompositeConstruct, tF(3), {rows_[0], rows_[1], row});
            Id eye = i.op == TEXM3X3SPEC ? first3(read(i.p[2]))
                                         : s.op(O::OpCompositeConstruct, tF(3), {part(texcoord(n - 2), 3), part(texcoord(n - 1), 3), part(texcoord(n), 3)});
            Id twice = mul(f(2), mul(dot(normal, eye), inverse(dot(normal, normal)), 1), 1);
            return write(i, look(n, join(sub(scale(normal, twice, 3), eye, 3), f(0))));
        }
        case TEXDEPTH: {
            Id r = load(v4(), temp(5));
            Id z = clamp01(div(part(r, 0), part(r, 1), 1), 1);
            store(keep(depth_, v4(), s.null(v4())), splat(choose(s.op(O::OpFOrdEqual, s.tBool(), {part(r, 1), f(0)}), f(1), z, 1)));
            return;
        }
        default: return;
        }
    }

    void instruction(const Instruction9& i) {
        auto a = [&] { return read(i.p[1]); };
        auto b = [&] { return read(i.p[2]); };
        auto c = [&] { return read(i.p[3]); };
        switch (i.op) {
        case NOP: case DEF: case DEFI: case DEFB: case PHASE: return;
        case DCL: return declare(i);
        case MOV: case MOVA: return write(i, a());
        case ADD: return write(i, add(a(), b()));
        case SUB: return write(i, sub(a(), b()));
        case MUL: return write(i, mul(a(), b()));
        case MAD: return write(i, add(mul(a(), b()), c()));
        case RCP: return write(i, splat(inverse(scalar(i.p[1]))));
        case RSQ: return write(i, splat(inverseRoot(scalar(i.p[1]))));
        case DP3: return write(i, splat(dot(first3(a()), first3(b()))));
        case DP4: return write(i, splat(dot(a(), b())));
        case MIN: return write(i, min(a(), b()));
        case MAX: return write(i, max(a(), b()));
        case SLT: return write(i, choose(s.op(O::OpFOrdLessThan, s.tBool(4), {a(), b()}), all(1), all(0)));
        case SGE: return write(i, choose(s.op(O::OpFOrdGreaterThanEqual, s.tBool(4), {a(), b()}), all(1), all(0)));
        case EXP: return write(i, splat(bounded(s.math(GLSLstd450Exp2, tF(), {scalar(i.p[1])}))));
        case LOG: case LOGP: return write(i, splat(log2Of(scalar(i.p[1]))));
        case EXPP: {
            Id x = scalar(i.p[1]);
            if (in_.major >= 2) return write(i, splat(bounded(s.math(GLSLstd450Exp2, tF(), {x}))));
            Id whole = s.math(GLSLstd450Floor, tF(), {x});
            return write(i, construct(s.math(GLSLstd450Exp2, tF(), {whole}), sub(x, whole, 1), s.math(GLSLstd450Exp2, tF(), {x}), f(1)));
        }
        case LIT: {
            Id v = a(), x = part(v, 0), y = part(v, 1);
            Id w = s.math(GLSLstd450NClamp, tF(), {part(v, 3), f(-127.9961f), f(127.9961f)});
            Id lit = s.op(O::OpFOrdGreaterThan, s.tBool(), {x, f(0)});
            Id shines = s.op(O::OpLogicalAnd, s.tBool(), {lit, s.op(O::OpFOrdGreaterThan, s.tBool(), {y, f(0)})});
            return write(i, construct(f(1), max(x, f(0), 1), choose(shines, power(y, w), f(0), 1), f(1)));
        }
        case DST: {
            Id x = a(), y = b();
            return write(i, construct(f(1), mul(part(x, 1), part(y, 1), 1), part(x, 2), part(y, 3)));
        }
        case LRP: {
            Id t = a(), x = b(), y = c();
            return write(i, add(mul(t, sub(x, y)), y));
        }
        case FRC: return write(i, s.math(GLSLstd450Fract, v4(), {a()}));
        case M4X4: return write(i, matrix(i, 4, true));
        case M4X3: return write(i, matrix(i, 3, true));
        case M3X4: return write(i, matrix(i, 4, false));
        case M3X3: return write(i, matrix(i, 3, false));
        case M3X2: return write(i, matrix(i, 2, false));
        case POW: return write(i, splat(bounded(power(scalar(i.p[1]), scalar(i.p[2])))));
        case CRS: return write(i, join(s.math(GLSLstd450Cross, tF(3), {first3(a()), first3(b())}), f(0)));
        case SGN: return write(i, s.math(GLSLstd450FSign, v4(), {a()}));
        case ABS: return write(i, abs(a()));
        case NRM: {
            Id v = a(), xyz = first3(v);
            return write(i, scale(v, inverseRoot(dot(xyz, xyz))));
        }
        case SINCOS: {
            Id x = scalar(i.p[1]);
            return write(i, construct(s.math(GLSLstd450Cos, tF(), {x}), s.math(GLSLstd450Sin, tF(), {x}), f(0), f(0)));
        }
        case CMP: return write(i, choose(s.op(O::OpFOrdGreaterThanEqual, s.tBool(4), {a(), all(0)}), b(), c()));
        case CND: {
            // Before version 1.4 only the alpha of r0 decides.
            return write(i, choose(s.op(O::OpFOrdGreaterThan, s.tBool(4), {a(), all(0.5f)}), b(), c()));
        }
        case DP2ADD: {
            Id sum = s.op(O::OpDot, tF(), {pick(a(), {0, 1}), pick(b(), {0, 1})});
            return write(i, splat(add(sum, scalar(i.p[3]), 1)));
        }
        case DSX: return write(i, s.op(O::OpDPdx, v4(), {a()}));
        // Rows are counted downwards in both.
        case DSY: return write(i, s.op(O::OpDPdy, v4(), {a()}));
        case SETP: {
            Id v = compared(i.control(), a(), b(), 4), old = load(s.tBool(4), predicate());
            uint32_t m = i.p[0].mask();
            if (m != 15) v = s.op(O::OpVectorShuffle, s.tBool(4), {old, v, m & 1 ? 4u : 0u, m & 2 ? 5u : 1u, m & 4 ? 6u : 2u, m & 8 ? 7u : 3u});
            store(predicate(), v);
            return;
        }

        case TEXKILL: {
            Id v = i.p[0].type() == R_ADDR && in_.major < 2 && in_.minor < 4 ? texcoord(i.p[0].number()) : registerValue(i.p[0]);
            uint32_t mask = in_.major >= 2 ? i.p[0].mask() : 7;
            Id below = 0;
            for (uint32_t n = 0; n < 4; n++) {
                if (!(mask >> n & 1)) continue;
                Id one = s.op(O::OpFOrdLessThan, s.tBool(), {part(v, n), f(0)});
                below = below ? s.op(O::OpLogicalOr, s.tBool(), {below, one}) : one;
            }
            if (below) discard(below);
            return;
        }
        case TEX: {
            if (in_.major < 2) return oldTexture(i);
            Id at = a();
            uint32_t slot = i.p[2].number();
            if (i.control() & 1) at = projected(at);
            Id v = i.control() & 2 ? look(slot, at, How::Bias, part(at, 3)) : look(slot, at);
            return write(i, swizzled(v, i.p[2].swizzle()));
        }
        case TEXLDL: {
            Id at = a();
            return write(i, swizzled(look(i.p[2].number(), at, How::Level, part(at, 3)), i.p[2].swizzle()));
        }
        case TEXLDD: return write(i, swizzled(look(i.p[2].number(), a(), How::Slopes, 0, c(), read(i.p[4])), i.p[2].swizzle()));
        case TEXCOORD: case TEXBEM: case TEXBEML: case TEXREG2AR: case TEXREG2GB: case TEXREG2RGB: case TEXM3X2PAD: case TEXM3X2TEX:
        case TEXM3X3PAD: case TEXM3X3TEX: case TEXM3X3DIFF: case TEXM3X3SPEC: case TEXM3X3VSPEC: case TEXDP3TEX: case TEXM3X2DEPTH:
        case TEXDP3: case TEXM3X3: case TEXDEPTH: case BEM: return oldTexture(i);

        case IF: {
            const Parameter& p = i.p[0];
            Id condition = p.type() == R_PREDICATE
                               ? s.op(O::OpCompositeExtract, s.tBool(), {load(s.tBool(4), predicate()), p.swizzle() & 3}) : constantBool(p.number());
            if (p.modifier() == 13) condition = s.op(O::OpLogicalNot, s.tBool(), {condition});
            return branchIf(condition);
        }
        case IFC: return branchIf(compared(i.control(), scalar(i.p[0]), scalar(i.p[1]), 1));
        case ELSE: case ENDIF: {
            if (blocks_.empty() || blocks_.back().kind != Block::If) {
                error_ = "an else of nothing";
                return;
            }
            Block& block = blocks_.back();
            s.run(O::OpBranch, {block.merge});
            if (!block.hasElse) s.label(block.other);
            if (i.op == ELSE) {
                block.hasElse = true;
                return;
            }
            if (!block.hasElse) s.run(O::OpBranch, {block.merge});
            s.label(block.merge);
            blocks_.pop_back();
            return;
        }
        case REP: return beginLoop(false, constantInt(i.p[0].number()));
        case LOOP: return beginLoop(true, constantInt(i.p[1].number()));
        case ENDREP: case ENDLOOP:
            if (blocks_.empty() || blocks_.back().kind == Block::If) error_ = "the end of no loop";
            else endLoop();
            return;
        case BREAK: return breakIf(0);
        case BREAKC: return breakIf(compared(i.control(), scalar(i.p[0]), scalar(i.p[1]), 1));
        case BREAKP: {
            Id condition = s.op(O::OpCompositeExtract, s.tBool(), {load(s.tBool(4), predicate()), i.p[0].swizzle() & 3});
            if (i.p[0].modifier() == 13) condition = s.op(O::OpLogicalNot, s.tBool(), {condition});
            return breakIf(condition);
        }
        case CALL: return call(i.p[0].number());
        case CALLNZ: {
            const Parameter& p = i.p[1];
            Id condition = p.type() == R_PREDICATE
                               ? s.op(O::OpCompositeExtract, s.tBool(), {load(s.tBool(4), predicate()), p.swizzle() & 3}) : constantBool(p.number());
            if (p.modifier() == 13) condition = s.op(O::OpLogicalNot, s.tBool(), {condition});
            Id yes = s.id(), after = s.id();
            s.run(O::OpSelectionMerge, {after, 0});
            s.run(O::OpBranchConditional, {condition, yes, after});
            s.label(yes);
            call(i.p[0].number());
            s.run(O::OpBranch, {after});
            s.label(after);
            return;
        }
        case RET: return;
        default: error_ = "instruction " + std::to_string(i.op); return;
        }
    }

    void declare(const Instruction9& i) {
        uint32_t usage = i.declaration & 31, index = i.declaration >> 16 & 15, reg = i.p[0].number() & 15, type = i.p[0].type();
        if (type == R_OUTPUT && !in_.pixel) {
            // One register may hold two things side by side.
            outputParts_.push_back({uint8_t(usage), uint8_t(index), uint8_t(reg), uint8_t(i.p[0].mask())});
            outputDeclared_[reg] = true;
            output(reg);
        } else if (type == R_INPUT && in_.pixel && in_.major >= 3) {
            uint32_t at = placeOf(usage, index), mask = i.p[0].mask();
            Id& known = placeInputs_[at];
            if (!known) {
                if (pixel_.pointSprite && usage == D3DDECLUSAGE_TEXCOORD) known = pointCoordinate();
                else if (usage == D3DDECLUSAGE_COLOR && index < 2) known = colourInput(at, pixel_.flat);
                else known = load(v4(), input(at, pixel_.flat && usage == D3DDECLUSAGE_COLOR));
            }
            Id& v = pixelInputs_[reg];
            v = v ? merged(v, known, mask ? mask : 15) : known;
        }
    }

    // ================ Ends ================

    void finishVertex() {
        Id position = 0, pointSize = 0;
        std::map<uint32_t, Id> values;
        if (in_.major >= 3) {
            for (auto& o : outputParts_) {
                Id v = load(v4(), output(o.reg));
                if ((o.usage == D3DDECLUSAGE_POSITION || o.usage == D3DDECLUSAGE_POSITIONT) && !o.index) position = v;
                if (o.usage == D3DDECLUSAGE_PSIZE) pointSize = part(v, o.mask & 1 ? 0 : o.mask & 2 ? 1 : o.mask & 4 ? 2 : 3);
                Id& known = values[placeOf(o.usage, o.index)];
                known = known ? merged(known, v, o.mask) : v;
            }
        } else {
            if (raster_[0]) position = load(v4(), raster_[0]);
            if (raster_[1]) values[PLACE_FOG] = clamp01(load(v4(), raster_[1]));
            if (raster_[2]) pointSize = part(load(v4(), raster_[2]), 0);
            for (uint32_t i = 0; i < 2; i++)
                if (colors_[i]) values[PLACE_COLOR0 + i] = clamp01(load(v4(), colors_[i]));
            for (uint32_t i = 0; i < 8; i++)
                if (outputs_[i]) values[PLACE_TEXCOORD0 + i] = load(v4(), outputs_[i]);
        }
        endVertex(position ? position : vec(0, 0, 0, 1), pointSize, [&](uint32_t place) {
            auto at = values.find(place);
            return at == values.end() ? 0 : at->second;
        });
    }

    void finishPixel() {
        std::array<Id, 4> colors = {};
        if (in_.major < 2) {
            colors[0] = load(v4(), temp(0));
        } else {
            for (uint32_t i = 0; i < 4; i++)
                if (written_ >> i & 1) colors[i] = load(v4(), output(i));
        }
        Id depth = depth_ ? part(load(v4(), depth_), 0) : 0;
        endPixel(colors, depth, [&] { return part(load(v4(), input(PLACE_FOG)), 0); });
    }

    const Shader9& in_;
    std::string error_;
    Id temps_[64] = {}, outputs_[16] = {}, attributes_[16] = {}, pixelInputs_[16] = {}, texcoords_[8] = {}, textures_[8] = {}, raster_[3] = {}, colors_[2] = {};
    Id address_ = 0, loop_ = 0, predicate_ = 0, depth_ = 0, floats_ = 0, inputList_ = 0;
    std::map<uint32_t, Id> placeInputs_;
    Id rows_[2] = {};
    uint32_t rowCount_ = 0, written_ = 0, depth9_ = 0;
    struct Part {
        uint8_t usage, index, reg, mask;
    };
    std::vector<Part> outputParts_;
    bool outputDeclared_[16] = {};
    std::vector<Block> blocks_;
    std::map<uint32_t, size_t> labels_;
    bool waiting_ = false;
    struct Held {
        Id to, value;
        uint32_t mask;
    };
    std::vector<Held> held_;
};

}  // namespace

std::optional<Translated> translate9(const Shader9& shader, const VertexVariant& vertex, const PixelVariant& pixel, std::string& error) {
    return Translator9(shader, vertex, pixel).run(error);
}

}  // namespace gd
