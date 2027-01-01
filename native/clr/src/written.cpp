#include "written.h"

#include "icalls.h"
#include "reflection.h"

namespace clr {

namespace {

constexpr int FILTER_START = -1;

template <class T> const T* items(Object* array, Class* element, u64 n) { return reinterpret_cast<const T*>(static_cast<Array*>(array)->data + n * element->valueSize()); }

// How the class library keeps a protected stretch and what belongs to it.
struct Protected { Object* handlers; i32 start, length, end; };
struct Block { Object* caught; i32 kind, start, length, filter; };

} // namespace

void writeBody(Written& written, Object* source) {
    const auto field = [](Object* of, const char* name) { return get<Object*>(of, fieldOf(of->cls(), name)); };
    const auto* const code = static_cast<const Array*>(field(source, "code"));
    const i32 size = get<i32>(source, fieldOf(source->cls(), "code_len"));
    if (code) written.code.assign(code->data, code->data + size);
    if (auto* const locals = static_cast<Array*>(field(source, "locals")))
        for (u64 n = 0; n < locals->length; n++) written.locals.push_back(typeFrom(field(locals->items<Object*>()[n], "type")));
    if (auto* const all = static_cast<Array*>(field(source, "ex_handlers"))) {
        // The inner ones come later here, and have to come first.
        for (u64 n = all->length; n-- > 0;) {
            const auto* const one = items<Protected>(all, all->cls()->element, n);
            if (!one->handlers) continue;
            auto* const blocks = static_cast<Array*>(one->handlers);
            for (u64 k = 0; k < blocks->length; k++) {
                const auto* const block = items<Block>(blocks, blocks->cls()->element, k);
                if (block->kind == FILTER_START) continue;
                Clause clause{u32(block->kind), u32(one->start), u32(one->start + one->length), u32(block->start), u32(block->start + block->length), u32(block->filter)};
                if (block->kind == CLAUSE_CATCH && block->caught) {
                    newHandle(block->caught, Hold::Strong);
                    if (written.shared) {
                        clause.filterOrToken = written.shared->add(block->caught);
                    } else {
                        written.objects.push_back(block->caught);
                        clause.filterOrToken = u32(written.objects.size());
                    }
                }
                written.clauses.push_back(clause);
            }
        }
    }

}

namespace {

Method* write(Object* from) {
    Class* const own = from->cls();
    const auto field = [](Object* of, const char* name) { return get<Object*>(of, fieldOf(of->cls(), name)); };
    auto* const written = new Written();
    // What it speaks of lives as long as the code does.
    if (auto* const objects = static_cast<Array*>(field(from, "refs"))) {
        const i32 count = get<i32>(from, fieldOf(own, "nrefs"));
        for (i32 n = 0; n < count; n++) {
            Object* const one = objects->items<Object*>()[n];
            written->objects.push_back(one);
            if (one) newHandle(one, Hold::Strong);
        }
    }
    writeBody(*written, field(from, "ilgen"));

    Object* const owner = field(from, "owner");
    Object* const module = field(from, "module");
    Class* cls = owner ? typeFrom(owner)->cls : nullptr;
    if (!cls || cls->isArray() || cls->open) {
        Assembly* const assembly = module ? assemblyFrom(field(module, "assembly")) : nullptr;
        cls = classFromDefinition((assembly ? assembly : known.corlib)->image, 1);
    }
    std::vector<Type*> params;
    if (auto* const types = static_cast<Array*>(field(from, "parameters"))) for (u64 n = 0; n < types->length; n++) params.push_back(typeFrom(types->items<Object*>()[n]));
    Object* const gives = field(from, "returnType");
    const std::string name = text(static_cast<String*>(field(from, "name")));
    const Guard guard(typeLock);
    auto* const method = new (takeNear(sizeof(Method), 16)) Method();
    method->cls = cls;
    method->name = kept(name);
    method->flags = flag::STATIC | flag::PUBLIC;
    method->special = Special::Written;
    method->noInline = true;
    method->extra = written;
    method->sig = typeArena.make<Sig>();
    method->sig->ret = gives ? typeFrom(gives) : &known.voidType->type;
    method->sig->params = typeArena.copy(params);
    return method;
}

const Internal all[] = {
    INTERNAL("System.Reflection.Emit.DynamicMethod::create_dynamic_method", (Object* from) -> void {
        from->at<Method*>(fieldOf(from->cls(), "mhandle")->offset) = write(from);
    }),
    INTERNAL("System.Reflection.Emit.DynamicMethod::create_dynamic_method(System.Reflection.Emit.DynamicMethod)", (Object*, Object* from) -> void {
        from->at<Method*>(fieldOf(from->cls(), "mhandle")->offset) = write(from);
    }),
    // Methods that belong to nobody would get an assembly made at run time as their home. The class
    // library's own does as well.
    INTERNAL("System.Reflection.Emit.DynamicMethod/AnonHostModuleHolder::.cctor", () -> void {
        Class* const holder = findNested(KNOWN("System.Reflection.Emit", "DynamicMethod"), "AnonHostModuleHolder");
        store(reinterpret_cast<Object**>(staticsOf(holder) + fieldOf(holder, "anon_host_module")->offset), moduleObject(known.corlib));
    }),
};

} // namespace

Sig* signatureFrom(Object* helper) {
    if (!helper) return nullptr;
    const auto field = [&](const char* name) { return fieldOf(helper->cls(), name); };
    std::vector<Type*> params;
    if (auto* const types = static_cast<Array*>(get<Object*>(helper, field("arguments")))) for (u64 n = 0; n < types->length; n++) params.push_back(typeFrom(types->items<Object*>()[n]));
    Object* const gives = get<Object*>(helper, field("returnType"));
    const Guard guard(typeLock);
    Sig* const sig = typeArena.make<Sig>();
    sig->ret = gives ? typeFrom(gives) : &known.voidType->type;
    sig->params = typeArena.copy(params);
    sig->hasThis = get<i32>(helper, field("callConv")) & 0x20;
    // How functions of the system are called there counts from one, as here.
    sig->convention = u8(get<i32>(helper, field("unmanagedCallConv")));
    return sig;
}

void addWrittenInternals() { addInternals(all, std::size(all)); }

} // namespace clr
