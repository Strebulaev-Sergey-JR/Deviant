#include "varargs.h"

#include "icalls.h"

namespace clr {

namespace {

thread_local Variables* handed;

// System.ArgIterator as the class library declares it: a struct, told by where it lies.
Field* partOf(const char* name) { return fieldOf(KNOWN("System", "ArgIterator"), name); }
template <class T> T& part(void* self, Field* field) { return *reinterpret_cast<T*>(static_cast<u8*>(self) + field->offset - HEADER); }

Variables* listOf(void* self) {
    static Field* const args = partOf("args");
    return part<Variables*>(self, args);
}
i32& nextOf(void* self) {
    static Field* const next = partOf("next_arg");
    return part<i32>(self, next);
}
const Variable* nextVariable(void* self) {
    const Variables* const all = listOf(self);
    i32& next = nextOf(self);
    if (!all || next < 0 || uptr(next) >= all->count) raise("InvalidOperationException", "Enumeration has not started or has finished.");
    return &all->all[next++];
}

const Internal all[] = {
    INTERNAL("System.ArgIterator::Setup", (void* self, Variables* given, void* start) -> void {
        static Field* const args = partOf("args");
        static Field* const count = partOf("num_args");
        part<Variables*>(self, args) = given;
        part<i32>(self, count) = given ? i32(given->count) : 0;
        nextOf(self) = 0;
    }),
    INTERNAL("System.ArgIterator::IntGetNextArg", (void* self, Variable* out) -> void { *out = *nextVariable(self); }),
    INTERNAL("System.ArgIterator::IntGetNextArgWithType", (void* self, Variable* out, Type* wanted) -> void {
        const Variable* found = nextVariable(self);
        while (found->type != wanted) found = nextVariable(self);
        *out = *found;
    }),
    INTERNAL("System.ArgIterator::IntGetNextArgType", (void* self) -> Type* {
        const Variable* const found = nextVariable(self);
        nextOf(self)--;
        return found->type;
    }),
};

} // namespace

void handVariables(Variables* of) { handed = of; }
Variables* takeVariables() {
    Variables* const of = handed;
    handed = nullptr;
    return of;
}
void addVariableInternals() { addInternals(all, std::size(all)); }

} // namespace clr
