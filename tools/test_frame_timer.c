/* Tests game/frame_timer.c: the drawing thread's steps become whole display ticks, no time is lost or gained, and no other
 * thread's or fixed timer's steps change. Built and run by tools/test_c_programs.py. */
#include "../game/frame_timer.c"

static uint8_t mem[4096]; uint8_t* vm_base = mem;
void (*g_rsx_label_written)(uint32_t ea);        /* the renderer's hook (rsx_commands.c), which ncaa_label_wait sets */
static uint64_t told; void cellGcm_frame_time(uint64_t ns) { told = ns; }
static int bad;
#define CHECK(x, ...) do { if (!(x)) { bad++; printf("FAILED line %d: %s ", __LINE__, #x); printf(__VA_ARGS__); printf("\n"); } } while (0)

static double noise(void) { static uint32_t s = 1; s = s * 1664525u + 1013904223u; return (double)(s >> 8) / 8388608.0 - 1.0; }      /* -1 to 1 */

/* A frame every `every` ms, begun up to `late` ms off. most: how far a step may lie from a whole number of ticks. */
static void steady(const char* what, double every, double late, double ticks, double most)
{
    double owed = 0, at = 0, begun = 0, given = 0, worst = 0, off = 0;
    for (int i = 0; i < 100000; i++) {
        at += every * 1e6;
        const double now = at + noise() * late * 1e6, step = now - begun; begun = now;
        const double s = ncaa_even_step(&owed, step); given += s;
        const double n = floor(s / TICK_NS + 0.5), away = fabs(s - n * TICK_NS) * 1e-6;
        if (i > 100 && away > worst) worst = away;
        if (i > 100 && ticks > 0 && fabs(n - ticks) > 0.5) off++;
        CHECK(s > 0 && fabs(owed) <= TICK_NS, "%s: step %.3f ms, owed %.3f ms", what, s * 1e-6, owed * 1e-6);
        if (bad > 5) return;
    }
    CHECK(fabs(given - begun) <= TICK_NS, "%s: %.3f ms gained", what, (given - begun) * 1e-6);
    CHECK(worst <= most, "%s: a step %.3f ms off a whole tick", what, worst);
    CHECK(off == 0, "%s: %.0f steps of another length", what, off);
}

static DWORD WINAPI run(LPVOID render)
{
    if (render) SetThreadDescription(GetCurrentThread(), L"ppu LoopRender");
    const uint32_t t = 256; const uint64_t was = 20000000, total = 5000000000ull;
    for (int mode = 0; mode < 3; mode++) {
        put32(t + TIMER_MODE, (uint32_t)mode); put64(t + TIMER_TOTAL, total); put64(t + TIMER_STEP, was); put32(t + TIMER_STEP_S, 0); told = 0;
        ncaa_timer_step(t);
        const uint64_t now = get64(t + TIMER_STEP);
        if (!render || !mode) CHECK(now == was && !get32(t + TIMER_STEP_S) && !told, "mode %d: step %llu", mode, (unsigned long long)now);
        else {
            const uint32_t b = get32(t + TIMER_STEP_S); float s; memcpy(&s, &b, 4);
            CHECK(now != was && fabs((double)now - TICK_NS) < 1e6 && fabs(s - now * 1e-9) < 1e-6 && told == total + now, "mode %d: step %llu, %f s", mode, (unsigned long long)now, s);
        }
    }
    return 0;
}

int main(void)
{
    steady("plays", TICK_NS * 1e-6, 5, 1, 0.52);
    steady("cutscenes", TICK_NS * 2e-6, 5, 2, 0.52);
    steady("a display that is 0.1% slower", TICK_NS * 1.001e-6, 5, 0, 0.6);
    steady("40 ms a frame", 40, 6, 0, 0.6);
    steady("faster than the display", 4, 1, 0, 1e9);
    for (int i = 0; i < 2; i++) { HANDLE h = CreateThread(NULL, 0, run, (void*)(intptr_t)i, 0, NULL); WaitForSingleObject(h, INFINITE); CloseHandle(h); }
    printf(bad ? "FAILED\n" : "PASS\n");
    return bad != 0;
}
