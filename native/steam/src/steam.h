// What all of our Steam shares. A game finds these libraries where it would find those of Valve's
// client and talks to them the same way; what is true of the player comes from the app, which is
// signed in to Steam's own servers.
#pragma once
#define NOMINMAX
#include <winsock2.h>
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

using u8 = uint8_t;
using u16 = uint16_t;
using u32 = uint32_t;
using u64 = uint64_t;
using i32 = int32_t;
using i64 = int64_t;

// How Microsoft's compiler calls a member function.
#ifdef __i386__
#define THISCALL __attribute__((thiscall))
#else
#define THISCALL
#endif

// Something handed over by value of which only the size matters.
template <int size>
struct Bytes {
    u8 bytes[size];
};

// An address from a game, that fits wherever it is taken.
struct Any {
    void* p;
    template <class T>
    operator T*() const { return static_cast<T*>(p); }
};

// How things ended, as Steam counts.
enum Result : i32 { Ok = 1, Fail = 2, NoConnection = 3, FileNotFound = 9 };

// What Steam tells a game without being asked, and what it answers with.
enum Told : i32 {
    ServersDisconnected = 103,
    CallCompleted = 703,
    StatsReceived = 1101,
    AchievementStored = 1103,
    WriteDone = 1331,
    ReadDone = 1332,
    GamepadTextDismissed = 714,
    ScreenshotReady = 2301,
    ScreenshotRequested = 2302,
};

// Bytes of a message, put together or taken apart: whole numbers with the lowest byte first, and
// everything of no fixed length behind its length.
class Writer {
public:
    std::vector<u8> bytes;

    template <class T>
    Writer& put(T value) {
        const u8* from = reinterpret_cast<const u8*>(&value);
        bytes.insert(bytes.end(), from, from + sizeof(T));
        return *this;
    }
    Writer& blob(const void* data, size_t size) {
        put(u32(size));
        const u8* from = static_cast<const u8*>(data);
        bytes.insert(bytes.end(), from, from + size);
        return *this;
    }
    Writer& text(const char* text) { return blob(text ? text : "", text ? strlen(text) : 0); }
};

class Reader {
public:
    Reader(const u8* data, size_t size) : at_(data), left_(size) {}

    template <class T>
    T take() {
        T value{};
        if (left_ < sizeof(T)) return left_ = 0, value;
        memcpy(&value, at_, sizeof(T));
        skip(sizeof(T));
        return value;
    }
    std::vector<u8> blob() {
        const u32 size = length();
        std::vector<u8> data(at_, at_ + size);
        skip(size);
        return data;
    }
    std::string text() {
        const u32 size = length();
        std::string text(reinterpret_cast<const char*>(at_), size);
        skip(size);
        return text;
    }
    // How many things follow, for a list: never more than there are bytes left.
    u32 count() {
        const u32 count = take<u32>();
        return count > left_ ? u32(left_) : count;
    }
    const u8* rest() const { return at_; }
    size_t left() const { return left_; }

private:
    u32 length() {
        const u32 size = take<u32>();
        return size > left_ ? u32(left_) : size;
    }
    void skip(size_t size) { at_ += size, left_ -= size; }

    const u8* at_;
    size_t left_;
};

// Everything known is behind one lock. No call to the app is made while it is held.
class Locked {
public:
    Locked();
    ~Locked();
    Locked(const Locked&) = delete;
};

// A text a game may keep the address of for as long as it runs.
const char* keep(const std::string& text);
// Copies as much as there is room for, always with an end.
void copy(const std::string& text, char* into, int size);
// The texts Windows takes for paths.
std::wstring wide(const std::string& text);
std::string narrow(const wchar_t* text);

// --- layout.cpp: what a game calls through.

struct Version {
    const char* name;
    const char* part;
    struct {
        const void* const* table;
    } face;
};
const void* face(const char* version);
// A call that ours has no answer to. The app decides what follows from it.
void missed(int which);
void missed(const char* what);

// --- pipe.cpp: what waits to be told to the game.

bool openPipe(int pipe);
int newPipe();
bool closePipe(int pipe);
void tell(i32 id, const void* data, size_t size);
template <class T>
void tell(i32 id, const T& data) { tell(id, &data, sizeof data); }

u64 newCall();
void finish(u64 call, i32 id, bool failed, const void* data, size_t size);
template <class T>
u64 finished(i32 id, const T& data) {
    const u64 call = newCall();
    finish(call, id, false, &data, sizeof data);
    return call;
}
bool callDone(u64 call, bool* failed);
bool callResult(u64 call, void* into, int size, i32 id, bool* failed);

// --- channel.cpp: the way to the app.

enum Ask : u16 {
    SessionTicket = 1,
    WebApiTicket = 2,
    CancelTicket = 3,
    EncryptedTicket = 4,
    PlayersNow = 5,
    FindBoard = 6,
    BoardEntries = 7,
    BoardEntriesOf = 8,
    UploadScore = 9,
    Percentages = 10,
    StatsOf = 11,
};

bool connectApp();
// Asks without waiting: the answer comes as the result of the call that is given back.
u64 ask(Ask what, const Writer& body);
// Asks and waits, for what a game wants to know at once. Nothing when the app does not answer.
bool askNow(Ask what, const Writer& body, std::vector<u8>& answer);
void send(u8 kind, const Writer& body);

enum Sent : u8 {
    Hello = 1,
    Asked = 2,
    StatsToStore = 3,
    StatsToReset = 4,
    Missed = 5,
    WantedUser = 6,
    Presence = 7,
    WantedPicture = 8,
    Screen = 9,
};

// Something the app says of the world, taken over by the part it is about. The lock is held.
enum Section : u16 { Account = 1, Game = 2, Stats = 3, People = 4, Picture = 5, Board = 6, Entries = 7, Shares = 8, Sealed = 9, Workshop = 10, Others = 11, Typed = 12 };
void takeTyped(Reader& in);

// What the app is to show or do on the screen for a game. It does not wait for an answer.
enum Shown : u16 {
    ShowOverlay = 1,
    ShowUser = 2,
    ShowPage = 3,
    ShowStore = 4,
    ShowTextInput = 5,
    ShowKeyboard = 6,
    HideKeyboard = 7,
    ShowScreenshot = 8,
    ShowPixels = 9,
    ShowPicture = 10,
};
constexpr u32 MostOfAPicture = 12 << 20;
void show(Shown what, const std::string& text, const void* data = nullptr, u32 size = 0);

// What Steam Input tells of one action, laid out as the headers of Steamworks have it.
struct DigitalData {
    bool pressed;
    bool active;
};
#pragma pack(push, 1)
struct AnalogData {
    i32 mode;
    float x, y;
    bool active;
};
#pragma pack(pop)
struct MotionData {
    float values[10];
};
void takeAccount(Reader& in);
void takeGame(Reader& in);
void takeStats(Reader& in);
void takePeople(Reader& in);
void takePicture(Reader& in);
void takeBoard(Reader& in);
void takeEntries(Reader& in);
void takeShares(Reader& in);
void takeSealed(Reader& in);
void takeWorkshop(Reader& in);
void takeOthers(Reader& in);

// --- Who plays, and what.

struct AccountInfo {
    u64 id = 0;
    bool online = false;
    std::string name;
    std::string country;
    i64 clock = 0;  // Steam's time less ours, in seconds
    bool behindNat = false;
    int state = 0;
    bool cloud = false;
};
struct Addition {
    u32 id;
    std::string name;
    bool owned;
    bool installed;
};
struct GameInfo {
    u32 id = 0;
    i32 build = 0;
    std::string language;
    std::string languages;
    std::string folder;
    std::string saves;
    std::string data;
    std::string shown;  // the language Steam itself is shown in
    u64 owner = 0;
    u32 bought = 0;
    bool owned = false;
    bool freeWeekend = false;
    u64 room = 0;  // how much of Steam's cloud the game may fill
    std::vector<std::string> unsent;  // saves Steam does not have yet
    std::vector<Addition> additions;
    std::vector<u32> depots;
    std::vector<u32> others;  // what else the account owns
};
extern AccountInfo account;
extern GameInfo game;

// A picture's number and size, as GetImageSize tells them.
bool pictureSize(int picture, u32* width, u32* height);
bool pictureColours(int picture, u8* into, int size);
// Its number by name, or 0 while the app still has to fetch it.
int pictureFor(const std::string& name);
