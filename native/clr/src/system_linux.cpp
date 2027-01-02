#ifndef _WIN32
#include "system.h"

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <link.h>
#include <linux/futex.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/random.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>

#include <condition_variable>
#include <map>

namespace clr::sys {

namespace {

constexpr size_t CODE = 112ull << 20, NEAR = 400ull << 20, HEAP = 3000ull << 20, POOL = 512ull << 20;
u8* base;
thread_local Thread* own;
thread_local Native* ownNative;
bool (*faultHandler)(Registers&, Fault, u64);

int suspendSignal() { return SIGRTMIN + 6; }

void futexWait(std::atomic<i32>* word, i32 value) { syscall(SYS_futex, word, FUTEX_WAIT_PRIVATE, value, nullptr, nullptr, 0); }
void futexWake(std::atomic<i32>* word) { syscall(SYS_futex, word, FUTEX_WAKE_PRIVATE, 1 << 30, nullptr, nullptr, 0); }

} // namespace

struct Native {
    pid_t id;
    Registers registers;
    std::atomic<i32> stopped{0}, go{0};
    bool alerted = false;
};

bool reserveAll() {
    if (base) return true;
    void* const all = mmap(nullptr, CODE + NEAR + HEAP + POOL + (2 << 20), PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (all == MAP_FAILED) return false;
    base = reinterpret_cast<u8*>(alignUp(uintptr_t(all), 2 << 20));
    return true;
}
u8* codeStart() { return base; }
u8* codeEnd() { return base + CODE; }
u8* nearStart() { return base + CODE; }
u8* nearEnd() { return base + CODE + NEAR; }
u8* heapStart() { return base + CODE + NEAR; }
u8* heapEnd() { return base + CODE + NEAR + HEAP; }
u8* moreHeap(size_t) { return nullptr; }
u8* poolStart() { return heapEnd(); }
u8* poolEnd() { return heapEnd() + POOL; }
bool commit(u8* at, size_t size) { return mprotect(at, size, PROT_READ | PROT_WRITE | (at < codeEnd() ? PROT_EXEC : 0)) == 0; }
void giveBack(u8* at, size_t size) { madvise(at, size, MADV_DONTNEED); }
u8* pages(size_t size) {
    void* const at = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    return at == MAP_FAILED ? nullptr : static_cast<u8*>(at);
}
void freePages(u8* at, size_t size) { munmap(at, size); }
void flushCode(const void* at, size_t size) {
    char* const from = static_cast<char*>(const_cast<void*>(at));
    __builtin___clear_cache(from, from + size);
}

const u8* mapFile(const char* path, size_t* size) {
    const int file = open(path, O_RDONLY | O_CLOEXEC);
    if (file < 0) return nullptr;
    struct stat about;
    void* at = MAP_FAILED;
    if (!fstat(file, &about) && about.st_size > 0) at = mmap(nullptr, size_t(about.st_size), PROT_READ, MAP_PRIVATE, file, 0);
    ::close(file);
    if (at == MAP_FAILED) return nullptr;
    *size = size_t(about.st_size);
    return static_cast<const u8*>(at);
}
void unmapFile(const u8* at, size_t size) { munmap(const_cast<u8*>(at), size); }
bool exists(const char* path) {
    struct stat about;
    return !stat(path, &about) && S_ISREG(about.st_mode);
}
bool writeFile(const char* path, const void* data, size_t size) {
    const std::string next = std::string(path) + ".new";
    FILE* const file = fopen(next.c_str(), "wb");
    if (!file) return false;
    const bool good = fwrite(data, 1, size, file) == size;
    return !fclose(file) && good && !rename(next.c_str(), path);
}
void ownModule(const u8** start, size_t* size, std::string* path) {
    Dl_info about;
    if (!dladdr(reinterpret_cast<void*>(&ownModule), &about)) fatal("the engine does not know where it is");
    struct Search { u64 base; u64 end; } search{u64(uintptr_t(about.dli_fbase)), 0};
    dl_iterate_phdr([](dl_phdr_info* one, size_t, void* data) {
        auto* const to = static_cast<Search*>(data);
        u64 end = 0;
        bool ours = false;
        for (int n = 0; n < one->dlpi_phnum; n++) {
            const auto& part = one->dlpi_phdr[n];
            if (part.p_type != PT_LOAD) continue;
            const u64 from = one->dlpi_addr + part.p_vaddr;
            ours |= from <= to->base && to->base < from + part.p_memsz;
            end = std::max<u64>(end, from + part.p_memsz);
        }
        if (ours) to->end = end;
        return ours ? 1 : 0;
    }, &search);
    *start = static_cast<const u8*>(about.dli_fbase);
    *size = size_t(search.end - search.base);
    char whole[PATH_MAX];
    *path = realpath(about.dli_fname, whole) ? whole : about.dli_fname;
}
void* ownFunction(const char* name) { return dlsym(RTLD_DEFAULT, name); }
void random(u8* out, size_t size) {
    for (ssize_t got; size; out += got, size -= size_t(got)) if ((got = getrandom(out, size, 0)) < 0) got = 0;
}

Native* attachNative() {
    if (ownNative) return ownNative;
    auto* const native = new Native();
    native->id = pid_t(syscall(SYS_gettid));
    return ownNative = native;
}
void detachNative(Native* native) {
    if (ownNative == native) ownNative = nullptr;
    delete native;
}

struct Starting { void (*run)(void*); void* argument; };
bool start(void (*run)(void*), void* argument, size_t stack) {
    pthread_attr_t how;
    pthread_attr_init(&how);
    pthread_attr_setdetachstate(&how, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&how, stack < 256 << 10 ? 1 << 20 : stack);
    pthread_t thread;
    auto* const starting = new Starting{run, argument};
    const int failed = pthread_create(&thread, &how, [](void* from) -> void* {
        const Starting now = *static_cast<Starting*>(from);
        delete static_cast<Starting*>(from);
        now.run(now.argument);
        return nullptr;
    }, starting);
    pthread_attr_destroy(&how);
    if (failed) delete starting;
    return !failed;
}

void endThread() { pthread_exit(nullptr); }

void stackBounds(u8** low, u8** high) {
    pthread_attr_t how;
    void* at;
    size_t size;
    pthread_getattr_np(pthread_self(), &how);
    pthread_attr_getstack(&how, &at, &size);
    pthread_attr_destroy(&how);
    *low = static_cast<u8*>(at);
    *high = static_cast<u8*>(at) + size;
}

static void load(Registers& to, const ucontext_t& from) {
    memcpy(to.x, from.uc_mcontext.regs, sizeof(to.x));
    to.sp = from.uc_mcontext.sp;
    to.pc = from.uc_mcontext.pc;
    const auto* const vectors = reinterpret_cast<const fpsimd_context*>(from.uc_mcontext.__reserved);
    for (int n = 0; n < 16; n++) to.v[n] = vectors->head.magic == FPSIMD_MAGIC ? u64(vectors->vregs[n]) : 0;
}

static void onSuspend(int, siginfo_t*, void* context) {
    Native* const native = ownNative;
    if (!native) return;
    const int before = errno;
    const i32 turn = native->go.load();
    load(native->registers, *static_cast<ucontext_t*>(context));
    native->stopped.store(1);
    futexWake(&native->stopped);
    while (native->go.load() == turn) futexWait(&native->go, turn);
    errno = before;
}

bool suspend(Native* native, Registers* out) {
    static const bool ready = [] {
        struct sigaction action = {};
        action.sa_sigaction = onSuspend;
        action.sa_flags = SA_SIGINFO | SA_RESTART;
        sigfillset(&action.sa_mask);
        return !sigaction(suspendSignal(), &action, nullptr);
    }();
    if (!ready) return false;
    native->stopped.store(0);
    if (syscall(SYS_tgkill, getpid(), native->id, suspendSignal())) return false;
    while (!native->stopped.load()) futexWait(&native->stopped, 0);
    *out = native->registers;
    return true;
}
void resume(Native* native) {
    native->go.fetch_add(1);
    futexWake(&native->go);
}

u64 threadId() { return u64(syscall(SYS_gettid)); }
void yield() { sched_yield(); }
void sleep(u32 milliseconds) {
    timespec left{time_t(milliseconds / 1000), long(milliseconds % 1000) * 1000000};
    while (nanosleep(&left, &left) && errno == EINTR) {}
}
void nameThread(const char* name) { prctl(PR_SET_NAME, name, 0, 0, 0); }
void lowerPriority() {}
int cores() {
    const long count = sysconf(_SC_NPROCESSORS_ONLN);
    return count > 0 ? int(count) : 1;
}
Thread* current() { return own; }
void setCurrent(Thread* thread) { own = thread; }

u64 mostMemory() {
    rusage used{};
    getrusage(RUSAGE_SELF, &used);
    return u64(used.ru_maxrss) << 10;
}
u64 freeMemory() {
    u64 free = 0;
    if (FILE* const file = fopen("/proc/meminfo", "r")) {
        char line[128];
        while (fgets(line, sizeof(line), file)) if (sscanf(line, "MemAvailable: %lu", &free) == 1) break;
        fclose(file);
    }
    return free << 10;
}
void report(const char*) {}                 // no games run here
u64 ticks() {
    timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return u64(now.tv_sec) * 10000000 + u64(now.tv_nsec) / 100;
}
u64 clock() {
    timespec now;
    clock_gettime(CLOCK_REALTIME, &now);
    return (u64(now.tv_sec) + 11644473600ull) * 10000000 + u64(now.tv_nsec) / 100;
}
std::string currentLocale() { return ""; }
u32 codePage() { return 0; }
i64 zoneOffset(u64 at) {
    const time_t when = time_t(at / 10000000) - 11644473600ll;
    tm local;
    return localtime_r(&when, &local) ? i64(local.tm_gmtoff) * 10000000 : 0;
}

// ---- Events, mutexes and semaphores as Windows has them

namespace {

struct Waitable {
    int kind;  // 0 event, 1 mutex, 2 semaphore
    bool manual = false;
    i32 count = 0, most = 1;
    u64 owner = 0;
    int users = 1;
    std::u16string name;
};
constexpr intptr_t TAG = 0x4000000000000000;
std::mutex waitLock;
std::condition_variable waitChanged;
std::map<std::u16string, Waitable*> named;

Waitable* waitableOf(Handle handle) { return handle & TAG && handle > 0 ? reinterpret_cast<Waitable*>(handle & ~TAG) : nullptr; }
Handle handleOf(Waitable* waitable) { return intptr_t(waitable) | TAG; }

Handle made(Waitable* waitable, const char16* name, int length, bool* fresh) {
    *fresh = true;
    if (!name || length <= 0) return handleOf(waitable);
    waitable->name.assign(name, size_t(length));
    const std::lock_guard guard(waitLock);
    Waitable*& place = named[waitable->name];
    if (place) {
        *fresh = false;
        const bool fits = place->kind == waitable->kind;
        delete waitable;
        if (!fits) return 0;
        place->users++;
        return handleOf(place);
    }
    place = waitable;
    return handleOf(waitable);
}

bool ready(const Waitable* waitable, u64 thread) { return waitable->count > 0 || (waitable->kind == 1 && waitable->owner == thread); }
void take(Waitable* waitable, u64 thread) {
    if (waitable->kind == 1) {
        waitable->owner = thread;
        waitable->most++;  // how often it was taken
        waitable->count = 0;
    } else if (!waitable->manual) {
        waitable->count--;
    }
}

} // namespace

Handle newEvent(bool manual, bool set, const char16* name, int length, i32* error) {
    auto* const waitable = new Waitable{0, manual, set ? 1 : 0};
    bool fresh;
    const Handle handle = made(waitable, name, length, &fresh);
    if (error) *error = !handle ? 6 : fresh ? 0 : 183;
    return handle;
}
Handle newMutex(bool owned, const char16* name, int length, bool* fresh) {
    auto* const waitable = new Waitable{1, false, owned ? 0 : 1, owned ? 1 : 0, owned ? threadId() : 0};
    return made(waitable, name, length, fresh);
}
Handle newSemaphore(i32 count, i32 most, const char16* name, int length, i32* error) {
    auto* const waitable = new Waitable{2, false, count, most};
    bool fresh;
    const Handle handle = made(waitable, name, length, &fresh);
    if (error) *error = !handle ? 6 : fresh ? 0 : 183;
    return handle;
}
Handle openNamed(int kind, const char16* name, int length, u32, i32* error) {
    const std::lock_guard guard(waitLock);
    const auto found = named.find(std::u16string(name, size_t(length)));
    const bool good = found != named.end() && found->second->kind == kind;
    *error = good ? 0 : found == named.end() ? 2 : 6;
    if (!good) return 0;
    found->second->users++;
    return handleOf(found->second);
}
bool setEvent(Handle handle) {
    Waitable* const waitable = waitableOf(handle);
    if (!waitable) return false;
    const std::lock_guard guard(waitLock);
    waitable->count = 1;
    waitChanged.notify_all();
    return true;
}
bool resetEvent(Handle handle) {
    Waitable* const waitable = waitableOf(handle);
    if (!waitable) return false;
    const std::lock_guard guard(waitLock);
    waitable->count = 0;
    return true;
}
bool releaseMutex(Handle handle) {
    Waitable* const waitable = waitableOf(handle);
    if (!waitable) return false;
    const std::lock_guard guard(waitLock);
    if (waitable->owner != threadId()) return false;
    if (--waitable->most == 0) {
        waitable->owner = 0;
        waitable->count = 1;
        waitChanged.notify_all();
    }
    return true;
}
bool releaseSemaphore(Handle handle, i32 count, i32* before) {
    Waitable* const waitable = waitableOf(handle);
    if (!waitable) return false;
    const std::lock_guard guard(waitLock);
    if (before) *before = waitable->count;
    if (count <= 0 || waitable->count > waitable->most - count) return false;
    waitable->count += count;
    waitChanged.notify_all();
    return true;
}
void close(Handle handle) {
    Waitable* const waitable = waitableOf(handle);
    if (!waitable) {
        if (handle > 2) ::close(int(handle));
        return;
    }
    const std::lock_guard guard(waitLock);
    if (--waitable->users) return;
    if (!waitable->name.empty()) named.erase(waitable->name);
    delete waitable;
}
u32 wait(const Handle* handles, int count, bool all, i32 milliseconds) {
    std::unique_lock guard(waitLock);
    Native* const native = ownNative;
    const u64 thread = threadId();
    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(milliseconds < 0 ? 0 : milliseconds);
    for (;;) {
        int good = 0, first = -1;
        for (int n = 0; n < count; n++) {
            Waitable* const waitable = waitableOf(handles[n]);
            if (!waitable) return WAIT_BROKEN;
            if (!ready(waitable, thread)) continue;
            good++;
            if (first < 0) first = n;
        }
        if (all ? good == count : good > 0) {
            for (int n = 0; n < count; n++) if (all || n == first) take(waitableOf(handles[n]), thread);
            return u32(all ? 0 : first);
        }
        if (native && native->alerted) {
            native->alerted = false;
            return WAIT_ALERTED;
        }
        if (milliseconds < 0) waitChanged.wait(guard);
        else if (waitChanged.wait_until(guard, until) == std::cv_status::timeout && std::chrono::steady_clock::now() >= until) return WAIT_EXPIRED;
    }
}
void wake(Native* native) {
    const std::lock_guard guard(waitLock);
    native->alerted = true;
    waitChanged.notify_all();
}

// ---- The rest

static struct sigaction older[2];
static void onSignal(int signal, siginfo_t* about, void* context) {
    auto& machine = static_cast<ucontext_t*>(context)->uc_mcontext;
    Registers registers;
    load(registers, *static_cast<ucontext_t*>(context));
    if (faultHandler && faultHandler(registers, signal == SIGSEGV || signal == SIGBUS ? Fault::Memory : Fault::Other, u64(about->si_addr))) {
        memcpy(machine.regs, registers.x, sizeof(registers.x));
        machine.sp = registers.sp;
        machine.pc = registers.pc;
        return;
    }
    sigaction(signal, &older[signal == SIGBUS], nullptr);
}
void describeCode(bool (*)(u64, FramedCode*)) {}   // nobody walks over it here
std::string moduleAt(u64 address) {
    Dl_info found;
    if (!dladdr(reinterpret_cast<void*>(address), &found) || !found.dli_fname) return "";
    const char* const last = strrchr(found.dli_fname, '/');
    char offset[32];
    snprintf(offset, sizeof(offset), "+%llx", static_cast<unsigned long long>(address - u64(uintptr_t(found.dli_fbase))));
    return "(" + std::string(last ? last + 1 : found.dli_fname) + offset + ")";
}

void onFault(bool (*handler)(Registers&, Fault, u64)) {
    faultHandler = handler;
    struct sigaction action = {};
    action.sa_sigaction = onSignal;
    action.sa_flags = SA_SIGINFO | SA_NODEFER;
    sigemptyset(&action.sa_mask);
    sigaction(SIGSEGV, &action, &older[0]);
    sigaction(SIGBUS, &action, &older[1]);
}

void* allocateNative(size_t size) { return malloc(size ? size : 1); }
void freeNative(void* at) { free(at); }
void* reallocateNative(void* at, size_t size) { return realloc(at, size ? size : 1); }
void* loadLibrary(const char* name, std::string* why) {
    // By that name there is only a text for the linker.
    void* const library = dlopen(!strcmp(name, "libc") ? "libc.so.6" : *name ? name : nullptr, RTLD_LAZY);
    if (!library && why) *why = dlerror();
    return library;
}
void* findSymbol(void* library, const char* name) { return dlsym(library, name); }
i32 lastError() { return errno; }
void setLastError(i32 error) { errno = error; }
bool isForeign(const void*) { return false; }
void* foreignCall() { return nullptr; }
void* foreignReturn() { return nullptr; }

} // namespace clr::sys
#endif
