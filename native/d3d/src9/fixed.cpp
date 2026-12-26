// What Direct3D 9 draws without shaders, made into shaders.
#include "emitter9.h"

namespace gd {
namespace {

class FixedVertex : Emitter9 {
public:
    explicit FixedVertex(const FixedVertexKey& key) : Emitter9(Stage::Vertex, key.variant, {}), k_(key) {}

    std::optional<Translated> run() {
        begin();
        Id position = in(FIXED_POSITION), eye = 0, normal = 0, clip;
        if (k_.transformed) {
            // Already where it belongs on the screen; what it was divided by is undone for Vulkan to do.
            Id by = part(position, 3);
            Id w = choose(s.op(O::OpFOrdEqual, s.tBool(), {by, f(0)}), f(1), inverse(by), 1);
            Id at = add(mul(position, extra(offsetof(VertexExtra, screenScale))), extra(offsetof(VertexExtra, screenOffset)));
            clip = join(scale(first3(at), w, 3), w);
            eye = position;
        } else {
            place3(position, eye, normal);
            clip = times(eye, offsetof(FixedVertexConstants, projection), 4);
        }
        Id white = all(1);
        Id color0 = k_.color0 ? in(FIXED_COLOR0) : white, color1 = k_.color1 ? in(FIXED_COLOR1) : 0;
        Id diffuse = color0, specular = color1 ? color1 : all(0);
        if (k_.lighting && !k_.transformed) light(eye, normal, color0, color1 ? color1 : all(0), diffuse, specular);

        Id fog = color1 ? part(color1, 3) : f(1);
        if (k_.fog && !k_.transformed) {
            Id depth = k_.rangeFog ? length3(first3(eye)) : abs(part(eye, 2), 1);
            Id misc = constant(offsetof(FixedVertexConstants, misc));
            fog = fogAmount(k_.fog, depth, part(misc, 1), part(misc, 2), part(misc, 3));
        }

        Id size = 0;
        if (vertex_.points) {
            if (k_.pointSize) size = part(in(FIXED_PSIZE), 0);
            if (k_.pointScale && !k_.transformed) {
                if (!size) size = part(extra(offsetof(VertexExtra, point)), 0);
                Id by = constant(offsetof(FixedVertexConstants, pointScale)), d = length3(first3(eye));
                Id sum = add(part(by, 0), mul(d, add(part(by, 1), mul(part(by, 2), d, 1), 1), 1), 1);
                size = mul(mul(size, part(by, 3), 1), inverseRoot(sum), 1);
            }
        }
        endVertex(clip, size, [&](uint32_t place) -> Id {
            if (place == PLACE_COLOR0) return clamp01(diffuse);
            if (place == PLACE_COLOR1) return clamp01(specular);
            if (place == PLACE_FOG) return splat(clamp01(fog, 1));
            if (place >= PLACE_TEXCOORD0 && place < PLACE_TEXCOORD0 + 8) return texcoord(place - PLACE_TEXCOORD0, eye, normal);
            return 0;
        });
        return finish();
    }

private:
    Id in(uint32_t n) {
        if (!inputs_[n]) inputs_[n] = load(v4(), input(n));
        return inputs_[n];
    }
    Id constant(size_t offset) {
        if (!constants_) constants_ = rows(0, sizeof(FixedVertexConstants), v4());
        return load(v4(), chain(StorageClass::Uniform, v4(), constants_, {s.u32(0), s.u32(uint32_t(offset / 16))}));
    }
    // A row of numbers times the matrix at [offset].
    Id times(Id v, size_t offset, uint32_t lanes) {
        Id sum = 0;
        for (uint32_t i = 0; i < lanes; i++) {
            Id one = scale(constant(offset + i * 16), part(v, i));
            sum = sum ? add(sum, one) : one;
        }
        return sum;
    }
    Id length3(Id v) { return s.math(GLSLstd450Length, tF(), {v}); }

    void place3(Id position, Id& eye, Id& normal) {
        Id at = join(first3(position), f(1));
        Id n = k_.normals ? in(FIXED_NORMAL) : 0;
        if (!k_.blends) {
            eye = times(at, offsetof(FixedVertexConstants, worldView), 4);
            if (n) normal = first3(times(n, offsetof(FixedVertexConstants, normal), 3));
        } else {
            Id weights = in(FIXED_WEIGHTS), rest = f(1);
            for (uint32_t i = 0; i <= k_.blends; i++) {
                Id w = i < k_.blends ? part(weights, i) : rest;
                if (i < k_.blends) rest = sub(rest, w, 1);
                Id one = scale(times(at, offsetof(FixedVertexConstants, worldView) + i * 64, 4), w);
                eye = eye ? add(eye, one) : one;
                if (n) {
                    Id turned = scale(first3(times(n, offsetof(FixedVertexConstants, normal) + i * 48, 3)), w, 3);
                    normal = normal ? add(normal, turned, 3) : turned;
                }
            }
        }
        if (!normal) normal = all(0, 3);
        else if (k_.normalize) normal = normalize3(normal);
    }

    Id source(uint32_t which, size_t material, Id color0, Id color1) {
        if (k_.colorVertex && which == D3DMCS_COLOR1 && k_.color0) return color0;
        if (k_.colorVertex && which == D3DMCS_COLOR2 && k_.color1) return color1;
        return constant(material);
    }
    void light(Id eye4, Id normal, Id color0, Id color1, Id& diffuse, Id& specular) {
        Id eye = first3(eye4), misc = constant(offsetof(FixedVertexConstants, misc));
        Id lit = all(0), shine = all(0), around = constant(offsetof(FixedVertexConstants, ambient));
        for (uint32_t i = 0; i < 8; i++) {
            uint32_t type = k_.lights >> i * 4 & 15;
            if (!type) continue;
            size_t base = offsetof(FixedVertexConstants, lights) + i * sizeof(FixedVertexConstants::Light);
            using L = FixedVertexConstants::Light;
            Id direction = first3(constant(base + offsetof(L, direction))), amount = f(1), towards;
            if (type == D3DLIGHT_DIRECTIONAL) {
                towards = neg(direction, 3);
            } else {
                Id delta = sub(first3(constant(base + offsetof(L, position))), eye, 3), d = length3(delta);
                Id range = constant(base + offsetof(L, range)), falls = constant(base + offsetof(L, attenuation));
                towards = scale(delta, inverse(d), 3);
                Id sum = add(part(falls, 0), mul(d, add(part(falls, 1), mul(d, part(falls, 2), 1), 1), 1), 1);
                amount = choose(s.op(O::OpFOrdGreaterThan, s.tBool(), {d, part(range, 0)}), f(0), inverse(sum), 1);
                if (type == D3DLIGHT_SPOT) {
                    Id rho = neg(dot(towards, direction), 1), inner = part(range, 2), outer = part(range, 3);
                    Id t = clamp01(mul(sub(rho, outer, 1), inverse(sub(inner, outer, 1)), 1), 1);
                    Id spot = s.math(GLSLstd450Pow, tF(), {max(t, f(1e-20f), 1), part(range, 1)});
                    spot = choose(s.op(O::OpFOrdGreaterThan, s.tBool(), {rho, inner}), f(1), spot, 1);
                    spot = choose(s.op(O::OpFOrdLessThanEqual, s.tBool(), {rho, outer}), f(0), spot, 1);
                    amount = mul(amount, spot, 1);
                }
            }
            Id facing = max(dot(normal, towards), f(0), 1);
            around = add(around, scale(constant(base + offsetof(L, ambient)), amount));
            lit = add(lit, scale(constant(base + offsetof(L, diffuse)), mul(facing, amount, 1)));
            if (k_.specular) {
                Id viewer = k_.localViewer ? normalize3(neg(eye, 3)) : s.composite(tF(3), {f(0), f(0), f(-1)});
                Id half = normalize3(add(towards, viewer, 3));
                Id h = max(dot(normal, half), f(0), 1);
                Id power = s.math(GLSLstd450Pow, tF(), {max(h, f(1e-20f), 1), part(misc, 0)});
                Id seen = s.op(O::OpLogicalAnd, s.tBool(), {s.op(O::OpFOrdGreaterThan, s.tBool(), {facing, f(0)}), s.op(O::OpFOrdGreaterThan, s.tBool(), {h, f(0)})});
                shine = add(shine, scale(constant(base + offsetof(L, specular)), mul(choose(seen, power, f(0), 1), amount, 1)));
            }
        }
        using C = FixedVertexConstants;
        Id own = source(k_.diffuseSource, offsetof(C, materialDiffuse), color0, color1);
        Id sum = add(source(k_.emissiveSource, offsetof(C, materialEmissive), color0, color1),
                     add(mul(source(k_.ambientSource, offsetof(C, materialAmbient), color0, color1), around), mul(own, lit)));
        diffuse = join(first3(sum), part(own, 3));
        Id glossy = source(k_.specularSource, offsetof(C, materialSpecular), color0, color1);
        specular = join(first3(mul(glossy, shine)), part(glossy, 3));
    }

    Id texcoord(uint32_t stage, Id eye, Id normal) {
        uint32_t from = k_.coordSource >> stage * 2 & 3, count = k_.transforms >> stage * 3 & 7;
        bool divided = k_.sphere >> (8 + stage) & 1;
        Id v;
        uint32_t given = 3;
        if (k_.sphere >> stage & 1 || from == 3) {
            Id e = normalize3(first3(eye));
            Id r = sub(e, scale(normal, mul(f(2), dot(e, normal), 1), 3), 3);
            if (from == 3) {
                v = join(r, f(1));
            } else {
                Id z = add(part(r, 2), f(1), 1), x = part(r, 0), y = part(r, 1);
                Id m = mul(f(0.5f), inverseRoot(add(add(mul(x, x, 1), mul(y, y, 1), 1), mul(z, z, 1), 1)), 1);
                v = s.op(O::OpCompositeConstruct, v4(), {add(mul(x, m, 1), f(0.5f), 1), add(mul(y, m, 1), f(0.5f), 1), f(0), f(1)});
            }
        } else if (from == 1) {
            v = join(normal, f(1));
        } else if (from == 2) {
            v = join(first3(eye), f(1));
        } else {
            uint32_t index = k_.coordIndex >> stage * 3 & 7;
            given = k_.texcoords >> index * 3 & 7;
            if (!given) return vec(0, 0, 0, 1);
            v = in(FIXED_TEXCOORD0 + index);
        }
        if (count && !k_.transformed) {
            // What the input lacks is filled up with a one and then nothing.
            if (given < 4) {
                std::vector<uint32_t> lanes;
                for (uint32_t i = 0; i < 4; i++) lanes.push_back(i < given ? part(v, i) : f(i == given));
                v = s.op(O::OpCompositeConstruct, v4(), lanes);
            }
            v = times(v, offsetof(FixedVertexConstants, texture) + stage * 64, 4);
        } else if (count == 0) {
            count = given;
        }
        if (divided && count >= 2 && count <= 4) return join(first3(v), part(v, count - 1));
        return v;
    }

    const FixedVertexKey k_;
    Id inputs_[16] = {};
    Id constants_ = 0;
};

class FixedPixel : Emitter9 {
public:
    explicit FixedPixel(const FixedPixelKey& key) : Emitter9(Stage::Pixel, {}, key.variant), k_(key) {}

    std::optional<Translated> run() {
        begin();
        uint32_t places = fixedPlaces(k_);
        Id diffuse = colourInput(PLACE_COLOR0, pixel_.flat);
        Id specular = places >> PLACE_COLOR1 & 1 ? colourInput(PLACE_COLOR1, pixel_.flat) : all(0);
        Id current = diffuse, temp = all(0), bend = 0, dim = 0;
        for (uint32_t i = 0; i < 8; i++) {
            auto& t = k_.stages[i];
            if (t.colorOp == D3DTOP_DISABLE) break;
            Id texture = all(1);
            if (t.textured) {
                Id at = pixel_.pointSprite ? pointCoordinate() : load(v4(), input(PLACE_TEXCOORD0 + i));
                if (pixel_.projected >> i & 1) at = scale(at, inverse(part(at, 3)));
                if (bend) at = add(at, bend);
                texture = sample(sampler(i, uint8_t(2 + t.dim), pixel_.compared >> i & 1), at);
                if (dim) texture = scale(texture, dim);
            }
            bend = dim = 0;
            if (t.colorOp == D3DTOP_BUMPENVMAP || t.colorOp == D3DTOP_BUMPENVMAPLUMINANCE) {
                Id m = extra(offsetof(PixelExtra, bump) + i * 16), x = part(texture, 0), y = part(texture, 1);
                bend = s.op(O::OpCompositeConstruct, v4(), {add(mul(part(m, 0), x, 1), mul(part(m, 2), y, 1), 1),
                                                            add(mul(part(m, 1), x, 1), mul(part(m, 3), y, 1), 1), f(0), f(0)});
                if (t.colorOp == D3DTOP_BUMPENVMAPLUMINANCE) {
                    Id l = extra(offsetof(PixelExtra, luminance) + i * 16);
                    dim = clamp01(add(mul(part(texture, 2), part(l, 0), 1), part(l, 1), 1), 1);
                }
                continue;
            }
            auto argument = [&](uint32_t which) {
                Id v;
                switch (which & D3DTA_SELECTMASK) {
                case D3DTA_DIFFUSE: v = diffuse; break;
                case D3DTA_CURRENT: v = current; break;
                case D3DTA_TEXTURE: v = texture; break;
                case D3DTA_TFACTOR: v = extraColour(offsetof(PixelExtra, factor)); break;
                case D3DTA_SPECULAR: v = specular; break;
                case D3DTA_TEMP: v = temp; break;
                default: v = extraColour(offsetof(PixelExtra, constants) + i * 16); break;
                }
                if (which & D3DTA_COMPLEMENT) v = sub(all(1), v);
                if (which & D3DTA_ALPHAREPLICATE) v = splat(part(v, 3));
                return v;
            };
            auto combine = [&](uint32_t op, uint32_t a0, uint32_t a1, uint32_t a2) -> Id {
                auto one = [&] { return argument(a1); };
                auto two = [&] { return argument(a2); };
                auto blend = [&](Id by) { return mix(two(), one(), splat(part(by, 3))); };
                switch (op) {
                case D3DTOP_SELECTARG1: case D3DTOP_PREMODULATE: return one();
                case D3DTOP_SELECTARG2: return two();
                case D3DTOP_MODULATE: return mul(one(), two());
                case D3DTOP_MODULATE2X: return scale(mul(one(), two()), f(2));
                case D3DTOP_MODULATE4X: return scale(mul(one(), two()), f(4));
                case D3DTOP_ADD: return add(one(), two());
                case D3DTOP_ADDSIGNED: return sub(add(one(), two()), all(0.5f));
                case D3DTOP_ADDSIGNED2X: return scale(sub(add(one(), two()), all(0.5f)), f(2));
                case D3DTOP_SUBTRACT: return sub(one(), two());
                case D3DTOP_ADDSMOOTH: {
                    Id x = one(), y = two();
                    return sub(add(x, y), mul(x, y));
                }
                case D3DTOP_BLENDDIFFUSEALPHA: return blend(diffuse);
                case D3DTOP_BLENDTEXTUREALPHA: return blend(texture);
                case D3DTOP_BLENDFACTORALPHA: return blend(extraColour(offsetof(PixelExtra, factor)));
                case D3DTOP_BLENDCURRENTALPHA: return blend(current);
                case D3DTOP_BLENDTEXTUREALPHAPM: return add(one(), scale(two(), sub(f(1), part(texture, 3), 1)));
                case D3DTOP_MODULATEALPHA_ADDCOLOR: {
                    Id x = one();
                    return add(x, scale(two(), part(x, 3)));
                }
                case D3DTOP_MODULATECOLOR_ADDALPHA: {
                    Id x = one();
                    return add(mul(x, two()), splat(part(x, 3)));
                }
                case D3DTOP_MODULATEINVALPHA_ADDCOLOR: {
                    Id x = one();
                    return add(x, scale(two(), sub(f(1), part(x, 3), 1)));
                }
                case D3DTOP_MODULATEINVCOLOR_ADDALPHA: {
                    Id x = one();
                    return add(mul(sub(all(1), x), two()), splat(part(x, 3)));
                }
                case D3DTOP_DOTPRODUCT3: {
                    Id x = sub(one(), all(0.5f)), y = sub(two(), all(0.5f));
                    return splat(clamp01(mul(dot(first3(x), first3(y)), f(4), 1), 1));
                }
                case D3DTOP_MULTIPLYADD: return add(argument(a0), mul(one(), two()));
                case D3DTOP_LERP: return mix(two(), one(), argument(a0));
                default: return current;
                }
            };
            Id color = combine(t.colorOp, t.colorArg0, t.colorArg1, t.colorArg2), result;
            if (t.colorOp == D3DTOP_DOTPRODUCT3) {
                result = color;
            } else {
                Id before = t.toTemp ? temp : current;
                Id alpha = t.alphaOp == D3DTOP_DISABLE ? part(before, 3) : part(combine(t.alphaOp, t.alphaArg0, t.alphaArg1, t.alphaArg2), 3);
                result = join(first3(color), alpha);
            }
            (t.toTemp ? temp : current) = clamp01(result);
        }
        if (k_.specular) current = join(add(first3(current), first3(specular), 3), part(current, 3));
        endPixel({current, 0, 0, 0}, 0, [&] { return part(load(v4(), input(PLACE_FOG)), 0); });
        return finish();
    }

private:
    Id pointCoordinate() {
        Id at = load(tF(2), builtin(BuiltIn::PointCoord, tF(2), StorageClass::Input));
        return s.op(O::OpCompositeConstruct, v4(), {at, f(0), f(1)});
    }

    const FixedPixelKey k_;
};

}  // namespace

uint32_t fixedPlaces(const FixedPixelKey& key) {
    uint32_t places = 1u << PLACE_COLOR0;
    if (key.specular) places |= 1u << PLACE_COLOR1;
    if (key.variant.fog == PixelVariant::VertexFog) places |= 1u << PLACE_FOG;
    for (uint32_t i = 0; i < 8; i++) {
        auto& t = key.stages[i];
        if (t.colorOp == D3DTOP_DISABLE) break;
        if (t.textured && !key.variant.pointSprite) places |= 1u << (PLACE_TEXCOORD0 + i);
        for (uint32_t a : {t.colorArg0, t.colorArg1, t.colorArg2, t.alphaArg0, t.alphaArg1, t.alphaArg2})
            if ((a & D3DTA_SELECTMASK) == D3DTA_SPECULAR) places |= 1u << PLACE_COLOR1;
    }
    return places;
}

std::optional<Translated> fixedVertex(const FixedVertexKey& key, std::string&) { return FixedVertex(key).run(); }
std::optional<Translated> fixedPixel(const FixedPixelKey& key, std::string&) { return FixedPixel(key).run(); }

}  // namespace gd
