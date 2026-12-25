// Types and their members as objects a program can hold, and their names.
#pragma once
#include "runtime.h"

namespace clr {

enum class Naming { Plain, Reflection, Full, Qualified };
std::string typeName(const Type* type, Naming naming);
// Finds a type by the name programs use for it; null when there is none.
Type* typeByName(std::string_view name, Assembly* from, bool ignoreCase);
std::string assemblyFullName(const Assembly* assembly);

Object* methodObject(Method* method, Class* asked = nullptr);
Object* fieldObject(Field* field, Class* asked = nullptr);
Object* propertyObject(Property* property, Class* asked = nullptr);
Object* eventObject(Event* event, Class* asked = nullptr);
Object* assemblyObject(Assembly* assembly);
Object* moduleObject(Assembly* assembly);
Array* parameterObjects(Method* method, Object* member);

Type* typeFrom(Object* object);
Method* methodFrom(Object* object);
Field* fieldFrom(Object* object);
Property* propertyFrom(Object* object);
Event* eventFrom(Object* object);
Assembly* assemblyFrom(Object* object);

// What stands at a member, as a row of its image.
struct Attributed { Image* image = nullptr; u32 token = 0; };
Attributed attributedBy(Object* provider);
Class* attributeClass(Image* image, u32 row, Method** ctor = nullptr);
Object* makeAttribute(Image* image, u32 row);
Array* attributesOf(const Attributed& of, Class* wanted);
bool isDefined(const Attributed& of, Class* wanted);
Array* attributeData(const Attributed& of);
void attributeArguments(Method* ctor, Image* image, const u8* data, u32 size, Object** fixed, Object** named);

Object* constantOf(Image* image, u32 token, Type* type);  // null when there is none
u32 tokenOf(const Method* method);

} // namespace clr
