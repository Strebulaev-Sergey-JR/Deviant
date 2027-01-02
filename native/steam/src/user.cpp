// Who plays: the account, its tickets, and what a game may ask of the machine.
#include "calls.h"

#include <cstdio>
#include <ctime>
#include <mutex>
#include <unordered_map>
#include <unordered_set>

AccountInfo account;
GameInfo game;

namespace {

std::recursive_mutex everything;
std::vector<u8> sealed;
std::atomic<int> lastTicket = 0;

struct Image {
    u32 width, height;
    std::vector<u8> colours;
};
std::unordered_map<int, Image> pictures;
std::unordered_map<std::string, int> pictureNames;

const ULONGLONG started = GetTickCount64();

}  // namespace

Locked::Locked() { everything.lock(); }
Locked::~Locked() { everything.unlock(); }

const char* keep(const std::string& text) {
    static std::unordered_set<std::string> kept;
    Locked lock;
    return kept.insert(text).first->c_str();
}

void copy(const std::string& text, char* into, int size) {
    if (into && size > 0) snprintf(into, size_t(size), "%s", text.c_str());
}

std::wstring wide(const std::string& text) {
    std::wstring made(size_t(MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0)), 0);
    MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), made.data(), int(made.size()));
    return made;
}

std::string narrow(const wchar_t* text) {
    const int length = int(wcslen(text));
    std::string made(size_t(WideCharToMultiByte(CP_UTF8, 0, text, length, nullptr, 0, nullptr, nullptr)), 0);
    WideCharToMultiByte(CP_UTF8, 0, text, length, made.data(), int(made.size()), nullptr, nullptr);
    return made;
}

void takeAccount(Reader& in) {
    account.id = in.take<u64>();
    account.online = in.take<u8>();
    account.name = in.text();
    account.country = in.text();
    account.clock = in.take<i64>() - i64(time(nullptr));
    account.state = in.take<i32>();
    account.behindNat = in.take<u8>();
    account.cloud = in.take<u8>();
}

void takePicture(Reader& in) {
    const int number = in.take<i32>();
    const std::string name = in.text();
    Image image{in.take<u32>(), in.take<u32>(), {}};
    image.colours = in.blob();
    if (!image.width || image.colours.size() / image.width / 4 < image.height) return;
    pictures[number] = std::move(image);
    pictureNames[name] = number;
}

int pictureFor(const std::string& name) {
    {
        Locked lock;
        const auto [found, first] = pictureNames.try_emplace(name, 0);
        // Asked for once: the game hears of it when it is there.
        if (!first) return found->second;
    }
    send(WantedPicture, Writer().text(name.c_str()));
    return 0;
}

bool pictureSize(int picture, u32* width, u32* height) {
    Locked lock;
    const auto found = pictures.find(picture);
    if (found == pictures.end() || !width || !height) return false;
    *width = found->second.width;
    *height = found->second.height;
    return true;
}

bool pictureColours(int picture, u8* into, int size) {
    Locked lock;
    const auto found = pictures.find(picture);
    if (found == pictures.end() || !into || size < 0) return false;
    const size_t bytes = size_t(found->second.width) * found->second.height * 4;
    if (size_t(size) < bytes) return false;
    memcpy(into, found->second.colours.data(), bytes);
    return true;
}

void takeSealed(Reader& in) { sealed = in.blob(); }

// --- User

int User::GetHSteamUser() { return 1; }
bool User::BLoggedOn() {
    Locked lock;
    return account.online;
}
bool User::BConnected() { return BLoggedOn(); }
u64 User::GetSteamID() {
    Locked lock;
    return account.id;
}

bool User::GetUserDataFolder(char* into, int size) {
    Locked lock;
    if (game.data.empty() || size_t(size) <= game.data.size()) return false;
    CreateDirectoryW(wide(game.data).c_str(), nullptr);
    copy(game.data, into, size);
    return true;
}

// Nobody speaks through Steam here: "not recording".
int User::GetAvailableVoice(u32* packed, u32* raw) {
    if (packed) *packed = 0;
    if (raw) *raw = 0;
    return 2;
}
int User::GetAvailableVoice(u32* packed, u32* raw, int) { return GetAvailableVoice(packed, raw); }
int User::GetVoice(u8, void*, int, u32* written, u8, void*, int, u32* rawWritten) {
    if (written) *written = 0;
    if (rawWritten) *rawWritten = 0;
    return 2;
}
int User::GetVoice(u8 packed, void* into, int size, u32* written, u8 raw, void* rawInto, int rawSize, u32* rawWritten, int) {
    return GetVoice(packed, into, size, written, raw, rawInto, rawSize, rawWritten);
}
int User::GetVoiceOptimalSampleRate() { return 24000; }

// The game sends the ticket on at once, so this waits for Steam to have given it.
int User::GetAuthSessionTicket(void* into, int size, u32* written) {
    if (written) *written = 0;
    const int number = ++lastTicket;
    std::vector<u8> answer;
    if (!into || !askNow(SessionTicket, Writer().put(i32(number)), answer) || answer.empty()) return 0;
    if (size < 0 || size_t(size) < answer.size()) {
        CancelAuthTicket(number);
        return 0;
    }
    memcpy(into, answer.data(), answer.size());
    if (written) *written = u32(answer.size());
    return number;
}
int User::GetAuthSessionTicket(void* into, int size, u32* written, const void*) {
    return GetAuthSessionTicket(into, size, written);
}

int User::GetAuthTicketForWebApi(const char* service) {
    const int number = ++lastTicket;
    return ask(WebApiTicket, Writer().put(i32(number)).text(service)) ? number : 0;
}

void User::CancelAuthTicket(int ticket) { ask(CancelTicket, Writer().put(i32(ticket))); }

bool User::BIsBehindNAT() {
    Locked lock;
    return account.behindNat;
}

u64 User::RequestEncryptedAppTicket(const void* data, int size) {
    return ask(EncryptedTicket, Writer().blob(data ? data : "", data && size > 0 ? size_t(size) : 0));
}

bool User::GetEncryptedAppTicket(void* into, int size, u32* written) {
    Locked lock;
    if (written) *written = u32(sealed.size());
    if (sealed.empty() || !into || size < 0 || size_t(size) < sealed.size()) return false;
    memcpy(into, sealed.data(), sealed.size());
    return true;
}

// Steam does not tell the app, and a game may give something for it.
static bool untold(std::atomic<bool>& said, const char* what) {
    if (!said.exchange(true)) missed(what);
    return false;
}

bool User::BIsPhoneVerified() {
    static std::atomic<bool> said;
    return untold(said, "User::BIsPhoneVerified");
}
bool User::BIsTwoFactorEnabled() {
    static std::atomic<bool> said;
    return untold(said, "User::BIsTwoFactorEnabled");
}

// --- Utils

int Utils::GetSecondsSinceAppActive() { return int((GetTickCount64() - started) / 1000); }
int Utils::GetSecondsSinceComputerActive() {
    LASTINPUTINFO last{sizeof last, 0};
    return GetLastInputInfo(&last) ? int((GetTickCount() - last.dwTime) / 1000) : 0;
}
int Utils::GetConnectedUniverse() { return 1; }
int Utils::GetServerRealTime() {
    Locked lock;
    return int(time(nullptr) + account.clock);
}
const char* Utils::GetIPCountry() {
    Locked lock;
    return keep(account.country);
}
bool Utils::GetImageSize(int picture, u32* width, u32* height) { return pictureSize(picture, width, height); }
bool Utils::GetImageRGBA(int picture, u8* into, int size) { return pictureColours(picture, into, size); }
int Utils::GetCurrentBatteryPower() {
    SYSTEM_POWER_STATUS power;
    // 255 is what Steam says of a machine on the mains.
    return GetSystemPowerStatus(&power) && !power.ACLineStatus ? power.BatteryLifePercent : 255;
}
int Utils::GetAppID() {
    Locked lock;
    return int(game.id);
}
bool Utils::IsAPICallCompleted(u64 call, bool* failed) { return callDone(call, failed); }
int Utils::GetAPICallFailureReason(u64 call) {
    bool failed = false;
    // "None", and "the network failed".
    return callDone(call, &failed) && failed ? 1 : -1;
}
bool Utils::GetAPICallResult(u64 call, void* into, int size, int id, bool* failed) {
    return callResult(call, into, size, id, failed);
}
int Utils::GetIPCCallCount() { return 0; }
const char* Utils::GetSteamUILanguage() {
    Locked lock;
    return keep(game.shown);
}

// There are no words to filter by, and a game is told so: the text comes back as it was.
bool Utils::InitFilterText() { return false; }
bool Utils::InitFilterText(int) { return false; }
int Utils::FilterText(char* into, int size, const char* text, u8) {
    copy(text ? text : "", into, size);
    return 0;
}
int Utils::FilterText(int, u64, const char* text, char* into, int size) { return FilterText(into, size, text, 0); }

// --- What Steam calls its network, of which a phone has none of its own.

// Millionths of a second from no point in particular, but never near nothing.
u64 NetworkingUtils::GetLocalTimestamp() {
    LARGE_INTEGER now, rate;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&rate);
    constexpr u64 Day = 86400ull * 1000000;
    return Day + u64(now.QuadPart / rate.QuadPart) * 1000000 + u64(now.QuadPart % rate.QuadPart) * 1000000 / u64(rate.QuadPart);
}

static std::atomic<bool> hooked = false;
void Screenshots::HookScreenshots(u8 on) { hooked = on; }
// The picture is the app's to take, unless the game wants to hand it over itself.
void Screenshots::TriggerScreenshot() {
    if (hooked) tell(ScreenshotRequested, u8(0));
    else show(ShowScreenshot, "");
}
static u32 ready() {
    static std::atomic<u32> last = 0;
    const struct {
        u32 handle;
        i32 outcome;
    } told{++last, Ok};
    tell(ScreenshotReady, told);
    return told.handle;
}
u32 Screenshots::WriteScreenshot(const void* pixels, u32 size, int width, int height) {
    if (!pixels || width <= 0 || height <= 0 || width > 8192 || height > 8192 || size < u32(width) * u32(height) * 3 || size > MostOfAPicture)
        return 0;
    show(ShowPixels, std::to_string(width) + " " + std::to_string(height), pixels, u32(width) * u32(height) * 3);
    return ready();
}
u32 Screenshots::AddScreenshotToLibrary(const char* path, const char*, int, int) {
    if (!path) return 0;
    HANDLE file = CreateFileW(wide(path).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) return 0;
    const DWORD size = GetFileSize(file, nullptr);
    std::vector<u8> bytes(size && size <= MostOfAPicture ? size : 0);
    DWORD read = 0;
    const bool done = !bytes.empty() && ReadFile(file, bytes.data(), size, &read, nullptr) && read == size;
    CloseHandle(file);
    if (!done) return 0;
    show(ShowPicture, "", bytes.data(), size);
    return ready();
}

// --- What the app shows over the game for it: Steam's window of a PC.

void show(Shown what, const std::string& text, const void* data, u32 size) {
    send(Screen, Writer().put(u16(what)).text(text.c_str()).blob(data, size));
}

namespace {
std::string typed;
}

void takeTyped(Reader& in) {
    const bool submitted = in.take<u8>();
    typed = in.text();
    const struct {
        u8 submitted;
        u32 length;
        u32 app;
    } told{submitted, submitted ? u32(typed.size() + 1) : 0, game.id};
    tell(GamepadTextDismissed, told);
}

static bool ask(const char* description, const char* existing, u32 most, bool secret) {
    std::string said = std::to_string(most) + "\n" + (secret ? "1" : "0") + "\n" + (description ? description : "") + "\n" + (existing ? existing : "");
    show(ShowTextInput, said);
    return true;
}
bool Utils::ShowGamepadTextInput(int mode, int, const char* description, u32 most) { return ask(description, "", most, mode == 1); }
bool Utils::ShowGamepadTextInput(int mode, int, const char* description, u32 most, const char* existing) {
    return ask(description, existing, most, mode == 1);
}
u32 Utils::GetEnteredGamepadTextLength() {
    Locked lock;
    return u32(typed.size() + 1);
}
bool Utils::GetEnteredGamepadTextInput(char* into, u32 size) {
    if (!into || !size) return false;
    Locked lock;
    copy(typed, into, int(size));
    return true;
}
bool Utils::ShowFloatingGamepadTextInput(int, int, int, int, int) {
    show(ShowKeyboard, "");
    return true;
}
bool Utils::DismissFloatingGamepadTextInput() {
    show(HideKeyboard, "");
    return true;
}
bool Utils::DismissGamepadTextInput() {
    show(HideKeyboard, "");
    return true;
}
bool Utils::IsOverlayEnabled() {
    Locked lock;
    return account.id != 0;
}
bool Screenshots::IsScreenshotsHooked() { return hooked; }
