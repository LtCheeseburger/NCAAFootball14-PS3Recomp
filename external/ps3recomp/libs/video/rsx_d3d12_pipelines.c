/*
 * ps3recomp - guest pipelines built ahead of time and on several threads.
 * See rsx_d3d12_pipelines.h.
 */
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <d3d12.h>
#include <d3dcompiler.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define RSX_PIPE_INTERNAL
#include "rsx_d3d12_pipelines.h"

enum { NEW = 0, QUEUED, BUSY, DONE, FAILED };

typedef struct Shader { u64 h; size_t len; int fragment; volatile int state; ID3DBlob* blob; char* text; } Shader;
typedef struct Program { u32 hash, len; int fragment, from_draw, saved, keep, queued, form2; const u8* code; Shader* vs; } Program;     /* form2: a vertex program's second form (vs2_text) */
typedef struct Pipe { RsxPipeKey k; u32 h, fp_addr; int state, asked, saved, literal; ID3D12PipelineState* pso; } Pipe;
typedef struct Job { Pipe* pipe; Shader* shader; Program* program; } Job;      /* one of the three */
typedef struct Queue { Job* j; u32 head, n, cap; } Queue;      /* head..n */
typedef struct Text { char* a; char* b; } Text;

enum { PROG_N = 8192, SHADER_N = 32768, PIPE_N = 262144, LIST_MAX = 32768 };   /* tables: powers of two, at most half full */
static Program*  s_prog[PROG_N];   static u32 s_prog_n;
static Shader*   s_shader[SHADER_N]; static u32 s_shader_n;
static Pipe*     s_pipe[PIPE_N];   static u32 s_pipe_n;
static Queue     s_urgent, s_later;
static SRWLOCK   s_lock = SRWLOCK_INIT;       /* the tables, the queues and every state */
static CONDITION_VARIABLE s_work = CONDITION_VARIABLE_INIT, s_done = CONDITION_VARIABLE_INIT;
static SRWLOCK   s_file = SRWLOCK_INIT;       /* the two files */
static RsxPipeBuilder s_b;
static char      s_dir[512];
static int       s_threads, s_ahead, s_started, s_loaded;
static int       s_file_form = -1;            /* the "#form" line that stands last in our own list; -1: none */
static HANDLE    s_thread[16];
static unsigned  s_waited_n, s_built, s_ahead_busy; static int s_ahead_open; static double s_waited, s_idle_at, s_t0;

static double now(void) { LARGE_INTEGER f, c; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&c); return (double)c.QuadPart / (double)f.QuadPart; }
#define LOCK()   AcquireSRWLockExclusive(&s_lock)
#define UNLOCK() ReleaseSRWLockExclusive(&s_lock)

static void push(Queue* q, Pipe* p, Shader* s, Program* v)
{
    if (q->n == q->cap) {
        if (q->head > q->cap / 2) { memmove(q->j, q->j + q->head, sizeof(Job) * (q->n - q->head)); q->n -= q->head; q->head = 0; }
        else { const u32 c = q->cap ? q->cap * 2 : 1024; Job* j = (Job*)realloc(q->j, sizeof(Job) * c); if (!j) return; q->j = j; q->cap = c; }
    }
    const Job j = { p, s, v };
    q->j[q->n++] = j;
    WakeConditionVariable(&s_work);
}
/* The next job that nobody has taken, now BUSY. */
static int pop(Queue* q, Job* out)
{
    while (q->head < q->n) {
        const Job j = q->j[q->head++];
        if (j.pipe && j.pipe->state == QUEUED) { j.pipe->state = BUSY; *out = j; return 1; }
        if (j.shader && j.shader->state == QUEUED) { j.shader->state = BUSY; *out = j; return 1; }
        if (j.program && !j.program->vs) { *out = j; return 1; }
    }
    q->head = q->n = 0;
    return 0;
}

/* ---- the tables, under s_lock ---- */
static Program** prog_at(int fragment, u32 hash)
{
    u32 i = (hash * 2654435761u + (u32)fragment) & (PROG_N - 1);
    while (s_prog[i] && (s_prog[i]->hash != hash || s_prog[i]->fragment != fragment)) i = (i + 1) & (PROG_N - 1);
    return &s_prog[i];
}
static Program* prog_add(int fragment, u32 hash, const u8* code, u32 len)
{
    Program** at = prog_at(fragment, hash);
    if (*at || s_prog_n >= PROG_N / 2) return *at;
    Program* p = (Program*)calloc(1, sizeof *p + len);
    if (!p) return NULL;
    memcpy(p + 1, code, len);
    p->hash = hash; p->len = len; p->fragment = fragment; p->keep = 1; p->code = (const u8*)(p + 1);
    s_prog_n++;
    return *at = p;
}
/* The second form of a vertex program (RsxPipeBuilder.vs2_text): an entry of its own, under its own name, with the same code. */
static Program* prog_second(Program* v)
{
    if (!v || v->fragment || v->form2 || !s_b.vs2_text) return NULL;
    Program** at = prog_at(0, v->hash ^ s_b.vs2_xor);
    if (!*at) {
        Program* p = prog_add(0, v->hash ^ s_b.vs2_xor, v->code, v->len);
        if (p) { p->form2 = 1; p->keep = v->keep; }
    }
    return *at && (*at)->form2 ? *at : NULL;
}
static Shader* shader_at(int fragment, const char* text, size_t len)
{
    u64 h = 1469598103934665603ull;
    for (size_t i = 0; i < len; i++) { h ^= (u8)text[i]; h *= 1099511628211ull; }
    LOCK();
    u32 i = (u32)(h ^ (h >> 32)) & (SHADER_N - 1);
    while (s_shader[i] && (s_shader[i]->h != h || s_shader[i]->len != len || s_shader[i]->fragment != fragment)) i = (i + 1) & (SHADER_N - 1);
    Shader* s = s_shader[i];
    if (!s && (s = (Shader*)calloc(1, sizeof *s)) != NULL) {
        s->h = h; s->len = len; s->fragment = fragment;
        if (s_shader_n < SHADER_N / 2) { s_shader[i] = s; s_shader_n++; }
    }
    UNLOCK();
    return s;
}
static u32 key_hash(const RsxPipeKey* k)
{
    u64 h = 1469598103934665603ull, w;
    for (size_t i = 0; i + 8 <= sizeof *k; i += 8) { memcpy(&w, (const char*)k + i, 8); h = (h ^ w) * 1099511628211ull; h ^= h >> 29; }
    return (u32)(h ^ (h >> 32));
}
typedef char key_is_whole_words[sizeof(RsxPipeKey) % 8 ? -1 : 1];
static Pipe* pipe_at(const RsxPipeKey* k)
{
    const u32 h = key_hash(k);
    u32 i = h & (PIPE_N - 1);
    while (s_pipe[i] && (s_pipe[i]->h != h || memcmp(&s_pipe[i]->k, k, sizeof *k))) i = (i + 1) & (PIPE_N - 1);
    if (s_pipe[i] || s_pipe_n >= PIPE_N / 2) return s_pipe[i];
    Pipe* p = (Pipe*)calloc(1, sizeof *p);
    if (!p) return NULL;
    p->k = *k; p->h = h; s_pipe_n++;
    return s_pipe[i] = p;
}

/* ---- the files ---- */
static void put_bytes(FILE* f, const u8* b)
{
    int any = 0; for (int i = 0; i < 16; i++) any |= b[i];
    if (!any) { fputs(" -", f); return; }
    fputc(' ', f); for (int i = 0; i < 16; i++) fprintf(f, "%02x", b[i]);
}
static int get_bytes(const char* s, u8* b)
{
    if (!strcmp(s, "-")) return 1;
    if (strlen(s) != 32) return 0;
    for (int i = 0; i < 16; i++) { unsigned v; if (sscanf(s + i * 2, "%2x", &v) != 1) return 0; b[i] = (u8)v; }
    return 1;
}
/* One line: vs fs zs blend rtfmt ctrl cull cube zb_scale zb_bias nrt cmask gamma expand shadow unnorm [unit:w,h,d ...] */
static void put_key(FILE* f, const RsxPipeKey* k)
{
    u8 sh[16]; for (int i = 0; i < 16; i++) sh[i] = (u8)(k->shadow[i].enabled | k->shadow[i].linear << 1 | k->shadow[i].unnormalized << 2 | k->shadow[i].func << 4);
    fprintf(f, "%08x %08x %llx %x %x %x %x %x %x %x %x %x", k->vs, k->fs, (unsigned long long)k->zs, k->blend, k->rtfmt, k->ctrl,
            k->cull, k->cube_mask, k->zb_scale, k->zb_bias, k->nrt, k->cmask);
    put_bytes(f, k->gamma); put_bytes(f, k->expand); put_bytes(f, sh);
    fprintf(f, " %x", k->unnorm_mask);
    for (int i = 0; i < 16; i++) if (k->unnorm_mask & (1u << i)) fprintf(f, " %x,%x,%x", k->unnorm_dim[i][0], k->unnorm_dim[i][1], k->unnorm_dim[i][2]);
    fputc('\n', f);
}
static int get_key(const char* line, RsxPipeKey* k)
{
    char g[40], e[40], s[40]; unsigned long long zs; unsigned nrt, cmask; int n = 0; u8 sh[16] = {0};
    memset(k, 0, sizeof *k);
    if (sscanf(line, "%x %x %llx %x %x %x %x %x %x %x %x %x %39s %39s %39s %x%n", &k->vs, &k->fs, &zs, &k->blend, &k->rtfmt, &k->ctrl, &k->cull,
               &k->cube_mask, &k->zb_scale, &k->zb_bias, &nrt, &cmask, g, e, s, &k->unnorm_mask, &n) != 16) return 0;
    if (nrt > 4 || !get_bytes(g, k->gamma) || !get_bytes(e, k->expand) || !get_bytes(s, sh)) return 0;
    k->zs = zs; k->nrt = (u8)nrt; k->cmask = (u8)cmask;
    for (int i = 0; i < 16; i++) { k->shadow[i].enabled = sh[i] & 1u; k->shadow[i].linear = sh[i] >> 1 & 1u; k->shadow[i].unnormalized = sh[i] >> 2 & 1u; k->shadow[i].func = sh[i] >> 4; }
    for (int i = 0; i < 16; i++) if (k->unnorm_mask & (1u << i)) {
        int m = 0;
        if (sscanf(line + n, " %x,%x,%x%n", &k->unnorm_dim[i][0], &k->unnorm_dim[i][1], &k->unnorm_dim[i][2], &m) != 3) return 0;
        n += m;
    }
    return 1;
}
#define PROGRAMS_MAGIC "RSXPROG1"
typedef struct { u32 fragment, hash, len; } ProgramHead;
static void save(Pipe* p)
{
    char pth[600];
    AcquireSRWLockExclusive(&s_file);
    LOCK();
    Program* pr[2] = { *prog_at(0, p->k.vs), *prog_at(1, p->k.fs) };
    const int ok = s_dir[0] && s_ahead && s_loaded && !p->saved && !p->literal && pr[0] && pr[1] && pr[0]->keep && pr[1]->keep && s_pipe_n < LIST_MAX;
    if (ok && pr[0]->form2) {       /* the file holds a program once, in its first form: the second is made from it (prog_second) */
        Program* const second = pr[0];
        pr[0] = *prog_at(0, second->hash ^ s_b.vs2_xor);
        if (!pr[0]) pr[0] = prog_add(0, second->hash ^ s_b.vs2_xor, second->code, second->len);
        if (pr[0] && (pr[0]->form2 || pr[0]->fragment)) pr[0] = NULL;
    }
    UNLOCK();
    if (ok && pr[0]) {
        for (int i = 0; i < 2; i++) if (!pr[i]->saved) {
            snprintf(pth, sizeof pth, "%s/programs.bin", s_dir);
            FILE* f = fopen(pth, "ab");
            if (!f) break;
            fseek(f, 0, SEEK_END); if (ftell(f) == 0) fwrite(PROGRAMS_MAGIC, 1, 8, f);
            const ProgramHead h = { (u32)i, pr[i]->hash, pr[i]->len };
            fwrite(&h, sizeof h, 1, f); fwrite(pr[i]->code, 1, pr[i]->len, f); fclose(f);
            pr[i]->saved = 1;
        }
        snprintf(pth, sizeof pth, "%s/pipelines.txt", s_dir);
        FILE* f = pr[0]->saved && pr[1]->saved ? fopen(pth, "a") : NULL;
        if (f) {
            /* What follows was asked for while draws used this form of the vertex programs: load_list reads it. A comment to
             * a version that does not know it. */
            if (s_b.vs2_text && s_file_form != (s_b.vs2_on != 0)) { s_file_form = s_b.vs2_on != 0; fprintf(f, "#form %d\n", s_file_form); }
            put_key(f, &p->k); fclose(f); p->saved = 1;
        }
    }
    ReleaseSRWLockExclusive(&s_file);
}
static void load_programs(const char* path)
{
    FILE* f = fopen(path, "rb"); if (!f) return;
    char m[8]; ProgramHead h; static u8 buf[65536]; u32 n = 0;
    if (fread(m, 1, 8, f) == 8 && !memcmp(m, PROGRAMS_MAGIC, 8))
        while (fread(&h, sizeof h, 1, f) == 1 && h.fragment < 2 && h.len >= 16 && h.len <= sizeof buf && fread(buf, 1, h.len, f) == h.len) {
            if (s_b.hash((int)h.fragment, buf, h.len) != h.hash) continue;     /* made by a version that hashed differently, or damaged */
            LOCK(); Program* p = prog_add((int)h.fragment, h.hash, buf, h.len); if (p) p->saved = 1; UNLOCK(); n++;
        }
    fclose(f);
    fprintf(stderr, "[PIPES] %u programs from earlier runs\n", n);
}
/* Queue what a list names. Where there are two forms of each vertex program (vs2_text), a line stands for its pipeline in the
 * form the draws use, whichever form it names: a list made before there was a second form, or with it turned off, is as
 * good as any. Lines after "#form 1" were asked for while draws used the second form, so a first form among them is one a
 * draw could not do without (a draw the renderer converts itself): those are built too, after everything else. */
static int load_list(const char* path, int own)
{
    FILE* f = fopen(path, "r"); if (!f) return 0;
    char line[1024]; int n = 0, more = 0, no_prog = 0, lines = 0, form = 0; RsxPipeKey k;
    const u32 x = s_b.vs2_text ? s_b.vs2_xor : 0u; const int second = x && s_b.vs2_on;
    for (int pass = 0; pass < (second ? 2 : 1); pass++) {
        int at = 0; form = 0; rewind(f);
        while (fgets(line, sizeof line, f) && at < LIST_MAX) {
            if (!strncmp(line, "#form ", 6)) { form = atoi(line + 6) != 0; continue; }
            if (line[0] == '#' || !get_key(line, &k)) continue;
            at++; lines += !pass;
            LOCK();
            const u32 named = k.vs;
            Program* v = *prog_at(0, k.vs);
            if (x && (v ? v->form2 : *prog_at(0, k.vs ^ x) != NULL)) { k.vs ^= x; v = *prog_at(0, k.vs); }      /* the program in its first form */
            if (!v || v->form2 || !*prog_at(1, k.fs)) no_prog += !pass;
            else {
                int want = !pass;
                if (second && !pass) { want = prog_second(v) != NULL; k.vs ^= x; }
                else if (second) want = form && named == k.vs;
                Pipe* p = want ? pipe_at(&k) : NULL;
                if (p) {
                    if (own && named == k.vs) p->saved = 1;
                    if (p->state == NEW) { p->state = QUEUED; s_ahead_open = 1; push(&s_later, p, NULL, NULL); if (pass) more++; else n++; }
                }
            }
            UNLOCK();
        }
    }
    if (own) s_file_form = ftell(f) > 0 ? form : -1;
    fclose(f);
    fprintf(stderr, "[PIPES] %d of %d pipelines queued from %s (%d without their programs)%s\n", n, lines, own ? "earlier runs" : "the list", no_prog,
            second ? ", with vertex shaders that fetch their vertices" : "");
    if (more) fprintf(stderr, "[PIPES] %d more queued with the other vertex shaders, as earlier runs needed them\n", more);
    return n + more;
}

/* ---- building ---- */
static void finish(volatile int* state, int to) { LOCK(); *state = to; UNLOCK(); WakeAllConditionVariable(&s_done); }
static void compile(Shader* s, const char* text, char* tmp)
{
    ID3DBlob* b = text ? s_b.compile(s->fragment, text, s->len, s->h, tmp) : NULL;
    s->blob = b;
    finish(&s->state, b ? DONE : FAILED);
}
/* The compiled shader; compiles it here unless another thread is at it. */
static ID3DBlob* shader_get(Shader* s, const char* text, char* tmp)
{
    if (!s) return NULL;
    LOCK();
    if (s->state == NEW || s->state == QUEUED) {
        s->state = BUSY; char* own = s->text; s->text = NULL; UNLOCK();
        compile(s, text ? text : own, tmp); free(own);
        LOCK();
    }
    while (s->state == BUSY) SleepConditionVariableSRW(&s_done, &s_lock, INFINITE, 0);
    ID3DBlob* b = s->state == DONE ? s->blob : NULL;
    UNLOCK();
    return b;
}
/* A vertex program's compiled shader. NULL: it failed. */
static ID3DBlob* vertex_get(Program* v, const Text* t)
{
    LOCK(); Shader* s = v->vs; UNLOCK();
    if (s) return shader_get(s, NULL, t->b);
    if ((v->form2 ? s_b.vs2_text : s_b.vs_text)(v->code, v->len, t->a) <= 0 || !(s = shader_at(0, t->a, strlen(t->a)))) return NULL;
    ID3DBlob* b = shader_get(s, t->a, t->b);
    if (b) { LOCK(); if (!v->vs) v->vs = s; UNLOCK(); }
    return b;
}
static void run(const Job* j, const Text* t, int ahead)
{
    if (j->program) { vertex_get(j->program, t); return; }
    if (j->shader) { char* own; LOCK(); own = j->shader->text; j->shader->text = NULL; UNLOCK(); compile(j->shader, own, t->b); free(own); return; }
    Pipe* p = j->pipe;
    LOCK();
    Program* v = *prog_at(0, p->k.vs); Program* f = *prog_at(1, p->k.fs);
    const u8* fc = f ? f->code : NULL; const int draw = f ? f->from_draw : 0;
    UNLOCK();
    ID3D12PipelineState* pso = NULL; int again = 0;
    if (v && f) {
        ID3DBlob* vb = vertex_get(v, t);
        const int ok = vb ? s_b.ps_text(&p->k, fc, p->fp_addr, t->a, t->b) : 0;
        if (ok == 2) { p->literal = 1; again = !draw; }        /* needs a draw's own constants */
        if (ok && !again) {
            ID3DBlob* pb = shader_get(shader_at(1, t->a, strlen(t->a)), t->a, t->b);
            if (pb) pso = s_b.create(&p->k, vb, pb, p->fp_addr, v->form2);
        }
    }
    LOCK();
    p->pso = pso; p->state = pso ? DONE : again ? NEW : FAILED;
    if (ahead && pso && !p->asked) s_built++;
    const int asked = p->asked;
    UNLOCK();
    WakeAllConditionVariable(&s_done);
    if (pso && asked && !p->saved) save(p);
}
static int text_alloc(Text* t) { t->a = (char*)malloc(s_b.text_max); t->b = (char*)malloc(s_b.text_max); return t->a && t->b; }
static DWORD WINAPI worker(LPVOID arg)
{
    Text t; (void)arg;
    if (!text_alloc(&t)) return 0;
    for (;;) {
        Job j; int ahead = 0;
        LOCK();
        while (!pop(&s_urgent, &j)) {
            if (pop(&s_later, &j)) { ahead = 1; s_ahead_busy++; break; }
            if (s_ahead_open && !s_ahead_busy) {
                s_ahead_open = 0; s_idle_at = now() - s_t0;
                fprintf(stderr, "[PIPES] %u pipelines ready ahead of time, %.1f s after the start\n", s_built, s_idle_at);
            }
            SleepConditionVariableSRW(&s_work, &s_lock, INFINITE, 0);
        }
        UNLOCK();
        run(&j, &t, ahead);
        if (ahead) { LOCK(); s_ahead_busy--; UNLOCK(); }
    }
}
static DWORD WINAPI load_own(LPVOID arg)
{
    char pth[600]; (void)arg;
    snprintf(pth, sizeof pth, "%s/programs.bin", s_dir); load_programs(pth);
    snprintf(pth, sizeof pth, "%s/pipelines.txt", s_dir); load_list(pth, 1);
    LOCK(); s_loaded = 1; UNLOCK(); WakeAllConditionVariable(&s_done);
    return 0;
}
void rsx_pipe_start(const RsxPipeBuilder* b, const char* cache_dir, int ahead)
{
    if (s_started) return;
    s_b = *b; s_t0 = now(); s_ahead = ahead;
    { const char* e = getenv("RSX_PIPE_AHEAD"); if (e && *e == '0') s_ahead = 0; }
    if (cache_dir && *cache_dir) { snprintf(s_dir, sizeof s_dir, "%s", cache_dir); CreateDirectoryA(s_dir, NULL); }
    SYSTEM_INFO si; GetSystemInfo(&si);
    int n = (int)si.dwNumberOfProcessors / 2; n = n < 2 ? 2 : n > 6 ? 6 : n;
    { const char* e = getenv("RSX_PIPE_THREADS"); if (e && *e) { n = atoi(e); n = n < 0 ? 0 : n > 16 ? 16 : n; } }
    for (int i = 0; i < n; i++) {
        s_thread[s_threads] = CreateThread(NULL, 1 << 20, worker, NULL, 0, NULL);
        if (s_thread[s_threads]) { SetThreadPriority(s_thread[s_threads], THREAD_PRIORITY_BELOW_NORMAL); s_threads++; }
    }
    if (!s_threads) s_ahead = 0;
    LOCK(); s_started = 1; s_loaded = !s_ahead || !s_dir[0]; UNLOCK(); WakeAllConditionVariable(&s_done);
    if (!s_loaded) { HANDLE t = CreateThread(NULL, 0, load_own, NULL, 0, NULL); if (t) CloseHandle(t); else s_loaded = 1; }
}

/* ---- for the host ---- */
/* The host may be ahead of the renderer's start. */
static void wait_started(int loaded)
{
    LOCK(); while (!s_started || (loaded && !s_loaded)) SleepConditionVariableSRW(&s_done, &s_lock, INFINITE, 0); UNLOCK();
}
void rsx_pipe_add_program(int fragment, const u8* code, u32 len)
{
    wait_started(0);
    const u32 h = s_b.hash(fragment, code, len);
    LOCK(); if (h) prog_add(fragment, h, code, len); UNLOCK();
}
u32 rsx_pipe_programs(void) { LOCK(); const u32 n = s_prog_n; UNLOCK(); return n; }
void rsx_pipe_compile_vertex(void)
{
    wait_started(1);
    LOCK();
    const int second = s_b.vs2_text && s_b.vs2_on;
    for (u32 i = 0; i < PROG_N && s_ahead; i++) {
        Program* v = s_prog[i];
        if (!v || v->fragment || !v->keep) continue;
        if (second && !v->form2 && !(v = prog_second(v))) continue;     /* the form the draws use; the entry made here may come by again */
        if (!v->vs && !v->queued) { v->queued = 1; s_ahead_open = 1; push(&s_later, NULL, NULL, v); }
    }
    UNLOCK();
}
int rsx_pipe_load(const char* path) { wait_started(1); return s_ahead ? load_list(path, 0) : 0; }
void rsx_pipe_waited(unsigned* count, double* seconds) { *count = s_waited_n; *seconds = s_waited; }
void rsx_pipe_progress(unsigned* ready, unsigned* queued, double* idle_at) { LOCK(); *ready = s_built; *queued = s_later.n - s_later.head + s_ahead_busy; *idle_at = s_idle_at; UNLOCK(); }

/* ---- for the renderer ---- */
void rsx_pipe_draw_program(int fragment, u32 hash, const u8* code, u32 len)
{
    LOCK();
    Program* p = prog_add(fragment, hash, code, len);
    if (p && !p->from_draw) {
        if (p->len == len && memcmp(p->code, code, len)) {      /* a worker may be reading the old copy: it stays */
            u8* c = (u8*)malloc(len);
            if (c) { memcpy(c, code, len); p->code = c; }
        }
        p->from_draw = 1;
    }
    UNLOCK();
}
void rsx_pipe_vs(u32 hash, const u8* code, u32 len, const char* text, int keep, int form2)
{
    Shader* s = shader_at(0, text, strlen(text));
    if (!s) return;
    LOCK();
    if (form2 && keep) prog_add(0, hash ^ s_b.vs2_xor, code, len);      /* its first form: what the files hold (save) */
    Program* p = prog_add(0, hash, code, len);
    if (p && (!p->vs || p->form2 == (form2 != 0))) { p->vs = s; p->keep = keep; p->form2 = form2 != 0; }
    if (s->state == NEW && (s->text = _strdup(text)) != NULL) { s->state = QUEUED; if (s_threads) push(&s_urgent, NULL, s, NULL); }
    UNLOCK();
}
int rsx_pipe_vs_state(u32 hash)
{
    LOCK();
    Program* const p = *prog_at(0, hash); const Shader* const s = p ? p->vs : NULL;
    const int r = !s ? 0 : s->state == DONE ? 1 : s->state == FAILED ? -1 : 0;
    UNLOCK();
    return r;
}
ID3D12PipelineState* rsx_pipe_get(const RsxPipeKey* k, u32 fp_addr, int wait, int* pending)
{
    static Text t;                                    /* only the graphics thread waits */
    LOCK();
    Pipe* p = pipe_at(k); Pipe spare;
    if (!p) {                                         /* the table is full: built each time the renderer's own cache misses */
        if (!wait) { UNLOCK(); *pending = 1; return NULL; }
        memset(&spare, 0, sizeof spare); spare.k = *k; spare.saved = 1; p = &spare;
    }
    if (p->state < DONE) { p->fp_addr = fp_addr; if (!p->asked) s_waited_n++; }
    p->asked = 1;
    if (p->state < DONE && !wait) {
        if (p->state != BUSY) { if (p->state == NEW) p->state = QUEUED; push(&s_urgent, p, NULL, NULL); }
        UNLOCK(); *pending = 1; return NULL;
    }
    if (p->state < DONE) {
        const double t0 = now(); unsigned tries = 0;
        for (int i = 0; i < s_threads; i++) SetThreadPriority(s_thread[i], THREAD_PRIORITY_NORMAL);
        while (p->state < DONE) {
            tries++;
            Job j = { p, NULL, NULL };
            if (p->state != BUSY) p->state = BUSY;
            else if (!pop(&s_urgent, &j)) { SleepConditionVariableSRW(&s_done, &s_lock, INFINITE, 0); continue; }
            UNLOCK();
            if (t.a || text_alloc(&t)) run(&j, &t, 0);
            LOCK();
        }
        for (int i = 0; i < s_threads; i++) SetThreadPriority(s_thread[i], THREAD_PRIORITY_BELOW_NORMAL);
        s_waited += now() - t0;
        /* A wait a player notices is worth a line in the log: which pipeline, and how often the loop went round. */
        if (now() - t0 > 0.5)
            fprintf(stderr, "[PIPES] the graphics thread waited %.1f s for a pipeline (vs %08X, fs %08X, fp 0x%X, %u rounds, state %d)%c",
                    now() - t0, (unsigned)p->k.vs, (unsigned)p->k.fs, (unsigned)fp_addr, tries, (int)p->state, 10);
    }
    ID3D12PipelineState* pso = p->state == DONE ? p->pso : NULL;
    UNLOCK();
    if (pso && p != &spare) pso->lpVtbl->AddRef(pso);
    return pso;
}
ID3D12PipelineState* rsx_pipe_now(const RsxPipeKey* k, ID3DBlob* vs, const u8* code, u32 fp_addr)
{
    static Text t;
    if (!t.a && !text_alloc(&t)) return NULL;
    if (!s_b.ps_text(k, code, fp_addr, t.a, t.b)) return NULL;
    ID3DBlob* pb = shader_get(shader_at(1, t.a, strlen(t.a)), t.a, t.b);
    return pb ? s_b.create(k, vs, pb, fp_addr, 0) : NULL;
}
#endif
