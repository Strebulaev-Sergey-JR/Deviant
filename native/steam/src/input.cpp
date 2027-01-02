// Steam Input over the phone's controller. The game sees that controller as Windows shows it, so
// what a game asks of Steam by the names of its actions is read from XInput here. Which button is
// which action comes from the files the game ships: its list of actions and the layouts made for an
// Xbox controller. Where a game brings neither, it is told that there is no controller, and reads
// it as Windows shows it.
#include "calls.h"

#include <xinput.h>

#include <cmath>
#include <cstdio>

#include <map>
#include <memory>

namespace {

// --- Valve's text format: names and either a value or a block of more of them.

struct Node {
    std::string name, value;
    std::vector<Node> children;

    const Node* find(const char* wanted) const {
        for (const Node& child : children)
            if (!_stricmp(child.name.c_str(), wanted)) return &child;
        return nullptr;
    }
    std::string of(const char* wanted) const {
        const Node* found = find(wanted);
        return found ? found->value : std::string();
    }
};

class Text {
public:
    explicit Text(const std::string& text) : text_(text) {}

    void read(Node& into, int depth) {
        std::string token;
        bool quoted = false;
        while (next(token, quoted)) {
            if (!quoted && token == "}") return;
            Node child;
            child.name = token;
            if (!next(token, quoted)) return;
            if (!quoted && token == "{") {
                if (depth > 16) return;
                read(child, depth + 1);
            } else {
                child.value = token;
            }
            into.children.push_back(std::move(child));
        }
    }

private:
    bool next(std::string& token, bool& quoted) {
        for (;;) {
            while (at_ < text_.size() && strchr(" \t\r\n", text_[at_])) at_++;
            if (at_ + 1 < text_.size() && text_[at_] == '/' && text_[at_ + 1] == '/') {
                while (at_ < text_.size() && text_[at_] != '\n') at_++;
                continue;
            }
            break;
        }
        if (at_ >= text_.size()) return false;
        token.clear();
        quoted = text_[at_] == '"';
        if (text_[at_] == '{' || text_[at_] == '}') {
            token = text_[at_++];
            return true;
        }
        if (quoted) {
            for (at_++; at_ < text_.size() && text_[at_] != '"'; at_++) {
                if (text_[at_] == '\\' && at_ + 1 < text_.size()) at_++;
                token += text_[at_];
            }
            at_++;
            return true;
        }
        while (at_ < text_.size() && !strchr(" \t\r\n{}\"", text_[at_])) token += text_[at_++];
        return true;
    }

    const std::string& text_;
    size_t at_ = 0;
};

bool load(const std::wstring& path, Node& into) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    const DWORD size = GetFileSize(file, nullptr);
    std::string text(size && size < (4 << 20) ? size : 0, 0);
    DWORD read = 0;
    const bool done = !text.empty() && ReadFile(file, text.data(), DWORD(text.size()), &read, nullptr);
    CloseHandle(file);
    if (!done) return false;
    text.resize(read);
    // Written with two bytes a letter by some tools.
    if (text.size() > 2 && u8(text[0]) == 0xFF && u8(text[1]) == 0xFE)
        text = narrow(std::wstring(reinterpret_cast<const wchar_t*>(text.data() + 2), (text.size() - 2) / 2).c_str());
    Text(text).read(into, 0);
    return true;
}

// --- What an action can be bound to.

enum Button : u32 {
    DpadUp = 0x0001, DpadDown = 0x0002, DpadLeft = 0x0004, DpadRight = 0x0008, Start = 0x0010, Back = 0x0020,
    LeftStickClick = 0x0040, RightStickClick = 0x0080, LeftBumper = 0x0100, RightBumper = 0x0200,
    A = 0x1000, B = 0x2000, X = 0x4000, Y = 0x8000,
    // Beyond the bits of XInput.
    LeftTrigger = 0x10000, RightTrigger = 0x20000,
    LeftUp = 0x40000, LeftDown = 0x80000, LeftLeft = 0x100000, LeftRight = 0x200000,
    RightUp = 0x400000, RightDown = 0x800000, RightLeft = 0x1000000, RightRight = 0x2000000,
};

enum Source : u8 { Nowhere, LeftStick, RightStick, Dpad, PullLeft, PullRight };

struct Set {
    std::string name;
    std::map<std::string, u32> buttons;   // action to the buttons that press it
    std::map<std::string, Source> axes;   // action to what moves it
};

struct Actions {
    std::vector<Set> sets;              // action sets and layers
    std::vector<std::string> digital;   // a handle is the place here, counted from one
    std::vector<std::string> analog;
    bool bound = false;                 // a layout of the game's says what is what

    Set* set(const std::string& name) {
        for (Set& one : sets)
            if (!_stricmp(one.name.c_str(), name.c_str())) return &one;
        return nullptr;
    }
};

std::string lower(std::string text) {
    for (char& c : text) c = char(tolower(u8(c)));
    return text;
}

u64 place(std::vector<std::string>& names, const std::string& name, bool add) {
    for (size_t n = 0; n < names.size(); n++)
        if (!_stricmp(names[n].c_str(), name.c_str())) return n + 1;
    if (!add) return 0;
    names.push_back(name);
    return names.size();
}

// The list of the game's actions, in a file of its own or inside a manifest.
void declare(Actions& all, const Node& root) {
    for (const char* kind : {"actions", "action_layers"}) {
        const Node* sets = root.find(kind);
        if (!sets) continue;
        for (const Node& described : sets->children) {
            if (!all.set(described.name)) all.sets.push_back({described.name, {}, {}});
            for (const Node& group : described.children) {
                const bool button = !_stricmp(group.name.c_str(), "Button");
                if (!button && _stricmp(group.name.c_str(), "StickPadGyro") && _stricmp(group.name.c_str(), "AnalogTrigger")) continue;
                for (const Node& action : group.children) {
                    place(button ? all.digital : all.analog, action.name, true);
                    // Declared here, so that the set is known to hold it even with nothing bound.
                    Set* set = all.set(described.name);
                    if (button) set->buttons.try_emplace(lower(action.name), 0);
                    else set->axes.try_emplace(lower(action.name), Nowhere);
                }
            }
        }
    }
}

u32 buttonOf(const std::string& source, const std::string& input) {
    if (input == "button_a") return A;
    if (input == "button_b") return B;
    if (input == "button_x") return X;
    if (input == "button_y") return Y;
    if (input == "left_bumper") return LeftBumper;
    if (input == "right_bumper") return RightBumper;
    if (input == "button_escape") return Start;
    if (input == "button_menu") return Back;
    if (input == "left_trigger") return LeftTrigger;
    if (input == "right_trigger") return RightTrigger;
    const bool left = source == "joystick", right = source == "right_joystick";
    if (input == "click") {
        if (left) return LeftStickClick;
        if (right) return RightStickClick;
        if (source == "left_trigger") return LeftTrigger;
        if (source == "right_trigger") return RightTrigger;
    }
    if (input == "edge" && source == "left_trigger") return LeftTrigger;
    if (input == "edge" && source == "right_trigger") return RightTrigger;
    if (input == "dpad_north") return left ? LeftUp : right ? RightUp : DpadUp;
    if (input == "dpad_south") return left ? LeftDown : right ? RightDown : DpadDown;
    if (input == "dpad_west") return left ? LeftLeft : right ? RightLeft : DpadLeft;
    if (input == "dpad_east") return left ? LeftRight : right ? RightRight : DpadRight;
    return 0;
}

// Every "binding" anywhere under a node: "game_action Set action, Label".
void bind(Actions& all, const Node& node, u32 button) {
    if (!_stricmp(node.name.c_str(), "binding")) {
        char kind[32] = "", set[128] = "", action[128] = "";
        if (sscanf(node.value.c_str(), "%31s %127s %127[^, ]", kind, set, action) == 3 && !_stricmp(kind, "game_action")) {
            if (Set* found = all.set(set)) {
                place(all.digital, action, true);
                found->buttons[lower(action)] |= button;
                all.bound = true;
            }
        }
    }
    for (const Node& child : node.children) bind(all, child, button);
}

// One layout for a controller: groups of inputs, and for each set which part of the controller each is on.
void layout(Actions& all, const Node& file) {
    const Node* root = file.find("controller_mappings");
    if (!root) return;
    for (const Node& preset : root->children) {
        if (_stricmp(preset.name.c_str(), "preset")) continue;
        const Node* sources = preset.find("group_source_bindings");
        Set* set = all.set(preset.of("name"));
        if (!sources || !set) continue;
        for (const Node& used : sources->children) {
            char source[64] = "", state[32] = "";
            sscanf(used.value.c_str(), "%63s %31s", source, state);
            if (_stricmp(state, "active")) continue;
            const std::string where = lower(source);
            for (const Node& group : root->children) {
                if (_stricmp(group.name.c_str(), "group") || group.of("id") != used.name) continue;
                if (const Node* actions = group.find("gameactions")) {
                    for (const Node& action : actions->children) {
                        if (_stricmp(action.name.c_str(), set->name.c_str()) || !place(all.analog, action.value, false)) continue;
                        const Source from = where == "joystick" ? LeftStick
                            : where == "right_joystick" || where == "right_trackpad" || where == "gyro" ? RightStick
                            : where == "dpad" ? Dpad
                            : where == "left_trigger" ? PullLeft
                            : where == "right_trigger" ? PullRight : Nowhere;
                        Source& now = set->axes[lower(action.value)];
                        if (from != Nowhere && now == Nowhere) now = from, all.bound = true;
                    }
                }
                if (const Node* inputs = group.find("inputs"))
                    for (const Node& input : inputs->children)
                        if (const u32 button = buttonOf(where, lower(input.name))) bind(all, input, button);
            }
        }
    }
}

bool has(const std::string& name, std::initializer_list<const char*> words) {
    for (const char* word : words)
        if (name.find(word) != std::string::npos) return true;
    return false;
}

// For a game that gives its actions but no layout: by what they are called, as most games lay them.
void guess(Actions& all) {
    static const struct {
        u32 button;
        const char* words[5];
    } usual[] = {
        {Start, {"pause", "menu_open", "system", "start", "escape"}},
        {Back, {"scoreboard", "journal", "view", "options", "back_button"}},
        {DpadUp, {"up"}}, {DpadDown, {"down"}}, {DpadLeft, {"left"}}, {DpadRight, {"right"}},
        {A, {"jump", "confirm", "select", "accept", "ok"}},
        {B, {"cancel", "dodge", "crouch", "back", "roll"}},
        {X, {"reload", "use", "interact", "attack", "action"}},
        {Y, {"inventory", "map", "switch", "special", "menu"}},
        {RightTrigger, {"fire", "shoot", "accel"}}, {LeftTrigger, {"aim", "brake", "block"}},
        {RightBumper, {"next", "grenade"}}, {LeftBumper, {"prev", "sprint", "run"}},
    };
    static const u32 spare[] = {A, B, X, Y, RightBumper, LeftBumper, RightTrigger, LeftTrigger, Back, Start, RightStickClick, LeftStickClick};
    for (Set& set : all.sets) {
        u32 taken = 0;
        for (auto& [name, buttons] : set.buttons) {
            for (const auto& one : usual) {
                bool called = false;
                for (const char* word : one.words) called |= word && name.find(word) != std::string::npos;
                if (called && !(taken & one.button)) {
                    taken |= buttons = one.button;
                    break;
                }
            }
        }
        for (auto& [name, buttons] : set.buttons)
            for (const u32 next : spare)
                if (!buttons && !(taken & next)) taken |= buttons = next;
        for (auto& [name, source] : set.axes) {
            source = has(name, {"look", "camera", "aim", "mouse"}) ? RightStick
                : has(name, {"throttle", "accel", "gas", "fire"}) ? PullRight
                : has(name, {"brake"}) ? PullLeft : LeftStick;
        }
    }
}

void search(const std::wstring& folder, int depth, std::vector<std::wstring>& found) {
    WIN32_FIND_DATAW entry;
    HANDLE handle = FindFirstFileW((folder + L"\\*").c_str(), &entry);
    if (handle == INVALID_HANDLE_VALUE) return;
    do {
        const std::wstring name = entry.cFileName;
        if (name == L"." || name == L"..") continue;
        if (entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (depth > 0) search(folder + L"\\" + name, depth - 1, found);
        } else if (name.size() > 4 && !_wcsicmp(name.c_str() + name.size() - 4, L".vdf")) {
            found.push_back(folder + L"\\" + name);
        }
    } while (found.size() < 64 && FindNextFileW(handle, &entry));
    FindClose(handle);
}

std::wstring folderOf(const std::wstring& path) {
    const size_t cut = path.find_last_of(L"\\/");
    return cut == std::wstring::npos ? L"." : path.substr(0, cut);
}

// The layouts a manifest names, those for Xbox controllers before any other.
void layoutsOf(Actions& all, const Node& manifest, const std::wstring& folder) {
    const Node* configurations = manifest.find("configurations");
    if (!configurations) return;
    for (const char* kind : {"controller_xbox360", "controller_xboxone", "controller_generic", "controller_xboxelite"}) {
        const Node* of = configurations->find(kind);
        if (!of) continue;
        for (const Node& one : of->children) {
            Node file;
            const std::string path = one.of("path");
            if (path.empty()) continue;
            const std::wstring full = path.size() > 1 && path[1] == ':' ? wide(path) : folder + L"\\" + wide(path);
            if (load(full, file)) layout(all, file);
        }
        if (all.bound) return;
    }
}

bool read(Actions& all, const std::wstring& path) {
    Node file;
    if (!load(path, file)) return false;
    const Node* manifest = file.find("Action Manifest");
    const Node* listed = manifest ? manifest : file.find("In Game Actions");
    if (!listed) return false;
    declare(all, *listed);
    if (manifest) layoutsOf(all, *manifest, folderOf(path));
    return !all.sets.empty();
}

Actions actions;
std::wstring manifestPath;
bool looked = false;
u64 current = 0;
std::vector<u64> layers;
bool toldDevices = false, wantsDevices = false;

// Found once, when first asked about. The lock is held.
void look() {
    if (looked) return;
    const std::string folder = game.folder;
    if (manifestPath.empty() && folder.empty()) return;
    looked = true;
    actions = {};
    if (!manifestPath.empty() && read(actions, manifestPath)) {
        // The game itself says that it reads its controller through Steam.
        if (!actions.bound) guess(actions);
        actions.bound = true;
    } else {
        std::vector<std::wstring> files;
        search(wide(folder), 4, files);
        std::wstring listed;
        for (const std::wstring& path : files) {
            Actions found;
            if (!read(found, path)) continue;
            const bool better = listed.empty() || (found.bound && !actions.bound);
            if (better) actions = std::move(found), listed = path;
        }
        // Layouts shipped beside the list, which no manifest names.
        if (!listed.empty() && !actions.bound) {
            for (const bool xbox : {true, false}) {
                for (const std::wstring& path : files) {
                    Node file;
                    if (!actions.bound && (!xbox || wcsstr(path.c_str(), L"xbox")) && load(path, file)) layout(actions, file);
                }
            }
        }
    }
    if (!actions.sets.empty()) current = 1;
}

using GetState = DWORD(WINAPI*)(DWORD, XINPUT_STATE*);
using SetState = DWORD(WINAPI*)(DWORD, XINPUT_VIBRATION*);
GetState getState;
SetState setState;

bool state(u32 pad, XINPUT_GAMEPAD& into) {
    static const bool loaded = [] {
        HMODULE module = LoadLibraryA("xinput1_4.dll");
        if (!module) module = LoadLibraryA("xinput1_3.dll");
        if (!module) module = LoadLibraryA("xinput9_1_0.dll");
        if (!module) return false;
        getState = reinterpret_cast<GetState>(reinterpret_cast<void*>(GetProcAddress(module, "XInputGetState")));
        setState = reinterpret_cast<SetState>(reinterpret_cast<void*>(GetProcAddress(module, "XInputSetState")));
        return getState != nullptr;
    }();
    XINPUT_STATE now{};
    if (!loaded || pad > 3 || getState(pad, &now) != ERROR_SUCCESS) return false;
    into = now.Gamepad;
    return true;
}

u32 pressed(const XINPUT_GAMEPAD& pad) {
    u32 bits = pad.wButtons;
    if (pad.bLeftTrigger > 64) bits |= LeftTrigger;
    if (pad.bRightTrigger > 64) bits |= RightTrigger;
    constexpr int Far = 16000;
    if (pad.sThumbLY > Far) bits |= LeftUp;
    if (pad.sThumbLY < -Far) bits |= LeftDown;
    if (pad.sThumbLX < -Far) bits |= LeftLeft;
    if (pad.sThumbLX > Far) bits |= LeftRight;
    if (pad.sThumbRY > Far) bits |= RightUp;
    if (pad.sThumbRY < -Far) bits |= RightDown;
    if (pad.sThumbRX < -Far) bits |= RightLeft;
    if (pad.sThumbRX > Far) bits |= RightRight;
    return bits;
}

// A stick at rest is never quite in the middle.
void stick(int x, int y, int rest, float& outX, float& outY) {
    const float length = std::sqrt(float(x) * x + float(y) * y);
    if (length <= rest) return;
    const float share = std::min(1.f, (length - rest) / (32767 - rest)) / length;
    outX = x * share;
    outY = y * share;
}

// The sets that count now: the chosen one and the layers over it, the last laid first.
std::vector<const Set*> active() {
    std::vector<const Set*> found;
    for (auto at = layers.rbegin(); at != layers.rend(); ++at)
        if (*at && *at <= actions.sets.size()) found.push_back(&actions.sets[*at - 1]);
    if (current && current <= actions.sets.size()) found.push_back(&actions.sets[current - 1]);
    return found;
}

}  // namespace

bool Input::Init() { return true; }
bool Input::Init(u8) { return true; }
bool Input::Shutdown() { return true; }
void Input::RunFrame() {}
void Input::RunFrame(u8) {}
bool Input::BNewDataAvailable() { return true; }

bool Input::SetInputActionManifestFilePath(const char* path) {
    if (!path || !*path) return false;
    Locked lock;
    manifestPath = wide(path);
    looked = false;
    return true;
}

int Input::GetConnectedControllers(u64* into) {
    Locked lock;
    look();
    if (!into || !actions.bound) return 0;
    int count = 0;
    XINPUT_GAMEPAD pad;
    for (u32 n = 0; n < 4; n++)
        if (state(n, pad)) into[count++] = n + 1;
    if (count && wantsDevices && !toldDevices) {
        toldDevices = true;
        for (int n = 0; n < count; n++) tell(2801, into[n]);
    }
    return count;
}

void Input::EnableDeviceCallbacks() {
    {
        Locked lock;
        wantsDevices = true;
        toldDevices = false;
    }
    u64 all[16];
    GetConnectedControllers(all);
}

u64 Input::GetActionSetHandle(const char* name) {
    Locked lock;
    look();
    for (size_t n = 0; name && n < actions.sets.size(); n++)
        if (!_stricmp(actions.sets[n].name.c_str(), name)) return n + 1;
    return 0;
}
void Input::ActivateActionSet(u64, u64 set) {
    Locked lock;
    if (set != current) layers.clear();
    current = set;
}
u64 Input::GetCurrentActionSet(u64) {
    Locked lock;
    return current;
}
void Input::ActivateActionSetLayer(u64, u64 set) {
    Locked lock;
    std::erase(layers, set);
    layers.push_back(set);
}
void Input::DeactivateActionSetLayer(u64, u64 set) {
    Locked lock;
    std::erase(layers, set);
}
void Input::DeactivateAllActionSetLayers(u64) {
    Locked lock;
    layers.clear();
}
int Input::GetActiveActionSetLayers(u64, u64* into) {
    Locked lock;
    for (size_t n = 0; into && n < layers.size() && n < 16; n++) into[n] = layers[n];
    return into ? int(std::min<size_t>(layers.size(), 16)) : 0;
}

u64 Input::GetDigitalActionHandle(const char* name) {
    Locked lock;
    look();
    return name ? place(actions.digital, name, false) : 0;
}
u64 Input::GetAnalogActionHandle(const char* name) {
    Locked lock;
    look();
    return name ? place(actions.analog, name, false) : 0;
}

DigitalData Input::GetDigitalActionData(u64 controller, u64 action) {
    DigitalData data{false, false};
    Locked lock;
    XINPUT_GAMEPAD pad;
    if (!action || action > actions.digital.size() || !controller || !state(u32(controller - 1), pad)) return data;
    const std::string name = lower(actions.digital[action - 1]);
    for (const Set* set : active()) {
        const auto found = set->buttons.find(name);
        if (found == set->buttons.end()) continue;
        data.active = true;
        data.pressed = (pressed(pad) & found->second) != 0;
        break;
    }
    return data;
}

AnalogData Input::GetAnalogActionData(u64 controller, u64 action) {
    AnalogData data{0, 0, 0, false};
    Locked lock;
    XINPUT_GAMEPAD pad;
    if (!action || action > actions.analog.size() || !controller || !state(u32(controller - 1), pad)) return data;
    const std::string name = lower(actions.analog[action - 1]);
    for (const Set* set : active()) {
        const auto found = set->axes.find(name);
        if (found == set->axes.end()) continue;
        float x = 0, y = 0;
        // Steam's numbers for how a thing moves: a stick, a pull, a cross of buttons.
        int mode = 6;
        switch (found->second) {
            case LeftStick: stick(pad.sThumbLX, pad.sThumbLY, XINPUT_GAMEPAD_LEFT_THUMB_DEADZONE, x, y); break;
            case RightStick: stick(pad.sThumbRX, pad.sThumbRY, XINPUT_GAMEPAD_RIGHT_THUMB_DEADZONE, x, y); break;
            case Dpad:
                x = float(!!(pad.wButtons & DpadRight)) - float(!!(pad.wButtons & DpadLeft));
                y = float(!!(pad.wButtons & DpadUp)) - float(!!(pad.wButtons & DpadDown));
                mode = 1;
                break;
            case PullLeft: x = pad.bLeftTrigger / 255.f, mode = 5; break;
            case PullRight: x = pad.bRightTrigger / 255.f, mode = 5; break;
            case Nowhere: break;
        }
        data = {mode, x, y, found->second != Nowhere};
        break;
    }
    return data;
}

// No pictures of buttons are handed out for actions, and no motion is read this way.
int Input::GetDigitalActionOrigins(u64, u64, u64, int*) { return 0; }
int Input::GetAnalogActionOrigins(u64, u64, u64, int*) { return 0; }
MotionData Input::GetMotionData(u64) { return {}; }

void Input::TriggerVibration(u64 controller, int left, int right) {
    XINPUT_GAMEPAD pad;
    if (!controller || !state(u32(controller - 1), pad) || !setState) return;
    XINPUT_VIBRATION strength{WORD(left), WORD(right)};
    setState(DWORD(controller - 1), &strength);
}
// An Xbox 360 controller, which is what the phone's is to Windows.
int Input::GetInputTypeForHandle(u64 controller) { return controller ? 2 : 0; }
u64 Input::GetControllerForGamepadIndex(int pad) {
    XINPUT_GAMEPAD now;
    return pad >= 0 && state(u32(pad), now) ? u64(pad) + 1 : 0;
}
int Input::GetGamepadIndexForController(u64 controller) { return controller ? int(controller) - 1 : -1; }

// The older name of the same things.
bool Controller::Init() { return true; }
bool Controller::Init(const char*) { return true; }
bool Controller::Shutdown() { return true; }
void Controller::RunFrame() {}
int Controller::GetConnectedControllers(u64* into) { return Input::GetConnectedControllers(into); }
u64 Controller::GetActionSetHandle(const char* name) { return Input::GetActionSetHandle(name); }
void Controller::ActivateActionSet(u64 c, u64 set) { Input::ActivateActionSet(c, set); }
u64 Controller::GetCurrentActionSet(u64 c) { return Input::GetCurrentActionSet(c); }
void Controller::ActivateActionSetLayer(u64 c, u64 set) { Input::ActivateActionSetLayer(c, set); }
void Controller::DeactivateActionSetLayer(u64 c, u64 set) { Input::DeactivateActionSetLayer(c, set); }
void Controller::DeactivateAllActionSetLayers(u64 c) { Input::DeactivateAllActionSetLayers(c); }
int Controller::GetActiveActionSetLayers(u64 c, u64* into) { return Input::GetActiveActionSetLayers(c, into); }
u64 Controller::GetDigitalActionHandle(const char* name) { return Input::GetDigitalActionHandle(name); }
u64 Controller::GetAnalogActionHandle(const char* name) { return Input::GetAnalogActionHandle(name); }
DigitalData Controller::GetDigitalActionData(u64 c, u64 action) { return Input::GetDigitalActionData(c, action); }
AnalogData Controller::GetAnalogActionData(u64 c, u64 action) { return Input::GetAnalogActionData(c, action); }
int Controller::GetDigitalActionOrigins(u64, u64, u64, int*) { return 0; }
int Controller::GetAnalogActionOrigins(u64, u64, u64, int*) { return 0; }
MotionData Controller::GetMotionData(u64) { return {}; }
void Controller::TriggerVibration(u64 c, int left, int right) { Input::TriggerVibration(c, left, right); }
int Controller::GetInputTypeForHandle(u64 c) { return Input::GetInputTypeForHandle(c); }
u64 Controller::GetControllerForGamepadIndex(int pad) { return Input::GetControllerForGamepadIndex(pad); }
int Controller::GetGamepadIndexForController(u64 c) { return Input::GetGamepadIndexForController(c); }
