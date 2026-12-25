// Threads as programs see them, and the one that runs finalizers.
#pragma once
#include "runtime.h"

namespace clr {

void startThreads();
bool startThread(Object* internal, Object* start, u32 stack);   // System.Threading.InternalThread, a delegate
Object* currentThread();                                         // System.Threading.Thread
Object* internalOf(Thread* thread);
Thread* threadOf(Object* internal);                              // null when it is not running
bool join(Object* internal, i32 milliseconds);
void changeState(Object* internal, u32 set, u32 clear);
u32 stateOf(Object* internal);
void waitForFinalizers();
void waitForForeground();                                        // until only background ones are left
extern Object* domain;                                           // System.AppDomain

enum ThreadState : u32 { RUNNING = 0, STOP_REQUESTED = 1, BACKGROUND = 4, UNSTARTED = 8, STOPPED = 16, WAITING = 32, SUSPENDED = 64, ABORT_REQUESTED = 128 };

} // namespace clr
