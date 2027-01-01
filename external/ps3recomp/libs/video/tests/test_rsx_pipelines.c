/* rsx_d3d12_pipelines.c with a renderer that has two forms of each vertex program (RsxPipeBuilder.vs2_text, the D3D12
 * renderer's GPU_VTX): which form is built ahead of time from a list, what is written to the files of the shader cache,
 * and what a later run makes of them. Shaders and pipelines are made up here: no graphics device is needed.
 * The program starts itself four times, as each run of a title starts with an empty table. Windows only.
 *
 *   cc -std=gnu17 -I include -I libs/video libs/video/tests/test_rsx_pipelines.c libs/video/rsx_d3d12_pipelines.c
 */
#include <stdio.h>
#ifdef _WIN32
#include <windows.h>
#include <d3d12.h>
#include <d3dcompiler.h>
#include <stdlib.h>
#include <string.h>
#define RSX_PIPE_INTERNAL
#include "rsx_d3d12_pipelines.h"

#define X 0x6A09E667u
static int bad;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); bad++; } } while (0)

static u32 fnv(const u8* p, u32 n) { u32 h = 2166136261u; for (u32 i = 0; i < n; i++) { h ^= p[i]; h *= 16777619u; } return h ? h : 1u; }
static u32 b_hash(int fragment, const u8* code, u32 len) { (void)fragment; return fnv(code, len); }
static int b_vs(const u8* code, u32 len, char* text) { sprintf(text, "VS1 %08x", fnv(code, len)); return 1; }
static int b_vs2(const u8* code, u32 len, char* text) { sprintf(text, "VS2 %08x", fnv(code, len)); return 1; }
static int b_ps(const RsxPipeKey* k, const u8* code, u32 fp_addr, char* text, char* tmp) { (void)code; (void)fp_addr; (void)tmp; sprintf(text, "PS %08x", k->fs); return 1; }
/* A blob is its text. A pipeline remembers its key's vertex name and which text its vertex shader had. */
static ID3DBlob* b_compile(int fragment, const char* text, size_t len, u64 hash, char* tmp) { (void)fragment; (void)len; (void)hash; (void)tmp; return (ID3DBlob*)_strdup(text); }
typedef struct { const ID3D12PipelineStateVtbl* lpVtbl; u32 vs, fs; int form; } Fake;
static ULONG STDMETHODCALLTYPE f_addref(ID3D12PipelineState* p) { (void)p; return 2; }
static ID3D12PipelineStateVtbl s_vtbl;
static Fake s_made[256]; static volatile LONG s_made_n;
static volatile LONG s_form_wrong;
static ID3D12PipelineState* b_create(const RsxPipeKey* k, ID3DBlob* vs, ID3DBlob* ps, u32 fp_addr, int vs_form2)
{
    (void)ps; (void)fp_addr;
    Fake* f = &s_made[InterlockedIncrement(&s_made_n) - 1];
    f->lpVtbl = &s_vtbl; f->vs = k->vs; f->fs = k->fs; f->form = !strncmp((const char*)vs, "VS2", 3) ? 2 : 1;
    if ((vs_form2 != 0) != (f->form == 2)) InterlockedIncrement(&s_form_wrong);     /* the renderer is told which form it links */
    return (ID3D12PipelineState*)f;
}
static int made(u32 vs, u32 fs) { int n = 0; for (LONG i = 0; i < s_made_n; i++) n += s_made[i].vs == vs && s_made[i].fs == fs; return n; }
static int forms_right(void)        /* a pipeline named as a second form has the second text, and the other way round */
{
    if (s_form_wrong) return 0;
    for (LONG i = 0; i < s_made_n; i++) {
        int second = 0; for (u32 c = 0; c < 4; c++) { u8 code[32]; memset(code, 0x10 + c, sizeof code); if (s_made[i].vs == (fnv(code, 32) ^ X)) second = 1; }
        if (s_made[i].form != (second ? 2 : 1)) return 0;
    }
    return 1;
}
static void key(RsxPipeKey* k, u32 vs, u32 fs, u32 blend) { memset(k, 0, sizeof *k); k->vs = vs; k->fs = fs; k->blend = blend; k->rtfmt = 0x1c; k->nrt = 1; k->cmask = 0xf; }
static void settle(void)        /* until the workers have nothing left */
{
    for (int i = 0; i < 2000; i++) { unsigned r, q; double t; Sleep(5); rsx_pipe_progress(&r, &q, &t); if (!q && i > 20) return; }
    printf("FAIL: the workers did not finish\n"); bad++;
}
static int file_has(const char* dir, const char* what)
{
    char p[600], line[1024]; snprintf(p, sizeof p, "%s/pipelines.txt", dir); int n = 0;
    FILE* f = fopen(p, "r"); if (!f) return 0;
    while (fgets(line, sizeof line, f)) n += !strncmp(line, what, strlen(what));
    fclose(f); return n;
}

static int phase(int ph, const char* dir)
{
    u8 vc[4][32], fc[2][32]; u32 v[4], f[2]; char s[64];
    for (u32 i = 0; i < 4; i++) { memset(vc[i], 0x10 + i, 32); v[i] = fnv(vc[i], 32); }
    for (u32 i = 0; i < 2; i++) { memset(fc[i], 0x80 + i, 32); f[i] = fnv(fc[i], 32); }
    s_vtbl.AddRef = f_addref;
    RsxPipeBuilder b = { 4096, b_hash, b_vs, b_ps, b_compile, b_create, X, ph != 3, ph == 4 ? NULL : b_vs2 };
    _putenv("RSX_PIPE_THREADS=2"); _putenv("RSX_PIPE_AHEAD=1");
    rsx_pipe_start(&b, dir, 1);
    RsxPipeKey k; int pending = 0;
    if (ph == 1) {
        /* An empty cache; the host's list names first forms, as tools/pipelines.txt does. Draws use the second form. */
        char list[600]; snprintf(list, sizeof list, "%s/host.txt", dir);
        FILE* h = fopen(list, "w"); if (!h) return 1;
        fprintf(h, "# a list\n%08x %08x 0 0 1c 0 0 0 0 0 1 f - - - 0\n%08x %08x 0 1 1c 0 0 0 0 0 1 f - - - 0\n%08x %08x 0 0 1c 0 0 0 0 0 1 f - - - 0\n", v[0], f[0], v[1], f[1], 0x12345678u, f[0]);
        fclose(h);
        for (u32 i = 0; i < 3; i++) rsx_pipe_add_program(0, vc[i], 32);
        for (u32 i = 0; i < 2; i++) rsx_pipe_add_program(1, fc[i], 32);
        CHECK(rsx_pipe_load(list) == 2);            /* the third line has no program */
        rsx_pipe_compile_vertex();
        settle();
        CHECK(s_made_n == 2 && made(v[0] ^ X, f[0]) == 1 && made(v[1] ^ X, f[1]) == 1 && forms_right());
        /* A draw: the renderer gives its text, the same as the builder's, and asks. Built already: nothing is made. */
        b_vs2(vc[0], 32, s); rsx_pipe_vs(v[0] ^ X, vc[0], 32, s, 1, 1);
        key(&k, v[0] ^ X, f[0], 0); CHECK(rsx_pipe_get(&k, 0, 1, &pending) != NULL && s_made_n == 2);
        CHECK(rsx_pipe_vs_state(v[0] ^ X) == 1 && rsx_pipe_vs_state(0x77777777u) == 0);
        /* One that no list had, in the second form; and one the renderer converts itself, in the first. */
        b_vs2(vc[2], 32, s); rsx_pipe_vs(v[2] ^ X, vc[2], 32, s, 1, 1);
        rsx_pipe_draw_program(1, f[1], fc[1], 32);
        key(&k, v[2] ^ X, f[1], 0); CHECK(rsx_pipe_get(&k, 0, 1, &pending) != NULL && made(v[2] ^ X, f[1]) == 1);
        b_vs(vc[1], 32, s); rsx_pipe_vs(v[1], vc[1], 32, s, 1, 0);
        key(&k, v[1], f[0], 0); CHECK(rsx_pipe_get(&k, 0, 1, &pending) != NULL && made(v[1], f[0]) == 1);
        /* a program that came from no file, in the second form only: its code is kept for the next run all the same */
        b_vs2(vc[3], 32, s); rsx_pipe_vs(v[3] ^ X, vc[3], 32, s, 1, 1);
        key(&k, v[3] ^ X, f[0], 0); CHECK(rsx_pipe_get(&k, 0, 1, &pending) != NULL && made(v[3] ^ X, f[0]) == 1);
        CHECK(forms_right() && s_made_n == 5);
        Sleep(50);
        sprintf(s, "%08x %08x", v[2] ^ X, f[1]); CHECK(file_has(dir, s) == 1);
        sprintf(s, "%08x %08x", v[1], f[0]); CHECK(file_has(dir, s) == 1);
        sprintf(s, "%08x %08x", v[0] ^ X, f[0]); CHECK(file_has(dir, s) == 0);         /* it was there before a draw asked: the host's list has it */
        CHECK(file_has(dir, "#form 1") == 1 && file_has(dir, "#form 0") == 0);
    } else if (ph == 2) {
        /* The next run, nothing from the host: what the cache names is built as that run needed it. */
        settle();
        CHECK(made(v[2] ^ X, f[1]) == 1 && made(v[3] ^ X, f[0]) == 1);
        CHECK(made(v[1], f[0]) == 1 && made(v[1] ^ X, f[0]) == 1);       /* the first form that a draw needed, and its second */
        CHECK(s_made_n == 4 && forms_right());
        CHECK(file_has(dir, "#form") == 1);
    } else if (ph == 3) {
        /* A run with the second form turned off (GPU_VTX=0): every line stands for its first form. */
        settle();
        CHECK(made(v[2], f[1]) == 1 && made(v[3], f[0]) == 1 && made(v[1], f[0]) == 1 && s_made_n == 3 && forms_right());
        b_vs(vc[2], 32, s); rsx_pipe_vs(v[2], vc[2], 32, s, 1, 0);
        key(&k, v[2], f[1], 0); CHECK(rsx_pipe_get(&k, 0, 1, &pending) != NULL && s_made_n == 3);
        rsx_pipe_draw_program(1, f[0], fc[0], 32);
        key(&k, v[2], f[0], 5); CHECK(rsx_pipe_get(&k, 0, 1, &pending) != NULL && s_made_n == 4);       /* a new one */
        Sleep(50);
        sprintf(s, "%08x %08x", v[2], f[0]); CHECK(file_has(dir, s) == 1);
        CHECK(file_has(dir, "#form 0") == 1 && file_has(dir, "#form 1") == 1);
    } else {
        /* A renderer that has one form only reads the same files: lines that name a second form are left out. */
        settle();
        CHECK(made(v[1], f[0]) == 1 && made(v[2], f[0]) == 1 && s_made_n == 2 && forms_right());
        CHECK(file_has(dir, "#form") == 2);
    }
    return bad;
}

int main(int argc, char** argv)
{
    if (argc == 3) return phase(atoi(argv[1]), argv[2]);
    char tmp[MAX_PATH], dir[MAX_PATH], self[MAX_PATH], cmd[1200];
    GetTempPathA(sizeof tmp, tmp); snprintf(dir, sizeof dir, "%spipes_test_%lu", tmp, (unsigned long)GetCurrentProcessId());
    CreateDirectoryA(dir, NULL); GetModuleFileNameA(NULL, self, sizeof self);
    int failed = 0;
    for (int ph = 1; ph <= 4 && !failed; ph++) {
        STARTUPINFOA si; PROCESS_INFORMATION pi; DWORD code = 1; memset(&si, 0, sizeof si); si.cb = sizeof si;
        snprintf(cmd, sizeof cmd, "\"%s\" %d \"%s\"", self, ph, dir);
        if (!CreateProcessA(NULL, cmd, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi)) { printf("FAIL: cannot start phase %d\n", ph); failed = 1; break; }
        WaitForSingleObject(pi.hProcess, 60000); GetExitCodeProcess(pi.hProcess, &code); CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
        if (code) { printf("FAIL: phase %d (%lu)\n", ph, (unsigned long)code); failed = 1; }
    }
    const char* const names[] = { "pipelines.txt", "programs.bin", "host.txt" };
    for (int i = 0; i < 3; i++) { snprintf(cmd, sizeof cmd, "%s/%s", dir, names[i]); DeleteFileA(cmd); }
    RemoveDirectoryA(dir);
    printf("test_rsx_pipelines: %s\n", failed ? "FAILED" : "PASS");
    return failed;
}
#else
int main(void) { printf("test_rsx_pipelines: Windows only\n"); return 0; }
#endif
