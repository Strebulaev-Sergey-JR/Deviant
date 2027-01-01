// Threads as programs see them, and the one that runs finalizers.
#pragma once
#include "runtime.h"

namespace clr {

// Of a thread there are two objects: Thread, and InternalThread behind it.
void startThreads();
bool startThread(Object* managed, Object* start);                // System.Threading.Thread, a delegate
void constructInternal(Object* managed);
void forgetThread(Object* internal);                             // its object is gone
Object* innerOf(Object* managed);   // the InternalThread of a Thread, or the Thread itself in the old library
i32 nextManagedId();
Object* currentThread();                                         // System.Threading.Thread
Object* internalOf(Thread* thread);
Thread* threadOf(Object* internal);                              // null when it is not running
bool join(Object* internal, i32 milliseconds);
// Has a thread end by an exception. It is raised where the thread waits, takes a lock or needs more
// room for objects, and raised again behind everyone who catches it, unless one of them forgives.
void askToEnd(Object* internal, Object* reason);
void checkEnding();
void checkEndingAgain();                                         // behind a catch
void forgiveEnding();
void changeState(Object* internal, u32 set, u32 clear);
u32 stateOf(Object* internal);
void waitForFinalizers();
void waitForForeground();                                        // until only background ones are left
void tellDomain(const char* event, Object* about);
void hearOfAssemblies();                  // from here on the domain's listeners are asked and told
void unhandled(Object* exception);                               // tells of one that ends the program
bool threadsMayFail();                                           // an exception ends only the thread it is in
extern Object* domain;                                           // System.AppDomain

enum ThreadState : u32 { RUNNING = 0, STOP_REQUESTED = 1, BACKGROUND = 4, UNSTARTED = 8, STOPPED = 16, WAITING = 32, SUSPENDED = 64, ABORT_REQUESTED = 128 };

} // namespace clr
