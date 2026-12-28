// The files C# programs are made of: a Windows library with tables that describe types and hold
// their code (ECMA-335, partition II).
#pragma once
#include "base.h"

namespace clr {

enum Table : u8 {
    MODULE = 0x00, TYPE_REF = 0x01, TYPE_DEF = 0x02, FIELD_PTR = 0x03, FIELD = 0x04, METHOD_PTR = 0x05, METHOD_DEF = 0x06, PARAM_PTR = 0x07,
    PARAM = 0x08, INTERFACE_IMPL = 0x09, MEMBER_REF = 0x0A, CONSTANT = 0x0B, CUSTOM_ATTRIBUTE = 0x0C, FIELD_MARSHAL = 0x0D,
    DECL_SECURITY = 0x0E, CLASS_LAYOUT = 0x0F, FIELD_LAYOUT = 0x10, STAND_ALONE_SIG = 0x11, EVENT_MAP = 0x12, EVENT = 0x14,
    PROPERTY_MAP = 0x15, PROPERTY = 0x17, METHOD_SEMANTICS = 0x18, METHOD_IMPL = 0x19, MODULE_REF = 0x1A, TYPE_SPEC = 0x1B,
    IMPL_MAP = 0x1C, FIELD_RVA = 0x1D, ASSEMBLY = 0x20, ASSEMBLY_REF = 0x23, FILE_TABLE = 0x26, EXPORTED_TYPE = 0x27,
    MANIFEST_RESOURCE = 0x28, NESTED_CLASS = 0x29, GENERIC_PARAM = 0x2A, METHOD_SPEC = 0x2B, GENERIC_PARAM_CONSTRAINT = 0x2C,
    USER_STRING = 0x70,
};

// Which columns a table has, in the order of the standard.
namespace column {
enum { TYPE_REF_SCOPE, TYPE_REF_NAME, TYPE_REF_SPACE };
enum { TYPE_FLAGS, TYPE_NAME, TYPE_SPACE, TYPE_EXTENDS, TYPE_FIELDS, TYPE_METHODS };
enum { FIELD_FLAGS, FIELD_NAME, FIELD_SIGNATURE };
enum { METHOD_RVA, METHOD_IMPL_FLAGS, METHOD_FLAGS, METHOD_NAME, METHOD_SIGNATURE, METHOD_PARAMS };
enum { PARAM_FLAGS, PARAM_SEQUENCE, PARAM_NAME };
enum { MEMBER_CLASS, MEMBER_NAME, MEMBER_SIGNATURE };
enum { CONSTANT_TYPE, CONSTANT_PARENT, CONSTANT_VALUE };
enum { ATTRIBUTE_PARENT, ATTRIBUTE_TYPE, ATTRIBUTE_VALUE };
enum { LAYOUT_PACKING, LAYOUT_SIZE, LAYOUT_PARENT };
enum { EVENT_FLAGS, EVENT_NAME, EVENT_TYPE };
enum { PROPERTY_FLAGS, PROPERTY_NAME, PROPERTY_SIGNATURE };
enum { SEMANTICS_FLAGS, SEMANTICS_METHOD, SEMANTICS_OWNER };
enum { IMPL_CLASS, IMPL_BODY, IMPL_DECLARATION };
enum { MAP_FLAGS, MAP_MEMBER, MAP_NAME, MAP_SCOPE };
enum { ASSEMBLY_HASH, ASSEMBLY_MAJOR, ASSEMBLY_MINOR, ASSEMBLY_BUILD, ASSEMBLY_REVISION, ASSEMBLY_FLAGS, ASSEMBLY_KEY, ASSEMBLY_NAME, ASSEMBLY_CULTURE };
enum { REF_MAJOR, REF_MINOR, REF_BUILD, REF_REVISION, REF_FLAGS, REF_KEY, REF_NAME, REF_CULTURE, REF_HASH };
enum { EXPORTED_FLAGS, EXPORTED_ID, EXPORTED_NAME, EXPORTED_SPACE, EXPORTED_WHERE };
enum { RESOURCE_OFFSET, RESOURCE_FLAGS, RESOURCE_NAME, RESOURCE_WHERE };
enum { GENERIC_NUMBER, GENERIC_FLAGS, GENERIC_OWNER, GENERIC_NAME };
}

struct Class;
struct Method;
struct Assembly;
struct Field;

struct Blob { const u8* data; u32 size; };

// Reads the packed numbers of signatures.
struct Reader {
    const u8* at;
    const u8* end;
    u8 byte() { return at < end ? *at++ : 0; }
    u8 peek() const { return at < end ? *at : 0; }
    u32 number() {
        const u8 first = byte();
        if (first < 0x80) return first;
        if (first < 0xC0) return u32(first & 0x3F) << 8 | byte();
        u32 value = first & 0x1F;
        for (int n = 0; n < 3; n++) value = value << 8 | byte();
        return value;
    }
    i32 signedNumber() {
        const u8* const start = at;
        const u32 value = number();
        const int bits = at - start == 1 ? 6 : at - start == 2 ? 13 : 28;
        return value & 1 ? i32(value >> 1) - (1 << bits) : i32(value >> 1);
    }
    u32 typeToken() {
        static constexpr u32 tables[] = {TYPE_DEF, TYPE_REF, TYPE_SPEC, 0};
        const u32 coded = number();
        return tables[coded & 3] << 24 | coded >> 2;
    }
    template <class T> T raw() {
        T value{};
        if (size_t(end - at) >= sizeof(T)) memcpy(&value, at, sizeof(T));
        at += sizeof(T);
        return value;
    }
    // A text with its length in front; nothing at all is told from an empty one.
    bool text(std::string& out) {
        if (peek() == 0xFF) { at++; return false; }
        const u32 size = number();
        if (size > size_t(end - at)) { at = end; return false; }
        out.assign(reinterpret_cast<const char*>(at), size);
        at += size;
        return true;
    }
};

struct AssemblyName {
    std::string name, culture;
    u16 version[4] = {};
    u8 token[8] = {};
    bool hasToken = false;
    u32 flags = 0;
    std::string full() const;
};
bool parseAssemblyName(std::string_view text, AssemblyName& out);

struct Clause { u32 kind, tryStart, tryEnd, handlerStart, handlerEnd, filterOrToken; };
enum { CLAUSE_CATCH = 0, CLAUSE_FILTER = 1, CLAUSE_FINALLY = 2, CLAUSE_FAULT = 4 };

struct Body {
    const u8* code = nullptr;
    u32 size = 0, maxStack = 8, locals = 0;
    bool initLocals = false;
    std::vector<Clause> clauses;
};

struct Image {
    std::string path, name;
    const u8* data = nullptr;
    size_t size = 0;
    u64 hash = 0;
    i32 stored = -2;                 // its number in the file with compiled code; -1 when it is not there, -2 when that is not known
    Assembly* assembly = nullptr;
    bool copied = false;             // what is read here is the engine's own copy of what it was handed
    void* owned = nullptr;           // given back when the image could not be read
    const char* metadataVersion = "";

    u32 rows[64] = {};
    u32 rowSize[64] = {};
    const u8* tables[64] = {};
    u8 columnCount[64] = {};
    u8 columnSize[64][9] = {};
    u8 columnAt[64][9] = {};

    // What has been made of the rows; owned by the type system.
    std::vector<Class*> types, refs;
    std::vector<Method*> methods;
    std::vector<Field*> fields;
    std::unordered_map<std::string_view, std::vector<u32>> byName;  // type rows by their name without the space
    std::unordered_map<std::string_view, u32> exported;             // "space\0name" of types that moved elsewhere
    std::unordered_map<u32, void*> strings;
    std::vector<u32> nestedIn;                                      // row of the outer type

    bool open(const u8* from, size_t length, std::string* why);

    u32 get(Table table, u32 row, int column) const {
        const u8* const at = tables[table] + size_t(row - 1) * rowSize[table] + columnAt[table][column];
        if (columnSize[table][column] == 2) return u32(at[0]) | u32(at[1]) << 8;
        u32 value;
        memcpy(&value, at, 4);
        return value;
    }
    const char* text(u32 at) const { return at < stringsSize_ ? reinterpret_cast<const char*>(strings_ + at) : ""; }
    const char* text(Table table, u32 row, int column) const { return text(get(table, row, column)); }
    Blob blob(u32 at) const;
    Blob blob(Table table, u32 row, int column) const { return blob(get(table, row, column)); }
    Blob userString(u32 at) const;
    const u8* guid() const { return guidSize_ >= 16 ? guids_ : nullptr; }
    // The rows [first, last) that belong to one row of another table.
    void range(Table table, u32 row, int column, Table of, u32& first, u32& last) const;
    // Rows of a sorted table whose key column holds the value: the first one, or 0.
    u32 find(Table table, int column, u32 value) const;

    const u8* at(u32 rva, u32 need = 1) const;
    bool body(u32 rva, Body& out) const;
    u32 entryPoint() const { return entry_; }
    Blob resource(u32 offset) const;
    u32 is32Bit() const { return flags_; }
    u16 machine() const { return machine_; }
    bool is64() const { return is64_; }

private:
    struct Section { u32 start, size, at, stored; };
    std::vector<Section> sections_;
    const u8* strings_ = nullptr;
    const u8* blobs_ = nullptr;
    const u8* user_ = nullptr;
    const u8* guids_ = nullptr;
    u32 stringsSize_ = 0, blobsSize_ = 0, userSize_ = 0, guidSize_ = 0;
    u32 entry_ = 0, flags_ = 0, resources_ = 0, resourcesSize_ = 0;
    u16 machine_ = 0;
    bool is64_ = false;

    static Blob counted(const u8* heap, u32 size, u32 at);
    bool readTables(const u8* stream, u32 size, std::string* why);
};

// A coded reference to one of several tables, as a token.
enum class Coded { TypeDefOrRef, HasConstant, HasCustomAttribute, HasFieldMarshal, HasDeclSecurity, MemberRefParent, HasSemantics, MethodDefOrRef,
    MemberForwarded, Implementation, CustomAttributeType, ResolutionScope, TypeOrMethodDef };
u32 decode(Coded kind, u32 value);
u32 encode(Coded kind, u32 token);

} // namespace clr
