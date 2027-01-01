"""A request for memory that the game's pool cannot meet at first (game/memory.cpp): it waits for room, leaves alone who can do without, and ends the
game with a report when no room comes. Before, the game went on with address 0 and cleared its own program."""
import os, shutil, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__)); ROOT = os.path.dirname(HERE)
MSYS = r'C:\msys64\ucrt64\bin'
cxx = os.environ.get('CXX') or (os.path.join(MSYS, 'g++.exe') if os.path.exists(os.path.join(MSYS, 'g++.exe')) else shutil.which('g++'))
HEAD = r'''
#pragma once
#include <stdint.h>
struct ppu_context { uint64_t gpr[32]; uint64_t lr, ctr; uint32_t thread_id; };
#define PPU_THREAD_LOCAL thread_local
'''
MAIN = r'''
#include "memory.cpp"
#define CHECK(x) do { if (!(x)) { printf("line %d: %s\n", __LINE__, #x); fflush(stdout); _exit(1); } } while (0)
extern "C" { uint8_t* vm_base; PPU_THREAD_LOCAL void (*g_trampoline_fn)(void*); }
static void (*ours[3])(ppu_context*);
static int calls, fails, stops, given; static uint64_t seen_how; static bool never, expect_end;
extern "C" void ppu_register_function(uint64_t at, void (*fn)(ppu_context*)) { ours[at == ALIGNED.code + 4 ? 1 : at == FAILED.code + 4 ? 2 : 0] = fn; }
/* The game's side: no room as long as `fails` says so; without the 2 a failure stops the game, unless the caller took the other way. */
extern "C" void ps3_indirect_call(ppu_context* ctx)
{
    if (ctx->ctr == BACK) { given++; ctx->gpr[3] = 7; return; }
    calls++; seen_how = ctx->gpr[6];
    CHECK(ctx->gpr[3] == 0x1000 && ctx->gpr[5] == 0x2000 && ctx->gpr[7] == 16);
    const bool none = never || fails > 0; if (fails) fails--;
    if (none && !(ctx->gpr[6] & 2)) { stops++; if (ours[2]) { const uint64_t r3 = ctx->gpr[3]; ctx->gpr[3] = 0x3000; ours[2](ctx); ctx->gpr[3] = r3; } }
    for (int i = 4; i < 13; i++) ctx->gpr[i] = 0xDEAD;          /* what a function may change */
    ctx->lr = 0xBAD; ctx->gpr[3] = none ? 0 : 0x18798DF0;
}
extern "C" void ncaa_report_no_memory(unsigned bytes, unsigned) { CHECK(expect_end && bytes == 5000); puts("ok"); fflush(stdout); _exit(0); }
static uint32_t want(int which, uint32_t size, uint64_t how)
{
    ppu_context c = {}; c.gpr[3] = 0x1000; c.gpr[4] = size; c.gpr[5] = 0x2000; c.gpr[6] = how; c.gpr[7] = 16; c.lr = 0x1234; calls = stops = 0;
    ours[which](&c); CHECK(c.lr == 0x1234); return (uint32_t)c.gpr[3];
}
int main()
{
    vm_base = (uint8_t*)calloc(1, 0x01C00000);
    ncaa_memory_link(); CHECK(!ours[0] && !ours[1]);            /* another version of the game: hands off */
    for (const Entry& x : { PLAIN, ALIGNED, FAILED }) { const uint32_t w = _byteswap_ulong(x.code); memcpy(vm_base + x.at, &w, 4); }
    { const uint32_t w = _byteswap_ulong(5000000); memcpy(vm_base + 0x3008, &w, 4); }      /* what the last failure was about: large */
    ncaa_memory_link(); CHECK(ours[0] && ours[1] && word(PLAIN.at) == PLAIN.code + 4 && word(ALIGNED.at) == ALIGNED.code + 4);
    for (int which = 0; which < 2; which++) {
        CHECK(want(which, 100, 0) && calls == 1 && seen_how == 2);              /* room: one call, and nothing else */
        fails = 5; CHECK(want(which, 100, 0) && calls == 6 && !stops);          /* room after a while */
        fails = 1; CHECK(!want(which, 100, 2) && calls == 1);                   /* the caller can do without: no wait */
    }
    fails = 2; CHECK(want(0, 100, 1) && calls == 3 && seen_how == 1);           /* the other way keeps its 1, and waits too */
    fails = 2; CHECK(want(1, 100, 1) && calls == 3 && seen_how == 3 && !stops);
    { const uint32_t w = _byteswap_ulong(7480); memcpy(vm_base + 0x3008, &w, 4); ppu_context c = {}; c.gpr[3] = 0x3000; CHECK(!lost); ours[2](&c); CHECK(lost == 1); }   /* a small one that did not come through here: noted */
    never = expect_end = true; want(1, 5000, 0); CHECK(!"it came back"); return 1;
}
'''

if not cxx: sys.exit('no C++ compiler')
d = tempfile.mkdtemp()
try:
    src, exe = os.path.join(d, 'm.cpp'), os.path.join(d, 'm.exe'); open(src, 'w').write(MAIN); open(os.path.join(d, 'ppu_recomp.h'), 'w').write(HEAD)
    env = dict(os.environ, PATH=MSYS + os.pathsep + os.environ.get('PATH', ''), NCAA_MEMORY_WAIT='300')
    for k in ('NCAA_MEMORY_LOG', 'NCAA_MEMORY_TEST'): env.pop(k, None)
    subprocess.run([cxx, '-std=c++17', '-O1', '-static', '-I', d, '-I', os.path.join(ROOT, 'game'), '-o', exe, src], check=True, env=env)
    r = subprocess.run([exe], capture_output=True, text=True, env=env, timeout=60); print('memory:', r.stdout.strip()); sys.exit(r.returncode)
finally: shutil.rmtree(d, ignore_errors=True)
