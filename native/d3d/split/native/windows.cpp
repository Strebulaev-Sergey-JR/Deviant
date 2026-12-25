// What the engine needs of user32.dll and gdi32.dll. These may not be loaded on this side of a 32-bit
// program, whose windows the ones on the other side look after. So each function is asked for there.
#include "../../src/apart.h"
#include "engine.h"

using namespace gd;
using namespace gd::split;

namespace {

// A copy that the other side can see.
template <class T>
class Seen {
public:
    explicit Seen(const T* from = nullptr, size_t count = 1) : count_(count), memory_(static_cast<T*>(sharedMemory(count * sizeof(T)))) {
        if (!memory_) return;
        if (from) memcpy(static_cast<void*>(memory_), from, count * sizeof(T));
        else memset(static_cast<void*>(memory_), 0, count * sizeof(T));
    }
    ~Seen() { freeShared(memory_); }
    Seen(const Seen&) = delete;
    operator uint32_t() const { return addressOf(memory_); }
    T* operator->() const { return memory_; }
    WINBOOL copy(uint32_t answer, T* to) const {
        if (answer && to && memory_) memcpy(static_cast<void*>(to), memory_, count_ * sizeof(T));
        return WINBOOL(answer);
    }

private:
    const size_t count_;
    T* const memory_;
};

template <class T>
T handle(uint32_t word) {
    return reinterpret_cast<T>(static_cast<intptr_t>(static_cast<int32_t>(word)));
}

struct SmallIcon {
    int32_t icon;
    uint32_t x, y, mask, color;
};

}  // namespace

#define ASK(name, ...) ask(Asked::name, {__VA_ARGS__})

DWORD gd::variable(const char* name, char* out, DWORD size) {
    const Seen<char> asked(name, strlen(name) + 1), value(nullptr, size);
    return DWORD(value.copy(ASK(GetEnvironmentVariableA, asked, value, uint32_t(size)), out));
}

extern "C" {

// ---- Windows ----

WINBOOL WINAPI IsWindow(HWND w) { return WINBOOL(ASK(IsWindow, addressOf(w))); }
WINBOOL WINAPI GetClientRect(HWND w, RECT* out) {
    const Seen<RECT> r;
    return r.copy(ASK(GetClientRect, addressOf(w), r), out);
}
WINBOOL WINAPI GetWindowRect(HWND w, RECT* out) {
    const Seen<RECT> r;
    return r.copy(ASK(GetWindowRect, addressOf(w), r), out);
}
LONG WINAPI GetWindowLongW(HWND w, int index) { return LONG(ASK(GetWindowLongW, addressOf(w), uint32_t(index))); }
LONG WINAPI SetWindowLongW(HWND w, int index, LONG value) { return LONG(ASK(SetWindowLongW, addressOf(w), uint32_t(index), uint32_t(value))); }
WINBOOL WINAPI SetWindowPos(HWND w, HWND after, int x, int y, int width, int height, UINT flags) {
    return WINBOOL(ASK(SetWindowPos, addressOf(w), addressOf(after), uint32_t(x), uint32_t(y), uint32_t(width), uint32_t(height), flags));
}
WINBOOL WINAPI AdjustWindowRectEx(RECT* rect, DWORD style, WINBOOL menu, DWORD more) {
    const Seen<RECT> r(rect);
    return r.copy(ASK(AdjustWindowRectEx, r, uint32_t(style), uint32_t(menu), uint32_t(more)), rect);
}
HMENU WINAPI GetMenu(HWND w) { return handle<HMENU>(ASK(GetMenu, addressOf(w))); }
WINBOOL WINAPI EqualRect(const RECT* a, const RECT* b) { return !memcmp(a, b, sizeof *a); }

// ---- The screen ----

WINBOOL WINAPI EnumDisplaySettingsW(LPCWSTR, DWORD index, DEVMODEW* mode) {
    const Seen<DEVMODEW> m(mode);
    return m.copy(ASK(EnumDisplaySettingsW, 0u, uint32_t(index), m), mode);
}
LONG WINAPI ChangeDisplaySettingsExW(LPCWSTR, DEVMODEW* mode, HWND w, DWORD flags, void*) {
    if (!mode) return LONG(ASK(ChangeDisplaySettingsExW, 0u, 0u, addressOf(w), uint32_t(flags), 0u));
    const Seen<DEVMODEW> m(mode);
    return LONG(ASK(ChangeDisplaySettingsExW, 0u, m, addressOf(w), uint32_t(flags), 0u));
}
HMONITOR WINAPI MonitorFromWindow(HWND w, DWORD flags) { return handle<HMONITOR>(ASK(MonitorFromWindow, addressOf(w), uint32_t(flags))); }
HMONITOR WINAPI MonitorFromPoint(POINT p, DWORD flags) { return handle<HMONITOR>(ASK(MonitorFromPoint, uint32_t(p.x), uint32_t(p.y), uint32_t(flags))); }
WINBOOL WINAPI GetMonitorInfoW(HMONITOR monitor, MONITORINFO* out) {
    const Seen<MONITORINFO> m(out);
    return m.copy(ASK(GetMonitorInfoW, addressOf(monitor), m), out);
}
int WINAPI GetSystemMetrics(int index) { return int(ASK(GetSystemMetrics, uint32_t(index))); }

// ---- The mouse ----

HICON WINAPI CreateIconIndirect(ICONINFO* icon) {
    const Seen<SmallIcon> small;
    *small.operator->() = {icon->fIcon, uint32_t(icon->xHotspot), uint32_t(icon->yHotspot), addressOf(icon->hbmMask), addressOf(icon->hbmColor)};
    return handle<HICON>(ASK(CreateIconIndirect, small));
}
WINBOOL WINAPI DestroyCursor(HCURSOR cursor) { return WINBOOL(ASK(DestroyCursor, addressOf(cursor))); }
HCURSOR WINAPI SetCursor(HCURSOR cursor) { return handle<HCURSOR>(ASK(SetCursor, addressOf(cursor))); }
HCURSOR WINAPI GetCursor() { return handle<HCURSOR>(ASK(GetCursor)); }
WINBOOL WINAPI GetCursorPos(POINT* out) {
    const Seen<POINT> p;
    return p.copy(ASK(GetCursorPos, p), out);
}
WINBOOL WINAPI SetCursorPos(int x, int y) { return WINBOOL(ASK(SetCursorPos, uint32_t(x), uint32_t(y))); }

// ---- Pictures ----

HBITMAP WINAPI CreateBitmap(int width, int height, UINT planes, UINT bits, const void* dots) {
    const size_t row = (size_t(width) * planes * bits + 15) / 16 * 2;
    const Seen<uint8_t> all(static_cast<const uint8_t*>(dots), row * size_t(height));
    return handle<HBITMAP>(ASK(CreateBitmap, uint32_t(width), uint32_t(height), planes, bits, all));
}
HDC WINAPI CreateCompatibleDC(HDC dc) { return handle<HDC>(ASK(CreateCompatibleDC, addressOf(dc))); }
HBITMAP WINAPI CreateDIBSection(HDC dc, const BITMAPINFO* info, UINT usage, void** dots, HANDLE, DWORD) {
    // The three masks may follow what every one of these begins with.
    const Seen<uint8_t> what(reinterpret_cast<const uint8_t*>(info), sizeof(BITMAPINFOHEADER) + 3 * sizeof(DWORD));
    const Seen<uint32_t> memory;
    const auto made = handle<HBITMAP>(ASK(CreateDIBSection, addressOf(dc), what, usage, memory, 0u, 0u));
    *dots = made ? at<void>(*memory.operator->()) : nullptr;
    return made;
}
HGDIOBJ WINAPI SelectObject(HDC dc, HGDIOBJ object) { return handle<HGDIOBJ>(ASK(SelectObject, addressOf(dc), addressOf(object))); }
WINBOOL WINAPI DeleteObject(HGDIOBJ object) { return WINBOOL(ASK(DeleteObject, addressOf(object))); }
WINBOOL WINAPI DeleteDC(HDC dc) { return WINBOOL(ASK(DeleteDC, addressOf(dc))); }
WINBOOL WINAPI GdiFlush() { return WINBOOL(ASK(GdiFlush)); }

}  // extern "C"
