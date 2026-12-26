// Runs the passes of the comparison inside the app, where a player's Wine and translator are, and
// writes down what they say. One that does not come to its end is worse than any number, so these are
// counted, and what they said last is told.
// Usage: passes compare | passes level | passes endure|leave MINUTES AT_ONCE ours|theirs
#include <windows.h>
#include <psapi.h>
#include <tlhelp32.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

static FILE* out;
static CRITICAL_SECTION lock;
static volatile LONG begun, ended, stoodStill, hungAtTheEnd, brokenOff;

static void say(const std::string& text) {
    EnterCriticalSection(&lock);
    fprintf(out, "%s\n", text.c_str());
    fflush(out);
    LeaveCriticalSection(&lock);
}

static std::string contents(const std::string& path) {
    std::string text;
    if (FILE* const file = fopen(path.c_str(), "rb")) {
        char room[4096];
        for (size_t got; (got = fread(room, 1, sizeof(room), file)) > 0;) text.append(room, got);
        fclose(file);
    }
    return text;
}

struct Library { uint64_t at, size; std::string name; };

static std::string placeOf(const std::vector<Library>& all, uint64_t at) {
    char text[80];
    for (const Library& one : all) {
        if (at - one.at >= one.size) continue;
        snprintf(text, sizeof(text), "+%llx", static_cast<unsigned long long>(at - one.at));
        return one.name + text;
    }
    snprintf(text, sizeof(text), "%llx", static_cast<unsigned long long>(at));
    return text;
}

// Where each thread of a program that stands still is, a few times, and what its stack leads back to.
// The engine's own numbers and the stacks go to a file, to be read with the engine's symbols.
static void show(HANDLE process, DWORD id, const std::string& name) {
    std::vector<Library> libraries;
    HMODULE all[512];
    DWORD needed = 0;
    if (K32EnumProcessModules(process, all, sizeof(all), &needed)) for (DWORD n = 0; n < needed / sizeof(HMODULE) && n < 512; n++) {
        char called[260] = "";
        MODULEINFO about{};
        K32GetModuleBaseNameA(process, all[n], called, sizeof(called));
        if (K32GetModuleInformation(process, all[n], &about, sizeof(about))) libraries.push_back({uint64_t(about.lpBaseOfDll), about.SizeOfImage, called});
    }
    FILE* const dump = fopen(("dump-" + name + ".bin").c_str(), "wb");
    const auto keep = [&](uint64_t from, uint64_t to) {
        std::vector<char> room(to - from);
        SIZE_T got = 0;
        for (uint64_t at = 0; at < room.size(); at += 4096) ReadProcessMemory(process, reinterpret_cast<void*>(from + at), room.data() + at, std::min<size_t>(4096, room.size() - at), &got);
        const uint64_t head[2] = {from, room.size()};
        if (dump) fwrite(head, sizeof(head), 1, dump), fwrite(room.data(), 1, room.size(), dump);
        return room;
    };
    for (const Library& one : libraries) {
        if (one.name.find("mono") == std::string::npos) continue;
        say("engine at " + placeOf({}, one.at));
        for (uint64_t at = one.at; at < one.at + one.size;) {
            MEMORY_BASIC_INFORMATION about{};
            if (!VirtualQueryEx(process, reinterpret_cast<void*>(at), &about, sizeof(about))) break;
            const uint64_t end = uint64_t(about.BaseAddress) + about.RegionSize;
            if (about.State == MEM_COMMIT && (about.Protect & (PAGE_READWRITE | PAGE_WRITECOPY))) keep(at, std::min(end, one.at + one.size));
            at = end;
        }
    }
    for (int look = 0; look < 4; look++) {
        const HANDLE list = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
        THREADENTRY32 one{};
        one.dwSize = sizeof(one);
        for (BOOL more = Thread32First(list, &one); more; more = Thread32Next(list, &one)) {
            if (one.th32OwnerProcessID != id) continue;
            const HANDLE thread = OpenThread(THREAD_ALL_ACCESS, FALSE, one.th32ThreadID);
            if (!thread) { say("thread " + std::to_string(one.th32ThreadID) + " cannot be opened: " + std::to_string(GetLastError())); continue; }
            FILETIME made, over, inside, outside;
            GetThreadTimes(thread, &made, &over, &inside, &outside);
            CONTEXT c;
            c.ContextFlags = CONTEXT_FULL;
            const DWORD held = SuspendThread(thread);
            const BOOL known = GetThreadContext(thread, &c);
            char line[700];
            snprintf(line, sizeof(line), "look %d thread %lu stopped %ld known %d ran %llu ms at %s sp %llx ax %llx bx %llx cx %llx dx %llx si %llx di %llx bp %llx r8 %llx r9 %llx r10 %llx r11 %llx r12 %llx r13 %llx r14 %llx r15 %llx", look, one.th32ThreadID,
                long(held), known, (*reinterpret_cast<unsigned long long*>(&inside) + *reinterpret_cast<unsigned long long*>(&outside)) / 10000, placeOf(libraries, c.Rip).c_str(), c.Rsp, c.Rax, c.Rbx, c.Rcx, c.Rdx,
                c.Rsi, c.Rdi, c.Rbp, c.R8, c.R9, c.R10, c.R11, c.R12, c.R13, c.R14, c.R15);
            say(line);
            if (!look && known) {
                MEMORY_BASIC_INFORMATION about{};
                VirtualQueryEx(process, reinterpret_cast<void*>(c.Rsp), &about, sizeof(about));
                const uint64_t end = std::min(uint64_t(about.BaseAddress) + about.RegionSize, uint64_t(c.Rsp) + (256 << 10));
                const std::vector<char> stack = end > c.Rsp ? keep(c.Rsp & ~7ull, end) : std::vector<char>();
                std::string back = "  back:";
                int count = 0;
                for (size_t at = 0; at + 8 <= stack.size() && count < 60; at += 8) {
                    uint64_t value;
                    memcpy(&value, stack.data() + at, 8);
                    const std::string place = placeOf(libraries, value);
                    if (place.find('+') != place.npos) back += " " + place, count++;
                }
                say(back);
            }
            ResumeThread(thread);
            CloseHandle(thread);
        }
        CloseHandle(list);
        Sleep(300);
    }
    if (dump) fclose(dump);
}

// Returns whether the program ended by itself in this time.
// Another translator may not let go of a thread that is looked at.
static bool looks = true;

static bool runs(std::string line, const std::string& log, DWORD most, const std::string& name = "") {
    SECURITY_ATTRIBUTES shared{sizeof(shared), nullptr, TRUE};
    // Every program that is started meanwhile would get the file as well, and hold it for as long as it runs.
    static CRITICAL_SECTION starting;
    static const bool ready = (InitializeCriticalSection(&starting), true);
    if (ready) EnterCriticalSection(&starting);
    const HANDLE file = CreateFileA(log.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &shared, CREATE_ALWAYS, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) say("== no log of its own: " + log + " " + std::to_string(GetLastError()));
    STARTUPINFOA how{};
    how.cb = sizeof(how);
    how.dwFlags = STARTF_USESTDHANDLES;
    how.hStdOutput = how.hStdError = file;
    PROCESS_INFORMATION made{};
    bool over = false;
    if (CreateProcessA(nullptr, line.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &how, &made)) {
        CloseHandle(file);
        LeaveCriticalSection(&starting);
        over = WaitForSingleObject(made.hProcess, most) == WAIT_OBJECT_0;
        if (!over) {
            say("== what stands: " + name);
            if (!name.empty() && looks) show(made.hProcess, made.dwProcessId, name);
            // One whose first thread is only stopped, with nobody left to let it go on, ends now.
            const DWORD held = ResumeThread(made.hThread);
            const bool then = WaitForSingleObject(made.hProcess, 5000) == WAIT_OBJECT_0;
            say("its first thread was stopped " + std::to_string(int(held)) + " times, and once let go on it " + (then ? "ended" : "did not end"));
            if (!then) {
                TerminateProcess(made.hProcess, 9);
                // As long as it is there it holds the file that the next pass of this lane writes to.
                WaitForSingleObject(made.hProcess, 20000);
            }
        }
        CloseHandle(made.hThread);
        CloseHandle(made.hProcess);
    } else {
        say("cannot start " + line + ": " + std::to_string(GetLastError()));
        CloseHandle(file);
        LeaveCriticalSection(&starting);
    }
    return over;
}

// Several at once share the processor, and a phone's would be slower still.
constexpr DWORD LONGEST = 200000;

static void pass(const std::string& name, const char* engine, const char* what, bool steps, const std::string& log, bool numbers, DWORD longest = LONGEST) {
    InterlockedIncrement(&begun);
    const DWORD start = GetTickCount();
    const bool over = runs(std::string("run.exe ./") + engine + "/mono-2.0-bdwgc.dll managed managed/Bench.dll " + what + (steps ? " steps" : "") + (!strncmp(what, "Leave", 5) ? " leave" : ""), log, longest, name);
    const std::string text = contents(log);
    const bool done = text.find("\nover") != std::string::npos;
    for (size_t at = 0; (at = text.find("lost ", at)) != text.npos; at++) say("== " + name + " " + text.substr(at, text.find_first_of("\r\n", at) - at));
    if (over && done) {
        InterlockedIncrement(&ended);
        say("ended " + name + " " + what + " in " + std::to_string((GetTickCount() - start) / 1000) + " s");
        for (size_t at = 0; numbers && at < text.size();) {
            size_t to = text.find('\n', at);
            if (to == text.npos) to = text.size();
            std::string line = text.substr(at, to - at);
            while (!line.empty() && line.back() == '\r') line.pop_back();
            for (const char* const kind : {"start ", "turn ", "frames ", "large ", "paced ", "memory "})
                if (!line.compare(0, strlen(kind), kind)) say("result " + name + " " + what + " " + line);
            at = to + 1;
        }
        return;
    }
    InterlockedIncrement(over ? &brokenOff : done ? &hungAtTheEnd : &stoodStill);
    say(std::string(over ? "== broken off: " : done ? "== hung at its end: " : "== stood still: ") + name + " " + what + "\n" + (text.size() > 4000 ? text.substr(text.size() - 4000) : text) + "\n==");
}

int main(int count, char** all) {
    char own[1024];
    GetModuleFileNameA(nullptr, own, sizeof(own));
    *strrchr(own, '\\') = 0;
    SetCurrentDirectoryA(own);
    InitializeCriticalSection(&lock);
    out = fopen("C:\\gamedeck-test.log", "w");
    if (count < 2 || !out) return 2;
    const std::string what = all[1];
    say("it begins: " + what);
    if ((what == "endure" || what.compare(0, 5, "leave") == 0) && count > 4) {
        const DWORD from = GetTickCount(), most = DWORD(atoi(all[2])) * 60000;
        const char* const engine = all[4];
        const bool leave = what != "endure", always = what != "leave" && leave;
        looks = what != "leave-steps-blind";
        std::vector<std::thread> lanes;
        for (int n = 1; n <= atoi(all[3]); n++) lanes.emplace_back([=] {
            for (int round = 1; GetTickCount() - from < most; round++) pass(std::to_string(n) + "-" + std::to_string(round) + (round % 2 ? "" : "-in-steps"), engine, leave ? (always && round & 2 ? "LeaveReady" : "Leave") : "Bench", round % 2 == 0, "lane" + std::to_string(n) + ".log", false, leave ? 30000 : LONGEST);
        });
        for (std::thread& one : lanes) one.join();
    } else {
        const bool everything = what == "compare";
        if (everything) {
            // What our engine compiles while a game downloads is there at its start.
            CreateDirectoryA("store", nullptr);
            runs("clr-prepare.exe ./ours/mono-2.0-bdwgc.dll managed run.exe store", "prepare.log", LONGEST);
            const std::string verdict = contents("store/verdict");
            say("the check says: " + verdict);
            if (verdict.compare(0, 3, "yes")) InterlockedIncrement(&brokenOff);
        }
        for (int round = 0; round < 3; round++) {
            for (const char* const engine : {"theirs", "ours"}) for (const bool steps : {false, true}) {
                const std::string name = engine + std::string(steps ? "-in-steps" : "");
                if (everything) pass(name, engine, "Bench", steps, "pass.log", true);
                pass(name, engine, "Level", steps, "pass.log", true);
            }
            if (!everything) continue;
            SetEnvironmentVariableA("CLR_STORE", "store");
            pass("ours-prepared", "ours", "Bench", false, "pass.log", true);
            SetEnvironmentVariableA("CLR_STORE", nullptr);
        }
    }
    say("passes begun " + std::to_string(begun) + ", ended " + std::to_string(ended) + ", stood still " + std::to_string(stoodStill) + ", hung at their end " + std::to_string(hungAtTheEnd) + ", broken off " + std::to_string(brokenOff));
}
