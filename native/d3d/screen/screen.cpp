// Sets the size of the desktop a game runs on, while it runs. Usage: screen.exe WIDTH HEIGHT
// Ends with 0 when Windows has taken the size.
#include <windows.h>
#include <stdlib.h>

int wmain(int argc, wchar_t** argv) {
    if (argc != 3) return 2;
    DEVMODEW mode = {};
    mode.dmSize = sizeof mode;
    mode.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT;
    mode.dmPelsWidth = wcstoul(argv[1], nullptr, 10);
    mode.dmPelsHeight = wcstoul(argv[2], nullptr, 10);
    // The game's desktop, not the one this program was started on.
    HDESK desktop = OpenDesktopW(L"game", 0, FALSE, GENERIC_ALL);
    if (!desktop || !SetThreadDesktop(desktop)) return 3;
    // Deviant's Wine offers no size larger than this one. It is gone when Windows ends.
    wchar_t size[32];
    int letters = wsprintfW(size, L"%ux%u", UINT(mode.dmPelsWidth), UINT(mode.dmPelsHeight));
    HKEY key;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Deviant", 0, nullptr, REG_OPTION_VOLATILE, KEY_SET_VALUE, nullptr, &key, nullptr)) return 4;
    LONG kept = RegSetValueExW(key, L"Screen", 0, REG_SZ, reinterpret_cast<const BYTE*>(size), DWORD((letters + 1) * sizeof(wchar_t)));
    RegCloseKey(key);
    if (kept) return 4;
    // Wine reads its sizes anew only after a change, so the one in force is set once more first.
    ChangeDisplaySettingsExW(nullptr, nullptr, nullptr, 0, nullptr);
    // Kept in the registry as well, or a game that puts the screen back would bring the old size.
    return ChangeDisplaySettingsExW(nullptr, &mode, nullptr, CDS_GLOBAL | CDS_UPDATEREGISTRY, nullptr) == DISP_CHANGE_SUCCESSFUL ? 0 : 1;
}
