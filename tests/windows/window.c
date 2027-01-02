/* A plain window that paints bands of colour and writes down everything that reaches it. */
#include "common.h"
#include "input.h"
#include <math.h>
#include <mmsystem.h>

typedef DWORD (WINAPI *get_state_fn)(DWORD, XINPUT_STATE *);

static LRESULT CALLBACK proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
    static const COLORREF colours[] = { RGB(220, 40, 40), RGB(40, 180, 70), RGB(40, 90, 220) };

    switch (message)
    {
    case WM_PAINT:
    {
        PAINTSTRUCT paint;
        RECT area, band;
        HDC dc = BeginPaint(window, &paint);
        int i;

        GetClientRect(window, &area);
        for (i = 0; i < 3; i++)
        {
            HBRUSH brush = CreateSolidBrush(colours[i]);
            band = area;
            band.left = area.right * i / 3;
            band.right = area.right * (i + 1) / 3;
            FillRect(dc, &band, brush);
            DeleteObject(brush);
        }
        TextOutA(dc, 20, 20, "GameDeck test window", 20);
        EndPaint(window, &paint);
        return 0;
    }
    case WM_LBUTTONDOWN: note("left %d %d", (short)LOWORD(lparam), (short)HIWORD(lparam)); return 0;
    case WM_RBUTTONDOWN: note("right %d %d", (short)LOWORD(lparam), (short)HIWORD(lparam)); return 0;
    case WM_KEYDOWN: note("key %u", (unsigned)wparam); return 0;
    case WM_INPUT: raw_input(lparam); break;
    case WM_DISPLAYCHANGE:
        note("display %d %d", (int)LOWORD(lparam), (int)HIWORD(lparam));
        SetWindowPos(window, 0, 0, 0, LOWORD(lparam), HIWORD(lparam), SWP_NOZORDER | SWP_NOACTIVATE);
        InvalidateRect(window, NULL, TRUE);
        return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcA(window, message, wparam, lparam);
}

static void play_tone(void)
{
    static short samples[48000];
    static WAVEHDR header;
    WAVEFORMATEX format = { WAVE_FORMAT_PCM, 1, 48000, 96000, 2, 16, 0 };
    HWAVEOUT out;
    MMRESULT result;
    int i;

    for (i = 0; i < 48000; i++) samples[i] = (short)(8000 * sin(i * 2 * 3.14159265 * 440 / 48000));
    result = waveOutOpen(&out, WAVE_MAPPER, &format, 0, 0, CALLBACK_NULL);
    if (result) { note("sound failed %u", result); return; }
    header.lpData = (char *)samples;
    header.dwBufferLength = sizeof(samples);
    waveOutPrepareHeader(out, &header, sizeof(header));
    result = waveOutWrite(out, &header, sizeof(header));
    Sleep(500);
    MMTIME time = { TIME_SAMPLES };
    waveOutGetPosition(out, &time, sizeof(time));
    note("sound write %u played %lu", result, time.u.sample);
}

/* A game that finds no helper for its crashes has to go on without one, and must not be given any. */
static void start_crash_helper(void)
{
    static const char helper[] = "C:\\UnityCrashHandler64.exe";
    char self[MAX_PATH];
    STARTUPINFOA startup = { sizeof(startup) };
    PROCESS_INFORMATION process;

    GetModuleFileNameA(NULL, self, sizeof(self));
    if (!CopyFileA(self, helper, FALSE)) note("no copy of itself");
    if (!CreateProcessA(helper, NULL, NULL, NULL, FALSE, CREATE_SUSPENDED, NULL, NULL, &startup, &process)) {
        note("crash helper refused %lu", GetLastError());
        return;
    }
    note("crash helper started");
    TerminateProcess(process.hProcess, 0);
}

int main(void)
{
    WNDCLASSA type = {0};
    HWND window;
    MSG message;
    HMODULE xinput = LoadLibraryA("xinput1_4.dll");
    get_state_fn get_state = xinput ? (get_state_fn)(void *)GetProcAddress(xinput, "XInputGetState") : NULL;
    WORD last = 0;
    int seen = 0;

    type.lpfnWndProc = proc;
    type.lpszClassName = "test";
    type.hCursor = LoadCursorA(NULL, (LPCSTR)IDC_ARROW);
    RegisterClassA(&type);
    window = CreateWindowA("test", "test", WS_POPUP | WS_VISIBLE, 0, 0,
                           GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN), 0, 0, 0, 0);
    SetForegroundWindow(window);
    note("window %d %d bits %u", GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN), (unsigned)sizeof(void *) * 8);
    {
        MEMORYSTATUSEX memory = { sizeof(memory) };
        GlobalMemoryStatusEx(&memory);
        note("space %lu", (unsigned long)(memory.ullTotalVirtual >> 20));
    }
    start_input(window);
    play_tone();
    start_crash_helper();

    for (;;)
    {
        XINPUT_STATE state;

        while (PeekMessageA(&message, 0, 0, 0, PM_REMOVE))
        {
            if (message.message == WM_QUIT) return 0;
            TranslateMessage(&message);
            DispatchMessageA(&message);
        }
        if (get_state && !get_state(0, &state))
        {
            if (!seen) note("controller connected"), seen = 1;
            if (state.Gamepad.wButtons != last) note("buttons %04x", last = state.Gamepad.wButtons);
        }
        read_dinput(window);
        Sleep(10);
    }
}
