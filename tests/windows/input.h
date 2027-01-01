/* DirectInput and RawInput: the ways besides XInput in which a game asks for a controller. */
#define DIRECTINPUT_VERSION 0x0800
#include <dinput.h>

static IDirectInput8A *direct;
static IDirectInputDevice8A *joystick;

static BOOL CALLBACK found_joystick(const DIDEVICEINSTANCEA *device, void *context)
{
    (void)context;
    note("dinput device %08lx %s", device->guidProduct.Data1, device->tszProductName);
    IDirectInput8_CreateDevice(direct, &device->guidInstance, &joystick, NULL);
    return DIENUM_STOP;
}

static void start_input(HWND window)
{
    RAWINPUTDEVICE pad = { 1, 5, RIDEV_INPUTSINK, window };

    if (!RegisterRawInputDevices(&pad, 1, sizeof(pad))) note("rawinput refused %lu", GetLastError());
    if (DirectInput8Create(GetModuleHandleA(NULL), DIRECTINPUT_VERSION, &IID_IDirectInput8A, (void **)&direct, NULL))
        note("no dinput");
}

static void raw_input(LPARAM lparam)
{
    static int seen;
    RAWINPUTHEADER header;
    UINT size = sizeof(header);

    if (!seen && GetRawInputData((HRAWINPUT)lparam, RID_HEADER, &header, &size, sizeof(header)) == sizeof(header)
        && header.dwType == RIM_TYPEHID)
        note("rawinput report"), seen = 1;
}

/* Called every few milliseconds. A controller may be plugged in after the program has started. */
static void read_dinput(HWND window)
{
    static unsigned calls, last;
    DIJOYSTATE2 state;
    unsigned held = 0;
    int i;

    if (!direct) return;
    if (!joystick)
    {
        if (calls++ % 100) return;
        IDirectInput8_EnumDevices(direct, DI8DEVCLASS_GAMECTRL, found_joystick, NULL, DIEDFL_ATTACHEDONLY);
        if (!joystick) return;
        IDirectInputDevice8_SetDataFormat(joystick, &c_dfDIJoystick2);
        IDirectInputDevice8_SetCooperativeLevel(joystick, window, DISCL_BACKGROUND | DISCL_NONEXCLUSIVE);
        IDirectInputDevice8_Acquire(joystick);
    }
    IDirectInputDevice8_Poll(joystick);
    if (IDirectInputDevice8_GetDeviceState(joystick, sizeof(state), &state)) return;
    for (i = 0; i < 16; i++)
        if (state.rgbButtons[i] & 0x80) held |= 1u << i;
    if (held != last) note("dinput buttons %04x", last = held);
}
