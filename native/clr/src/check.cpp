#include "check.h"

#include "code.h"
#include "icalls.h"

namespace clr {

namespace {

// A type with parameters is looked at with objects in their place, or with numbers where only a
// value will do.
std::vector<Type*> anything(const Span<Type*>& parameters) {
    std::vector<Type*> all;
    for (Type* const parameter : parameters) all.push_back(parameter->cls->constraintFlags & 8 ? &known.i4->type : &known.object->type);
    return all;
}

} // namespace

void compileAll(Assembly* assembly, Report& report) {
    Image* const image = assembly->image;
    for (u32 row = 1; row <= image->rows[TYPE_DEF]; row++) {
        Class* cls = classFromDefinition(image, row);
        if (!cls) { report.failed.push_back(std::string("a type: ") + missing()); continue; }
        if (cls->arguments) cls = instantiate(cls, anything(cls->arguments));
        if (!cls || !needMethods(cls)) { report.failed.push_back(std::string("a type: ") + (cls && cls->failure ? cls->failure : missing())); continue; }
        for (Method* method : cls->methods) {
            if (method->isInternal()) {
                if (!hasInternal(method)) report.absent.push_back(nameOf(method, true));
                continue;
            }
            if (method->isAbstract() || (!method->rva && !method->isPInvoke())) continue;
            if (method->arguments) method = instantiate(method, anything(method->arguments));
            report.now = method;
            std::string why;
            if (method && compile(method, &why)) report.compiled++;
            else report.failed.push_back(why.empty() ? std::string("a method: ") + missing() : why);
        }
    }
}

} // namespace clr
