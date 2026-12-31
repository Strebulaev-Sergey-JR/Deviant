// For a while only: locks as the engine takes them, without the engine.
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <thread>
#include <windows.h>

int main(int, char** argv) {
    static std::mutex mutex;
    static std::condition_variable freed;
    static int owner, wanted, shared;
    static CRITICAL_SECTION section;
    static SRWLOCK srw = SRWLOCK_INIT;
    InitializeCriticalSection(&section);
    const char* how = argv[1];
    std::thread all[4];
    for (int t = 0; t < 4; t++) all[t] = std::thread([how, t] {
        for (int i = 0; i < 20000; i++) {
            if (!strcmp(how, "mutex")) { mutex.lock(); shared++; mutex.unlock(); }
            else if (!strcmp(how, "srw")) { AcquireSRWLockExclusive(&srw); shared++; ReleaseSRWLockExclusive(&srw); }
            else if (!strcmp(how, "section")) { EnterCriticalSection(&section); shared++; LeaveCriticalSection(&section); }
            else {
                { std::unique_lock guard(mutex); while (owner) { wanted++; freed.wait(guard); wanted--; } owner = t + 1; }
                shared++;
                { std::lock_guard guard(mutex); owner = 0; if (wanted) freed.notify_one(); }
            }
        }
    });
    static volatile LONG ended;
    std::thread([how] {
        Sleep(8000);
        printf("stuck %s: shared %d owner %d wanted %d\n", how, shared, owner, wanted);
        fflush(stdout);
        ExitProcess(3);
    }).detach();
    for (auto& one : all) one.join();
    printf("done %d\n", shared);
}
