// What `lock` does, and waiting on objects.
#pragma once
#include "runtime.h"

namespace clr {

bool enter(Object* object, i32 milliseconds);      // false when the time is over
bool leave(Object* object);                        // false when it is not ours
bool holds(Object* object);
bool isLocked(Object* object);
bool waitOn(Object* object, i32 milliseconds);     // false when the time is over; ours to begin with
bool pulse(Object* object, bool all);              // false when it is not ours
void interrupt(Thread* thread);                    // ends its waiting
void checkInterrupted(Thread* thread);             // raises what it was woken for
void forgetMonitors();                             // of objects that are gone, while the world stands still

} // namespace clr
