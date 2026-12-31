/* rsx_replay: play recorded frames through the renderer, without the game.
 *
 *   rsx_replay [--frames N] [--warmup N] [--hold N] [--csv file] [--profile file] [--loads N] capture.rrc [capture.rrc ...]
 *
 * A capture is what RSX_CAP_RRC=1 writes (libs/video/rsx_rrc.c): the frame's command words and copies of the memory its
 * draws read. The words go into a ring in guest memory and through the walker and D3D12 backend the game uses, so the
 * time of a frame here is the work of the game's graphics thread. Several captures play in turn, which makes the
 * moving meshes change from frame to frame as they do in the game.
 *
 * --profile file samples the graphics thread every millisecond of the timed part and writes the functions and source
 * lines it was in, most frequent first.
 *
 * Not timed: putting the captured memory in place, and setting the registers a frame starts with. The game's other
 * threads are missing, so the numbers are lower than in the game; compare them only with each other. --loads N adds N
 * busy threads, for a processor that is as occupied as the game keeps it.
 *
 * tools/replay_bench.py runs this with the game's settings and compares builds. */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <timeapi.h>
#include <dbghelp.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ppu_fs.cpp counts the game's file reads for the performance log. Nothing reads files here. */
unsigned long long ps3_fs_reads, ps3_fs_bytes, ps3_fs_us, ps3_fs_worst_us;

typedef uint8_t u8; typedef uint32_t u32; typedef uint64_t u64;

u8* vm_base;
extern u32  cellGcm_syscall_bringup(u32 local_size);
extern void cellGcm_syscall_iomap(u32 ea, u32 io, u32 size);
extern void cellGcm_syscall_set_fifo(u32 put, u32 get);
extern u32  cellGcm_control_guest_addr(void);
extern int  cellGcmSetDisplayBuffer(u32 id, u32 offset, u32 pitch, u32 w, u32 h);
extern int  cellGcmSetFlipCommand(u32 id);
extern int  cellGcm_take_flip_pending(void);
extern void ncaa_perf_start(void);          /* perf_log.cpp */
extern void cellGcm_rsx_process_fifo(void);
extern int  rsx_d3d12_backend_init(u32 w, u32 h, const char* title);
extern void rsx_d3d12_backend_present(void);
extern int  rsx_d3d12_backend_pump_messages(void);

/* runtime/host/host_stubs.c has what the library expects of a host without a game, apart from these two. */
const u64 function_table[4] = { 0 }, function_table_count = 0;

#define RING_EA   0x10000000u           /* main memory; the captures of this title read only graphics memory */
#define RING_SIZE 0x04000000u
#define LOCAL_SIZE 0x10000000u
#define REGS (0x10000u / 4)
#define VP_WORDS (544u * 4u)

typedef struct { u32 off, size; const u8* p; u32 seen; } block_t;     /* seen: 1 + changes known when last checked */
typedef struct { u32 word; u32 block; } event_t;                      /* put `block` in place before ring word `word` */
typedef struct {
    u32 *words, nwords, prologue;       /* the first `prologue` words set the registers the frame starts with */
    event_t* ev; u32 nev;
    u32 *init, ninit;
    block_t* blk; u32 nblk;
    u32 draws, disp[4], ndisp; u32 dispbuf[8][4];
} capture_t;

static u8* s_local;                     /* host address of graphics memory */

static void die(const char* what, const char* arg) { fprintf(stderr, "rsx_replay: %s %s\n", what, arg ? arg : ""); exit(2); }
static void* grow(void* p, u32 n, u32* cap, size_t item)
{
    if (n < *cap) return p;
    *cap = *cap ? *cap * 2 : 4096;
    p = realloc(p, *cap * item);
    if (!p) die("out of memory", NULL);
    return p;
}

static u8* read_file(const char* path, size_t* size)
{
    FILE* f = fopen(path, "rb");
    if (!f) return NULL;
    _fseeki64(f, 0, SEEK_END); *size = (size_t)_ftelli64(f); _fseeki64(f, 0, SEEK_SET);
    u8* b = malloc(*size + 16);
    if (!b || fread(b, 1, *size, f) != *size) die("cannot read", path);
    memset(b + *size, 0, 16);
    fclose(f);
    return b;
}

static const u8 *s_at, *s_end;
static void need(u64 n) { if (n > (u64)(s_end - s_at)) die("the capture is cut short", NULL); }
static u32 r32(void) { u32 v; need(4); memcpy(&v, s_at, 4); s_at += 4; return v; }
static u64 r64(void) { u64 v; need(8); memcpy(&v, s_at, 8); s_at += 8; return v; }
static u64 rvle(void)
{
    u64 v = 0;
    for (int s = 0; s < 64; s += 7) { need(1); const u8 c = *s_at++; v |= (u64)(c & 0x7F) << s; if (!(c & 0x80)) break; }
    return v;
}

/* --- the command stream --- */
static u32 s_capwords;
static void word(capture_t* c, u32 w) { c->words = grow(c->words, c->nwords, &s_capwords, 4); c->words[c->nwords++] = w; }

/* Methods that act when written, or that only the game's own synchronisation uses. Everything else is state. */
static int is_action(u32 reg)
{
    if (reg >= 0xE000u) return 1;                                   /* driver methods: flip, user command */
    if (reg == 0xC40Cu || reg == 0x2328u || reg == 0xA400u) return 1; /* start a copy */
    if (reg > 0xA400u && reg < 0xC000u) return 1;                   /* inline transfer data */
    if (reg >= 0x2000u) return 0;
    return reg <= 0x0110u || (reg >= 0x0B80u && reg < 0x0C00u) || reg == 0x1710u || reg == 0x1714u ||
           reg == 0x17C8u || (reg >= 0x1800u && reg <= 0x1818u) || reg == 0x1824u || reg == 0x1828u ||
           reg == 0x1D70u || reg == 0x1D74u || reg == 0x1D94u || reg == 0x1E9Cu || (reg >= 0x1EFCu && reg < 0x1F80u);
}

/* The recorder wrote most methods as one-word commands. Join them again as libgcm sends them: a block for consecutive
 * registers, a non-incrementing block for repeated ones. The walker then does the work it does in the game. */
static u32 s_run_at, s_run_reg, s_run_n; static int s_run_ni;
static void method(capture_t* c, u32 reg, u32 value)
{
    if (s_run_n && s_run_n < 2047 && (reg >> 13) == (s_run_reg >> 13)) {
        if (!s_run_ni && reg == s_run_reg + s_run_n * 4 && (reg & 0x1FFCu)) {
            word(c, value); s_run_n++; c->words[s_run_at] = s_run_reg | s_run_n << 18; return;
        }
        if (reg == s_run_reg && (s_run_ni || s_run_n == 1)) {
            word(c, value); s_run_n++; s_run_ni = 1; c->words[s_run_at] = 0x40000000u | reg | s_run_n << 18; return;
        }
    }
    s_run_at = c->nwords; s_run_reg = reg; s_run_n = 1; s_run_ni = 0;
    word(c, reg | 1u << 18); word(c, value);
}

/* --- memory --- */
static u8* s_have;                      /* one bit per byte of graphics memory that the capture has set */
static struct { u32 off, size; }* s_chg; static u32 s_nchg, s_capchg;

/* Does the block hold other bytes than the capture has already put there? Fills in what was not set. */
static int place(const block_t* b)
{
    int differs = 0;
    u8* m = s_local + b->off;
    for (u32 i = 0; i < b->size;) {
        const u32 a = b->off + i;
        if (!(a & 7) && b->size - i >= 8 && (s_have[a >> 3] == 0xFF || !s_have[a >> 3])) {
            if (s_have[a >> 3]) differs |= memcmp(m + i, b->p + i, 8) != 0;
            else { memcpy(m + i, b->p + i, 8); s_have[a >> 3] = 0xFF; }
            i += 8; continue;
        }
        if (s_have[a >> 3] >> (a & 7) & 1) differs |= m[i] != b->p[i];
        else { m[i] = b->p[i]; s_have[a >> 3] |= (u8)(1u << (a & 7)); }
        i++;
    }
    return differs;
}

static void use_block(capture_t* c, u32 i, u32 at, u32* capev, u32* capinit)
{
    block_t* b = &c->blk[i];
    int touched = !b->seen;                             /* first use, or changed since it was last in place */
    int over = 0;
    for (u32 k = b->seen ? b->seen - 1 : 0; k < s_nchg; k++)
        if (s_chg[k].off < b->off + b->size && b->off < s_chg[k].off + s_chg[k].size) { over = 1; break; }
    if (!touched && !over) { b->seen = s_nchg + 1; return; }
    if (!over && !place(b)) {
        c->init = grow(c->init, c->ninit, capinit, sizeof *c->init); c->init[c->ninit++] = i;
        b->seen = s_nchg + 1; return;
    }
    /* Rewritten inside the frame: it must arrive just before this draw. */
    if (over) place(b);
    if (memcmp(s_local + b->off, b->p, b->size) || !b->seen) {
        memcpy(s_local + b->off, b->p, b->size);
        c->ev = grow(c->ev, c->nev, capev, sizeof *c->ev); c->ev[c->nev++] = (event_t){ at, i };
        s_chg = grow(s_chg, s_nchg, &s_capchg, sizeof *s_chg); s_chg[s_nchg].off = b->off; s_chg[s_nchg++].size = b->size;
    }
    b->seen = s_nchg + 1;
}

typedef struct { u64 id; u32 i; } id_t;
static int by_id(const void* a, const void* b) { const u64 x = ((const id_t*)a)->id, y = ((const id_t*)b)->id; return (x > y) - (x < y); }
static u32 find_id(const id_t* t, u32 n, u64 id)
{
    u32 lo = 0, hi = n;
    while (lo < hi) { const u32 m = (lo + hi) / 2; if (t[m].id < id) lo = m + 1; else hi = m; }
    if (lo == n || t[lo].id != id) die("the capture refers to memory it does not hold", NULL);
    return t[lo].i;
}

static void load(capture_t* c, const char* path)
{
    size_t size; u8* file = read_file(path, &size);
    if (!file) die("cannot open", path);
    s_at = file; s_end = file + size; s_capwords = 0; s_nchg = 0; s_run_n = 0;
    memset(c, 0, sizeof *c);
    if (r32() != 0x00435252u || r32() != 6 || r32() != 1) die("not a version 6 capture:", path);
    { const u64 n = rvle(); need(n * (15 * 16 + 8 * 24 + 8)); s_at += n * (15 * 16 + 8 * 24 + 8); }

    c->nblk = (u32)rvle(); need((u64)c->nblk * 24);
    c->blk = calloc(c->nblk + 1, sizeof *c->blk);
    id_t* bid = malloc((c->nblk + 1) * sizeof *bid); u64* want = malloc((c->nblk + 1) * sizeof *want);
    for (u32 i = 0; i < c->nblk; i++) {
        c->blk[i].off = r32();
        if (r32() != 0) die("a draw reads main memory, which this player does not map:", path);
        want[i] = r64(); bid[i] = (id_t){ r64(), i };
    }
    const u32 nd = (u32)rvle(); need((u64)nd * 9);
    struct { const u8* p; u32 n; }* data = malloc((nd + 1) * sizeof *data); id_t* did = malloc((nd + 1) * sizeof *did);
    for (u32 i = 0; i < nd; i++) { data[i].n = (u32)rvle(); need(data[i].n); data[i].p = s_at; s_at += data[i].n; did[i] = (id_t){ r64(), i }; }
    qsort(bid, c->nblk, sizeof *bid, by_id); qsort(did, nd, sizeof *did, by_id);
    for (u32 i = 0; i < c->nblk; i++) {
        const u32 k = find_id(did, nd, want[i]);
        c->blk[i].p = data[k].p; c->blk[i].size = data[k].n;
        if ((u64)c->blk[i].off + data[k].n > LOCAL_SIZE) die("memory outside the graphics card:", path);
    }
    { const u64 n = rvle(); need(n * 140);
      if (n) { memcpy(c->dispbuf, s_at, sizeof c->dispbuf); memcpy(&c->ndisp, s_at + 128, 4); if (c->ndisp > 8) c->ndisp = 8; }
      s_at += n * 140; }

    /* The registers stand behind the commands; find them first. */
    const u32 ncmd = (u32)rvle(); const u8* const cmds = s_at;
    for (u32 i = 0; i < ncmd; i++) { need(8); s_at += 8; const u64 m = rvle(); need(m * 8 + 16); s_at += m * 8 + 16; }
    need((VP_WORDS + REGS) * 4);
    const u32 *vp = (const u32*)s_at, *regs = vp + VP_WORDS;      /* x86 reads them unaligned */
    char wp[1024]; snprintf(wp, sizeof wp, "%s.written", path);
    size_t wsize = 0; u8* written = read_file(wp, &wsize);
    if (!written || wsize < REGS / 8) die("missing the list of registers the game has set:", wp);

    for (u32 r = 0; r < REGS; r++)
        if ((written[r >> 3] >> (r & 7) & 1) && !is_action(r * 4)) method(c, r * 4, regs[r]);
    method(c, 0x1E9C, 0);
    for (u32 i = 0; i < VP_WORDS; i++) { if (!(i % 32)) word(c, 0x0B80u | 32u << 18); word(c, vp[i]); }
    s_run_n = 0;
    if (written[(0x1E9Cu / 4) >> 3] >> ((0x1E9Cu / 4) & 7) & 1) method(c, 0x1E9C, regs[0x1E9C / 4]);
    s_run_n = 0;
    c->prologue = c->nwords;

    memset(s_have, 0, LOCAL_SIZE / 8);
    u32 capev = 0, capinit = 0, owed = 0, reg = 0, at = c->nwords; int in_draw = 0;
    s_at = cmds;
    for (u32 i = 0; i < ncmd; i++) {
        const u32 hdr = r32(), val = r32();
        if (hdr == 0x40u) { /* the NOP a recording starts with */ }
        else if (hdr) {
            const u32 n = hdr >> 18 & 0x7FF;
            reg = hdr & 0xFFFCu;
            if (n > 1) { s_run_n = 0; if (!in_draw) at = c->nwords; word(c, hdr); word(c, val); owed = n - 1; }
            else {
                /* The recorder attaches a draw's memory to its END. The backend reads it at the draw, so it must be
                 * there from BEGIN on. */
                if ((reg & 0x1FFCu) == 0x1808u && reg < 0x2000u) { in_draw = val != 0; if (val) { c->draws++; s_run_n = 0; at = c->nwords; } }
                else if (!in_draw && is_action(reg)) { s_run_n = 0; at = c->nwords; }
                method(c, reg, val);
            }
        } else if (owed) { word(c, val); owed--; }
        for (u64 m = rvle(); m--;) use_block(c, find_id(bid, c->nblk, r64()), at, &capev, &capinit);
        need(16); s_at += 16;
    }
    if ((u64)c->nwords * 4 + 64 > RING_SIZE) die("more commands than the ring holds:", path);
    for (u32 i = 1; i < c->nev; i++) if (c->ev[i].word < c->ev[i - 1].word) die("changes out of order:", path);
    fprintf(stderr, "[replay] %s: %u draws, %u words, %u memory blocks, %u changed during the frame\n",
            path, c->draws, c->nwords - c->prologue, c->ninit, c->nev);
    free(bid); free(want); free(data); free(did); free(written);
}

/* --- playing --- */
static LARGE_INTEGER s_freq;
static volatile LONG s_timed;            /* set while the clock runs: the profiler samples only then */
static double now_ms(void) { LARGE_INTEGER t; QueryPerformanceCounter(&t); return (double)t.QuadPart * 1000.0 / (double)s_freq.QuadPart; }

static void drain_to(u32 put_word)
{
    const u32 put = put_word * 4, ctl = cellGcm_control_guest_addr();
    *(volatile u32*)(vm_base + ctl) = _byteswap_ulong(put);
    for (int i = 0; i < 100000; i++) {
        cellGcm_rsx_process_fifo();
        if (_byteswap_ulong(*(volatile u32*)(vm_base + ctl + 4)) == put) return;
    }
    die("the walker stopped before the end of the frame", NULL);
}

static void put_block(const block_t* b) { if (memcmp(s_local + b->off, b->p, b->size)) memcpy(s_local + b->off, b->p, b->size); }

static void frame(const capture_t* c, double* fifo, double* present)
{
    for (u32 i = 0; i < c->ninit; i++) put_block(&c->blk[c->init[i]]);
    for (u32 i = 0; i < c->ndisp; i++) cellGcmSetDisplayBuffer(i, c->dispbuf[i][3], c->dispbuf[i][2], c->dispbuf[i][0], c->dispbuf[i][1]);
    u32* ring = (u32*)(vm_base + RING_EA);
    for (u32 i = 0; i < c->nwords; i++) ring[i] = _byteswap_ulong(c->words[i]);
    cellGcm_syscall_set_fifo(0, 0);
    drain_to(c->prologue);
    double t = 0;
    for (u32 e = 0; e < c->nev;) {
        const u32 at = c->ev[e].word;
        const double t0 = now_ms(); s_timed = 1; drain_to(at); s_timed = 0; t += now_ms() - t0;
        for (; e < c->nev && c->ev[e].word == at; e++) put_block(&c->blk[c->ev[e].block]);
    }
    double t0 = now_ms(); s_timed = 1; drain_to(c->nwords); s_timed = 0; t += now_ms() - t0;
    static u32 buffer;
    if (c->ndisp) cellGcmSetFlipCommand(buffer++ % c->ndisp);
    cellGcm_take_flip_pending();
    t0 = now_ms(); s_timed = 1; rsx_d3d12_backend_present(); s_timed = 0; *present = now_ms() - t0; *fifo = t;
}

static LONG WINAPI commit_on_fault(EXCEPTION_POINTERS* ep)
{
    if (ep->ExceptionRecord->ExceptionCode == EXCEPTION_ACCESS_VIOLATION) {
        const uintptr_t a = ep->ExceptionRecord->ExceptionInformation[1], base = (uintptr_t)vm_base;
        if (vm_base && a >= base && a < base + 0x100000000ull &&
            VirtualAlloc((void*)(a & ~(uintptr_t)0xFFFF), 0x10000, MEM_COMMIT, PAGE_READWRITE)) return EXCEPTION_CONTINUE_EXECUTION;
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

/* --- the profiler --- */
#define MAX_SAMPLES 400000u
static u64 s_pc[MAX_SAMPLES], s_from[MAX_SAMPLES];     /* where it was, and the first address of ours above it */
static volatile LONG s_npc, s_stop;
static HANDLE s_main; static u64 s_lo, s_hi;         /* this program's own code */
static DWORD WINAPI sampler(void* p)
{
    (void)p;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    while (!s_stop) {
        Sleep(1);
        if (!s_timed || s_npc >= (LONG)MAX_SAMPLES || SuspendThread(s_main) == (DWORD)-1) continue;
        CONTEXT c; c.ContextFlags = CONTEXT_FULL;
        if (s_timed && GetThreadContext(s_main, &c)) {
            const u64 pc = c.Rip;
            for (int d = 0; d < 24 && c.Rip && (c.Rip < s_lo || c.Rip >= s_hi); d++) {
                DWORD64 base, frame; void* data;
                RUNTIME_FUNCTION* rf = RtlLookupFunctionEntry(c.Rip, &base, NULL);
                if (rf) RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, c.Rip, rf, &c, &data, &frame, NULL);
                else { c.Rip = *(const DWORD64*)c.Rsp; c.Rsp += 8; }      /* a leaf function */
            }
            s_from[s_npc] = c.Rip; s_pc[s_npc++] = pc;
        }
        ResumeThread(s_main);
    }
    return 0;
}

typedef struct { char name[96]; u32 n; } count_t;
static int by_count(const void* a, const void* b) { return (int)((const count_t*)b)->n - (int)((const count_t*)a)->n; }
static void add_count(count_t* t, u32* n, u32 cap, const char* name)
{
    for (u32 i = 0; i < *n; i++) if (!strcmp(t[i].name, name)) { t[i].n++; return; }
    if (*n < cap) { snprintf(t[*n].name, sizeof t[*n].name, "%s", name); t[(*n)++].n = 1; }
}
static void write_profile(const char* path, double mean_ms)
{
    const HANDLE me = GetCurrentProcess();
    static count_t fn[4096], ln[16384]; u32 nfn = 0, nln = 0;
    SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME);
    SymInitialize(me, NULL, TRUE);
    for (LONG i = 0; i < s_npc; i++) {
        char buf[sizeof(SYMBOL_INFO) + 256], name[96], line[96]; SYMBOL_INFO* si = (SYMBOL_INFO*)buf; DWORD64 d; DWORD d2;
        si->SizeOfStruct = sizeof *si; si->MaxNameLen = 255;
        IMAGEHLP_MODULE64 m; m.SizeOfStruct = sizeof m;
        const int known = SymGetModuleInfo64(me, s_pc[i], &m) != 0;
        const int ours = s_pc[i] >= s_lo && s_pc[i] < s_hi;
        snprintf(name, sizeof name, "%s", known ? m.ModuleName : "?");
        if (SymFromAddr(me, s_pc[i], &d, si)) { if (ours) snprintf(name, sizeof name, "%.95s", si->Name);
                                                else snprintf(name, sizeof name, "%.20s!%.24s", m.ModuleName, si->Name); }
        if (!ours && SymFromAddr(me, s_from[i], &d, si)) { const size_t k = strlen(name); snprintf(name + k, sizeof name - k, " < %.36s", si->Name); }
        add_count(fn, &nfn, 4096, name);
        IMAGEHLP_LINE64 l; l.SizeOfStruct = sizeof l;
        if (SymGetLineFromAddr64(me, ours ? s_pc[i] : s_from[i] - 1, &d2, &l)) {
            const char* f = strrchr(l.FileName, '\\');
            snprintf(line, sizeof line, "%.60s:%lu%s", f ? f + 1 : l.FileName, l.LineNumber, ours ? "" : " (a call)");
            add_count(ln, &nln, 16384, line);
        }
    }
    qsort(fn, nfn, sizeof *fn, by_count); qsort(ln, nln, sizeof *ln, by_count);
    FILE* f = fopen(path, "w");
    if (!f) die("cannot write", path);
    const double k = s_npc ? mean_ms / s_npc : 0;
    fprintf(f, "%ld samples, ms per frame\n\n", (long)s_npc);
    for (u32 i = 0; i < nfn && i < 60; i++) fprintf(f, "%7.2f  %s\n", fn[i].n * k, fn[i].name);
    fprintf(f, "\n");
    for (u32 i = 0; i < nln && i < 100; i++) fprintf(f, "%7.2f  %s\n", ln[i].n * k, ln[i].name);
    fclose(f);
}

static DWORD WINAPI busy(void* p) { volatile u64 x = 0; (void)p; for (;;) x += x * 31 + 7; }
static int by_value(const void* a, const void* b) { const double x = *(const double*)a, y = *(const double*)b; return (x > y) - (x < y); }

int main(int argc, char** argv)
{
    u32 frames = 200, warmup = 40, loads = 0, hold = 1, n = 0; const char *csv = NULL, *profile = NULL;
    capture_t* caps = calloc((size_t)argc, sizeof *caps);
    const char** paths = calloc((size_t)argc, sizeof *paths);
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--frames") && i + 1 < argc) frames = (u32)atoi(argv[++i]);
        else if (!strcmp(argv[i], "--warmup") && i + 1 < argc) warmup = (u32)atoi(argv[++i]);
        else if (!strcmp(argv[i], "--hold") && i + 1 < argc) hold = (u32)atoi(argv[++i]);     /* pictures before the next capture */
        else if (!strcmp(argv[i], "--loads") && i + 1 < argc) loads = (u32)atoi(argv[++i]);
        else if (!strcmp(argv[i], "--csv") && i + 1 < argc) csv = argv[++i];
        else if (!strcmp(argv[i], "--profile") && i + 1 < argc) profile = argv[++i];
        else if (argv[i][0] == '-') die("unknown option", argv[i]);
        else paths[n++] = argv[i];
    }
    if (!hold) hold = 1;
    if (!n || !frames) die("usage: rsx_replay [--frames N] [--warmup N] [--hold N] [--csv file] [--loads N] capture.rrc ...", NULL);
    QueryPerformanceFrequency(&s_freq);
    timeBeginPeriod(1);
    AddVectoredExceptionHandler(1, commit_on_fault);
    vm_base = VirtualAlloc(NULL, 0x100000000ull, MEM_RESERVE, PAGE_READWRITE);
    s_have = malloc(LOCAL_SIZE / 8);
    if (!vm_base || !s_have) die("out of memory", NULL);
    s_local = vm_base + cellGcm_syscall_bringup(0);
    if (!VirtualAlloc(s_local, LOCAL_SIZE, MEM_COMMIT, PAGE_READWRITE) ||
        !VirtualAlloc(vm_base + RING_EA, RING_SIZE, MEM_COMMIT, PAGE_READWRITE)) die("out of memory", NULL);
    cellGcm_syscall_iomap(RING_EA, 0, RING_SIZE);
    for (u32 i = 0; i < n; i++) load(&caps[i], paths[i]);

    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);     /* as the game's graphics thread */
    if (getenv("NCAA_PERF_DIR")) ncaa_perf_start();     /* to measure what the performance log costs */
    if (rsx_d3d12_backend_init(1280, 720, "rsx_replay")) die("no D3D12 device", NULL);
    for (u32 i = 0; i < loads; i++) CreateThread(NULL, 0, busy, NULL, 0, NULL);

    double (*ms)[2] = malloc(sizeof *ms * frames), *total = malloc(sizeof *total * frames), skip[2];
    for (u32 i = 0; i < warmup; i++) { frame(&caps[i / hold % n], &skip[0], &skip[1]); if (rsx_d3d12_backend_pump_messages()) return 3; }
    if (profile) {
        DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &s_main, 0, FALSE, DUPLICATE_SAME_ACCESS);
        const u8* exe = (const u8*)GetModuleHandleW(NULL);
        s_lo = (u64)exe; s_hi = s_lo + ((const IMAGE_NT_HEADERS*)(exe + ((const IMAGE_DOS_HEADER*)exe)->e_lfanew))->OptionalHeader.SizeOfImage;
        CreateThread(NULL, 0, sampler, NULL, 0, NULL);
    }
    for (u32 i = 0; i < frames; i++) {
        frame(&caps[i / hold % n], &ms[i][0], &ms[i][1]);
        total[i] = ms[i][0] + ms[i][1];
        if (rsx_d3d12_backend_pump_messages()) return 3;
    }
    if (csv) {
        FILE* f = fopen(csv, "w");
        if (!f) die("cannot write", csv);
        fprintf(f, "capture,commands_ms,present_ms,total_ms\n");
        for (u32 i = 0; i < frames; i++) fprintf(f, "%u,%.3f,%.3f,%.3f\n", i / hold % n, ms[i][0], ms[i][1], total[i]);
        fclose(f);
    }
    s_stop = 1;
    double a = 0, b = 0;
    for (u32 i = 0; i < frames; i++) { a += ms[i][0]; b += ms[i][1]; }
    qsort(total, frames, sizeof *total, by_value);
    printf("{\"frames\": %u, \"commands_ms\": %.3f, \"present_ms\": %.3f, \"mean_ms\": %.3f, \"median_ms\": %.3f, \"p99_ms\": %.3f}\n",
           frames, a / frames, b / frames, (a + b) / frames, total[frames / 2], total[(u32)((frames - 1) * 0.99)]);
    if (profile) { Sleep(20); write_profile(profile, (a + b) / frames); }
    fflush(NULL);                                   /* every open file: the frame log, too */
    TerminateProcess(GetCurrentProcess(), 0);       /* the driver's worker threads hold no state worth waiting for */
}
