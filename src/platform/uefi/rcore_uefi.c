/**********************************************************************************************
*
*   rcore_uefi - raylib's platform layer for UEFI, for Open Doctrines
*
*   PLATFORM: a UEFI application, x86-64, running on the firmware with no operating system
*       - Screen:   the Graphics Output Protocol, presented with Blt (any pixel format,
*                   including firmware that has no linear framebuffer at all)
*       - Keyboard: the Simple Text Input Ex protocol
*       - Mouse:    every Absolute Pointer and Simple Pointer the firmware has
*       - Time:     the time-stamp counter (src/platform/uefi/syscalls.c)
*
*   HOW IT IS BUILT. As the DOS one: raylib is built as PLATFORM=Memory (rlsw, no OS
*   windowing) and this file is copied over platforms/rcore_memory.c.
*
*   KEYS ARE PRESSES, NOT STATES. UEFI reports a keystroke when a key goes down and again
*   for each typematic repeat, and never when it comes up. A key is held from its first
*   stroke until its repeats stop: 550 ms after the first (the usual typematic delay),
*   150 ms after a repeat. A tap is a press and, a few frames later, a release, which is
*   what every shortcut in the game wants; holding an arrow pans the map, after the
*   delay. Modifiers come with each stroke's shift state, where the firmware reports one.
*
*   LICENSE: zlib/libpng, as raylib (this file started from the game's DOS layer, itself
*   from raylib's rcore_memory.c, Copyright (c) 2025-2026 Ramon Santamaria (@raysan5)
*   and contributors).
*
**********************************************************************************************/

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <time.h>

#if defined(OD_UEFI_TARGET)
    #include "efi.h"            // src/platform/uefi, put on raylib's include path by CMake
    extern int od_uefi_console_on;
#endif

//----------------------------------------------------------------------------------
// Types and Structures Definition
//----------------------------------------------------------------------------------
#define OD_UEFI_MAX_POINTERS 8
static void UefiUsbMiceInit(void);

typedef struct {
    unsigned int *pixels;           // rlsw's frame (see SRC_R), width x height
    uint32_t *row;                  // the frame as the firmware's Blt takes it: B, G, R, X bytes
    int width, height;
    double timeBase;
#if defined(OD_UEFI_TARGET)
    EFI_GRAPHICS_OUTPUT_PROTOCOL *gop;
    EFI_SIMPLE_TEXT_INPUT_EX_PROTOCOL *keysEx;
    EFI_ABSOLUTE_POINTER_PROTOCOL *abs[OD_UEFI_MAX_POINTERS];
    int absCount;
    EFI_SIMPLE_POINTER_PROTOCOL *rel[OD_UEFI_MAX_POINTERS];
    int relCount;
    int physicalPointers;               // pointers with a device behind them, not the console splitter's
    int usbMice;                        // USB mice read directly (UefiUsbMiceInit)
#endif
} PlatformData;

//----------------------------------------------------------------------------------
// Global Variables Definition
//----------------------------------------------------------------------------------
extern CoreData CORE;                   // Global CORE state context

static PlatformData platform = { 0 };   // Platform specific data

int InitPlatform(void);
void ClosePlatform(void);

//----------------------------------------------------------------------------------
// Keyboard
//----------------------------------------------------------------------------------
static double uefiKeyUntil[MAX_KEYBOARD_KEYS];     // when a held key counts as let go

static void UefiPress(int key, int ch, double now)
{
    if ((key <= 0) || (key >= MAX_KEYBOARD_KEYS)) return;
    if (CORE.Input.Keyboard.currentKeyState[key])
    {
        CORE.Input.Keyboard.keyRepeatInFrame[key] = 1;
        uefiKeyUntil[key] = now + 0.150;
    }
    else
    {
        CORE.Input.Keyboard.currentKeyState[key] = 1;
        uefiKeyUntil[key] = now + 0.550;
        if (CORE.Input.Keyboard.keyPressedQueueCount < MAX_KEY_PRESSED_QUEUE)
            CORE.Input.Keyboard.keyPressedQueue[CORE.Input.Keyboard.keyPressedQueueCount++] = key;
    }
    if ((ch != 0) && (CORE.Input.Keyboard.charPressedQueueCount < MAX_CHAR_PRESSED_QUEUE))
        CORE.Input.Keyboard.charPressedQueue[CORE.Input.Keyboard.charPressedQueueCount++] = ch;
}

// A printable character -> the key it is on, US layout.
static int UefiKeyOfChar(int c)
{
    if ((c >= 'a') && (c <= 'z')) return KEY_A + (c - 'a');
    if ((c >= 'A') && (c <= 'Z')) return KEY_A + (c - 'A');
    if ((c >= '0') && (c <= '9')) return KEY_ZERO + (c - '0');
    switch (c)
    {
        case ' ': return KEY_SPACE;
        case ')': return KEY_ZERO;  case '!': return KEY_ONE;   case '@': return KEY_TWO;
        case '#': return KEY_THREE; case '$': return KEY_FOUR;  case '%': return KEY_FIVE;
        case '^': return KEY_SIX;   case '&': return KEY_SEVEN; case '*': return KEY_EIGHT;
        case '(': return KEY_NINE;
        case '-': case '_': return KEY_MINUS;
        case '=': case '+': return KEY_EQUAL;
        case '[': case '{': return KEY_LEFT_BRACKET;
        case ']': case '}': return KEY_RIGHT_BRACKET;
        case '\\': case '|': return KEY_BACKSLASH;
        case ';': case ':': return KEY_SEMICOLON;
        case '\'': case '"': return KEY_APOSTROPHE;
        case '`': case '~': return KEY_GRAVE;
        case ',': case '<': return KEY_COMMA;
        case '.': case '>': return KEY_PERIOD;
        case '/': case '?': return KEY_SLASH;
        default: return 0;
    }
}

// UEFI scan codes (the keys with no character).
static int UefiKeyOfScan(int scan)
{
    switch (scan)
    {
        case 0x01: return KEY_UP;       case 0x02: return KEY_DOWN;
        case 0x03: return KEY_RIGHT;    case 0x04: return KEY_LEFT;
        case 0x05: return KEY_HOME;     case 0x06: return KEY_END;
        case 0x07: return KEY_INSERT;   case 0x08: return KEY_DELETE;
        case 0x09: return KEY_PAGE_UP;  case 0x0A: return KEY_PAGE_DOWN;
        case 0x15: return KEY_F11;      case 0x16: return KEY_F12;
        case 0x17: return KEY_ESCAPE;
        default:
            if ((scan >= 0x0B) && (scan <= 0x14)) return KEY_F1 + (scan - 0x0B);
            return 0;
    }
}

#if defined(OD_UEFI_TARGET)
static void UefiFeedKey(const EFI_KEY_DATA *k, double now)
{
    const uint32_t shiftState = k->KeyState.KeyShiftState;
    int ctrl = 0;
    if (shiftState & EFI_SHIFT_STATE_VALID)
    {
        CORE.Input.Keyboard.currentKeyState[KEY_LEFT_SHIFT]    = (shiftState & EFI_LEFT_SHIFT_PRESSED) != 0;
        CORE.Input.Keyboard.currentKeyState[KEY_RIGHT_SHIFT]   = (shiftState & EFI_RIGHT_SHIFT_PRESSED) != 0;
        CORE.Input.Keyboard.currentKeyState[KEY_LEFT_CONTROL]  = (shiftState & EFI_LEFT_CONTROL_PRESSED) != 0;
        CORE.Input.Keyboard.currentKeyState[KEY_RIGHT_CONTROL] = (shiftState & EFI_RIGHT_CONTROL_PRESSED) != 0;
        CORE.Input.Keyboard.currentKeyState[KEY_LEFT_ALT]      = (shiftState & EFI_LEFT_ALT_PRESSED) != 0;
        CORE.Input.Keyboard.currentKeyState[KEY_RIGHT_ALT]     = (shiftState & EFI_RIGHT_ALT_PRESSED) != 0;
        ctrl = (shiftState & (EFI_LEFT_CONTROL_PRESSED | EFI_RIGHT_CONTROL_PRESSED)) != 0;
        // No stroke says a modifier came up, so a held one lapses like any key.
        const int mods[6] = { KEY_LEFT_SHIFT, KEY_RIGHT_SHIFT, KEY_LEFT_CONTROL, KEY_RIGHT_CONTROL, KEY_LEFT_ALT, KEY_RIGHT_ALT };
        for (int i = 0; i < 6; i++) if (CORE.Input.Keyboard.currentKeyState[mods[i]]) uefiKeyUntil[mods[i]] = now + 0.550;
    }

    const int c = k->Key.UnicodeChar;
    if (k->Key.ScanCode != 0) { UefiPress(UefiKeyOfScan(k->Key.ScanCode), 0, now); return; }
    switch (c)
    {
        case 0x08: UefiPress(KEY_BACKSPACE, 0, now); return;
        case 0x09: UefiPress(KEY_TAB, 0, now); return;
        case 0x0D: UefiPress(KEY_ENTER, 0, now); return;
        case 0x1B: UefiPress(KEY_ESCAPE, 0, now); return;
        default: break;
    }
    // Ctrl+letter, as firmware without shift state reports it: the control code.
    if ((c >= 1) && (c <= 26))
    {
        CORE.Input.Keyboard.currentKeyState[KEY_LEFT_CONTROL] = 1;
        uefiKeyUntil[KEY_LEFT_CONTROL] = now + 0.150;
        UefiPress(KEY_A + (c - 1), 0, now);
        return;
    }
    if (c >= 0x20) UefiPress(UefiKeyOfChar(c), ctrl ? 0 : c, now);
}
#endif

//----------------------------------------------------------------------------------
// Frame
//----------------------------------------------------------------------------------
static const char *uefiCursor[19] = {
    "X           ", "XX          ", "X.X         ", "X..X        ", "X...X       ",
    "X....X      ", "X.....X     ", "X......X    ", "X.......X   ", "X........X  ",
    "X.........X ", "X..........X", "X......XXXXX", "X...X..X    ", "X..XX..X    ",
    "X.X  X..X   ", "XX   X..X   ", "      X..X  ", "       XX   "
};

// rlsw's frame is BGRA bytes (RLSW_FRAMEBUFFER_OUTPUT_BGRA, as on DOS), which read as a
// little-endian word is 0xAARRGGBB -- the layout of EFI_GRAPHICS_OUTPUT_BLT_PIXEL with
// the alpha where Reserved is. So it goes to Blt as it stands.
static void ConvertFrame(void)
{
    const int n = platform.width*platform.height;
#if defined(RLSW_FRAMEBUFFER_OUTPUT_BGRA) && RLSW_FRAMEBUFFER_OUTPUT_BGRA
    memcpy(platform.row, platform.pixels, (size_t)n*4);
#else
    for (int i = 0; i < n; i++)
    {
        const uint32_t p = platform.pixels[i];
        platform.row[i] = ((p & 0xFF) << 16) | (p & 0xFF00) | ((p >> 16) & 0xFF);
    }
#endif
    if (CORE.Input.Mouse.cursorHidden) return;
    const int cx = (int)CORE.Input.Mouse.currentPosition.x, cy = (int)CORE.Input.Mouse.currentPosition.y;
    for (int y = 0; y < 19; y++)
    {
        if ((cy + y < 0) || (cy + y >= platform.height)) continue;
        for (int x = 0; x < 12; x++)
        {
            const char c = uefiCursor[y][x];
            if ((c == ' ') || (cx + x < 0) || (cx + x >= platform.width)) continue;
            platform.row[(cy + y)*platform.width + cx + x] = (c == 'X')? 0x00000000u : 0x00FFFFFFu;
        }
    }
}

static void PresentFrame(void)
{
#if defined(OD_UEFI_TARGET)
    if (platform.gop)
        platform.gop->Blt(platform.gop, (EFI_GRAPHICS_OUTPUT_BLT_PIXEL *)platform.row, EfiBltBufferToVideo,
                          0, 0, 0, 0, (UINTN)platform.width, (UINTN)platform.height, 0);
#endif
}

#if defined(OD_UEFI_TARGET)
// The mode closest to what the game asked for without being larger, at least 800x600;
// the current mode when none qualifies. Setting a mode clears the screen.
static int UefiSetMode(int wantW, int wantH)
{
    EFI_GRAPHICS_OUTPUT_PROTOCOL *gop = NULL;
    if (EFI_ERROR(od_efi_bs->LocateProtocol(&EFI_GRAPHICS_OUTPUT_PROTOCOL_GUID, NULL, (void **)&gop)) || !gop)
    {
        TRACELOG(LOG_WARNING, "UEFI: no Graphics Output Protocol: this firmware has no graphics console");
        return 0;
    }
    platform.gop = gop;
    int best = -1;
    long bestScore = -1;
    for (uint32_t m = 0; m < gop->Mode->MaxMode; m++)
    {
        EFI_GRAPHICS_OUTPUT_MODE_INFORMATION *info = NULL;
        UINTN size = 0;
        if (EFI_ERROR(gop->QueryMode(gop, m, &size, &info)) || !info) continue;
        const long w = info->HorizontalResolution, h = info->VerticalResolution;
        if ((w <= wantW) && (h <= wantH) && (w >= 800) && (h >= 600) && (w*h > bestScore)) { bestScore = w*h; best = (int)m; }
        od_efi_bs->FreePool(info);
    }
    if ((best >= 0) && ((uint32_t)best != gop->Mode->Mode)) gop->SetMode(gop, (uint32_t)best);
    platform.width = (int)gop->Mode->Info->HorizontalResolution;
    platform.height = (int)gop->Mode->Info->VerticalResolution;
    TRACELOG(LOG_INFO, "UEFI: GOP mode %u of %u: %ix%i, pixel format %d", gop->Mode->Mode, gop->Mode->MaxMode,
             platform.width, platform.height, (int)gop->Mode->Info->PixelFormat);
    return 1;
}

static void UefiFindInput(void)
{
    od_efi_bs->LocateProtocol(&EFI_SIMPLE_TEXT_INPUT_EX_PROTOCOL_GUID, NULL, (void **)&platform.keysEx);
    if (!platform.keysEx) TRACELOG(LOG_WARNING, "UEFI: no extended keyboard protocol; plain keystrokes only");

    UINTN n = 0;
    EFI_HANDLE *handles = NULL;
    // A boot manager connects drivers only to what it needs to boot: the
    // console's keyboard and screen, the disk. A mouse is neither, so on
    // OVMF and most PCs its USB device sits unbound and no pointer protocol
    // exists until something connects it. Connect everything, recursively,
    // as the UEFI shell's "connect -r" does; drivers already bound are left.
    if (!EFI_ERROR(od_efi_bs->LocateHandleBuffer(AllHandles, NULL, NULL, &n, &handles)))
    {
        for (UINTN i = 0; i < n; i++) od_efi_bs->ConnectController(handles[i], NULL, NULL, 1);
        od_efi_bs->FreePool(handles);
    }
    n = 0; handles = NULL;
    if (!EFI_ERROR(od_efi_bs->LocateHandleBuffer(ByProtocol, &EFI_ABSOLUTE_POINTER_PROTOCOL_GUID, NULL, &n, &handles)))
    {
        for (UINTN i = 0; (i < n) && (platform.absCount < OD_UEFI_MAX_POINTERS); i++)
        {
            EFI_ABSOLUTE_POINTER_PROTOCOL *p = NULL;
            if (!EFI_ERROR(od_efi_bs->HandleProtocol(handles[i], &EFI_ABSOLUTE_POINTER_PROTOCOL_GUID, (void **)&p)) && p)
            {
                p->Reset(p, 0);
                platform.abs[platform.absCount++] = p;
                void *dp = NULL;
                if (!EFI_ERROR(od_efi_bs->HandleProtocol(handles[i], &EFI_DEVICE_PATH_PROTOCOL_GUID, &dp)) && dp) platform.physicalPointers++;
            }
        }
        od_efi_bs->FreePool(handles);
    }
    n = 0; handles = NULL;
    if (!EFI_ERROR(od_efi_bs->LocateHandleBuffer(ByProtocol, &EFI_SIMPLE_POINTER_PROTOCOL_GUID, NULL, &n, &handles)))
    {
        for (UINTN i = 0; (i < n) && (platform.relCount < OD_UEFI_MAX_POINTERS); i++)
        {
            EFI_SIMPLE_POINTER_PROTOCOL *p = NULL;
            if (!EFI_ERROR(od_efi_bs->HandleProtocol(handles[i], &EFI_SIMPLE_POINTER_PROTOCOL_GUID, (void **)&p)) && p)
            {
                p->Reset(p, 0);
                platform.rel[platform.relCount++] = p;
                void *dp = NULL;
                if (!EFI_ERROR(od_efi_bs->HandleProtocol(handles[i], &EFI_DEVICE_PATH_PROTOCOL_GUID, &dp)) && dp) platform.physicalPointers++;
            }
        }
        od_efi_bs->FreePool(handles);
    }
    if (platform.physicalPointers == 0) UefiUsbMiceInit();
    TRACELOG(LOG_INFO, "UEFI: %d absolute and %d relative pointer(s), %d with a device; %d USB mouse/mice read directly",
             platform.absCount, platform.relCount, platform.physicalPointers, platform.usbMice);
}

// ── USB mice read directly ──
//
// When the firmware has no mouse driver -- OVMF has none, and nor do some PCs
// -- the only pointers are the console splitter's, with nothing behind them.
// Every USB mouse also speaks the HID boot protocol, a fixed report of
// buttons, dx, dy and wheel, and USB I/O lets anyone ask for it: switch the
// interface to boot protocol and have the host controller deliver each
// report to a callback. That is all a mouse driver does that the game needs.
typedef struct { volatile int32_t dx, dy, wheel; volatile uint8_t buttons; } OdUsbMouse;
static OdUsbMouse odUsbMouse;

static EFI_STATUS EFIAPI UefiUsbMouseReport(void *data, UINTN length, void *context, uint32_t status)
{
    (void)context;
    if ((status != 0) || (data == NULL) || (length < 3)) return EFI_SUCCESS;
    const uint8_t *r = (const uint8_t *)data;
    odUsbMouse.buttons = r[0];
    odUsbMouse.dx += (int8_t)r[1];
    odUsbMouse.dy += (int8_t)r[2];
    if (length >= 4) odUsbMouse.wheel += (int8_t)r[3];
    return EFI_SUCCESS;
}

static void UefiUsbMiceInit(void)
{
    UINTN n = 0;
    EFI_HANDLE *handles = NULL;
    if (EFI_ERROR(od_efi_bs->LocateHandleBuffer(ByProtocol, &EFI_USB_IO_PROTOCOL_GUID, NULL, &n, &handles))) return;
    for (UINTN i = 0; i < n; i++)
    {
        EFI_USB_IO_PROTOCOL *usb = NULL;
        if (EFI_ERROR(od_efi_bs->HandleProtocol(handles[i], &EFI_USB_IO_PROTOCOL_GUID, (void **)&usb)) || !usb) continue;
        EFI_USB_INTERFACE_DESCRIPTOR in;
        if (EFI_ERROR(usb->UsbGetInterfaceDescriptor(usb, &in))) continue;
        // HID (3), boot interface (1), mouse (2).
        if ((in.InterfaceClass != 3) || (in.InterfaceSubClass != 1) || (in.InterfaceProtocol != 2)) continue;
        uint8_t endpoint = 0;
        UINTN interval = 10;
        for (uint8_t e = 0; e < in.NumEndpoints; e++)
        {
            EFI_USB_ENDPOINT_DESCRIPTOR ep;
            if (EFI_ERROR(usb->UsbGetEndpointDescriptor(usb, e, &ep))) continue;
            if (((ep.Attributes & 3) == 3) && (ep.EndpointAddress & 0x80)) { endpoint = ep.EndpointAddress; if (ep.Interval) interval = ep.Interval; break; }
        }
        if (!endpoint) continue;
        uint32_t st = 0;
        EFI_USB_DEVICE_REQUEST setProtocol = { 0x21, 0x0B, 0, in.InterfaceNumber, 0 };   // SET_PROTOCOL: boot
        usb->UsbControlTransfer(usb, &setProtocol, EfiUsbNoData, 100, NULL, 0, &st);
        EFI_USB_DEVICE_REQUEST setIdle = { 0x21, 0x0A, 0, in.InterfaceNumber, 0 };       // SET_IDLE: report on change
        usb->UsbControlTransfer(usb, &setIdle, EfiUsbNoData, 100, NULL, 0, &st);
        if (!EFI_ERROR(usb->UsbAsyncInterruptTransfer(usb, endpoint, 1, interval, 8, UefiUsbMouseReport, NULL))) platform.usbMice++;
    }
    od_efi_bs->FreePool(handles);
}

static void UefiPollPointers(void)
{
    float x = CORE.Input.Mouse.currentPosition.x, y = CORE.Input.Mouse.currentPosition.y;
    for (int i = 0; i < platform.absCount; i++)
    {
        EFI_ABSOLUTE_POINTER_PROTOCOL *p = platform.abs[i];
        EFI_ABSOLUTE_POINTER_STATE s;
        if (p->GetState(p, &s) != EFI_SUCCESS) continue;
        const EFI_ABSOLUTE_POINTER_MODE *m = p->Mode;
        if ((m->AbsoluteMaxX > m->AbsoluteMinX) && (m->AbsoluteMaxY > m->AbsoluteMinY))
        {
            x = (float)((double)(s.CurrentX - m->AbsoluteMinX)*platform.width/(double)(m->AbsoluteMaxX - m->AbsoluteMinX));
            y = (float)((double)(s.CurrentY - m->AbsoluteMinY)*platform.height/(double)(m->AbsoluteMaxY - m->AbsoluteMinY));
        }
        CORE.Input.Mouse.currentButtonState[MOUSE_BUTTON_LEFT]  = (s.ActiveButtons & 1) != 0;
        CORE.Input.Mouse.currentButtonState[MOUSE_BUTTON_RIGHT] = (s.ActiveButtons & 2) != 0;
    }
    for (int i = 0; i < platform.relCount; i++)
    {
        EFI_SIMPLE_POINTER_PROTOCOL *p = platform.rel[i];
        EFI_SIMPLE_POINTER_STATE s;
        if (p->GetState(p, &s) != EFI_SUCCESS) continue;   // EFI_NOT_READY: nothing moved
        // Counts per millimetre (the console splitter rescales every mouse to
        // its own 65536). Sixteen pixels a millimetre is a 400-dpi mouse at
        // one pixel a count, about what a desktop does without acceleration.
        const double rx = p->Mode->ResolutionX? (double)p->Mode->ResolutionX : 1.0;
        const double ry = p->Mode->ResolutionY? (double)p->Mode->ResolutionY : 1.0;
        x += (float)(s.RelativeMovementX*16.0/rx);
        y += (float)(s.RelativeMovementY*16.0/ry);
        if (s.RelativeMovementZ != 0) CORE.Input.Mouse.currentWheelMove.y = (s.RelativeMovementZ > 0)? -1.0f : 1.0f;
        CORE.Input.Mouse.currentButtonState[MOUSE_BUTTON_LEFT]  = s.LeftButton != 0;
        CORE.Input.Mouse.currentButtonState[MOUSE_BUTTON_RIGHT] = s.RightButton != 0;
    }
    if (platform.usbMice > 0)
    {
        // Taken at TPL_NOTIFY, where the controller's callback cannot run.
        const UINTN old = od_efi_bs->RaiseTPL(TPL_NOTIFY);
        const int32_t dx = odUsbMouse.dx, dy = odUsbMouse.dy, wheel = odUsbMouse.wheel;
        const uint8_t buttons = odUsbMouse.buttons;
        odUsbMouse.dx = odUsbMouse.dy = odUsbMouse.wheel = 0;
        od_efi_bs->RestoreTPL(old);
        x += (float)dx;     // a boot report counts in device units: one pixel each
        y += (float)dy;
        if (wheel != 0) CORE.Input.Mouse.currentWheelMove.y = (wheel > 0)? 1.0f : -1.0f;
        CORE.Input.Mouse.currentButtonState[MOUSE_BUTTON_LEFT]   = (buttons & 1) != 0;
        CORE.Input.Mouse.currentButtonState[MOUSE_BUTTON_RIGHT]  = (buttons & 2) != 0;
        CORE.Input.Mouse.currentButtonState[MOUSE_BUTTON_MIDDLE] = (buttons & 4) != 0;
    }
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x > platform.width - 1) x = (float)(platform.width - 1);
    if (y > platform.height - 1) y = (float)(platform.height - 1);
    CORE.Input.Mouse.currentPosition.x = x;
    CORE.Input.Mouse.currentPosition.y = y;
    CORE.Input.Touch.position[0] = CORE.Input.Mouse.currentPosition;
}
#endif

//----------------------------------------------------------------------------------
// Module Functions Definition: Window and Graphics Device
//----------------------------------------------------------------------------------

bool WindowShouldClose(void)
{
    if (CORE.Window.ready) return CORE.Window.shouldClose;
    else return true;
}

void ToggleFullscreen(void) { }
void ToggleBorderlessWindowed(void) { }
void MaximizeWindow(void) { }
void MinimizeWindow(void) { }
void RestoreWindow(void) { }
void SetWindowState(unsigned int flags) { CORE.Window.flags |= (flags & FLAG_FULLSCREEN_MODE); }
void ClearWindowState(unsigned int flags) { (void)flags; }
void SetWindowIcon(Image image) { (void)image; }
void SetWindowIcons(Image *images, int count) { (void)images; (void)count; }
void SetWindowTitle(const char *title) { CORE.Window.title = title; }
void SetWindowPosition(int x, int y) { (void)x; (void)y; }
void SetWindowMonitor(int monitor) { (void)monitor; }
void SetWindowMinSize(int width, int height) { CORE.Window.screenMin.width = width; CORE.Window.screenMin.height = height; }
void SetWindowMaxSize(int width, int height) { CORE.Window.screenMax.width = width; CORE.Window.screenMax.height = height; }
void SetWindowSize(int width, int height) { (void)width; (void)height; }
void SetWindowOpacity(float opacity) { (void)opacity; }
void SetWindowFocused(void) { }
void *GetWindowHandle(void) { return NULL; }

int GetMonitorCount(void) { return 1; }
int GetCurrentMonitor(void) { return 0; }
Vector2 GetMonitorPosition(int monitor) { (void)monitor; return (Vector2){ 0, 0 }; }
int GetMonitorWidth(int monitor) { (void)monitor; return platform.width; }
int GetMonitorHeight(int monitor) { (void)monitor; return platform.height; }
int GetMonitorPhysicalWidth(int monitor) { (void)monitor; return 0; }
int GetMonitorPhysicalHeight(int monitor) { (void)monitor; return 0; }
int GetMonitorRefreshRate(int monitor) { (void)monitor; return 60; }
const char *GetMonitorName(int monitor) { (void)monitor; return "UEFI GOP"; }
Vector2 GetWindowPosition(void) { return (Vector2){ 0, 0 }; }
Vector2 GetWindowScaleDPI(void) { return (Vector2){ 1.0f, 1.0f }; }

void SetClipboardText(const char *text) { (void)text; }
const char *GetClipboardText(void) { return NULL; }
Image GetClipboardImage(void) { Image image = { 0 }; return image; }

void ShowCursor(void) { CORE.Input.Mouse.cursorHidden = false; }
void HideCursor(void) { CORE.Input.Mouse.cursorHidden = true; }
void EnableCursor(void)
{
    SetMousePosition(CORE.Window.screen.width/2, CORE.Window.screen.height/2);
    CORE.Input.Mouse.cursorHidden = false;
    CORE.Input.Mouse.cursorLocked = false;
}
void DisableCursor(void)
{
    SetMousePosition(CORE.Window.screen.width/2, CORE.Window.screen.height/2);
    CORE.Input.Mouse.cursorHidden = true;
    CORE.Input.Mouse.cursorLocked = true;
}

void SwapScreenBuffer(void)
{
    rlCopyFramebuffer(0, 0, CORE.Window.render.width, CORE.Window.render.height, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8, platform.pixels);
    ConvertFrame();
    PresentFrame();
}

//----------------------------------------------------------------------------------
// Module Functions Definition: Misc
//----------------------------------------------------------------------------------

double GetTime(void)
{
    struct timespec ts = { 0 };
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec*1e-9 - platform.timeBase;
}

void OpenURL(const char *url)
{
    TRACELOG(LOG_INFO, "SYSTEM: no browser on this platform: %s", url);
}

//----------------------------------------------------------------------------------
// Module Functions Definition: Inputs
//----------------------------------------------------------------------------------

int SetGamepadMappings(const char *mappings) { (void)mappings; return 0; }
void SetGamepadVibration(int gamepad, float leftMotor, float rightMotor, float duration)
{
    (void)gamepad; (void)leftMotor; (void)rightMotor; (void)duration;
}

void SetMousePosition(int x, int y)
{
    CORE.Input.Mouse.currentPosition = (Vector2){ (float)x, (float)y };
    CORE.Input.Mouse.previousPosition = CORE.Input.Mouse.currentPosition;
}

void SetMouseCursor(int cursor) { CORE.Input.Mouse.cursor = cursor; }

const char *GetKeyName(int key) { (void)key; return ""; }

void PollInputEvents(void)
{
#if SUPPORT_GESTURES_SYSTEM
    UpdateGestures();
#endif

    CORE.Input.Keyboard.keyPressedQueueCount = 0;
    CORE.Input.Keyboard.charPressedQueueCount = 0;
    CORE.Input.Mouse.currentWheelMove.x = 0;
    CORE.Input.Mouse.currentWheelMove.y = 0;
    CORE.Input.Mouse.previousPosition = CORE.Input.Mouse.currentPosition;
    CORE.Input.Gamepad.lastButtonPressed = 0;

    for (int i = 0; i < MAX_TOUCH_POINTS; i++) CORE.Input.Touch.previousTouchState[i] = CORE.Input.Touch.currentTouchState[i];
    for (int i = 0; i < MAX_KEYBOARD_KEYS; i++)
    {
        CORE.Input.Keyboard.previousKeyState[i] = CORE.Input.Keyboard.currentKeyState[i];
        CORE.Input.Keyboard.keyRepeatInFrame[i] = 0;
    }
    for (int i = 0; i < MAX_MOUSE_BUTTONS; i++) CORE.Input.Mouse.previousButtonState[i] = CORE.Input.Mouse.currentButtonState[i];

    const double now = GetTime();
    for (int i = 0; i < MAX_KEYBOARD_KEYS; i++)
        if (CORE.Input.Keyboard.currentKeyState[i] && (uefiKeyUntil[i] > 0) && (now >= uefiKeyUntil[i]))
        {
            CORE.Input.Keyboard.currentKeyState[i] = 0;
            uefiKeyUntil[i] = 0;
        }

#if defined(OD_UEFI_TARGET)
    for (int guard = 0; guard < 64; guard++)
    {
        EFI_KEY_DATA k;
        memset(&k, 0, sizeof(k));
        if (platform.keysEx)
        {
            if (platform.keysEx->ReadKeyStrokeEx(platform.keysEx, &k) != EFI_SUCCESS) break;
        }
        else if (od_efi_st->ConIn->ReadKeyStroke(od_efi_st->ConIn, &k.Key) != EFI_SUCCESS) break;
        UefiFeedKey(&k, now);
    }
    UefiPollPointers();
#endif

    if ((CORE.Input.Keyboard.exitKey != KEY_NULL) && CORE.Input.Keyboard.currentKeyState[CORE.Input.Keyboard.exitKey] &&
        !CORE.Input.Keyboard.previousKeyState[CORE.Input.Keyboard.exitKey]) CORE.Window.shouldClose = true;
}

//----------------------------------------------------------------------------------
// Module Internal Functions Definition
//----------------------------------------------------------------------------------

int InitPlatform(void)
{
    if (rlGetVersion() != RL_OPENGL_SOFTWARE)
    {
        TRACELOG(LOG_FATAL, "PLATFORM: UEFI needs the software renderer (GRAPHICS_API_OPENGL_SOFTWARE)");
        return -1;
    }

#if defined(OD_UEFI_TARGET)
    if (!UefiSetMode(CORE.Window.screen.width, CORE.Window.screen.height)) return -1;
    // The firmware's text console draws on the same screen; from here on the log
    // file alone gets stdout (syscalls.c).
    od_uefi_console_on = 0;
    if (od_efi_st->ConOut->EnableCursor) od_efi_st->ConOut->EnableCursor(od_efi_st->ConOut, 0);
#else
    platform.width = CORE.Window.screen.width;
    platform.height = CORE.Window.screen.height;
#endif
    atexit(ClosePlatform);

    CORE.Window.screen.width = platform.width;
    CORE.Window.screen.height = platform.height;
    CORE.Window.display.width = platform.width;
    CORE.Window.display.height = platform.height;
    CORE.Window.render.width = platform.width;
    CORE.Window.render.height = platform.height;
    CORE.Window.currentFbo.width = platform.width;
    CORE.Window.currentFbo.height = platform.height;
    CORE.Window.flags |= FLAG_FULLSCREEN_MODE;

    platform.pixels = (unsigned int *)RL_CALLOC((size_t)platform.width*platform.height, sizeof(unsigned int));
    platform.row = (uint32_t *)RL_CALLOC((size_t)platform.width*platform.height, 4);
    if ((platform.pixels == NULL) || (platform.row == NULL))
    {
        TRACELOG(LOG_FATAL, "PLATFORM: out of memory for a %ix%i frame", platform.width, platform.height);
        return -1;
    }

#if defined(OD_UEFI_TARGET)
    UefiFindInput();
#endif
    platform.timeBase = 0.0;
    platform.timeBase = GetTime();

    CORE.Window.ready = true;
    CORE.Input.Mouse.currentPosition = (Vector2){ platform.width/2.0f, platform.height/2.0f };

    InitTimer();
    CORE.Storage.basePath = GetWorkingDirectory();

    TRACELOG(LOG_INFO, "PLATFORM: UEFI: %ix%i", platform.width, platform.height);
    return 0;
}

void ClosePlatform(void)
{
#if defined(OD_UEFI_TARGET)
    // Back to the firmware's text console, for the shell or the boot menu.
    od_uefi_console_on = 1;
    if (od_efi_st->ConOut->ClearScreen) od_efi_st->ConOut->ClearScreen(od_efi_st->ConOut);
#endif
    RL_FREE(platform.pixels);
    RL_FREE(platform.row);
    platform.pixels = NULL;
    platform.row = NULL;
}

// EOF
