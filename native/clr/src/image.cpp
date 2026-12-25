#include "image.h"

#include <algorithm>
#include <cstdlib>

namespace clr {

namespace {

// How a column is stored: plain numbers, places in a heap, rows of a table or of one of several.
enum : u8 { N2 = 0x80, N4, NS, NG, NB, CODED = 0xC0 };
constexpr u8 coded(Coded kind) { return u8(CODED + int(kind)); }

struct Shape { u8 table; std::initializer_list<u8> columns; };
const Shape shapes[] = {
    {MODULE, {N2, NS, NG, NG, NG}}, {TYPE_REF, {coded(Coded::ResolutionScope), NS, NS}},
    {TYPE_DEF, {N4, NS, NS, coded(Coded::TypeDefOrRef), FIELD, METHOD_DEF}}, {FIELD_PTR, {FIELD}}, {FIELD, {N2, NS, NB}},
    {METHOD_PTR, {METHOD_DEF}}, {METHOD_DEF, {N4, N2, N2, NS, NB, PARAM}}, {PARAM_PTR, {PARAM}}, {PARAM, {N2, N2, NS}},
    {INTERFACE_IMPL, {TYPE_DEF, coded(Coded::TypeDefOrRef)}}, {MEMBER_REF, {coded(Coded::MemberRefParent), NS, NB}},
    {CONSTANT, {N2, coded(Coded::HasConstant), NB}}, {CUSTOM_ATTRIBUTE, {coded(Coded::HasCustomAttribute), coded(Coded::CustomAttributeType), NB}},
    {FIELD_MARSHAL, {coded(Coded::HasFieldMarshal), NB}}, {DECL_SECURITY, {N2, coded(Coded::HasDeclSecurity), NB}},
    {CLASS_LAYOUT, {N2, N4, TYPE_DEF}}, {FIELD_LAYOUT, {N4, FIELD}}, {STAND_ALONE_SIG, {NB}}, {EVENT_MAP, {TYPE_DEF, EVENT}}, {0x13, {EVENT}},
    {EVENT, {N2, NS, coded(Coded::TypeDefOrRef)}}, {PROPERTY_MAP, {TYPE_DEF, PROPERTY}}, {0x16, {PROPERTY}}, {PROPERTY, {N2, NS, NB}},
    {METHOD_SEMANTICS, {N2, METHOD_DEF, coded(Coded::HasSemantics)}},
    {METHOD_IMPL, {TYPE_DEF, coded(Coded::MethodDefOrRef), coded(Coded::MethodDefOrRef)}}, {MODULE_REF, {NS}}, {TYPE_SPEC, {NB}},
    {IMPL_MAP, {N2, coded(Coded::MemberForwarded), NS, MODULE_REF}}, {FIELD_RVA, {N4, FIELD}}, {0x1E, {N4, N4}}, {0x1F, {N4}},
    {ASSEMBLY, {N4, N2, N2, N2, N2, N4, NB, NS, NS}}, {0x21, {N4}}, {0x22, {N4, N4, N4}}, {ASSEMBLY_REF, {N2, N2, N2, N2, N4, NB, NS, NS, NB}},
    {0x24, {N4, ASSEMBLY_REF}}, {0x25, {N4, N4, N4, ASSEMBLY_REF}}, {FILE_TABLE, {N4, NS, NB}},
    {EXPORTED_TYPE, {N4, N4, NS, NS, coded(Coded::Implementation)}}, {MANIFEST_RESOURCE, {N4, N4, NS, coded(Coded::Implementation)}},
    {NESTED_CLASS, {TYPE_DEF, TYPE_DEF}}, {GENERIC_PARAM, {N2, N2, coded(Coded::TypeOrMethodDef), NS}},
    {METHOD_SPEC, {coded(Coded::MethodDefOrRef), NB}}, {GENERIC_PARAM_CONSTRAINT, {GENERIC_PARAM, coded(Coded::TypeDefOrRef)}},
};

struct Choice { int bits; std::vector<u8> tables; };
constexpr u8 NONE = 0xFF;
const Choice choices[] = {
    {2, {TYPE_DEF, TYPE_REF, TYPE_SPEC}},
    {2, {FIELD, PARAM, PROPERTY}},
    {5, {METHOD_DEF, FIELD, TYPE_REF, TYPE_DEF, PARAM, INTERFACE_IMPL, MEMBER_REF, MODULE, DECL_SECURITY, PROPERTY, EVENT, STAND_ALONE_SIG,
         MODULE_REF, TYPE_SPEC, ASSEMBLY, ASSEMBLY_REF, FILE_TABLE, EXPORTED_TYPE, MANIFEST_RESOURCE, GENERIC_PARAM, GENERIC_PARAM_CONSTRAINT, METHOD_SPEC}},
    {1, {FIELD, PARAM}},
    {2, {TYPE_DEF, METHOD_DEF, ASSEMBLY}},
    {3, {TYPE_DEF, TYPE_REF, MODULE_REF, METHOD_DEF, TYPE_SPEC}},
    {1, {EVENT, PROPERTY}},
    {1, {METHOD_DEF, MEMBER_REF}},
    {1, {FIELD, METHOD_DEF}},
    {2, {FILE_TABLE, ASSEMBLY_REF, EXPORTED_TYPE}},
    {3, {NONE, NONE, METHOD_DEF, MEMBER_REF, NONE}},
    {2, {MODULE, MODULE_REF, ASSEMBLY_REF, TYPE_REF}},
    {1, {TYPE_DEF, METHOD_DEF}},
};

template <class T> T load(const u8* at) {
    T value;
    memcpy(&value, at, sizeof(T));
    return value;
}

bool refuse(std::string* why, const char* text) {
    if (why) *why = text;
    return false;
}

} // namespace

u32 decode(Coded kind, u32 value) {
    const Choice& choice = choices[int(kind)];
    const u32 which = value & ((1u << choice.bits) - 1), row = value >> choice.bits;
    if (which >= choice.tables.size() || choice.tables[which] == NONE) return 0;
    return u32(choice.tables[which]) << 24 | row;
}

u32 encode(Coded kind, u32 token) {
    const Choice& choice = choices[int(kind)];
    for (size_t n = 0; n < choice.tables.size(); n++)
        if (choice.tables[n] == token >> 24) return (token & 0xFFFFFF) << choice.bits | u32(n);
    return ~0u;
}

bool Image::open(const u8* from, size_t length, std::string* why) {
    data = from;
    size = length;
    if (length < 0x80 || from[0] != 'M' || from[1] != 'Z') return refuse(why, "not a library");
    const u32 pe = load<u32>(from + 0x3C);
    if (size_t(pe) + 0x108 > length || load<u32>(from + pe) != 0x4550) return refuse(why, "not a library");
    machine_ = load<u16>(from + pe + 4);
    const u16 count = load<u16>(from + pe + 6), optional = load<u16>(from + pe + 20);
    is64_ = load<u16>(from + pe + 24) == 0x20B;
    const u8* const directories = from + pe + 24 + (is64_ ? 112 : 96);
    const u8* section = from + pe + 24 + optional;
    if (section + size_t(count) * 40 > from + length) return refuse(why, "cut short");
    for (int n = 0; n < count; n++, section += 40)
        sections_.push_back({load<u32>(section + 12), load<u32>(section + 8), load<u32>(section + 20), load<u32>(section + 16)});
    const u32 cliAt = load<u32>(directories + 14 * 8);
    const u8* const cli = cliAt ? at(cliAt, 72) : nullptr;
    if (!cli) return refuse(why, "no C# in it");
    flags_ = load<u32>(cli + 16);
    entry_ = load<u32>(cli + 20);
    resources_ = load<u32>(cli + 24);
    resourcesSize_ = load<u32>(cli + 28);
    const u32 metadataSize = load<u32>(cli + 12);
    const u8* const metadata = at(load<u32>(cli + 8), metadataSize);
    if (!metadata || metadataSize < 32 || load<u32>(metadata) != 0x424A5342) return refuse(why, "no description of types");
    const u32 versionSize = load<u32>(metadata + 12);
    metadataVersion = reinterpret_cast<const char*>(metadata + 16);
    const u8* entry = metadata + 16 + versionSize;
    const u16 streams = load<u16>(entry + 2);
    entry += 4;
    const u8* tableStream = nullptr;
    u32 tableSize = 0;
    for (int n = 0; n < streams; n++) {
        const u32 offset = load<u32>(entry), streamSize = load<u32>(entry + 4);
        const char* const streamName = reinterpret_cast<const char*>(entry + 8);
        if (u64(offset) + streamSize > metadataSize) return refuse(why, "cut short");
        const u8* const stream = metadata + offset;
        if (same(streamName, "#~") || same(streamName, "#-")) { tableStream = stream; tableSize = streamSize; }
        else if (same(streamName, "#Strings")) { strings_ = stream; stringsSize_ = streamSize; }
        else if (same(streamName, "#Blob")) { blobs_ = stream; blobsSize_ = streamSize; }
        else if (same(streamName, "#US")) { user_ = stream; userSize_ = streamSize; }
        else if (same(streamName, "#GUID")) { guids_ = stream; guidSize_ = streamSize; }
        entry += 8 + alignUp(strlen(streamName) + 1, 4);
    }
    if (!tableStream || !readTables(tableStream, tableSize, why)) return tableStream ? false : refuse(why, "no tables");
    hash = hashBytes(guid() ? guid() : from, guid() ? 16 : length, length);
    types.resize(rows[TYPE_DEF] + 1);
    refs.resize(rows[TYPE_REF] + 1);
    methods.resize(rows[METHOD_DEF] + 1);
    fields.resize(rows[FIELD] + 1);
    nestedIn.resize(rows[TYPE_DEF] + 1);
    for (u32 row = 1; row <= rows[NESTED_CLASS]; row++) nestedIn[get(NESTED_CLASS, row, 0)] = get(NESTED_CLASS, row, 1);
    for (u32 row = 1; row <= rows[TYPE_DEF]; row++) byName[text(TYPE_DEF, row, column::TYPE_NAME)].push_back(row);
    name = rows[ASSEMBLY] ? text(ASSEMBLY, 1, column::ASSEMBLY_NAME) : text(MODULE, 1, 1);
    return true;
}

bool Image::readTables(const u8* stream, u32 length, std::string* why) {
    if (length < 24) return refuse(why, "cut short");
    const u8 wide = stream[6];
    const u64 present = load<u64>(stream + 8);
    const u8* at = stream + 24;
    for (int n = 0; n < 64; n++) if (present >> n & 1) { rows[n] = load<u32>(at); at += 4; }
    if (wide & 0x40) at += 4;
    for (const Shape& shape : shapes) {
        u32 width = 0;
        int number = 0;
        for (const u8 kind : shape.columns) {
            u32 bytes = 2;
            if (kind == N4) bytes = 4;
            else if (kind == NS) bytes = wide & 1 ? 4 : 2;
            else if (kind == NG) bytes = wide & 2 ? 4 : 2;
            else if (kind == NB) bytes = wide & 4 ? 4 : 2;
            else if (kind >= CODED) {
                const Choice& choice = choices[kind - CODED];
                u32 most = 0;
                for (const u8 table : choice.tables) if (table != NONE) most = std::max(most, rows[table]);
                bytes = most >= 1u << (16 - choice.bits) ? 4 : 2;
            } else if (kind < 0x80) bytes = rows[kind] > 0xFFFF ? 4 : 2;
            columnAt[shape.table][number] = u8(width);
            columnSize[shape.table][number++] = u8(bytes);
            width += bytes;
        }
        columnCount[shape.table] = u8(number);
        rowSize[shape.table] = width;
    }
    for (int n = 0; n < 64; n++) {
        if (!rows[n]) continue;
        if (!rowSize[n]) return refuse(why, "a table nobody knows");
        tables[n] = at;
        at += size_t(rows[n]) * rowSize[n];
        if (at > stream + length + 3) return refuse(why, "cut short");
    }
    return rows[FIELD_PTR] || rows[METHOD_PTR] || rows[PARAM_PTR] ? refuse(why, "tables out of order") : true;
}

Blob Image::counted(const u8* heap, u32 size, u32 at) {
    if (at >= size) return {heap, 0};
    Reader reader{heap + at, heap + size};
    const u32 count = reader.number();
    return {reader.at, u32(std::min<size_t>(count, size_t(reader.end - reader.at)))};
}

Blob Image::blob(u32 at) const { return counted(blobs_, blobsSize_, at); }
Blob Image::userString(u32 at) const { return counted(user_, userSize_, at); }

void Image::range(Table table, u32 row, int column, Table of, u32& first, u32& last) const {
    first = get(table, row, column);
    last = row < rows[table] ? get(table, row + 1, column) : rows[of] + 1;
    if (last > rows[of] + 1) last = rows[of] + 1;
    if (first == 0 || first > last) first = last;
}

u32 Image::find(Table table, int column, u32 value) const {
    u32 low = 1, high = rows[table] + 1;
    while (low < high) {
        const u32 middle = (low + high) / 2;
        if (get(table, middle, column) < value) low = middle + 1; else high = middle;
    }
    return low <= rows[table] && get(table, low, column) == value ? low : 0;
}

const u8* Image::at(u32 rva, u32 need) const {
    for (const Section& section : sections_) {
        if (rva < section.start || rva - section.start >= std::max(section.size, section.stored)) continue;
        const u64 place = u64(section.at) + (rva - section.start);
        return place + need <= size ? data + place : nullptr;
    }
    return nullptr;
}

bool Image::body(u32 rva, Body& out) const {
    const u8* at = this->at(rva);
    if (!at) return false;
    const u8* const end = data + size;
    if ((*at & 3) == 2) {
        out.size = *at >> 2;
        out.code = at + 1;
        return out.code + out.size <= end;
    }
    if ((*at & 3) != 3 || at + 12 > end) return false;
    const u16 flags = load<u16>(at);
    out.maxStack = load<u16>(at + 2);
    out.size = load<u32>(at + 4);
    out.locals = load<u32>(at + 8);
    out.initLocals = flags & 0x10;
    out.code = at + size_t(flags >> 12) * 4;
    if (out.size > size_t(end - out.code)) return false;
    if (!(flags & 8)) return true;
    const u8* section = data + alignUp(uintptr_t(out.code + out.size - data), 4);
    for (u8 kind = 0x80; kind & 0x80;) {
        if (section + 4 > end) return false;
        kind = *section;
        const bool fat = kind & 0x40;
        const u32 length = fat ? load<u32>(section) >> 8 : section[1];
        if (length > size_t(end - section) || length < 4) return false;
        if ((kind & 0x3F) == 1) {
            const u32 one = fat ? 24 : 12;
            for (u32 n = 0; n < (length - 4) / one; n++) {
                const u8* const c = section + 4 + n * one;
                Clause clause;
                if (fat) {
                    clause = {load<u32>(c), load<u32>(c + 4), 0, load<u32>(c + 12), 0, load<u32>(c + 20)};
                    clause.tryEnd = clause.tryStart + load<u32>(c + 8);
                    clause.handlerEnd = clause.handlerStart + load<u32>(c + 16);
                } else {
                    clause = {load<u16>(c), load<u16>(c + 2), 0, load<u16>(c + 5), 0, load<u32>(c + 8)};
                    clause.tryEnd = clause.tryStart + c[4];
                    clause.handlerEnd = clause.handlerStart + c[7];
                }
                if (clause.tryEnd > out.size || clause.handlerEnd > out.size) return false;
                out.clauses.push_back(clause);
            }
        }
        section += alignUp(length, 4);
    }
    return true;
}

Blob Image::resource(u32 offset) const {
    const u8* const start = resources_ ? at(resources_, resourcesSize_) : nullptr;
    if (!start || u64(offset) + 4 > resourcesSize_) return {nullptr, 0};
    const u32 length = load<u32>(start + offset);
    if (u64(offset) + 4 + length > resourcesSize_) return {nullptr, 0};
    return {start + offset + 4, length};
}

std::string AssemblyName::full() const {
    std::string out = name + format(", Version=%u.%u.%u.%u, Culture=%s, PublicKeyToken=", version[0], version[1], version[2], version[3],
        culture.empty() ? "neutral" : culture.c_str());
    if (!hasToken) return out + "null";
    for (const u8 byte : token) out += format("%02x", byte);
    return out;
}

bool parseAssemblyName(std::string_view text, AssemblyName& out) {
    const auto trimmed = [](std::string_view part) {
        while (!part.empty() && part.front() == ' ') part.remove_prefix(1);
        while (!part.empty() && part.back() == ' ') part.remove_suffix(1);
        return part;
    };
    for (bool first = true; !text.empty(); first = false) {
        const size_t comma = text.find(',');
        std::string_view part = trimmed(text.substr(0, comma));
        text = comma == std::string_view::npos ? std::string_view() : text.substr(comma + 1);
        if (first) {
            if (part.size() >= 2 && part.front() == '"' && part.back() == '"') part = part.substr(1, part.size() - 2);
            if (part.empty()) return false;
            out.name = part;
            continue;
        }
        const size_t equals = part.find('=');
        if (equals == std::string_view::npos) return false;
        std::string key;
        for (const char c : trimmed(part.substr(0, equals))) key += char(c | 0x20);
        const std::string value(trimmed(part.substr(equals + 1)));
        if (key == "version") {
            const char* at = value.c_str();
            for (int n = 0; n < 4 && *at; n++) {
                char* next;
                out.version[n] = u16(strtoul(at, &next, 10));
                at = *next == '.' ? next + 1 : next;
            }
        } else if (key == "culture") {
            if (value != "neutral" && value != "\"\"") out.culture = value;
        } else if (key == "publickeytoken" && value != "null" && value.size() == 16) {
            for (int n = 0; n < 8; n++) out.token[n] = u8(strtoul(value.substr(size_t(n) * 2, 2).c_str(), nullptr, 16));
            out.hasToken = true;
        } else if (key == "retargetable" && (value[0] | 0x20) == 'y') {
            out.flags |= 0x100;
        }
    }
    return !out.name.empty();
}

} // namespace clr
