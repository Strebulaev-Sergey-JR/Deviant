#include "check.h"

#include <algorithm>
#include <deque>
#include <set>

#include "files.h"
#include "icalls.h"
#include "program.h"
#include "store.h"

namespace clr {

namespace {

// A type with parameters is looked at with objects in their place, or with numbers where only a
// value will do.
std::vector<Type*> anything(const Span<Type*>& parameters) {
    std::vector<Type*> all;
    for (Type* const parameter : parameters) all.push_back(parameter->cls->constraintFlags & 8 ? &known.i4->type : &known.object->type);
    return all;
}

// Every method that has something to compile, or is a function of the engine.
template <class F> void eachMethod(Assembly* assembly, std::vector<std::string>& failed, F each) {
    Image* const image = assembly->image;
    for (u32 row = 1; row <= image->rows[TYPE_DEF]; row++) {
        Class* cls = classFromDefinition(image, row);
        if (!cls) { failed.push_back(std::string("a type: ") + missing()); continue; }
        if (cls->arguments) cls = instantiate(cls, anything(cls->arguments));
        if (!cls || !needMethods(cls)) { failed.push_back(std::string("a type: ") + (cls && cls->failure ? cls->failure : missing())); continue; }
        for (Method* method : cls->methods) {
            if (method->isAbstract() || (!method->rva && !method->isPInvoke() && !method->isInternal())) continue;
            if (method->arguments) method = instantiate(method, anything(method->arguments));
            if (method) each(method);
            else failed.push_back(std::string("a method: ") + missing());
        }
    }
}

// Types a program has to name, or to derive from, before any object of it can live in another
// program, domain or context. What only carries a message or a value along does not lead there.
bool leadsElsewhere(const Class* cls) {
    if (cls->image != known.object->image) return false;
    if (same(cls->name, "ContextBoundObject")) return true;
    if (!startsWith(cls->space, "System.Runtime.Remoting")) return false;
    for (const char* const one : {"AsyncResult", "CallContext", "LogicalCallContext", "IllogicalCallContext", "ILogicalThreadAffinative", "RemotingServices"}) if (same(cls->name, one)) return false;
    return true;
}
bool leadsElsewhere(const Method* method) {
    if (method->cls->image != known.object->image) return false;
    // Whether an object is a stand-in is asked everywhere.
    if (same(method->cls->name, "RemotingServices")) return !same(method->name, "IsTransparentProxy") && !same(method->name, "IsObjectOutOfAppDomain");
    if (same(method->cls->name, "Marshal")) return same(method->name, "GetObjectForIUnknown") || same(method->name, "GetTypedObjectForIUnknown") || same(method->name, "CreateWrapperOfType");
    return leadsElsewhere(method->cls);
}

class Preparation {
public:
    StoreWriter store;
    explicit Preparation(const char* path) : store(path) {}
    std::vector<std::string> failed, absent, spared;
    u32 methods = 0;
    // Whatever else is on the phone must not have to go for this.
    const u64 room = sys::freeMemory() / 2;
    bool tooLarge = false;

    void add(Method* method, Method* cause) {
        if (!method || method->special == Special::Synthetic || !causes_.emplace(method, cause).second) return;
        if (method->isAbstract() || containsOpen(&method->cls->type) || method->isGenericDefinition()) return;
        if (method->isInternal()) {
            if (isLibrary(method->cls->image)) {
                if (!hasInternal(method)) lacking_.push_back(method);
                return;
            }
            if (!sys::WINDOWS) return;       // calls to the player look different there
        }
        waiting_.push_back(method);
    }
    void run() {
        while (!waiting_.empty() && !tooLarge) {
            if (methods % 256 == 0) tooLarge = room && sys::mostMemory() > room;
            Method* const method = waiting_.front();
            waiting_.pop_front();
            std::vector<Fix> needs;
            std::string why;
            if (!prepare(method, store, needs, &why)) { failed.push_back(why + chain(method)); continue; }
            methods++;
            const bool outside = method->cls->image != known.object->image;
            for (const Fix& fix : needs) {
                switch (fix.kind) {
                    case SymKind::Entry: case SymKind::MethodPtr: {
                        auto* const called = static_cast<Method*>(fix.of);
                        if (outside && leadsElsewhere(called)) elsewhere(nameOf(called), method);
                        add(called, method);
                        break;
                    }
                    case SymKind::Table: case SymKind::Statics: case SymKind::ClassPtr: {
                        auto* const used = static_cast<Class*>(fix.of);
                        if (outside && leadsElsewhere(used)) elsewhere(nameOf(used), method);
                        use(used, fix.kind == SymKind::Table, method);
                        break;
                    }
                    default: break;
                }
            }
        }
    }

    // A class of the game may only ever be made by its name, so that no code tells of it.
    void look(Class* cls) {
        for (const Class* one = cls->parent; one; one = one->parent) if (leadsElsewhere(one)) elsewhere(nameOf(one), cls->methods.count ? cls->methods[0] : nullptr);
    }
    // A function we lack does not count when what it works on cannot come about in this game. That is
    // looked at anew for each game. Should one get there all the same, the engine tells (unserved).
    void judge() {
        for (Method* const method : lacking_) {
            const char* const space = method->cls->image == known.object->image ? method->cls->space : "";
            const std::string name = nameOf(method, true);
            if (startsWith(space, "System.Runtime.Remoting") && elsewhere_.empty()) {
                spared.push_back(name + ": all objects live in the game itself, as nothing outside of mscorlib asks for anything else");
            } else if (same(space, "System.Reflection.Emit") && endsWith(method->cls->name, "Builder") && !made(KNOWN("System.Reflection.Emit", "AssemblyBuilder"))) {
                spared.push_back(name + ": types are put together in an assembly of their own, and nothing makes one");
            } else if (startsWith(method->cls->space, "System.Net.NetworkInformation") && (startsWith(method->cls->name, "MacOs") || startsWith(method->cls->name, "Aix"))) {
                spared.push_back(name + ": is for another system, and the library asks on which it is before it gets there");
            } else {
                absent.push_back(name + chain(causes_[method]));
            }
        }
        if (!lacking_.empty()) for (const std::string& one : elsewhere_) absent.push_back("objects that live elsewhere, by " + one);
    }

private:
    std::vector<Method*> lacking_;
    std::vector<std::string> elsewhere_;
    std::deque<Method*> waiting_;
    std::unordered_map<Method*, Method*> causes_;
    std::set<std::pair<Class*, bool>> used_;

    // Objects of a class can be asked for all of its virtual methods.
    void use(Class* cls, bool made, Method* cause) {
        if (containsOpen(&cls->type) || !used_.emplace(cls, made).second || !needTable(cls)) return;
        add(cls->cctor, cause);
        if (!made) return;
        add(cls->finalizer, cause);
        for (Method* const method : cls->slots) add(method, cause);
    }
    void elsewhere(const std::string& by, Method* from) { if (elsewhere_.size() < 8) elsewhere_.push_back(by + chain(from)); }
    bool made(Class* cls) const {
        for (const auto& [used, whole] : used_) if (whole && (used == cls || subclassOf(used, cls))) return true;
        return false;
    }
    std::string chain(Method* from) const {
        std::string all;
        for (int n = 0; from && n < 12; n++) {
            all += " < " + nameOf(from);
            const auto found = causes_.find(from);
            from = found == causes_.end() ? nullptr : found->second;
        }
        return all;
    }
};

// The functions of Mono a player names. It looks for them when it starts, and gives up without them.
void compareWithPlayer(const char* path, std::vector<std::string>& absent) {
    size_t size = 0;
    const char* const data = reinterpret_cast<const char*>(sys::mapFile(path, &size));
    if (!data) { absent.push_back(std::string("the player itself: ") + path); return; }
    std::set<std::string> seen;
    for (size_t at = 1; at + 5 < size; at++) {
        if (data[at] != 'm' || data[at - 1] || memcmp(data + at, "mono_", 5)) continue;
        size_t end = at;
        while (end < size && (isalnum(u8(data[end])) || data[end] == '_')) end++;
        if (end == size || data[end]) continue;
        const std::string name(data + at, end - at);
        if (seen.insert(name).second && !sys::ownFunction(name.c_str())) absent.push_back(name);
        at = end;
    }
    if (seen.empty()) absent.push_back("any function of Mono the player asks for");
}

std::vector<std::string> librariesIn(const std::string& folder) {
    std::vector<std::string> all;
    std::u16string name;
    i32 attributes = 0, error = 0;
    const sys::Handle find = sys::files::findFirst(toUtf16(folder + "/*.dll").c_str(), name, &attributes, &error);
    if (find == -1 || !find) return all;
    do all.push_back(toUtf8(name.data(), name.size())); while (sys::files::findNext(find, name, &attributes, &error));
    sys::files::findClose(find);
    std::sort(all.begin(), all.end());
    return all;
}

void write(std::string& to, const char* what, const std::vector<std::string>& all) {
    constexpr size_t MOST = 300;
    for (size_t n = 0; n < all.size() && n < MOST; n++) to += std::string(what) + ": " + all[n] + "\n";
    if (all.size() > MOST) to += format("%s: %zu more\n", what, all.size() - MOST);
}

// The verdict says no until the very end, and where it got to: whatever breaks this off, it is a no.
struct Course {
    std::string verdict, now;
    std::vector<std::string> notes;
    void tell() const {
        std::string report = "no\nnot finished: " + now + "\n";
        write(report, "note", notes);
        sys::writeFile(verdict.c_str(), report.data(), report.size());
    }
};
Course* course;

} // namespace

void compileAll(Assembly* assembly, Report& report) {
    eachMethod(assembly, report.failed, [&](Method* method) {
        if (method->isInternal()) {
            if (!hasInternal(method)) report.absent.push_back(nameOf(method, true));
            return;
        }
        report.now = method;
        std::string why;
        if (compile(method, &why)) report.compiled++;
        else report.failed.push_back(why);
    });
}

bool prepareGame(const char* managed, const char* player, const char* folder) {
    const u64 begun = sys::ticks();
    const std::string code = std::string(folder) + "/code", from = sys::fullPath(managed);
    course = new Course{std::string(folder) + "/verdict", "the player", {}};
    course->tell();
    noteSink = [](const char* text) {
        if (course->notes.size() < 50) course->notes.push_back(text);
        course->tell();
    };
    std::vector<std::string> unknown;
    std::string before;
    if (wasUnserved(folder, &before)) unknown.push_back(before + ", as the game showed while it ran");
    if (player) compareWithPlayer(player, unknown);
    if (!sys::exists((from + "/mscorlib.dll").c_str())) unknown.push_back("the class library in " + from);
    std::string report;
    if (unknown.empty()) {
        course->now = "the class library";
        course->tell();
        if (!started()) { addAllInternals(); start(from.c_str()); }
        Preparation work(code.c_str());
        for (const std::string& name : librariesIn(from)) {
            std::string why;
            // Libraries that are not C# lie among them at times.
            Assembly* const assembly = loadAssembly((from + "/" + name).c_str(), &why);
            if (!assembly || isLibrary(assembly->image)) continue;
            course->now = name;
            course->tell();
            eachMethod(assembly, work.failed, [&](Method* method) { work.look(method->cls); work.add(method, nullptr); });
            work.run();
            if (work.tooLarge) {
                course->now = name + ", as it took more than half of the free memory";
                course->tell();
                noteSink = nullptr;
                return false;
            }
        }
        work.judge();
        const u64 bytes = work.store.bytes();
        report = work.failed.empty() && work.absent.empty() && work.store.finish() ? "yes\n" : "no\n";
        write(report, "not compiled", work.failed);
        write(report, "absent", work.absent);
        write(report, "not needed", work.spared);
        write(report, "note", course->notes);
        report += format("%u methods, %u kept in %llu KB, %.1f seconds, %llu MB at most\n", work.methods, work.store.count(), static_cast<unsigned long long>(bytes >> 10), double(sys::ticks() - begun) / 1e7, static_cast<unsigned long long>(sys::mostMemory() >> 20));
    } else {
        report = "no\n";
        write(report, "absent", unknown);
    }
    noteSink = nullptr;
    return sys::writeFile(course->verdict.c_str(), report.data(), report.size()) && startsWith(report.c_str(), "yes");
}

} // namespace clr
