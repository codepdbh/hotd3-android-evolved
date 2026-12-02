/*
 * dinput8_hle.c - DirectInput 8 for the lifted hod3pc.exe (DINPUT8.dll!DirectInput8Create), win32hle shim ABI.
 *
 * The system keyboard and mouse are devices whose state comes from hotd3_input (touch, gamepad, Android keys:
 * runtime/input/hotd3_input.h); no joystick is enumerated yet (the game's pads come later through the same state).
 * Every method's first call is logged.
 */
#include <stdio.h>
#include <string.h>
#include "win32hle.h"
#include "hotd3_input.h"

#define DI_OK 0u
#define DIERR_INVALIDPARAM 0x80070057u
#define DIERR_NOTFOUND 0x80070002u
#define FIRST(name) do { static int seen; if (!seen) { seen = 1; fprintf(stderr, "[dinput8] %s\n", name); } } while (0)

hotd3_input_t hotd3_input;
static uint32_t g_vt_di, g_vt_dev, g_di;
enum { O_REF = 4, O_KIND = 8, O_FORMAT_SIZE = 12, O_END = 32 };
enum { K_KEYBOARD = 1, K_MOUSE = 2 };

/* GUID_SysKeyboard {6F1D2B61-D5A0-11CF-BFC7-444553540000}, GUID_SysMouse {6F1D2B60-...}: Data1 tells them apart */
static void di_CreateDevice(void)
{
    FIRST("IDirectInput8A::CreateDevice");
    uint32_t guid = A32(1), out = A32(2);
    if (!guid || !out) RET(DIERR_INVALIDPARAM, 4);
    uint32_t d1 = MEM32(guid), kind = d1 == 0x6F1D2B61u ? K_KEYBOARD : d1 == 0x6F1D2B60u ? K_MOUSE : 0;
    if (!kind) {
        fprintf(stderr, "[dinput8] CreateDevice: unknown device {%08X-...}\n", d1);
        RET(DIERR_NOTFOUND, 4);
    }
    uint32_t d = hle_com_new(g_vt_dev, O_END);
    MEM32(d + O_REF) = 1, MEM32(d + O_KIND) = kind;
    MEM32(out) = d;
    RET(DI_OK, 4);
}
static void di_EnumDevices(void) { FIRST("IDirectInput8A::EnumDevices (no joysticks yet)"); RET(DI_OK, 5); }
static void di_GetDeviceStatus(void) { RET(DI_OK, 2); }
static void ok2(void) { RET(DI_OK, 2); }
static void ok3(void) { RET(DI_OK, 3); }
static void ok4(void) { RET(DI_OK, 4); }
static void ok5(void) { RET(DI_OK, 5); }
static void ok6(void) { RET(DI_OK, 6); }
static void com_AddRef(void) { RET(++MEM32(A32(0) + O_REF), 1); }
static void com_Release(void) { uint32_t o = A32(0); RET(MEM32(o + O_REF) ? --MEM32(o + O_REF) : 0, 1); }
static void com_QueryInterface(void) { uint32_t o = A32(0); if (A32(2)) MEM32(A32(2)) = o; MEM32(o + O_REF)++; RET(DI_OK, 3); }

static void dev_GetCapabilities(void)
{
    uint32_t d = A32(0), c = A32(1);
    if (c) {   /* DIDEVCAPS: size, flags, devtype, axes, buttons, povs */
        MEM32(c + 4) = 1 /* ATTACHED */;
        MEM32(c + 8) = MEM32(d + O_KIND) == K_MOUSE ? 0x12 : 0x13;
        MEM32(c + 12) = MEM32(d + O_KIND) == K_MOUSE ? 3 : 0;
        MEM32(c + 16) = MEM32(d + O_KIND) == K_MOUSE ? 4 : 256;
        MEM32(c + 20) = 0;
    }
    RET(DI_OK, 2);
}
static void dev_Acquire(void) { FIRST("IDirectInputDevice8A::Acquire"); RET(DI_OK, 1); }
static void dev_Unacquire(void) { RET(DI_OK, 1); }
static void dev_Poll(void) { RET(DI_OK, 1); }
static void dev_SetDataFormat(void)
{
    FIRST("IDirectInputDevice8A::SetDataFormat");
    uint32_t d = A32(0), f = A32(1);
    if (f) MEM32(d + O_FORMAT_SIZE) = MEM32(f + 12);   /* DIDATAFORMAT.dwDataSize */
    RET(DI_OK, 2);
}
/* GetDeviceState(this, size, data): the keyboard as 256 bytes (0x80 = down), the mouse as DIMOUSESTATE(2):
 * lX, lY, lZ relative, then the buttons */
static void dev_GetDeviceState(void)
{
    uint32_t d = A32(0), n = A32(1);
    unsigned char* out = APTR(2);
    if (!out) RET(DIERR_INVALIDPARAM, 3);
    memset(out, 0, n);
    { static int seen[3]; uint32_t k = MEM32(d + O_KIND); if (k < 3 && !seen[k]) { seen[k] = 1; fprintf(stderr, "[dinput8] first GetDeviceState of the %s (%u bytes)\n", k == K_KEYBOARD ? "keyboard" : "mouse", n); } }
    if (MEM32(d + O_KIND) == K_KEYBOARD) {
        for (uint32_t i = 0; i < n && i < 256; i++) out[i] = hotd3_input.keys[i] ? 0x80 : 0;
        { static int said; for (uint32_t i = 0; i < 256 && !said; i++) if (hotd3_input.keys[i]) { said = 1; fprintf(stderr, "[dinput8] the game read key 0x%02X down\n", i); } }
    } else if (n >= 16) {
        int32_t dx, dy;
        hotd3_input_take_mouse_delta(&dx, &dy);
        memcpy(out, &dx, 4), memcpy(out + 4, &dy, 4);
        uint32_t buttons = hotd3_input.mouse_buttons | __atomic_exchange_n(&hotd3_input.mouse_pressed, 0, __ATOMIC_ACQ_REL);
        for (uint32_t b = 0; b < 4 && 12 + b < n; b++) out[12 + b] = buttons & (1u << b) ? 0x80 : 0;
        { static int said; if (!said && hotd3_input.mouse_buttons) { said = 1; fprintf(stderr, "[dinput8] the game read mouse buttons 0x%X\n", hotd3_input.mouse_buttons); } }
    }
    RET(DI_OK, 3);
}
/* Buffered data: none (the game is given state); *count = 0 */
static void dev_GetDeviceData(void) { if (A32(3)) MEM32(A32(3)) = 0; RET(DI_OK, 5); }
static void dev_GetDeviceInfo(void) { RET(DI_OK, 2); }

static void DirectInput8Create(void)
{
    FIRST("DirectInput8Create");
    static int ready;
    if (!ready) {
        ready = 1;
        static const win32hle_shim di[] = {
            {"IDirectInput8A::QueryInterface", com_QueryInterface}, {"IDirectInput8A::AddRef", com_AddRef},
            {"IDirectInput8A::Release", com_Release}, {"IDirectInput8A::CreateDevice", di_CreateDevice},
            {"IDirectInput8A::EnumDevices", di_EnumDevices}, {"IDirectInput8A::GetDeviceStatus", di_GetDeviceStatus},
            {"IDirectInput8A::RunControlPanel", ok3}, {"IDirectInput8A::Initialize", ok3},
            {"IDirectInput8A::FindDevice", ok4}, {"IDirectInput8A::EnumDevicesBySemantics", ok6},
            {"IDirectInput8A::ConfigureDevices", ok5}, {0, 0}};
        static const win32hle_shim dv[] = {
            {"IDirectInputDevice8A::QueryInterface", com_QueryInterface}, {"IDirectInputDevice8A::AddRef", com_AddRef},
            {"IDirectInputDevice8A::Release", com_Release}, {"IDirectInputDevice8A::GetCapabilities", dev_GetCapabilities},
            {"IDirectInputDevice8A::EnumObjects", ok4}, {"IDirectInputDevice8A::GetProperty", ok3},
            {"IDirectInputDevice8A::SetProperty", ok3}, {"IDirectInputDevice8A::Acquire", dev_Acquire},
            {"IDirectInputDevice8A::Unacquire", dev_Unacquire}, {"IDirectInputDevice8A::GetDeviceState", dev_GetDeviceState},
            {"IDirectInputDevice8A::GetDeviceData", dev_GetDeviceData}, {"IDirectInputDevice8A::SetDataFormat", dev_SetDataFormat},
            {"IDirectInputDevice8A::SetEventNotification", ok2},
            {"IDirectInputDevice8A::SetCooperativeLevel", ok3}, {"IDirectInputDevice8A::GetObjectInfo", ok4},
            {"IDirectInputDevice8A::GetDeviceInfo", dev_GetDeviceInfo}, {"IDirectInputDevice8A::RunControlPanel", ok3},
            {"IDirectInputDevice8A::Initialize", ok4}, {"IDirectInputDevice8A::CreateEffect", ok5},
            {"IDirectInputDevice8A::EnumEffects", ok4}, {"IDirectInputDevice8A::GetEffectInfo", ok3},
            {"IDirectInputDevice8A::GetForceFeedbackState", ok2}, {"IDirectInputDevice8A::SendForceFeedbackCommand", ok2},
            {"IDirectInputDevice8A::EnumCreatedEffectObjects", ok4}, {"IDirectInputDevice8A::Escape", ok2},
            {"IDirectInputDevice8A::Poll", dev_Poll}, {"IDirectInputDevice8A::SendDeviceData", ok5},
            {"IDirectInputDevice8A::EnumEffectsInFile", ok5}, {"IDirectInputDevice8A::WriteEffectToFile", ok5},
            {"IDirectInputDevice8A::BuildActionMap", ok4}, {"IDirectInputDevice8A::SetActionMap", ok4},
            {"IDirectInputDevice8A::GetImageInfo", ok2}, {0, 0}};
        g_vt_di = hle_com_vtable(di);
        g_vt_dev = hle_com_vtable(dv);
        g_di = hle_com_new(g_vt_di, O_END);
        MEM32(g_di + O_REF) = 1;
    }
    /* (hinst, version, riid, ppvOut, punkOuter) */
    if (A32(3)) MEM32(A32(3)) = g_di;
    RET(DI_OK, 5);
}

void hotd3_dinput8_register(void)
{
    static const win32hle_shim mod[] = {{"DirectInput8Create", DirectInput8Create}, {0, 0}};
    win32hle_register(mod);
}
