#include "store.h"

#include <algorithm>

#include "files.h"
#include "marshal.h"

namespace clr {

namespace {

constexpr char MARK[8] = {'c', 'l', 'r', 'c', 'o', 'd', 'e', '2'};

struct Header {
    char mark[8];
    u64 engine;                          // which engine made it: its code is written into the methods
    u64 size;
    u64 images, index;                   // where these are; the methods themselves come first
    u32 imageCount, methodCount;
};
struct StoredImage {
    char name[96], path[400];
    u64 size, hash;
    i64 written;
    u8 guid[16];
};
struct StoredMethod { u64 hash; u32 at; u32 unused; };

// A method's part of the file: its name, then what follows here, then its fixes, its protected
// stretches, its lines and its code.
struct Outline { u32 size, frame, outgoing; i32 stackSlot; u32 fixes, names, guarded, lines; };

// ---- What the addresses in the code stand for, said in a way that holds for every start

enum class Tag : u8 { Definition, Instance, List, Array, Pointer, Reference, Plain, Method, Chosen, Field, Class, Stub, Inside, Words };

struct Module { const u8* start = nullptr; size_t size = 0; u64 hash = 0; };
const Module& module() {
    static const Module own = [] {
        Module all;
        std::string path;
        sys::ownModule(&all.start, &all.size, &path);
        size_t size = 0;
        const u8* const file = sys::mapFile(path.c_str(), &size);
        all.hash = file ? hashBytes(file, size) : 0;
        return all;
    }();
    return own;
}

std::vector<Image*> told;                // while a file is made: the images in it, by number
i32 storedNumber(Image* image);          // the number in the file that is open

class Names {
public:
    std::vector<u8> out;
    bool good = true;
    const bool making;
    explicit Names(bool making) : making(making) {}

    void byte(u32 value) { out.push_back(u8(value)); }
    void number(u64 value) {
        for (; value >= 0x80; value >>= 7) byte(u32(value & 0x7F) | 0x80);
        byte(u32(value));
    }
    void tag(Tag value) { byte(u32(value)); }
    void image(Image* of) {
        if (making && of->stored < 0) {
            of->stored = i32(told.size());
            told.push_back(of);
        }
        const i32 known = making ? of->stored : storedNumber(of);
        good &= known >= 0;
        number(u32(known));
    }
    void type(const Type* of) {
        tag(of->byref ? Tag::Reference : Tag::Plain);
        cls(of->cls);
    }
    void types(const Span<Type*>& all) {
        number(all.count);
        for (const Type* const one : all) type(one);
    }
    void cls(Class* of) {
        if (of->definition) {
            tag(Tag::Instance);
            cls(of->definition);
            types(of->arguments);
        } else if (of->type.el == El::SzArray) {
            tag(Tag::List);
            cls(of->element);
        } else if (of->type.el == El::Array) {
            tag(Tag::Array);
            number(of->rank);
            cls(of->element);
        } else if (of->type.el == El::Ptr && of->element) {
            tag(Tag::Pointer);
            cls(of->element);
        } else if (of->token >> 24 == TYPE_DEF && of->image) {
            tag(Tag::Definition);
            image(of->image);
            number(of->token & 0xFFFFFF);
        } else {
            good = false;
        }
    }
    void method(Method* of) {
        Method* const definition = genericDefinitionOf(of);
        tag(definition == of ? Tag::Method : Tag::Chosen);
        cls(definition->cls);
        const Span<Method*>& all = definition->cls->methods;
        const auto found = std::find(all.begin(), all.end(), definition);
        if (found == all.end()) { good = false; return; }
        number(u64(found - all.begin()));
        if (definition != of) types(of->arguments);
    }
    void field(Field* of) {
        tag(Tag::Field);
        cls(of->parent);
        const size_t at = size_t(of - of->parent->fields.begin());
        if (at >= of->parent->fields.count) good = false;
        number(at);
    }
    void raw(void* of) {
        void* const* const all = reinterpret_cast<void* const*>(&stubs);
        for (u32 n = 0; n < sizeof(stubs) / sizeof(void*); n++) if (all[n] == of) { tag(Tag::Stub); return number(n); }
        const u8* at = static_cast<const u8*>(of);
        const bool jumps = at >= sys::codeStart() && at < sys::codeEnd();
        if (jumps) at = static_cast<const u8*>(behindVeneer(of));
        if (!at || at < module().start || at >= module().start + module().size) { good = false; return; }
        tag(Tag::Inside);
        byte(jumps);
        number(u64(at - module().start));
    }
    void symbol(SymKind kind, void* of) {
        byte(u32(kind));
        switch (kind) {
            case SymKind::ClassPtr: case SymKind::Table: case SymKind::Statics: case SymKind::TypeObject: case SymKind::TypePtr: return cls(static_cast<Class*>(of));
            case SymKind::MethodPtr: case SymKind::Entry: return method(static_cast<Method*>(of));
            case SymKind::FieldPtr: return field(static_cast<Field*>(of));
            case SymKind::Text: return image(static_cast<Image*>(of));
            case SymKind::Words: {
                const std::string_view text(static_cast<const char*>(of));
                number(text.size());
                out.insert(out.end(), text.begin(), text.end());
                return;
            }
            case SymKind::Raw: return raw(of);
        }
    }
};

// ---- An opened file

struct Opened {
    const u8* data = nullptr;
    const Header* header = nullptr;
    const StoredImage* images = nullptr;
    const StoredMethod* index = nullptr;
    std::vector<Image*> found;           // the images once they are loaded
};
Opened* opened;
std::atomic<bool> broken{false};         // something is not as it was: everything is compiled anew

i32 storedNumber(Image* image) {
    if (image->stored != -2) return image->stored;
    image->stored = -1;
    for (u32 n = 0; image->assembly && n < opened->header->imageCount; n++) {
        const StoredImage& stored = opened->images[n];
        if (image->assembly->name.name != stored.name) continue;
        if (image->size == stored.size && image->guid() && !memcmp(image->guid(), stored.guid, 16)) {
            opened->found[n] = image;
            return image->stored = i32(n);
        }
        note("%s is not the one its code was made for", stored.name);
        broken = true;
    }
    return -1;
}

Image* imageOf(u32 number) {
    if (number >= opened->header->imageCount) return nullptr;
    if (Image* const known = opened->found[number]) return known;
    const StoredImage& stored = opened->images[number];
    Assembly* assembly = loadedAssembly(stored.name);
    if (!assembly) {
        AssemblyName name;
        name.name = stored.name;
        assembly = findAssembly(name, nullptr);
    }
    return assembly && storedNumber(assembly->image) == i32(number) ? assembly->image : nullptr;
}

struct Finder {
    const u8* at;
    const u8* end;
    u32 byte() { return at < end ? *at++ : 0; }
    u64 number() {
        u64 value = 0;
        for (u32 shift = 0; shift < 64; shift += 7) {
            const u32 one = byte();
            value |= u64(one & 0x7F) << shift;
            if (one < 0x80) break;
        }
        return value;
    }
    Type* type() {
        const Tag tag = Tag(byte());
        Class* const of = cls();
        return !of ? nullptr : tag == Tag::Reference ? &of->byref : &of->type;
    }
    bool types(std::vector<Type*>& all) {
        for (u64 left = number(); left; left--) {
            all.push_back(type());
            if (!all.back()) return false;
        }
        return true;
    }
    Class* cls() {
        switch (Tag(byte())) {
            case Tag::Instance: {
                Class* const definition = cls();
                std::vector<Type*> all;
                return definition && types(all) ? instantiate(definition, all) : nullptr;
            }
            case Tag::List: { Class* const element = cls(); return element ? arrayOf(element) : nullptr; }
            case Tag::Array: { const u32 rank = u32(number()); Class* const element = cls(); return element ? arrayOf(element, rank) : nullptr; }
            case Tag::Pointer: { Class* const to = cls(); return to ? pointerTo(&to->type) : nullptr; }
            case Tag::Definition: { Image* const image = imageOf(u32(number())); const u32 row = u32(number()); return image ? classFromDefinition(image, row) : nullptr; }
            default: return nullptr;
        }
    }
    Method* method() {
        const Tag tag = Tag(byte());
        Class* const of = cls();
        const u64 at = number();
        if (!of || !needMethods(of) || at >= of->methods.count) return nullptr;
        if (tag == Tag::Method) return of->methods[at];
        std::vector<Type*> all;
        return types(all) ? instantiate(of->methods[at], all) : nullptr;
    }
    Field* field() {
        byte();
        Class* const of = cls();
        const u64 at = number();
        return of && needLayout(of) && at < of->fields.count ? &of->fields[at] : nullptr;
    }
    void* raw() {
        if (Tag(byte()) == Tag::Stub) return reinterpret_cast<void* const*>(&stubs)[number()];
        const bool jumps = byte();
        void* const inside = const_cast<u8*>(module().start) + number();
        return jumps ? veneer(inside) : inside;
    }
    void* symbol(SymKind& kind) {
        kind = SymKind(byte());
        switch (kind) {
            case SymKind::Statics: case SymKind::Table: { Class* const of = cls(); return of && needLayout(of) && (kind == SymKind::Statics || needTable(of)) ? of : nullptr; }
            // Whoever is given a class or a method may rely on what is known of it once code is made:
            // how large its values are, and where its virtual methods lie.
            case SymKind::ClassPtr: { Class* const of = cls(); return of && needLayout(of) ? of : nullptr; }
            case SymKind::MethodPtr: { Method* const of = method(); return of && needTable(of->cls) ? of : nullptr; }
            case SymKind::TypeObject: case SymKind::TypePtr: return cls();
            case SymKind::Entry: return method();
            case SymKind::FieldPtr: return field();
            case SymKind::Text: return imageOf(u32(number()));
            case SymKind::Words: {
                const size_t size = size_t(number());
                const char* const text = kept(std::string(reinterpret_cast<const char*>(at), size));
                at += size;
                return const_cast<char*>(text);
            }
            case SymKind::Raw: return raw();
        }
        return nullptr;
    }
};

template <class T> void put(std::vector<u8>& to, const T& value) {
    const auto* const at = reinterpret_cast<const u8*>(&value);
    to.insert(to.end(), at, at + sizeof(T));
}
template <class T> T take(const u8*& at) {
    T value;
    memcpy(&value, at, sizeof(T));
    at += sizeof(T);
    return value;
}

struct StoredFix { u32 at; u16 name; u8 how, size; i64 plus; };
struct StoredGuarded { u32 start, end, handler, filter, kind, type, ilTry, ilHandler, ilHandlerEnd; };

} // namespace

// ---- Taking

bool openStore(const char* path) {
    size_t size = 0;
    const u8* const data = sys::mapFile(path, &size);
    if (!data || size < sizeof(Header)) return false;
    const auto* const header = reinterpret_cast<const Header*>(data);
    if (memcmp(header->mark, MARK, sizeof(MARK)) || header->size != size || header->engine != module().hash) return false;
    const auto* const images = reinterpret_cast<const StoredImage*>(data + header->images);
    // A file that looks as it did is taken for the same one; any other is read.
    for (u32 n = 0; n < header->imageCount; n++) {
        sys::files::Stat now;
        i32 error = 0;
        if (!sys::files::stat(toUtf16(images[n].path).c_str(), &now, &error) || u64(now.length) != images[n].size) return false;
        if (now.written == images[n].written) continue;
        size_t length = 0;
        const u8* const file = sys::mapFile(images[n].path, &length);
        if (!file || hashBytes(file, length) != images[n].hash) return false;
    }
    auto* const all = new Opened();
    all->data = data;
    all->header = header;
    all->images = images;
    all->index = reinterpret_cast<const StoredMethod*>(data + header->index);
    all->found.resize(header->imageCount);
    opened = all;
    return true;
}

static std::string folder;
void openStore() {
    if (!sys::variable("CLR_STORE", folder)) return;
    // A game that the engine cannot go on with gets its own engine at its next start.
    onFatal = [](const char* why) { unserved(why); };
    if (openStore((folder + "/code").c_str())) return sys::report(format("our engine, with the code of %u methods from the disk", opened->header->methodCount).c_str());
    note("the compiled code in %s is of no use", folder.c_str());
    sys::report("our engine, which compiles as the game goes: the code on the disk is of no use");
}

void unserved(const std::string& what) {
    if (folder.empty()) return;
    const std::string verdict = "no\nneeded after all: " + what + "\n", needed = format("%016llx ", static_cast<unsigned long long>(module().hash)) + what;
    sys::report(("needed after all: " + what).c_str());
    const bool first = sys::writeFile((folder + "/needed").c_str(), needed.data(), needed.size());
    if (!sys::writeFile((folder + "/verdict").c_str(), verdict.data(), verdict.size()) || !first) note("%s is missing, and that cannot be written down", what.c_str());
}
bool wasUnserved(const char* folder, std::string* what) {
    size_t size = 0;
    const u8* const data = sys::mapFile((std::string(folder) + "/needed").c_str(), &size);
    if (!data || size < 17) return false;
    const std::string_view all(reinterpret_cast<const char*>(data), size);
    if (all.substr(0, 16) != format("%016llx", static_cast<unsigned long long>(module().hash))) return false;
    *what = all.substr(17);
    return true;
}

Code* storedCode(Method* method, std::vector<u32>& words, std::vector<Fix>& fixes) {
    if (!opened || broken || method->special == Special::Synthetic || method->special == Special::Written) return nullptr;
    Names names(false);
    names.method(method);
    if (!names.good || broken) return nullptr;
    const std::vector<u8>& name = names.out;
    const u64 hash = hashBytes(name.data(), name.size());
    const StoredMethod* const end = opened->index + opened->header->methodCount;
    const StoredMethod* found = std::lower_bound(opened->index, end, hash, [](const StoredMethod& one, u64 value) { return one.hash < value; });
    const u8* at = nullptr;
    for (; found != end && found->hash == hash; found++) {
        const u8* const here = opened->data + sizeof(Header) + found->at;
        u32 size;
        memcpy(&size, here, 4);
        if (size == name.size() && !memcmp(here + 4, name.data(), size)) { at = here + 4 + size; break; }
    }
    if (!at) return nullptr;
    const Outline shape = take<Outline>(at);
    struct Named { SymKind kind; void* of; };
    std::vector<Named> all(shape.names);
    const u32 bytes = take<u32>(at);
    Finder finder{at, at + bytes};
    for (Named& one : all) if (!(one.of = finder.symbol(one.kind)) || broken) return nullptr;
    at += bytes;
    fixes.resize(shape.fixes);
    for (Fix& fix : fixes) {
        const StoredFix stored = take<StoredFix>(at);
        fix = {decltype(Fix::how)(stored.how), stored.size, all[stored.name].kind, stored.at, all[stored.name].of, stored.plus};
    }
    std::vector<Guarded> guarded(shape.guarded);
    for (Guarded& one : guarded) {
        const StoredGuarded stored = take<StoredGuarded>(at);
        one = {stored.start, stored.end, stored.handler, stored.filter, u8(stored.kind), stored.type ? static_cast<Class*>(all[stored.type - 1].of) : nullptr, stored.ilTry, stored.ilHandler, stored.ilHandlerEnd};
    }
    std::vector<Line> lines(shape.lines);
    for (Line& line : lines) line = take<Line>(at);
    words.resize(shape.size / 4);
    memcpy(words.data(), at, shape.size);
    auto* const code = new Code();
    code->method = method;
    code->size = shape.size;
    code->frame = shape.frame;
    code->outgoing = shape.outgoing;
    code->stackSlot = shape.stackSlot;
    const Guard guard(typeLock);
    code->guarded = typeArena.copy(guarded);
    code->lines = typeArena.copy(lines);
    return code;
}

// ---- Making

bool StoreWriter::add(const Compiler& compiler, const Code& code) {
    Names own(true);
    own.method(code.method);
    if (!own.good) return false;
    Names names(true);
    std::vector<std::pair<SymKind, void*>> all;
    const auto numberOf = [&](SymKind kind, void* of) {
        const auto found = std::find(all.begin(), all.end(), std::make_pair(kind, of));
        const size_t at = size_t(found - all.begin());
        if (found == all.end()) {
            all.emplace_back(kind, of);
            names.symbol(kind, of);
        }
        return at;
    };
    std::vector<StoredFix> fixes;
    for (const Fix& fix : compiler.fixes) fixes.push_back({fix.at, u16(numberOf(fix.kind, fix.of)), u8(fix.how), fix.size, fix.plus});
    std::vector<StoredGuarded> guarded;
    for (const Guarded& one : code.guarded) {
        const u32 type = one.type ? u32(numberOf(SymKind::ClassPtr, one.type)) + 1 : 0;
        guarded.push_back({one.start, one.end, one.handler, one.filter, one.kind, type, one.ilTry, one.ilHandler, one.ilHandlerEnd});
    }
    if (!names.good || all.size() > 0xFFFF) return false;
    methods_.push_back({hashBytes(own.out.data(), own.out.size()), u32(bytes())});
    put(data_, u32(own.out.size()));
    data_.insert(data_.end(), own.out.begin(), own.out.end());
    put(data_, Outline{code.size, code.frame, code.outgoing, code.stackSlot, u32(fixes.size()), u32(all.size()), u32(guarded.size()), code.lines.count});
    put(data_, u32(names.out.size()));
    data_.insert(data_.end(), names.out.begin(), names.out.end());
    for (const StoredFix& one : fixes) put(data_, one);
    for (const StoredGuarded& one : guarded) put(data_, one);
    for (const Line& one : code.lines) put(data_, one);
    const auto* const words = reinterpret_cast<const u8*>(compiler.words.data());
    data_.insert(data_.end(), words, words + code.size);
    if (data_.size() > 1 << 20) flush();
    return true;
}

StoreWriter::StoreWriter(const char* path) : path_(path) {
    i32 error = 0;
    file_ = sys::files::open(toUtf16(path_ + ".new").c_str(), 2, 2, 0, 0, &error);  // a new one, to be written
    const Header none{};
    good_ = file_ != -1 && sys::files::write(file_, &none, sizeof(none), &error) == sizeof(none);
}
StoreWriter::~StoreWriter() {
    i32 error = 0;
    if (file_ == -1) return;
    sys::files::close(file_, &error);
    sys::files::remove(toUtf16(path_ + ".new").c_str(), &error);
}
void StoreWriter::flush() {
    i32 error = 0;
    good_ = good_ && sys::files::write(file_, data_.data(), i32(data_.size()), &error) == i32(data_.size());
    at_ += data_.size();
    data_.clear();
}

bool StoreWriter::finish() {
    const auto even = [&] { while ((sizeof(Header) + bytes()) % 8) data_.push_back(0); };
    std::sort(methods_.begin(), methods_.end(), [](const Entry& a, const Entry& b) { return a.hash < b.hash; });
    Header header{};
    memcpy(header.mark, MARK, sizeof(MARK));
    header.engine = module().hash;
    header.imageCount = u32(told.size());
    header.methodCount = u32(methods_.size());
    even();
    header.images = sizeof(Header) + bytes();
    for (Image* const image : told) {
        StoredImage stored{};
        const std::string file = sys::fullPath(image->path.c_str());
        sys::files::Stat now;
        i32 error = 0;
        const std::string& name = image->assembly->name.name;
        if (name.size() >= sizeof(stored.name) || file.size() >= sizeof(stored.path) || !image->guid() || !sys::files::stat(toUtf16(file).c_str(), &now, &error)) return false;
        memcpy(stored.name, name.data(), name.size());
        memcpy(stored.path, file.data(), file.size());
        stored.size = image->size;
        stored.hash = hashBytes(image->data, image->size);
        stored.written = now.written;
        memcpy(stored.guid, image->guid(), 16);
        put(data_, stored);
    }
    even();
    header.index = sizeof(Header) + bytes();
    for (const Entry& one : methods_) put(data_, StoredMethod{one.hash, one.at, 0});
    header.size = sizeof(Header) + bytes();
    flush();
    i32 error = 0;
    good_ = good_ && header.size < u64(1) << 32 && !sys::files::seek(file_, 0, 0, &error) && sys::files::write(file_, &header, sizeof(header), &error) == sizeof(header);
    good_ = sys::files::close(file_, &error) && good_;
    file_ = -1;
    const std::u16string made = toUtf16(path_ + ".new"), place = toUtf16(path_);
    sys::files::remove(place.c_str(), &error);
    return good_ && sys::files::move(made.c_str(), place.c_str(), &error);
}

} // namespace clr
