// Puts a SPIR-V module together. Types and constants are made once, however often they are asked for.
#pragma once
#include <bit>
#include <cstdint>
#include <initializer_list>
#include <map>
#include <spirv/unified1/GLSL.std.450.h>
#include <spirv/unified1/spirv.hpp11>
#include <string_view>
#include <vector>

namespace gd {

using Id = uint32_t;

class Spirv {
public:
    Spirv() { ext = id(); }

    Id id() { return bound_++; }

    void capability(spv::Capability c) {
        for (auto known : capabilities_)
            if (known == uint32_t(c)) return;
        capabilities_.push_back(uint32_t(c));
    }
    void extension(std::string_view name) {
        for (auto known : extensionNames_)
            if (known == name) return;
        extensionNames_.push_back(name);
        std::vector<uint32_t> words;
        text(words, name);
        put(extensions_, spv::Op::OpExtension, words);
    }

    Id type(spv::Op op, std::initializer_list<uint32_t> args = {}) { return once(op, 0, args.begin(), args.size()); }
    // A type that must stay apart from equal ones, for its decorations.
    Id ownType(spv::Op op, const std::vector<uint32_t>& args) {
        Id result = id();
        std::vector<uint32_t> words{result};
        words.insert(words.end(), args.begin(), args.end());
        put(globals_, op, words);
        return result;
    }
    Id tVoid() { return type(spv::Op::OpTypeVoid); }
    Id tBool(int n = 1) { return vector(type(spv::Op::OpTypeBool), n); }
    Id tU32(int n = 1) { return vector(type(spv::Op::OpTypeInt, {32, 0}), n); }
    Id tI32(int n = 1) { return vector(type(spv::Op::OpTypeInt, {32, 1}), n); }
    Id tF32(int n = 1) { return vector(type(spv::Op::OpTypeFloat, {32}), n); }
    Id vector(Id scalar, int n) { return n == 1 ? scalar : type(spv::Op::OpTypeVector, {scalar, uint32_t(n)}); }
    Id array(Id element, uint32_t n) { return type(spv::Op::OpTypeArray, {element, u32(n)}); }
    Id pointer(spv::StorageClass where, Id to) { return type(spv::Op::OpTypePointer, {uint32_t(where), to}); }

    Id constant(Id type, uint32_t bits) { return once(spv::Op::OpConstant, type, &bits, 1); }
    // One of 64 bits, by its halves.
    Id constant2(Id type, uint32_t low, uint32_t high) {
        const uint32_t words[] = {low, high};
        return once(spv::Op::OpConstant, type, words, 2);
    }
    Id u32(uint32_t v) { return constant(tU32(), v); }
    Id i32(int32_t v) { return constant(tI32(), uint32_t(v)); }
    Id f32(float v) { return constant(tF32(), std::bit_cast<uint32_t>(v)); }
    Id composite(Id type, const std::vector<Id>& parts) {
        return once(spv::Op::OpConstantComposite, type, parts.data(), parts.size());
    }
    Id splat(Id scalarType, Id value, int n) {
        return n == 1 ? value : composite(vector(scalarType, n), std::vector<Id>(size_t(n), value));
    }
    Id null(Id type) { return once(spv::Op::OpConstantNull, type, nullptr, 0); }

    Id variable(Id type, spv::StorageClass where, Id initial = 0) {
        Id result = id();
        std::vector<uint32_t> words{pointer(where, type), result, uint32_t(where)};
        if (initial) words.push_back(initial);
        put(globals_, spv::Op::OpVariable, words);
        interface_.push_back(result);
        return result;
    }

    void decorate(Id target, spv::Decoration what, std::initializer_list<uint32_t> args = {}) {
        std::vector<uint32_t> words{target, uint32_t(what)};
        words.insert(words.end(), args);
        put(decorations_, spv::Op::OpDecorate, words);
    }
    void decorateMember(Id target, uint32_t member, spv::Decoration what, std::initializer_list<uint32_t> args = {}) {
        std::vector<uint32_t> words{target, member, uint32_t(what)};
        words.insert(words.end(), args);
        put(decorations_, spv::Op::OpMemberDecorate, words);
    }

    // A value that is a colour, whatever else is known of it: at most about one, and never below nothing.
    void colour(Id value) { put(names_, spv::Op::OpName, {value, 'c'}); }

    void mode(spv::ExecutionMode m, std::initializer_list<uint32_t> args = {}) { modes_.push_back({uint32_t(m), args}); }

    // An instruction of the body that has a result.
    Id op(spv::Op op, Id type, std::initializer_list<uint32_t> args) { return this->op(op, type, std::vector<uint32_t>(args)); }
    Id op(spv::Op op, Id type, const std::vector<uint32_t>& args) {
        Id result = id();
        std::vector<uint32_t> words{type, result};
        words.insert(words.end(), args.begin(), args.end());
        put(body, op, words);
        return result;
    }
    // One that has none.
    void run(spv::Op op, std::initializer_list<uint32_t> args = {}) { put(body, op, std::vector<uint32_t>(args)); }
    void run(spv::Op op, const std::vector<uint32_t>& args) { put(body, op, args); }

    Id math(GLSLstd450 number, Id type, std::initializer_list<uint32_t> args) {
        std::vector<uint32_t> words{ext, uint32_t(number)};
        words.insert(words.end(), args);
        return op(spv::Op::OpExtInst, type, words);
    }

    void label(Id block) { run(spv::Op::OpLabel, {block}); }

    std::vector<uint32_t> finish(spv::ExecutionModel model, Id entry) {
        std::vector<uint32_t> out{spv::MagicNumber, 0x00010600, 0, bound_, 0};
        for (auto c : capabilities_) put(out, spv::Op::OpCapability, {c});
        out.insert(out.end(), extensions_.begin(), extensions_.end());
        std::vector<uint32_t> words{ext};
        text(words, "GLSL.std.450");
        put(out, spv::Op::OpExtInstImport, words);
        put(out, spv::Op::OpMemoryModel, {uint32_t(spv::AddressingModel::Logical), uint32_t(spv::MemoryModel::GLSL450)});
        words = {uint32_t(model), entry};
        text(words, "main");
        words.insert(words.end(), interface_.begin(), interface_.end());
        put(out, spv::Op::OpEntryPoint, words);
        for (auto& m : modes_) {
            words = {entry, m.mode};
            words.insert(words.end(), m.args.begin(), m.args.end());
            put(out, spv::Op::OpExecutionMode, words);
        }
        out.insert(out.end(), names_.begin(), names_.end());
        out.insert(out.end(), decorations_.begin(), decorations_.end());
        out.insert(out.end(), globals_.begin(), globals_.end());
        out.insert(out.end(), body.begin(), body.end());
        return out;
    }

    static void put(std::vector<uint32_t>& where, spv::Op op, const std::vector<uint32_t>& words) {
        where.push_back(uint32_t(words.size() + 1) << 16 | uint32_t(op));
        where.insert(where.end(), words.begin(), words.end());
    }

    std::vector<uint32_t> body;
    Id ext;

private:
    struct Mode {
        uint32_t mode;
        std::vector<uint32_t> args;
    };

    Id once(spv::Op op, Id type, const uint32_t* args, size_t count) {
        std::vector<uint32_t> key{uint32_t(op), type};
        key.insert(key.end(), args, args + count);
        auto [at, fresh] = known_.try_emplace(key, 0);
        if (!fresh) return at->second;
        Id result = id();
        at->second = result;
        std::vector<uint32_t> words;
        if (type) words.push_back(type);
        words.push_back(result);
        words.insert(words.end(), args, args + count);
        put(globals_, op, words);
        return result;
    }
    static void text(std::vector<uint32_t>& words, std::string_view s) {
        uint32_t word = 0;
        for (size_t i = 0; i <= s.size(); i++) {
            word |= (i < s.size() ? uint32_t(uint8_t(s[i])) : 0) << (i % 4 * 8);
            if (i % 4 == 3 || i == s.size()) {
                words.push_back(word);
                word = 0;
            }
        }
    }

    uint32_t bound_ = 1;
    std::vector<uint32_t> capabilities_, extensions_, names_, decorations_, globals_, interface_;
    std::vector<std::string_view> extensionNames_;
    std::vector<Mode> modes_;
    std::map<std::vector<uint32_t>, Id> known_;
};

}  // namespace gd
