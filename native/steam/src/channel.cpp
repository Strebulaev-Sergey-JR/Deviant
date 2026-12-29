// The way to the app: a connection inside the phone, on an address and with a secret that the app
// gives to the game alone.
#include "steam.h"

#include <condition_variable>
#include <mutex>
#include <unordered_map>

namespace {

enum Received : u8 { Ready = 1, Tell = 2, Finish = 3, Answer = 4, Learn = 5 };

constexpr u32 Protocol = 1;
constexpr u32 LargestMessage = 64 << 20;
// The app says that it is ready even when Steam does not answer; this is for an app that hangs.
constexpr auto LongestWait = std::chrono::seconds(40);
constexpr auto LongestAnswer = std::chrono::seconds(12);

std::mutex gate;
std::condition_variable changed;
SOCKET line = INVALID_SOCKET;
bool ready = false;
bool broken = false;
u32 lastTurn = 0;
std::unordered_map<u32, std::vector<u8>> answers;
std::vector<u32> waiting;
std::mutex sending;

bool sendAll(const u8* data, size_t size) {
    while (size) {
        const int sent = ::send(line, reinterpret_cast<const char*>(data), int(size), 0);
        if (sent <= 0) return false;
        data += sent;
        size -= size_t(sent);
    }
    return true;
}

bool receiveAll(u8* data, size_t size) {
    while (size) {
        const int count = recv(line, reinterpret_cast<char*>(data), int(size), 0);
        if (count <= 0) return false;
        data += count;
        size -= size_t(count);
    }
    return true;
}

void learn(Reader& in) {
    const u16 section = in.take<u16>();
    Locked lock;
    switch (section) {
        case Account: return takeAccount(in);
        case Game: return takeGame(in);
        case Stats: return takeStats(in);
        case People: return takePeople(in);
        case Picture: return takePicture(in);
        case Board: return takeBoard(in);
        case Entries: return takeEntries(in);
        case Shares: return takeShares(in);
        case Sealed: return takeSealed(in);
        case Workshop: return takeWorkshop(in);
        case Others: return takeOthers(in);
        case OneLobby: return takeLobby(in);
        case FoundLobbies: return takeFound(in);
        case Said: return takeSaid(in);
    }
}

void handle(const std::vector<u8>& message) {
    Reader in(message.data(), message.size());
    switch (in.take<u8>()) {
        case Ready: {
            std::lock_guard hold(gate);
            ready = true;
            changed.notify_all();
            break;
        }
        case Tell: {
            const i32 id = in.take<i32>();
            tell(id, in.rest(), in.left());
            break;
        }
        case Finish: {
            const u64 call = in.take<u64>();
            const i32 id = in.take<i32>();
            const bool failed = in.take<u8>();
            finish(call, id, failed, in.rest(), in.left());
            break;
        }
        case Answer: {
            const u32 turn = in.take<u32>();
            std::lock_guard hold(gate);
            for (size_t n = 0; n < waiting.size(); n++) {
                if (waiting[n] != turn) continue;
                waiting.erase(waiting.begin() + n);
                answers[turn].assign(in.rest(), in.rest() + in.left());
                changed.notify_all();
                break;
            }
            break;
        }
        case Learn:
            learn(in);
            break;
    }
}

DWORD WINAPI listen(void*) {
    std::vector<u8> message;
    u32 size = 0;
    while (receiveAll(reinterpret_cast<u8*>(&size), sizeof size) && size && size <= LargestMessage) {
        message.resize(size);
        if (!receiveAll(message.data(), size)) break;
        handle(message);
        // One large picture is no reason to keep as much for ever.
        if (message.capacity() > 1 << 16) std::vector<u8>().swap(message);
    }
    {
        std::lock_guard hold(gate);
        broken = true;
        changed.notify_all();
    }
    bool wasOnline;
    {
        Locked lock;
        wasOnline = account.online;
        account.online = false;
    }
    if (wasOnline) tell(ServersDisconnected, i32(NoConnection));
    return 0;
}

// "port:secret", for a game started by the app and for whatever that game starts.
SOCKET reach(std::string& secret) {
    char given[256];
    const DWORD length = GetEnvironmentVariableA("GAMEDECK_STEAM", given, sizeof given);
    char* colon = length && length < sizeof given ? strchr(given, ':') : nullptr;
    if (!colon) return INVALID_SOCKET;
    secret = colon + 1;
    WSADATA data;
    if (WSAStartup(MAKEWORD(2, 2), &data)) return INVALID_SOCKET;
    const SOCKET made = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (made == INVALID_SOCKET) return made;
    sockaddr_in to{};
    to.sin_family = AF_INET;
    to.sin_port = htons(u16(atoi(given)));
    to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(made, reinterpret_cast<sockaddr*>(&to), sizeof to)) return closesocket(made), INVALID_SOCKET;
    // Questions are short and somebody waits for each.
    const BOOL now = TRUE;
    setsockopt(made, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&now), sizeof now);
    // What a game starts must not hold on to this end of the line.
    SetHandleInformation(HANDLE(made), HANDLE_FLAG_INHERIT, 0);
    return made;
}

}  // namespace

bool connectApp() {
    static std::mutex once;
    static bool tried = false;
    std::lock_guard only(once);
    if (!tried) {
        tried = true;
        std::string secret;
        line = reach(secret);
        if (line == INVALID_SOCKET) return false;
        char id[16] = "";
        GetEnvironmentVariableA("SteamAppId", id, sizeof id);
        send(Hello, Writer().put(Protocol).text(secret.c_str()).put(u32(strtoul(id, nullptr, 10))).put(u32(GetCurrentProcessId())));
        const HANDLE thread = CreateThread(nullptr, 1 << 18, listen, nullptr, 0, nullptr);
        if (!thread) return false;
        CloseHandle(thread);
    }
    std::unique_lock hold(gate);
    changed.wait_for(hold, LongestWait, [] { return ready || broken; });
    return ready && !broken;
}

void send(u8 kind, const Writer& body) {
    Writer message;
    message.put(u32(body.bytes.size() + 1)).put(kind);
    message.bytes.insert(message.bytes.end(), body.bytes.begin(), body.bytes.end());
    std::lock_guard hold(sending);
    if (line != INVALID_SOCKET) sendAll(message.bytes.data(), message.bytes.size());
}

static void send(Ask what, u64 call, u32 turn, const Writer& body) {
    Writer question;
    question.put(u16(what)).put(call).put(turn);
    question.bytes.insert(question.bytes.end(), body.bytes.begin(), body.bytes.end());
    send(Asked, question);
}

u64 ask(Ask what, const Writer& body) {
    {
        std::lock_guard hold(gate);
        if (!ready || broken) return 0;
    }
    const u64 call = newCall();
    send(what, call, 0, body);
    return call;
}

bool askNow(Ask what, const Writer& body, std::vector<u8>& answer) {
    std::unique_lock hold(gate);
    if (!ready || broken) return false;
    const u32 turn = ++lastTurn;
    waiting.push_back(turn);
    hold.unlock();
    send(what, 0, turn, body);
    hold.lock();
    changed.wait_for(hold, LongestAnswer, [&] { return broken || answers.contains(turn); });
    std::erase(waiting, turn);
    const auto found = answers.find(turn);
    if (found == answers.end()) return false;
    answer = std::move(found->second);
    answers.erase(found);
    return true;
}
