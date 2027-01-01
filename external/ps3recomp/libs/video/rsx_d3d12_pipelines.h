/*
 * ps3recomp - guest pipelines built ahead of time and on several threads.
 *
 * A pipeline is made from a vertex program, a fragment program and a page of
 * state (RsxPipeKey). Translating, compiling and creating one takes from 20 to
 * a few hundred ms, and a title asks for many at once when a scene starts, so
 * doing it one by one in the graphics thread stops the picture for seconds the
 * first time. Here worker threads build them:
 *   - ahead of time, from lists of keys: the ones earlier runs needed
 *     (<shader cache>/pipelines.txt, written as they appear) and lists the
 *     host adds (rsx_pipe_load). A list holds numbers only. The programs come
 *     from <shader cache>/programs.bin, or from the host (rsx_pipe_program).
 *     A renderer with two forms of each vertex program (RsxPipeBuilder.vs2_text)
 *     gets the form its draws use, whichever form a list names: see load_list.
 *   - on demand: the renderer asks for everything a batch misses, then waits,
 *     and builds along while it waits.
 * RSX_PIPE_THREADS=<n> sets the number of workers; 0 builds in the caller.
 * RSX_PIPE_AHEAD=0 leaves the lists alone.
 */
#ifndef RSX_D3D12_PIPELINES_H
#define RSX_D3D12_PIPELINES_H

#include "ps3emu/ps3types.h"
#include "rsx_fp_decompiler.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Everything besides the two programs that a pipeline depends on. Zeroed before it is filled: compared as bytes. */
typedef struct RsxPipeKey {
    u64 zs;                      /* rsx_zs_key */
    u32 vs, fs;                  /* the programs' hashes; inline constants are not part of fs */
    u32 blend, rtfmt, ctrl, cull, cube_mask, unnorm_mask, zb_scale, zb_bias;
    u32 unnorm_dim[16][3];
    u8  nrt, cmask, pad[6];
    u8  gamma[16], expand[16];
    rsx_fp_shadow_desc shadow[16];
} RsxPipeKey;

/* A program for the store. Its hash is the one the renderer uses in RsxPipeKey. Vertex programs are in the renderer's
 * word order (little-endian words), fragment programs as in guest memory. Any thread; copies the code. */
void rsx_pipe_add_program(int fragment, const u8* code, u32 len);
u32  rsx_pipe_programs(void);
/* Queue every pipeline of a list whose programs are in the store. Any thread. Returns how many it queued. */
int  rsx_pipe_load(const char* path);
/* Then compile the vertex programs in the store that no list named. Their shaders depend on nothing else, and they are
 * the slower half of a new pipeline. */
void rsx_pipe_compile_vertex(void);
/* Pipelines the renderer had to wait for, and the seconds it waited. */
void rsx_pipe_waited(unsigned* count, double* seconds);
/* Pipelines built before the renderer asked, still queued, and the seconds since the start at which the queue was
 * last empty. */
void rsx_pipe_progress(unsigned* ready, unsigned* queued, double* idle_at);

#if defined(_WIN32) && defined(RSX_PIPE_INTERNAL)
/* What the renderer supplies. All of it is called from any thread. */
typedef struct RsxPipeBuilder {
    u32 text_max;                                      /* size of each text buffer below */
    u32 (*hash)(int fragment, const u8* code, u32 len);
    int (*vs_text)(const u8* code, u32 len, char* text);
    /* 1 = ok, 2 = ok, but the text holds the program's own constants, 0 = failed */
    int (*ps_text)(const RsxPipeKey* k, const u8* code, u32 fp_addr, char* text, char* tmp);
    ID3DBlob* (*compile)(int fragment, const char* text, size_t len, u64 hash, char* tmp);      /* hash: FNV-1a 64 of the text */
    ID3D12PipelineState* (*create)(const RsxPipeKey* k, ID3DBlob* vs, ID3DBlob* ps, u32 fp_addr, int vs_form2);      /* vs_form2: vs is a second form, see below */
    /* A second form of every vertex program, with a text of its own (the D3D12 renderer's GPU_VTX: the shader fetches its
     * vertices itself). Its name in RsxPipeKey is the program's hash ^ vs2_xor. vs2_text NULL: there is none. vs2_on: draws
     * use it, so it is the form that is built ahead of time; the first form then only where a run still asked for it. */
    u32 vs2_xor; int vs2_on;
    int (*vs2_text)(const u8* code, u32 len, char* text);
} RsxPipeBuilder;

/* cache_dir NULL: nothing is read or written. ahead 0: no lists (a debug switch changes the shaders). */
void rsx_pipe_start(const RsxPipeBuilder* b, const char* cache_dir, int ahead);
/* The program of a draw. Its constants replace the ones of a copy that came from a file. */
void rsx_pipe_draw_program(int fragment, u32 hash, const u8* code, u32 len);
/* A vertex program's text as the renderer made it: compiled by a worker from now on. keep 0: not for the lists.
 * form2: the text is the program's second form, and hash its name (the program's hash ^ vs2_xor). */
void rsx_pipe_vs(u32 hash, const u8* code, u32 len, const char* text, int keep, int form2);
/* The shader rsx_pipe_vs was given under this name: 1 compiled, -1 it does not compile, 0 not known yet. */
int rsx_pipe_vs_state(u32 hash);
/* The pipeline, or NULL. If it is not built yet and wait is 0, it is queued ahead of the lists and *pending is set. */
ID3D12PipelineState* rsx_pipe_get(const RsxPipeKey* k, u32 fp_addr, int wait, int* pending);
/* Build one with the given vertex shader, in the caller. */
ID3D12PipelineState* rsx_pipe_now(const RsxPipeKey* k, ID3DBlob* vs, const u8* code, u32 fp_addr);
#endif

#ifdef __cplusplus
}
#endif
#endif
