/* SDL3 gamepads -> cellPad.
 *
 * A host thread owns SDL: it initialises the gamepad subsystem, pumps events
 * (hotplug, button and axis updates) at about 250 Hz, and writes a snapshot of
 * each of the four host ports. cellPad asks for that snapshot through the host
 * provider hook (patches/ps3recomp/0023-cellpad-host-provider.patch), which
 * runs on guest threads and must not block, so it only copies under a mutex.
 *
 * Any SDL3-supported pad works: Xbox (XInput/GameInput), DualShock 3/4,
 * DualSense, Switch Pro, generic HID with a mapping in SDL's database. Buttons
 * map by position (SOUTH = cross, EAST = circle, WEST = square, NORTH =
 * triangle), so a Xbox A and a PlayStation cross both confirm.
 *
 * A port SDL has no pad on falls back to the runtime's XInput backend, and port
 * 0 to the keyboard after that; PAD_FILE / PAD_SCRIPT still override both.
 * NCAA_NO_SDL=1 skips all of this. */
#include <SDL3/SDL.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <atomic>
#include <mutex>
#include <thread>

#include "cellPad.h"   /* has its own extern "C" */

namespace {

constexpr int kPorts = 4;
constexpr int kDeadzone = 7849;          /* XInput's left-stick deadzone */
constexpr int kTriggerDigital = 30 * 128; /* L2/R2 digital bit threshold */

struct Slot {
    SDL_Gamepad*      pad = nullptr;
    SDL_JoystickID    id = 0;
    bool              connected = false;
    CellPadHostReport report{};
    uint16_t          rumble_lo = 0, rumble_hi = 0;
    bool              rumble_dirty = false;
    int               logged = 0;
};

std::mutex        g_lock;
Slot              g_slots[kPorts];
std::atomic<bool> g_run{false};
std::thread       g_thread;

uint8_t stick(Sint16 v)
{
    int x = v;
    if (x > -kDeadzone && x < kDeadzone) return 128;
    int u = (x + 32768) >> 8;            /* 0..255, 128 centred */
    return (uint8_t)(u < 0 ? 0 : u > 255 ? 255 : u);
}

uint8_t trigger(Sint16 v)
{
    int u = v <= 0 ? 0 : v >> 7;         /* 0..32767 -> 0..255 */
    return (uint8_t)(u > 255 ? 255 : u);
}

CellPadHostReport read_pad(SDL_Gamepad* p)
{
    struct { SDL_GamepadButton b; uint16_t bit; } const map[] = {
        { SDL_GAMEPAD_BUTTON_SOUTH,          CELL_PAD_CTRL_CROSS },
        { SDL_GAMEPAD_BUTTON_EAST,           CELL_PAD_CTRL_CIRCLE },
        { SDL_GAMEPAD_BUTTON_WEST,           CELL_PAD_CTRL_SQUARE },
        { SDL_GAMEPAD_BUTTON_NORTH,          CELL_PAD_CTRL_TRIANGLE },
        { SDL_GAMEPAD_BUTTON_BACK,           CELL_PAD_CTRL_SELECT },
        { SDL_GAMEPAD_BUTTON_START,          CELL_PAD_CTRL_START },
        { SDL_GAMEPAD_BUTTON_LEFT_STICK,     CELL_PAD_CTRL_L3 },
        { SDL_GAMEPAD_BUTTON_RIGHT_STICK,    CELL_PAD_CTRL_R3 },
        { SDL_GAMEPAD_BUTTON_LEFT_SHOULDER,  CELL_PAD_CTRL_L1 },
        { SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, CELL_PAD_CTRL_R1 },
        { SDL_GAMEPAD_BUTTON_DPAD_UP,        CELL_PAD_CTRL_UP },
        { SDL_GAMEPAD_BUTTON_DPAD_DOWN,      CELL_PAD_CTRL_DOWN },
        { SDL_GAMEPAD_BUTTON_DPAD_LEFT,      CELL_PAD_CTRL_LEFT },
        { SDL_GAMEPAD_BUTTON_DPAD_RIGHT,     CELL_PAD_CTRL_RIGHT },
    };
    CellPadHostReport r{};
    for (auto& m : map)
        if (SDL_GetGamepadButton(p, m.b)) r.buttons |= m.bit;
    r.lx = stick(SDL_GetGamepadAxis(p, SDL_GAMEPAD_AXIS_LEFTX));
    r.ly = stick(SDL_GetGamepadAxis(p, SDL_GAMEPAD_AXIS_LEFTY));   /* SDL: down = +, PS3: down = 255 */
    r.rx = stick(SDL_GetGamepadAxis(p, SDL_GAMEPAD_AXIS_RIGHTX));
    r.ry = stick(SDL_GetGamepadAxis(p, SDL_GAMEPAD_AXIS_RIGHTY));
    Sint16 l2 = SDL_GetGamepadAxis(p, SDL_GAMEPAD_AXIS_LEFT_TRIGGER);
    Sint16 r2 = SDL_GetGamepadAxis(p, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER);
    r.l2 = trigger(l2);
    r.r2 = trigger(r2);
    if (l2 > kTriggerDigital) r.buttons |= CELL_PAD_CTRL_L2;
    if (r2 > kTriggerDigital) r.buttons |= CELL_PAD_CTRL_R2;
    return r;
}

void open_pad(SDL_JoystickID id)
{
    std::lock_guard<std::mutex> g(g_lock);
    for (auto& s : g_slots) if (s.pad && s.id == id) return;
    for (int i = 0; i < kPorts; i++) {
        Slot& s = g_slots[i];
        if (s.pad) continue;
        SDL_Gamepad* p = SDL_OpenGamepad(id);
        if (!p) {
            printf("[sdl3] could not open gamepad %u: %s\n", (unsigned)id, SDL_GetError());
            return;
        }
        s = Slot{};
        s.pad = p; s.id = id;
        const char* name = SDL_GetGamepadName(p);
        const char* type = SDL_GetGamepadStringForType(SDL_GetGamepadType(p));
        printf("[sdl3] gamepad connected: \"%s\" (%s) -> pad port %d\n",
               name ? name : "?", type ? type : "unknown", i);
        return;
    }
    printf("[sdl3] gamepad %u ignored: all %d ports in use\n", (unsigned)id, kPorts);
}

void close_pad(SDL_JoystickID id)
{
    std::lock_guard<std::mutex> g(g_lock);
    for (int i = 0; i < kPorts; i++) {
        Slot& s = g_slots[i];
        if (!s.pad || s.id != id) continue;
        SDL_CloseGamepad(s.pad);
        s = Slot{};
        printf("[sdl3] gamepad disconnected from pad port %d\n", i);
    }
}

void pump()
{
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");  /* the window is not SDL's */
    if (!SDL_Init(SDL_INIT_GAMEPAD)) {
        printf("[sdl3] SDL_Init(GAMEPAD) failed: %s -- XInput/keyboard input only\n", SDL_GetError());
        return;
    }
    printf("[sdl3] SDL %d.%d.%d gamepad input ready\n",
           SDL_VERSIONNUM_MAJOR(SDL_GetVersion()), SDL_VERSIONNUM_MINOR(SDL_GetVersion()),
           SDL_VERSIONNUM_MICRO(SDL_GetVersion()));
    while (g_run.load(std::memory_order_relaxed)) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_EVENT_GAMEPAD_ADDED)   open_pad(e.gdevice.which);
            if (e.type == SDL_EVENT_GAMEPAD_REMOVED) close_pad(e.gdevice.which);
        }
        {
            std::lock_guard<std::mutex> g(g_lock);
            for (auto& s : g_slots) {
                s.connected = s.pad && SDL_GamepadConnected(s.pad);
                if (!s.connected) continue;
                const uint16_t before = s.report.buttons;
                s.report = read_pad(s.pad);
                /* The first few button changes per port, as proof input flows. */
                if (s.report.buttons != before && s.logged < 12) {
                    s.logged++;
                    printf("[sdl3] pad port %d buttons=0x%04x lx=%u ly=%u\n", (int)(&s - g_slots),
                           s.report.buttons, s.report.lx, s.report.ly);
                }
                if (s.rumble_dirty) {
                    SDL_RumbleGamepad(s.pad, s.rumble_lo, s.rumble_hi, 0);  /* 0 = until changed */
                    s.rumble_dirty = false;
                }
            }
        }
        SDL_Delay(4);
    }
    {
        std::lock_guard<std::mutex> g(g_lock);
        for (auto& s : g_slots) { if (s.pad) SDL_CloseGamepad(s.pad); s = Slot{}; }
    }
    SDL_Quit();
}

int provider_poll(int port, CellPadHostReport* out)
{
    if (port < 0 || port >= kPorts) return 0;
    std::lock_guard<std::mutex> g(g_lock);
    const Slot& s = g_slots[port];
    if (!s.connected) return 0;
    *out = s.report;
    return 1;
}

void provider_rumble(int port, uint16_t lo, uint16_t hi)
{
    if (port < 0 || port >= kPorts) return;
    std::lock_guard<std::mutex> g(g_lock);
    Slot& s = g_slots[port];
    if (s.rumble_lo == lo && s.rumble_hi == hi) return;
    s.rumble_lo = lo; s.rumble_hi = hi; s.rumble_dirty = true;
}

} // namespace

/* Called once from main() before the guest starts (so before cellPadInit). */
extern "C" void ncaa_sdl_input_start(void)
{
    const char* off = getenv("NCAA_NO_SDL");
    if (off && off[0] && off[0] != '0') {
        printf("[sdl3] disabled by NCAA_NO_SDL\n");
        return;
    }
    g_run = true;
    g_thread = std::thread(pump);
    g_thread.detach();   /* lives for the process; the guest exits via ExitProcess */
    cellPad_set_host_provider(provider_poll, provider_rumble);
}
