/* frame_timer.c: two changes to the game's own frame timers (hooked in by tools/ppu_hotfix.py, FRAME TIMERS).
 *
 * LoopCore, LoopSimulation and LoopRender each run off a timer object. func_005C5EC8 asks it whether the next round is
 * due, and func_005C5B70 sets the round's step: the period (mode 0; the simulation's, 1/30 s) or the time since the last
 * round (modes 1 and 2; the drawing thread's). The game moves the camera and every player by that step.
 *
 * 1. Even steps. LoopRender starts a frame when it can, some 5 ms sooner or later than the last time, so its measured
 *    steps go 12, 21, 17, 12 ms, while the pictures are shown exactly 16.7 ms apart: people move unevenly. Here a step is
 *    a whole number of the display's ticks (59.94 a second), and what that adds or leaves out goes to the next steps. No
 *    time is lost or gained, and only this thread's steps change. NCAA_EVEN_STEPS=0: the measured steps.
 * 2. Sleep between rounds. LoopSimulation has no sleep in its idle function in a match (on the console a hardware thread
 *    was its own), and asked for the time 200,000 times a second, for 60% of the time. It sleeps until a timer is due.
 *    NCAA_LOOP_REST=0: it polls.
 *
 * The time LoopRender has given out so far goes to the renderer with each picture (cellGcm_frame_time), which needs it
 * for the pictures in between (RSX_FPS). */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif

extern uint8_t* vm_base;
void cellGcm_frame_time(uint64_t ns);

enum { TIMER_MODE = 0x2C, TIMER_TOTAL = 0x48, TIMER_STEP = 0x68, TIMER_STEP_S = 0x74 };
#define TICK_NS (1001.0e9 / 60000.0)

static uint32_t get32(uint32_t a) { uint32_t v; memcpy(&v, vm_base + a, 4); return _byteswap_ulong(v); }
static uint64_t get64(uint32_t a) { uint64_t v; memcpy(&v, vm_base + a, 8); return _byteswap_uint64(v); }
static void put32(uint32_t a, uint32_t v) { v = _byteswap_ulong(v); memcpy(vm_base + a, &v, 4); }
static void put64(uint32_t a, uint64_t v) { v = _byteswap_uint64(v); memcpy(vm_base + a, &v, 8); }
static int on(const char* name) { const char* e = getenv(name); return !(e && e[0] == '0'); }

/* The step for a measured one. owed: what the thread has measured and not been given yet. */
double ncaa_even_step(double* owed, double step)
{
    *owed += step;
    const double ticks = floor(*owed / TICK_NS + 0.5);
    double s = step;                                    /* faster than the display: as measured */
    if (ticks >= 1.0) s = ticks * TICK_NS + (*owed - ticks * TICK_NS) * 0.05;       /* and 5% of the rest: a slow drift is followed */
    *owed -= s;
    return s;
}

/* After func_005C5B70 has set the step of the timer at t. */
void ncaa_timer_step(uint32_t t)
{
    static __thread int render;                         /* 1: LoopRender, -1: another thread */
    static int even = -1;
    static double owed;
    if (!render) {
        PWSTR w = NULL;
        render = SUCCEEDED(GetThreadDescription(GetCurrentThread(), &w)) && w && wcsstr(w, L"LoopRender") ? 1 : -1;
        LocalFree(w);
    }
    if (render < 0 || get32(t + TIMER_MODE) == 0) return;
    if (even < 0) even = on("NCAA_EVEN_STEPS");
    int64_t step = (int64_t)get64(t + TIMER_STEP);
    if (even && step > 0 && step < 250000000) {
        step = (int64_t)(ncaa_even_step(&owed, (double)step) + 0.5);
        const float s = (float)((double)step * 1e-9); uint32_t bits; memcpy(&bits, &s, 4);
        put64(t + TIMER_STEP, (uint64_t)step); put32(t + TIMER_STEP_S, bits);
    }
    cellGcm_frame_time(get64(t + TIMER_TOTAL) + (uint64_t)step);
}

/* func_005C5EC8 has asked a timer: left is the time until its round, 0 or less when that begins now. */
static __thread struct { int asked, due; int64_t left; HANDLE timer; } t_loop;
void ncaa_timer_left(int64_t left)
{
    if (left <= 0) { t_loop.due = 1; return; }
    if (!t_loop.asked || left < t_loop.left) t_loop.left = left;
    t_loop.asked = 1;
}

/* The game's wait for the renderer (00F23B4C). It puts a label command into the command buffer and polls the label word
 * with sleeps of 50 and 250 us until the renderer has written the value. A sleep that short is timed by spinning, and
 * this wait alone was 21% of a core in plays (LoopRender, every frame); timed by a timer instead it ends up to a
 * millisecond late. Here the thread sleeps on the word itself: the renderer wakes it when it writes the label
 * (g_rsx_label_written, rsx_commands.c). seen: the value the game has just read. Returns 0: not here, sleep as the game
 * does (NCAA_LABEL_WAIT=0); 1: the word has changed; 2: a millisecond went by, which stands for four of the game's
 * sleeps. */
extern void (*g_rsx_label_written)(uint32_t ea);     /* rsx_commands.c */
static void label_written(uint32_t ea) { if (vm_base) WakeByAddressAll(vm_base + ea); }
int ncaa_label_wait(uint32_t ea, uint32_t seen)
{
    static int wait = -1; if (wait < 0) { wait = on("NCAA_LABEL_WAIT"); if (wait) g_rsx_label_written = label_written; }
    if (!wait || !ea || !vm_base) return 0;
    uint32_t raw = _byteswap_ulong(seen);
    const int woken = WaitOnAddress(vm_base + ea, &raw, sizeof raw, 1) != 0;
    static int log = -1; static volatile LONG n[2]; static volatile LONG64 due;       /* NCAA_LABEL_LOG=1: every 10 s how the waits ended */
    if (log < 0) { const char* e = getenv("NCAA_LABEL_LOG"); log = e && e[0] == '1'; }
    if (log) {
        InterlockedIncrement(&n[woken]);
        const LONG64 now = (LONG64)GetTickCount64(), d = due;
        if (now >= d && InterlockedCompareExchange64(&due, now + 10000, d) == d)
            fprintf(stderr, "[label] waits ended by the renderer's write %ld, by the millisecond %ld\n", InterlockedExchange(&n[1], 0), InterlockedExchange(&n[0], 0));
    }
    return woken ? 1 : 2;
}

/* The idle function of a loop that would poll: nothing to do until the first of the timers it asked. */
void ncaa_loop_rest(void)
{
    static int rest = -1; if (rest < 0) rest = on("NCAA_LOOP_REST");
    const int idle = t_loop.asked && !t_loop.due; const int64_t left = t_loop.left;
    t_loop.asked = t_loop.due = 0;
    if (!rest || !idle) return;
    if (left < 300000) { SwitchToThread(); return; }    /* a sleep can end 0.2 ms late */
    if (!t_loop.timer) t_loop.timer = CreateWaitableTimerExW(NULL, NULL, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    const int64_t ns = (left > 2000000 ? 2000000 : left) - 200000;     /* no longer than 2 ms: the game may change a timer or end the loop */
    LARGE_INTEGER at; at.QuadPart = -(ns / 100);
    if (t_loop.timer && SetWaitableTimer(t_loop.timer, &at, 0, NULL, NULL, FALSE)) WaitForSingleObject(t_loop.timer, 5);
    else Sleep(1);
}
