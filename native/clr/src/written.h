// Methods a program writes while it runs (System.Reflection.Emit.DynamicMethod). What an instruction
// means by a number is an object the program gave, not a row of a file.
#pragma once
#include <deque>
#include <mutex>

#include "runtime.h"

namespace clr {

// Objects that many bodies share, added to while code of others is read.
class Tokens {
public:
    u32 add(Object* object) { const std::lock_guard<std::mutex> guard(lock_); all_.push_back(object); return u32(all_.size()); }
    Object* at(u32 token) const { const std::lock_guard<std::mutex> guard(lock_); return token && token <= all_.size() ? all_[token - 1] : nullptr; }
private:
    mutable std::mutex lock_;
    std::deque<Object*> all_;
};

struct Written {
    std::vector<u8> code;
    std::vector<Type*> locals;
    std::vector<Clause> clauses;         // the caught type is the number of an object as well
    std::vector<Object*> objects;
    Tokens* shared = nullptr;            // instead of the own list, for methods of an assembly made at run time
    bool ownCode = true;                 // of a DynamicMethod, which stands alone
    Object* object(u32 token) const { return shared ? shared->at(token) : token && token <= objects.size() ? objects[token - 1] : nullptr; }
};
// What an ILGenerator has collected.
void writeBody(Written& written, Object* generator);
Sig* signatureFrom(Object* helper);      // SignatureHelper, for calls by an address
inline const Written* writtenOf(const Method* method) { return method->special == Special::Written ? static_cast<const Written*>(method->extra) : nullptr; }

void addWrittenInternals();

} // namespace clr
