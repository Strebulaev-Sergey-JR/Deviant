#include "core.h"

#include <cstdio>
#include <cstdlib>
#include <unordered_map>

#include "files.h"
#include "marshal.h"
#include "program.h"
#include "reflection.h"
#include "threads.h"

namespace clr::core {

std::vector<std::pair<std::string, std::string>> properties;

// ---- MethodTable

namespace {

std::unordered_map<const Type*, u8*> tables;

// In front of the table lies the type it stands for.
constexpr u32 BEFORE = 16, TABLE = 64;

template <class T> void write(u8* table, u32 at, T value) { memcpy(table + at, &value, sizeof(T)); }

} // namespace

u8* methodTable(Type* type) {
    if (!type) return nullptr;
    const Guard guard(typeLock);
    const auto found = tables.find(type);
    if (found != tables.end()) return found->second;
    u8* const start = static_cast<u8*>(takeNear(BEFORE + TABLE, 16));
    memset(start, 0, BEFORE + TABLE);
    *reinterpret_cast<Type**>(start) = type;
    u8* const table = start + BEFORE;
    tables[type] = table;                    // before what it names, which may name it
    if (type->byref) return table;
    Class* const cls = type->cls;
    const bool open = cls->open;
    if (!open) needLayout(cls);
    u32 flags = 0, size = 0;
    if (cls->isArray()) {
        flags = 0x80000000u | (cls->elementSize & 0xFFFF);
        size = 24 + (cls->type.el == El::Array ? cls->rank * 8 : 0);
        Class* const element = cls->element;
        if (isReference(&element->type) || element->hasPointers) flags |= 0x01000000;
        write<u8*>(table, 48, methodTable(&element->type));
    } else if (cls == known.string) {
        flags = 0x80000000u | 2;
        size = 2 * sizeof(void*) + 6;
    } else {
        if (cls->hasPointers) flags |= 0x01000000;
        if (cls->valueType) flags |= cls->nullable || (cls->definition && cls->definition->nullable) ? 0x50000u : 0x40000u;
        if (cls->definition) flags |= 0x10;
        else if (cls->arguments.count) flags |= 0x30;
        if (!open && cls->size >= HEADER) size = u32(alignUp(cls->size - HEADER + 2 * sizeof(void*), sizeof(void*)));
    }
    write<u32>(table, 0, flags);
    write<u32>(table, 4, size);
    if (cls->parent) write<u8*>(table, 16, methodTable(&cls->parent->type));
    if (!open && needTable(cls) && cls->interfaces.count) {
        write<u16>(table, 14, u16(cls->interfaces.count));
        u8** const all = static_cast<u8**>(takeNear(cls->interfaces.count * sizeof(u8*), sizeof(u8*)));
        for (u32 n = 0; n < cls->interfaces.count; n++) all[n] = methodTable(&cls->interfaces[n]->type);
        write<u8**>(table, 56, all);
    }
    return table;
}

Type* typeOfTable(const void* table) { return table ? *reinterpret_cast<Type* const*>(static_cast<const u8*>(table) - BEFORE) : nullptr; }

// ---- Fields of the engine

void addFields(Class* cls, std::vector<Field>& fields) {
    if (cls->outer || cls->definition) return;
    const auto add = [&](const char* name, Class* type) {
        Field field;
        field.parent = cls;
        field.name = name;
        field.type = &type->type;
        field.flags = 1;                     // private
        fields.push_back(field);
    };
    if (same(cls->space, "System") && same(cls->name, "Delegate")) {
        add("_clrMethod", known.i);
    } else if (same(cls->space, "System.Threading") && same(cls->name, "Thread")) {
        add("state", known.u4);
        add("managed_id", known.i4);
        add("priority", known.i4);
        add("apartment_state", known.u1);
        add("thread_id", known.i8);
        add("runtime_thread_info", known.i);
        add("longlived", known.i);
        add("stack_size", known.i4);
        add("name_chars", known.i);
    }
}

const char* delegateField(const char* name) {
    static const char* const NAMES[][2] = {
        {"method_ptr", "_methodPtrAux"}, {"invoke_impl", "_methodPtr"}, {"m_target", "_target"}, {"extra_arg", "_methodPtrAux"},
        {"delegates", "_invocationList"},
        // What only Mono's library looks at goes into the one word of the method.
        {"method", "_clrMethod"}, {"method_code", "_clrMethod"}, {"method_info", "_clrMethod"}, {"data", "_clrMethod"}, {"method_is_virtual", "_clrMethod"},
    };
    for (const auto& one : NAMES) if (same(name, one[0])) return one[1];
    return name;
}

// ---- Where the class library is

namespace {

std::string readAll(const std::string& path) {
    std::string all;
    FILE* const file = fopen(path.c_str(), "rb");
    if (!file) return all;
    char buffer[4096];
    for (size_t got; (got = fread(buffer, 1, sizeof(buffer), file)) > 0;) all.append(buffer, got);
    fclose(file);
    return all;
}

// The text in quotes behind a place, after a colon.
std::string textAfter(const std::string& json, size_t at) {
    const size_t colon = json.find(':', at);
    if (colon == std::string::npos) return {};
    const size_t from = json.find('"', colon);
    if (from == std::string::npos) return {};
    const size_t to = json.find('"', from + 1);
    return to == std::string::npos ? std::string() : json.substr(from + 1, to - from - 1);
}

// What stands under configProperties, each as the text the library is given.
void readProperties(const std::string& json) {
    const size_t at = json.find("\"configProperties\"");
    if (at == std::string::npos) return;
    const size_t open = json.find('{', at), close = json.find('}', at);
    if (open == std::string::npos || close == std::string::npos) return;
    for (size_t from = json.find('"', open); from != std::string::npos && from < close;) {
        const size_t end = json.find('"', from + 1);
        const size_t colon = end == std::string::npos ? end : json.find(':', end);
        if (colon == std::string::npos || colon > close) return;
        size_t value = json.find_first_not_of(" \t\r\n", colon + 1);
        if (value == std::string::npos) return;
        size_t last;
        std::string text;
        if (json[value] == '"') {
            last = json.find('"', value + 1);
            if (last == std::string::npos) return;
            text = json.substr(value + 1, last - value - 1);
            last++;
        } else {
            last = json.find_first_of(",}\r\n ", value);
            if (last == std::string::npos) return;
            text = json.substr(value, last - value);
        }
        properties.push_back({json.substr(from + 1, end - from - 1), text});
        from = json.find('"', last);
    }
}

std::vector<int> versionOf(const std::string& text) {
    std::vector<int> all;
    for (const char* at = text.c_str(); *at >= '0' && *at <= '9';) {
        char* end;
        all.push_back(int(strtol(at, &end, 10)));
        at = *end == '.' ? end + 1 : end;
        if (*end != '.') break;
    }
    return all;
}

} // namespace

std::string libraryFor(const std::string& program, const std::string& root) {
    const size_t slash = program.find_last_of("/\\");
    const std::string folder = slash == std::string::npos ? std::string(".") : program.substr(0, slash);
    std::string base = program;
    if (const size_t dot = base.find_last_of('.'); dot != std::string::npos) base.resize(dot);
    const std::string settings = readAll(base + ".runtimeconfig.json");
    properties.clear();
    readProperties(settings);
    // A program that brings the library along has it beside itself.
    if (sys::exists((folder + "/System.Private.CoreLib.dll").c_str())) return folder;
    if (root.empty()) return {};
    const size_t framework = settings.find("\"Microsoft.NETCore.App\"");
    const size_t version = framework == std::string::npos ? framework : settings.find("\"version\"", framework);
    const std::vector<int> wanted = versionOf(version == std::string::npos ? std::string() : textAfter(settings, version));
    const std::string all = root + "/shared/Microsoft.NETCore.App";
    std::u16string name;
    i32 attributes = 0, error = 0;
    const std::u16string pattern = toUtf16(all + "/*");
    const sys::Handle search = sys::files::findFirst(pattern.c_str(), name, &attributes, &error);
    if (search == -1 || search == 0) return {};
    std::vector<int> best;
    std::string chosen;
    do {
        const std::string one = toUtf8(name.data(), name.size());
        const std::vector<int> found = versionOf(one);
        // The same major version when there is one, else a later one; of those the latest.
        if (found.empty() || (!wanted.empty() && found[0] < wanted[0])) continue;
        const bool alike = !wanted.empty() && found[0] == wanted[0];
        const bool had = !wanted.empty() && !best.empty() && best[0] == wanted[0];
        if (best.empty() || (alike && !had) || (alike == had && found > best)) { best = found; chosen = all + "/" + one; }
    } while (sys::files::findNext(search, name, &attributes, &error));
    sys::files::findClose(search);
    return chosen;
}

// ---- Beginning and end

namespace {

Method* staticMethod(const char* space, const char* type, const char* name, int parameters) {
    Class* const cls = findKnown(space, type);
    return cls ? findMethod(cls, name, parameters, false) : nullptr;
}

void run(Method* method, void** arguments) {
    if (!method) return;
    Object* thrown = nullptr;
    invoke(method, nullptr, arguments, &thrown);
    if (thrown) core::unhandled(thrown);
}

} // namespace

void started() {
    std::vector<std::pair<std::string, std::string>> all = properties;
    const auto unless = [&](const char* name, const std::string& value) {
        for (const auto& [each, text] : all) if (each == name) return;
        all.push_back({name, value});
    };
    unless("APP_CONTEXT_BASE_DIRECTORY", programFolder());
    // No ICU, no resources looked up by reflection, and no events for tools that are not there.
    unless("System.Globalization.Invariant", "true");
    unless("System.Resources.UseSystemResourceKeys", "true");
    unless("System.Diagnostics.Tracing.EventSource.IsSupported", "false");
    std::vector<std::u16string> texts;
    for (const auto& [name, value] : all) {
        texts.push_back(toUtf16(name));
        texts.push_back(toUtf16(value));
    }
    std::vector<const char16*> names, values;
    for (size_t n = 0; n < all.size(); n++) {
        names.push_back(texts[n * 2].c_str());
        values.push_back(texts[n * 2 + 1].c_str());
    }
    i32 count = i32(all.size());
    void* arguments[] = {names.data(), values.data(), &count};
    run(staticMethod("System", "AppContext", "Setup", 3), arguments);
}

void ending() { run(staticMethod("System", "AppContext", "OnProcessExit", 0), nullptr); }

namespace {

// What the engine can tell of an exception by itself, for one that cannot be asked: its class, what
// it was given to say, where it came from, and what is inside of it.
std::string told(Object* exception, int depth) {
    std::string all = nameOf(exception->cls());
    if (!isInstance(exception, known.exception)) return all;
    const auto textOf = [&](const char* name) {
        const Field* const field = findField(exception->cls(), name);
        const Object* const value = field ? exception->at<Object*>(field->offset) : nullptr;
        return value && value->cls() == known.string ? clr::text(static_cast<const String*>(value)) : std::string();
    };
    if (const std::string message = textOf("_message"); !message.empty()) all += ": " + message;
    if (const std::string type = textOf("_typeName"); !type.empty()) all += " [type " + type + "]";
    if (const std::string argument = textOf("_paramName"); !argument.empty()) all += " [parameter " + argument + "]";
    const auto* const trace = static_cast<const Array*>(get<Object*>(exception, CLR_FIELD(known.exception, "_stackTrace")));
    for (u64 n = 0; trace && n + 1 < trace->length && n < 60; n += 2) {
        const u64* const words = reinterpret_cast<const u64*>(trace->data);
        all += "\n   at " + nameOf(reinterpret_cast<const Method*>(uintptr_t(words[n])), true) + " IL " + std::to_string(i64(words[n + 1]));
    }
    if (Object* const inner = get<Object*>(exception, CLR_FIELD(known.exception, "_innerException")); inner && depth < 6)
        all += "\n ---> " + told(inner, depth + 1);
    return all;
}

} // namespace

void unhandled(Object* exception) {
    fflush(stdout);
    // First what needs nothing of the program: asking it may fail as well.
    fprintf(stderr, "Unhandled exception. %s\n", told(exception, 0).c_str());
    fflush(stderr);
    Object* again = nullptr;
    if (Method* const say = findMethod(known.object, "ToString", 0)) {
        Object* const said = invoke(virtualTarget(exception->cls(), say), exception, nullptr, &again);
        if (again) fprintf(stderr, "Its ToString failed: %s\n", told(again, 0).c_str());
        else if (said) fprintf(stderr, "It says: %s\n", clr::text(static_cast<String*>(said)).c_str());
    }
}

} // namespace clr::core
