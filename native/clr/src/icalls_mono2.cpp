// What only the class library of old players (.NET 2.0 and 3.5) asks: it leaves to the engine much of
// what later ones write in C#.
#include <cmath>
#include <cstdlib>

#include "helpers.h"
#include "icalls.h"
#include "marshal.h"
#include "reflection.h"

namespace clr {

namespace {

#include "chars.inc"

// ---- What is known of each character

struct CharTables {
    u8 kind[0x10000], number[0x10000];
    u16 lowerLow[9424], lowerHigh[0x10000 - 65313], upperLow[9450], upperHigh[0x10000 - 65313];
    CharTables() {
        const auto each = [](const auto& runs, auto use) {
            for (size_t n = 0; n < std::size(runs); n += 2) {
                const u32 end = n + 2 < std::size(runs) ? runs[n + 2] : 0x10000;
                for (u32 c = runs[n]; c < end; c++) use(c, runs[n + 1]);
            }
        };
        each(KIND_RUNS, [&](u32 c, u16 value) { kind[c] = u8(value); });
        each(NUMBER_RUNS, [&](u32 c, u16 value) { number[c] = u8(value); });
        each(LOWER_RUNS, [&](u32 c, u16 by) {
            if (c < std::size(lowerLow)) lowerLow[c] = u16(c + by);
            else if (c >= 65313) lowerHigh[c - 65313] = u16(c + by);
        });
        each(UPPER_RUNS, [&](u32 c, u16 by) {
            if (c < std::size(upperLow)) upperLow[c] = u16(c + by);
            else if (c >= 65313) upperHigh[c - 65313] = u16(c + by);
        });
    }
};
void charTables(const u8** kind, const u8** number, const double** values, const u16** lowerLow, const u16** lowerHigh, const u16** upperLow, const u16** upperHigh) {
    static const CharTables* const all = new CharTables;
    *kind = all->kind;
    *number = all->number;
    *values = NUMBER_VALUES;
    *lowerLow = all->lowerLow;
    *lowerHigh = all->lowerHigh;
    *upperLow = all->upperLow;
    *upperHigh = all->upperHigh;
}

// ---- Texts

String* fromChars(const char16* chars, i32 start, i32 length) { return newString(chars + start, size_t(length)); }
size_t wideEnd(const char16* text) { size_t n = 0; while (text[n]) n++; return n; }

// Bytes are read by an Encoding when one is given, and as UTF-8 otherwise.
String* fromBytes(const char* bytes, i32 start, i32 length, Object* encoding) {
    if (start < 0 || length < 0) raise("ArgumentOutOfRangeException");
    if (!bytes) {
        if (length) raise("ArgumentOutOfRangeException", "Pointer is null.");
        return newString(0);
    }
    if (!encoding) return newString(std::string_view(bytes + start, size_t(length)));
    Array* const all = newArray(known.u1, size_t(length));
    memcpy(all->data, bytes + start, size_t(length));
    Method* const say = findMethod(encoding->cls(), "GetString", 1);
    if (!say) raiseMissing();
    void* arguments[] = {all};
    Object* thrown = nullptr;
    Object* const made = invoke(virtualTarget(encoding->cls(), say), encoding, arguments, &thrown);
    if (thrown) raise(thrown);
    return static_cast<String*>(made);
}

Array* splitText(String* text, Array* separators, i32 most, i32 options) {
    const bool drop = options & 1;
    const char16* const chars = text->chars;
    const auto separates = [&](char16 c) {
        if (!separators || !separators->length) return c == ' ' || (c >= 9 && c <= 13) || c == 0x85 || c == 0xA0 || c == 0x1680 || (c >= 0x2000 && c <= 0x200B) || c == 0x2028 || c == 0x2029 || c == 0x3000;
        for (u64 n = 0; n < separators->length; n++) if (separators->items<char16>()[n] == c) return true;
        return false;
    };
    std::vector<std::pair<i32, i32>> pieces;
    i32 from = 0;
    for (i32 at = 0; at <= text->length && most > 0; at++) {
        if (at < text->length && (!separates(chars[at]) || i32(pieces.size()) == most - 1)) continue;
        if (at > from || !drop) pieces.push_back({from, at - from});
        from = at + 1;
    }
    Array* const all = newArray(known.string, pieces.size());
    for (size_t n = 0; n < pieces.size(); n++) store(&all->items<Object*>()[n], static_cast<Object*>(newString(chars + pieces[n].first, size_t(pieces[n].second))));
    return all;
}

Array* base64(const char16* text, size_t length, bool onlySpaceAllowed) {
    std::vector<u8> out;
    u32 bits = 0;
    int count = 0, padding = 0;
    size_t seen = 0;
    for (size_t n = 0; n < length; n++) {
        const char16 c = text[n];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') continue;
        seen++;
        int value = c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26 : c >= '0' && c <= '9' ? c - '0' + 52 : c == '+' ? 62 : c == '/' ? 63 : -1;
        if (c == '=') { padding++; value = 0; }
        else if (value < 0 || padding) raise("FormatException", "Invalid character found.");
        bits = bits << 6 | u32(value);
        if (++count < 4) continue;
        for (int m = 0; m < 3 - padding && m < 3; m++) out.push_back(u8(bits >> (16 - m * 8)));
        bits = 0;
        count = 0;
    }
    if (count || padding > 2 || (!seen && length && !onlySpaceAllowed)) raise("FormatException", "Invalid length.");
    Array* const all = newArray(known.u1, out.size());
    if (!out.empty()) memcpy(all->data, out.data(), out.size());
    return all;
}

// ---- Enums

void enumInfo(Object* type, Object** out) {
    Array* values = nullptr;
    Array* names = nullptr;
    Class* const cls = typeFrom(type)->cls;
    if (!needFields(cls)) raiseMissing();
    std::vector<const Field*> all;
    for (const Field& field : cls->fields) if (field.isStatic() && field.isLiteral()) all.push_back(&field);
    values = newArray(cls, all.size());
    names = newArray(known.string, all.size());
    const u32 size = cls->valueSize();
    for (size_t n = 0; n < all.size(); n++) {
        Object* const value = constantOf(cls->image, all[n]->token, &cls->type);
        if (value) memcpy(values->data + n * size, value->value(), size);
        store(&names->items<Object*>()[n], static_cast<Object*>(newString(all[n]->name)));
    }
    // Where the library wants them: the type of the numbers, the values and their names.
    store(&out[0], typeObject(&cls->element->type));
    store(&out[1], static_cast<Object*>(values));
    store(&out[2], static_cast<Object*>(names));
    out[3] = nullptr;
}

// ---- Assemblies

void setObject(Object* object, const char* field, Object* value) { store(&object->at<Object*>(fieldOf(object->cls(), field)->offset), value); }
template <class T> void setValue(Object* object, const char* field, T value) { object->at<T>(fieldOf(object->cls(), field)->offset) = value; }

void fillAssemblyName(Object* into, const AssemblyName& name, const u8* key) {
    setObject(into, "name", newString(name.name));
    setValue<i32>(into, "major", name.version[0]);
    setValue<i32>(into, "minor", name.version[1]);
    setValue<i32>(into, "build", name.version[2]);
    setValue<i32>(into, "revision", name.version[3]);
    setValue<i32>(into, "flags", i32(name.flags));
    setValue<i32>(into, "hashalg", 0x8004);
    setValue<i32>(into, "versioncompat", 1);
    Class* const version = findKnown("System", "Version");
    Object* const made = newObject(version);
    const char* const parts[] = {"_Major", "_Minor", "_Build", "_Revision"};
    for (int n = 0; n < 4; n++) setValue<i32>(made, parts[n], name.version[n]);
    setObject(into, "version", made);
    if (name.hasToken) {
        Array* const token = newArray(known.u1, 8);
        memcpy(token->data, name.token, 8);
        setObject(into, "keyToken", token);
    }
    if (key) {
        Reader reader{key, key + 5};
        const u32 size = reader.number();
        Array* const all = newArray(known.u1, size);
        memcpy(all->data, reader.at, size);
        setObject(into, "publicKey", all);
    }
}

Array* referencedBy(Object* assembly) {
    Image* const image = assemblyFrom(assembly)->image;
    Class* const cls = KNOWN("System.Reflection", "AssemblyName");
    Array* const all = newArray(cls, image->rows[ASSEMBLY_REF]);
    for (u32 row = 1; row <= image->rows[ASSEMBLY_REF]; row++) {
        AssemblyName name;
        name.name = image->text(ASSEMBLY_REF, row, column::REF_NAME);
        for (int n = 0; n < 4; n++) name.version[n] = u16(image->get(ASSEMBLY_REF, row, n));
        Object* const made = newObject(cls);
        store(&all->items<Object*>()[row - 1], made);
        fillAssemblyName(made, name, nullptr);
    }
    return all;
}

template <class T> T readAt(const void* at, i32 offset) { T value; memcpy(&value, static_cast<const u8*>(at) + offset, sizeof(T)); return value; }
template <class T> void writeAt(void* at, i32 offset, T value) { memcpy(static_cast<u8*>(at) + offset, &value, sizeof(T)); }
#define MEMORY(name, type, called) \
    INTERNAL("System.Runtime.InteropServices.Marshal::Read" name "(intptr,int)", (const void* at, i32 offset) -> type { return readAt<type>(at, offset); }), \
    INTERNAL("System.Runtime.InteropServices.Marshal::Write" name "(intptr,int," called ")", (void* at, i32 offset, type value) -> void { writeAt(at, offset, value); })

const Internal all[] = {
    INTERNAL("System.Object::obj_address", (Object* object) -> iptr { return iptr(object); }),
    INTERNAL("System.Char::GetDataTablePointers", (const u8** kind, const u8** number, const double** values, const u16** lowerLow, const u16** lowerHigh, const u16** upperLow, const u16** upperHigh) -> void {
        charTables(kind, number, values, lowerLow, lowerHigh, upperLow, upperHigh);
    }),

    INTERNAL("System.String::InternalAllocateStr", (i32 length) -> Object* { return newString(length); }),
    INTERNAL("System.String::InternalSplit", (String* text, Array* separators, i32 most, i32 options) -> Array* { return splitText(text, separators, most, options); }),
    INTERNAL("System.String::.ctor(char*)", (const char16* chars) -> String* { return chars ? newString(chars, wideEnd(chars)) : newString(0); }),
    INTERNAL("System.String::.ctor(char*,int,int)", (const char16* chars, i32 start, i32 length) -> String* {
        if (start < 0 || length < 0 || (!chars && length)) raise("ArgumentOutOfRangeException");
        return length ? fromChars(chars, start, length) : newString(0);
    }),
    INTERNAL("System.String::.ctor(sbyte*)", (const char* bytes) -> String* { return fromBytes(bytes, 0, bytes ? i32(strlen(bytes)) : 0, nullptr); }),
    INTERNAL("System.String::.ctor(sbyte*,int,int)", (const char* bytes, i32 start, i32 length) -> String* { return fromBytes(bytes, start, length, nullptr); }),
    INTERNAL("System.String::.ctor(sbyte*,int,int,System.Text.Encoding)", (const char* bytes, i32 start, i32 length, Object* encoding) -> String* { return fromBytes(bytes, start, length, encoding); }),
    INTERNAL("System.String::.ctor(char[],int,int)", (Array* chars, i32 start, i32 length) -> String* {
        if (!chars) raiseNull("value");
        if (start < 0 || length < 0 || u64(start) + u64(length) > chars->length) raise("ArgumentOutOfRangeException");
        return fromChars(chars->items<char16>(), start, length);
    }),
    INTERNAL("System.String::.ctor(char[])", (Array* chars) -> String* { return chars ? newString(chars->items<char16>(), size_t(chars->length)) : newString(0); }),
    INTERNAL("System.String::.ctor(char,int)", (char16 c, i32 count) -> String* {
        if (count < 0) raise("ArgumentOutOfRangeException");
        String* const made = newString(count);
        for (i32 n = 0; n < count; n++) made->chars[n] = c;
        return made;
    }),

    INTERNAL("System.Array::Clone", (Object* array) -> Object* { return clone(array); }),
    INTERNAL("System.Delegate::SetMulticastInvoke", (Object* delegate) -> void { makeMulticast(delegate); }),
    INTERNAL("System.Enum::ToObject", (Object* type, Object* value) -> Object* {
        if (!value) raiseNull("value");
        i64 number = 0;
        const u32 size = value->cls()->valueSize();
        memcpy(&number, value->value(), size);
        return box(typeFrom(type)->cls, &number);
    }),
    INTERNAL("System.MonoEnumInfo::get_enum_info", (Object* type, Object** out) -> void { enumInfo(type, out); }),
    INTERNAL("System.Buffer::SetByteInternal", (Array* array, i32 index, i32 value) -> void {
        if (!array || index < 0 || u64(index) >= u64(array->length) * array->cls()->elementSize) raise("ArgumentOutOfRangeException");
        array->data[index] = u8(value);
    }),
    INTERNAL("System.Convert::InternalFromBase64String", (String* text, bool spaces) -> Array* { return base64(text->chars, size_t(text->length), spaces); }),
    INTERNAL("System.Convert::InternalFromBase64CharArray", (Array* chars, i32 start, i32 length) -> Array* { return base64(chars->items<char16>() + start, size_t(length), false); }),
    // Ticks of 100 nanoseconds since the year 1, from those since 1601.
    INTERNAL("System.DateTime::GetNow", () -> i64 { return i64(sys::clock()) + 504911232000000000; }),
    INTERNAL("System.DateTime::GetTimeMonotonic", () -> i64 { return i64(sys::ticks()); }),
    INTERNAL("System.Environment::get_NewLine", () -> Object* { return newString(sys::WINDOWS ? "\r\n" : "\n"); }),
    INTERNAL("System.Environment::internalGetEnvironmentVariable", (String* name) -> Object* {
        std::string value;
        if (!name || !sys::variable(toUtf8(name->chars, size_t(name->length)).c_str(), value)) return nullptr;
        return newString(value);
    }),
    INTERNAL("System.Environment::InternalSetEnvironmentVariable(string,string)", (String* name, String* value) -> void {
        if (!name) return;
        const std::string at = toUtf8(name->chars, size_t(name->length));
        if (value && value->length) sys::setVariable(at.c_str(), toUtf8(value->chars, size_t(value->length)).c_str());
        else sys::setVariable(at.c_str(), nullptr);
    }),
    INTERNAL("System.Environment::get_EmbeddingHostName", () -> Object* { return newString(""); }),
    INTERNAL("System.Environment::get_SocketSecurityEnabled", () -> bool { return false; }),
    INTERNAL("System.Double::ParseImpl", (const char* text, double* out) -> bool {
        char* end = nullptr;
        *out = strtod(text, &end);
        return end && end != text && !*end;
    }),
    INTERNAL("System.Math::Round2", (double value, i32 digits, bool away) -> double {
        if (digits < 0 || digits > 15) raise("ArgumentOutOfRangeException");
        if (!std::isfinite(value) || std::fabs(value) >= 1e16) return value;
        const double by = std::pow(10.0, digits);
        return (away ? std::round(value * by) : std::nearbyint(value * by)) / by;
    }),
    INTERNAL("System.Text.Encoding::InternalCodePage", (i32* page) -> Object* { *page = 106; return newString("utf_8"); }),
    INTERNAL("System.Security.SecurityManager::get_CheckExecutionRights", () -> bool { return false; }),
    INTERNAL("System.Security.SecurityManager::set_CheckExecutionRights", (bool) -> void {}),

    INTERNAL("System.Reflection.Assembly::FillName", (Object* assembly, Object* name) -> void {
        Assembly* const of = assemblyFrom(assembly);
        fillAssemblyName(name, of->name, keyOf(of->image));
    }),
    INTERNAL("System.ComponentModel.Win32Exception::W32ErrorMessage", (i32 code) -> Object* { return newString("Win32 error " + std::to_string(code)); }),
    // What the engine does for these by itself.
    INTERNAL("System.GC::KeepAlive", (Object*) -> void {}),
    INTERNAL("System.MonoType::type_from_obj", (Object*, Object*) -> void {}),
    INTERNAL("System.Reflection.Emit.GenericTypeParameterBuilder::initialize", (Object*) -> void {}),
    INTERNAL("System.Reflection.Emit.DynamicMethod::destroy_dynamic_method", (Object*, Object*) -> void {}),
    INTERNAL("System.Reflection.AssemblyName::ParseName", (Object* into, String* text) -> bool {
        AssemblyName name;
        if (!text || !parseAssemblyName(toUtf8(text->chars, size_t(text->length)), name)) return false;
        fillAssemblyName(into, name, nullptr);
        return true;
    }),
    INTERNAL("System.Reflection.Assembly::GetReferencedAssemblies", (Object* assembly) -> Array* { return referencedBy(assembly); }),

    MEMORY("Byte", u8, "byte"), MEMORY("Int16", i16, "int16"), MEMORY("Int32", i32, "int"), MEMORY("Int64", i64, "long"), MEMORY("IntPtr", iptr, "intptr"),
    INTERNAL("System.Runtime.InteropServices.Marshal::WriteInt16(intptr,int,char)", (void* at, i32 offset, char16 value) -> void { writeAt(at, offset, value); }),
};

} // namespace

void addMono2Internals() {
    addInternals(all, std::size(all));
    static const char* const SAME[][2] = {
        {"System.Enum::get_underlying_type", "System.Enum::InternalGetUnderlyingType"}, {"System.Enum::compare_value_to", "System.Enum::InternalCompareTo"},
        {"System.Buffer::ByteLengthInternal", "System.Buffer::_ByteLength"}, {"System.Buffer::GetByteInternal", "System.Buffer::_GetByte"},
        {"System.Buffer::BlockCopyInternal", "System.Buffer::InternalBlockCopy"}, {"System.GC::get_MaxGeneration", "System.GC::GetMaxGeneration"},
        {"System.GC::SuppressFinalize", "System.GC::_SuppressFinalize"}, {"System.GC::ReRegisterForFinalize", "System.GC::_ReRegisterForFinalize"},
        {"System.GC::CollectionCount", "System.GC::GetCollectionCount"},
    };
    for (const auto& [name, is] : SAME) addAlias(name, is);
}

} // namespace clr
