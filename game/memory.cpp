/* The game's own requests for memory. It has pools of a fixed size, and after the intro two threads load files into the same one. Each
 * takes up to 10 MB for a file and gives it back once the file is unpacked. If both want it at the same moment, the second finds no room.
 * EA's answer is to stop: it writes to address 0, which ends a PS3 game. Here such a write does nothing, so the game went on, cleared
 * "its" 10 MB from address 0 on, and with them its own program: LOADING for ever, about once in fifteen starts on a busy PC.
 *
 * So a request that fails waits until it can be met. If that takes too long, the game ends with a report. Some requests do not come through
 * here, and only their failure does: a small one is noted in the log, a large one ends the game. docs/memory.md has the story.
 * NCAA_MEMORY_WAIT=<ms>: how long at most (30000), 0: as EA made it. NCAA_MEMORY_LOG=1: every request of 1 MB and more.
 * NCAA_MEMORY_TEST=<ms>: fills the pool before the first request of 10 MB, and empties it that much later. */
#include <windows.h>
#include <atomic>
#include <vector>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ppu_recomp.h"
#include "mods.h"

extern "C" {
extern uint8_t* vm_base;
void ppu_register_function(uint64_t addr, void (*fn)(ppu_context*));
void ps3_indirect_call(ppu_context* ctx);
extern PPU_THREAD_LOCAL void (*g_trampoline_fn)(void*);
void ncaa_report_no_memory(unsigned bytes, unsigned seconds);    /* crash_report.cpp */
}

namespace {
/* Places in the official v1.02: where the game keeps the address of a function, and that function. The first two take (pool, size, name,
 * how), the second one an alignment behind that. In `how`, 1 means from the upper end, and the plain one then ignores the rest; 2 means that
 * the caller can do without. FAILED is called when there is no room: (three words: the pool's name, what for, size). BACK gives back: (pool, address). */
struct Entry { uint32_t at, code; };
const Entry PLAIN = { 0x01BED358, 0x00434414 }, ALIGNED = { 0x01BED360, 0x0043448C }, FAILED = { 0x01BEC138, 0x0041F1A8 };
enum : uint32_t { BACK = 0x004345AC, LARGE = 10u << 20, HARMLESS = 0xF000 };     /* what is written to the first 64 KB goes nowhere */
enum : uint64_t { MAY_FAIL = 2 };
unsigned most = 30000; bool log_them;
thread_local bool trying;                                        /* in request(): it will ask again */
std::atomic<unsigned> waited{0}, lost{0}, test{0};

uint32_t word(uint32_t at) { uint32_t w; memcpy(&w, vm_base + at, 4); return _byteswap_ulong(w); }

uint32_t ask(ppu_context* ctx, uint32_t code, const uint64_t (&with)[6])
{
    for (int i = 0; i < 6; i++) ctx->gpr[3 + i] = with[i];
    const bool was = trying;
    ctx->ctr = code; trying = most != 0;
    ps3_indirect_call(ctx);
    while (g_trampoline_fn) { void (*f)(void*) = g_trampoline_fn; g_trampoline_fn = nullptr; f(ctx); }
    trying = was;
    return (uint32_t)ctx->gpr[3];
}

void request(ppu_context* ctx, uint32_t code)
{
    uint64_t with[6]; for (int i = 0; i < 6; i++) with[i] = ctx->gpr[3 + i];
    const uint64_t lr = ctx->lr, how = with[3];
    const uint32_t size = (uint32_t)with[1];
    const bool upper = code == PLAIN.code && (uint32_t)how == 1;
    if (most && !upper) with[3] = how | MAY_FAIL;                /* so that EA's own code does not stop */

    std::vector<uint32_t> full;
    const unsigned keep = size >= LARGE && !(how & 3) ? test.exchange(0) : 0;
    if (keep) { uint64_t w[6]; memcpy(w, with, sizeof w); w[3] = how | MAY_FAIL; while (full.size() < 64) { const uint32_t a = ask(ctx, code, w); if (!a) break; full.push_back(a); } }

    uint32_t got = ask(ctx, code, with);
    if (log_them && size >= 1u << 20) fprintf(stderr, "[memory] %u bytes, how %u, at %08X%s, thread %u, %llu ms\n", size, (unsigned)how, got, got ? "" : " (no room)", (unsigned)ctx->thread_id, GetTickCount64());
    if (!got && most && !(how & MAY_FAIL)) {
        const ULONGLONG from = GetTickCount64(); ULONGLONG t = 0;
        while (!got && t < most) {
            Sleep(upper ? 16 : 1);
            t = GetTickCount64() - from;
            if (t >= keep) { for (uint32_t a : full) { const uint64_t w[6] = { with[0], a }; ask(ctx, BACK, w); } full.clear(); }
            got = ask(ctx, code, with);
        }
        if (++waited <= 50 || !got) fprintf(stderr, "[memory] no room for %u bytes, thread %u: %s after %llu ms\n", size, (unsigned)ctx->thread_id, got ? "there" : "still none", t);
        if (!got) ncaa_report_no_memory(size, most / 1000);      /* does not come back */
    }
    ctx->gpr[3] = got; ctx->lr = lr;
}
extern "C" void ncaa_memory_failed(ppu_context* ctx)
{
    if (trying) return;
    const uint32_t about = (uint32_t)ctx->gpr[3], pool = word(about), what = word(about + 4), size = word(about + 8);
    if (++lost <= 50) fprintf(stderr, "[memory] no room for %u bytes, thread %u, in \"%.60s\" for \"%.60s\": the game does without\n", size, (unsigned)ctx->thread_id,
        pool ? (const char*)vm_base + pool : "", what ? (const char*)vm_base + what : "");
    if (size >= HARMLESS) ncaa_report_no_memory(size, 0);
}
extern "C" void ncaa_memory_plain(ppu_context* ctx) { request(ctx, PLAIN.code); }
extern "C" void ncaa_memory_aligned(ppu_context* ctx) { request(ctx, ALIGNED.code); }
}

/* As in menus.cpp: the game's code asks this program only for an address at which none of its functions begins. */
void ncaa_memory_link(void)
{
    const char* e = getenv("NCAA_MEMORY_WAIT"); if (e && *e) most = (unsigned)strtoul(e, NULL, 10);
    e = getenv("NCAA_MEMORY_LOG"); log_them = e && *e == '1';
    e = getenv("NCAA_MEMORY_TEST"); if (e) test = (unsigned)strtoul(e, NULL, 10);
    if (!most && !log_them && !test) return;
    for (const Entry& x : { PLAIN, ALIGNED })
        if (word(x.at) != x.code) { fprintf(stderr, "[memory] another version of the game: a request for memory that fails does not wait\n"); return; }
    ppu_register_function(PLAIN.code + 4, ncaa_memory_plain); ppu_register_function(ALIGNED.code + 4, ncaa_memory_aligned);
    for (const Entry& x : { PLAIN, ALIGNED }) { const uint32_t w = _byteswap_ulong(x.code + 4); memcpy(vm_base + x.at, &w, 4); }
    if (most && word(FAILED.at) == FAILED.code) { ppu_register_function(FAILED.code + 4, ncaa_memory_failed); const uint32_t w = _byteswap_ulong(FAILED.code + 4); memcpy(vm_base + FAILED.at, &w, 4); }
}
