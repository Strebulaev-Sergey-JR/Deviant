// What the engine asks of the system under it: Windows in a game, Linux where programs are
// compiled ahead and in most of the tests.
#pragma once
#include "base.h"

namespace clr {

constexpr u32 THREAD_STATICS = 256 << 10;  // what one thread has for fields marked ThreadStatic

struct Thread;

namespace sys {

// One stretch of addresses holds the code, the types and the objects, so that code reaches all of
// it with two instructions.
bool reserveAll();
u8* codeStart();
u8* codeEnd();
u8* nearStart();
u8* nearEnd();
u8* heapStart();
u8* heapEnd();
// More room for objects anywhere, only reserved, or null. Only where addresses are so few that the
// first stretch cannot be large enough for every game.
u8* moreHeap(size_t size);
u8* poolStart();                          // for the engine itself, see pool.cpp
u8* poolEnd();
bool commit(u8* at, size_t size);
void giveBack(u8* at, size_t size);       // reads as zeroes afterwards
u8* pages(size_t size);                   // zeroed memory anywhere; never asks the C library
void freePages(u8* at, size_t size);
void flushCode(const void* at, size_t size);

const u8* mapFile(const char* path, size_t* size);
void unmapFile(const u8* at, size_t size);
bool exists(const char* path);
bool writeFile(const char* path, const void* data, size_t size);  // whole or not at all
void ownModule(const u8** start, size_t* size, std::string* path);  // where the engine itself lies
void* ownFunction(const char* name);      // one it exports, or null
void sha1(const u8* data, size_t size, u8 out[20]);
void random(u8* out, size_t size);

// ---- Threads

struct Registers {
    u64 x[31];
    u64 sp, pc;
    u64 v[16];  // the lower halves
};

struct Native;  // a thread as the system knows it
Native* attachNative();                    // for the thread that asks
void detachNative(Native* native);
bool start(void (*run)(void*), void* argument, size_t stack);
[[noreturn]] void endThread();
void stackBounds(u8** low, u8** high);
bool suspend(Native* native, Registers* out);  // the thread stands still when this returns
void resume(Native* native);
u64 threadId();
void yield();
void sleep(u32 milliseconds);
void nameThread(const char* name);
void lowerPriority();
int cores();

// ---- The machine and who uses it

#ifdef _WIN32
constexpr bool WINDOWS = true;
#else
constexpr bool WINDOWS = false;
#endif
std::string moduleAt(u64 address);           // the library an address is in, and how far into it, "" when in none
std::string osVersion();
std::string userName();
std::string machineName();
i32 processId();
[[noreturn]] void endProcess(int code);     // at once, whatever still runs
bool variable(const char* name, std::string& value);
void setVariable(const char* name, const char* value);  // null takes it away
std::vector<std::string> variables();
std::string folder(i32 which);             // Environment.SpecialFolder
std::vector<std::string> drives();
std::string fullPath(const char* path);
bool isTerminal(intptr_t file);

Thread* current();
void setCurrent(Thread* thread);

// A line for the report that the app can send, into Wine's log. Nothing unless the app asks for it.
void report(const char* line);
u64 mostMemory();                          // the most this program has had at a time, in bytes
u64 freeMemory();                          // what is left for all programs
u64 ticks();                               // 100 ns steps that never go back
u64 clock();                               // 100 ns since 1601
i64 zoneOffset(u64 at);
std::string currentLocale();              // the language of the player, "en-US"
u32 codePage();                          // of texts in old programs, 0 when they are UTF-8

// ---- Waiting. Handles are those of Windows, or imitated ones.

using Handle = intptr_t;
constexpr u32 WAIT_ABANDONED = 0x80, WAIT_EXPIRED = 0x102, WAIT_ALERTED = 0xC0, WAIT_BROKEN = 0xFFFFFFFF;
Handle newEvent(bool manual, bool set, const char16* name, int length, i32* error);
Handle newMutex(bool owned, const char16* name, int length, bool* made);
Handle newSemaphore(i32 count, i32 most, const char16* name, int length, i32* error);
Handle openNamed(int kind, const char16* name, int length, u32 rights, i32* error);  // 0 event, 1 mutex, 2 semaphore
bool setEvent(Handle handle);
bool resetEvent(Handle handle);
bool releaseMutex(Handle handle);
bool releaseSemaphore(Handle handle, i32 count, i32* before);
void close(Handle handle);
u32 wait(const Handle* handles, int count, bool all, i32 milliseconds);
void wake(Native* native);                 // ends a wait of that thread with WAIT_ALERTED

// ---- Failures of the processor in compiled code

enum class Fault { Memory, Other };
// The registers may be changed, and the program goes on with them when true is given.
void onFault(bool (*handler)(Registers& registers, Fault kind, u64 address));
// Lets the system find its way over compiled code when it looks for who takes an exception of code
// outside. A frame is this large, from where register 29 points to its caller.
struct FramedCode { u64 start; u32 size, frame; };
void describeCode(bool (*find)(u64 pc, FramedCode* out));

// ---- Libraries and calls into them

// Memory that code outside gives back or gets to keep.
void* allocateNative(size_t size);
void freeNative(void* at);
void* reallocateNative(void* at, size_t size);
void* loadLibrary(const char* name, std::string* why);
void* findSymbol(void* library, const char* name);
i32 lastError();
void setLastError(i32 error);
// Windows only: whether a function is x64 code, and what makes one of ours callable from there.
bool isForeign(const void* function);
void* foreignCall();                       // the system's way into x64 code
void* foreignReturn();

} // namespace sys
} // namespace clr
