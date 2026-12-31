/* rsx_d3d12_recorder.h: every call made on the stand-in arrives on the real command list, in the same order and with the
 * same arguments, whether it is one of the 27 recorded methods or one of the others (which wait for the thread and are
 * then made by the caller). The "real" list here is a table of functions that write down what they are called with; no
 * graphics device is needed. The same script of calls is run on that list itself, through the recorder a batch at a time
 * (GFX_THREAD) and through it as the calls are made (RSX_RECORD_THREAD), and the three records must be the same.
 * What a call points at is overwritten right after the call, so a recorder that kept the pointer shows.
 * Also: a batch handed over whole is not touched before it is submitted; a batch larger than the ring goes through; no
 * method of the list is without a stand-in. Windows only.
 *
 *   cc -std=gnu17 -O2 -I include -I libs/video libs/video/tests/test_rsx_recorder.c
 */
#include <stdio.h>
#ifdef _WIN32
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
typedef uint32_t u32; typedef uint8_t u8; typedef uint64_t u64;
#ifdef __MINGW32__          /* its headers lack these */
#define align aligned
#define ReadAcquire64(p)     __atomic_load_n(p, __ATOMIC_ACQUIRE)
#define WriteRelease64(p, v) __atomic_store_n(p, v, __ATOMIC_RELEASE)
#define ReadNoFence(p)       __atomic_load_n(p, __ATOMIC_RELAXED)
#endif
static struct { ID3D12CommandQueue* cmd_queue; ID3D12Fence* fence; IDXGISwapChain3* swap_chain; ID3D12GraphicsCommandList* cmd_list; } s_d3d;
static int s_bt_on;
static int gpu_overlap(void) { return 1; }
#include "../rsx_d3d12_recorder.h"

/* ---- what the real list, the queue and the swap chain are called with ---- */
enum { LOG_MAX = 48 << 20 };
static u8* s_log[3]; static size_t s_len[3]; static int s_w;
static void lg(u32 id, const void* p, size_t n)
{
    if (s_len[s_w] + 8 + n > LOG_MAX) { printf("FAILED: the record is full\n"); ExitProcess(1); }
    const u32 head[2] = { id, (u32)n };
    memcpy(s_log[s_w] + s_len[s_w], head, 8); if (n) memcpy(s_log[s_w] + s_len[s_w] + 8, p, n); s_len[s_w] += 8 + n;
}
#define LG(id_, v_) lg(id_, &(v_), sizeof(v_))
typedef ID3D12GraphicsCommandList CL;
#define M STDMETHODCALLTYPE
static void M f_ResourceBarrier(CL* l, UINT n, const D3D12_RESOURCE_BARRIER* b) { LG(1, n); lg(1, b, n * sizeof *b); }
static void M f_CopyTextureRegion(CL* l, const D3D12_TEXTURE_COPY_LOCATION* d, UINT x, UINT y, UINT z, const D3D12_TEXTURE_COPY_LOCATION* s, const D3D12_BOX* box)
{ const u32 a[4] = { x, y, z, box != NULL }; LG(2, *d); LG(2, *s); LG(2, a); if (box) LG(2, *box); }
static void M f_CopyResource(CL* l, ID3D12Resource* d, ID3D12Resource* s) { const void* a[2] = { d, s }; LG(3, a); }
static void M f_CopyBufferRegion(CL* l, ID3D12Resource* d, UINT64 da, ID3D12Resource* s, UINT64 sa, UINT64 n) { const u64 a[5] = { (u64)(size_t)d, da, (u64)(size_t)s, sa, n }; LG(4, a); }
static void M f_OMSetRenderTargets(CL* l, UINT n, const D3D12_CPU_DESCRIPTOR_HANDLE* rt, BOOL single, const D3D12_CPU_DESCRIPTOR_HANDLE* ds)
{ const u32 a[3] = { n, (u32)single, ds != NULL }; LG(5, a); if (n) lg(5, rt, (single ? 1u : n) * sizeof *rt); if (ds) LG(5, *ds); if (!n && rt) lg(5, "rt", 2); }
static void M f_SetGraphicsRootSignature(CL* l, ID3D12RootSignature* r) { LG(6, r); }
static void M f_SetGraphicsRootDescriptorTable(CL* l, UINT i, D3D12_GPU_DESCRIPTOR_HANDLE h) { LG(7, i); LG(7, h); }
static void M f_SetDescriptorHeaps(CL* l, UINT n, ID3D12DescriptorHeap* const* h) { LG(8, n); lg(8, h, n * sizeof *h); }
static void M f_RSSetViewports(CL* l, UINT n, const D3D12_VIEWPORT* v) { LG(9, n); lg(9, v, n * sizeof *v); }
static void M f_RSSetScissorRects(CL* l, UINT n, const D3D12_RECT* r) { LG(10, n); lg(10, r, n * sizeof *r); }
static void M f_ClearRenderTargetView(CL* l, D3D12_CPU_DESCRIPTOR_HANDLE h, const FLOAT c[4], UINT n, const D3D12_RECT* r) { LG(11, h); lg(11, c, 16); LG(11, n); if (n) lg(11, r, n * sizeof *r); else if (r) lg(11, "r", 1); }
static void M f_ClearDepthStencilView(CL* l, D3D12_CPU_DESCRIPTOR_HANDLE h, D3D12_CLEAR_FLAGS f, FLOAT z, UINT8 s, UINT n, const D3D12_RECT* r)
{ const u32 a[3] = { (u32)f, s, n }; LG(12, h); LG(12, a); LG(12, z); if (n) lg(12, r, n * sizeof *r); else if (r) lg(12, "r", 1); }
static void M f_SetPipelineState(CL* l, ID3D12PipelineState* s) { LG(13, s); }
static void M f_SetGraphicsRootConstantBufferView(CL* l, UINT i, D3D12_GPU_VIRTUAL_ADDRESS a) { LG(14, i); LG(14, a); }
static void M f_SetGraphicsRootShaderResourceView(CL* l, UINT i, D3D12_GPU_VIRTUAL_ADDRESS a) { LG(15, i); LG(15, a); }
static void M f_SetGraphicsRoot32BitConstants(CL* l, UINT i, UINT n, const void* v, UINT at) { const u32 a[3] = { i, n, at }; LG(16, a); lg(16, v, n * 4u); }
static void M f_DrawInstanced(CL* l, UINT n, UINT inst, UINT first, UINT ifirst) { const u32 a[4] = { n, inst, first, ifirst }; LG(17, a); }
static void M f_DrawIndexedInstanced(CL* l, UINT n, UINT inst, UINT first, INT base, UINT ifirst) { const u32 a[5] = { n, inst, first, (u32)base, ifirst }; LG(18, a); }
static void M f_IASetVertexBuffers(CL* l, UINT slot, UINT n, const D3D12_VERTEX_BUFFER_VIEW* v) { const u32 a[2] = { slot, n }; LG(19, a); lg(19, v, n * sizeof *v); }
static void M f_IASetIndexBuffer(CL* l, const D3D12_INDEX_BUFFER_VIEW* v) { LG(20, *v); }
static void M f_IASetPrimitiveTopology(CL* l, D3D12_PRIMITIVE_TOPOLOGY t) { LG(21, t); }
static void M f_EndQuery(CL* l, ID3D12QueryHeap* h, D3D12_QUERY_TYPE t, UINT i) { LG(22, h); LG(22, t); LG(22, i); }
static void M f_ResolveQueryData(CL* l, ID3D12QueryHeap* h, D3D12_QUERY_TYPE t, UINT first, UINT n, ID3D12Resource* to, UINT64 at) { const u64 a[6] = { (u64)(size_t)h, (u64)t, first, n, (u64)(size_t)to, at }; LG(23, a); }
static void M f_OMSetBlendFactor(CL* l, const FLOAT c[4]) { lg(24, c, 16); }
static void M f_OMSetStencilRef(CL* l, UINT v) { LG(25, v); }
static HRESULT M f_Reset(CL* l, ID3D12CommandAllocator* a, ID3D12PipelineState* s) { const void* p[2] = { a, s }; LG(26, p); return S_OK; }
static HRESULT M f_Close(CL* l) { lg(27, NULL, 0); return S_OK; }
/* some of the others, with their arguments */
static void M f_Dispatch(CL* l, UINT x, UINT y, UINT z) { const u32 a[3] = { x, y, z }; LG(40, a); }
static void M f_ClearState(CL* l, ID3D12PipelineState* s) { LG(41, s); }
static void M f_SetMarker(CL* l, UINT meta, const void* d, UINT n) { LG(42, meta); lg(42, d, n); }
static void M f_ExecuteIndirect(CL* l, ID3D12CommandSignature* sig, UINT max, ID3D12Resource* args, UINT64 at, ID3D12Resource* count, UINT64 count_at)
{ const u64 a[6] = { (u64)(size_t)sig, max, (u64)(size_t)args, at, (u64)(size_t)count, count_at }; LG(43, a); }
static void M f_SetGraphicsRootUnorderedAccessView(CL* l, UINT i, D3D12_GPU_VIRTUAL_ADDRESS a) { LG(44, i); LG(44, a); }
static void M f_ClearUnorderedAccessViewFloat(CL* l, D3D12_GPU_DESCRIPTOR_HANDLE g, D3D12_CPU_DESCRIPTOR_HANDLE c, ID3D12Resource* r, const FLOAT v[4], UINT n, const D3D12_RECT* rc)
{ LG(45, g); LG(45, c); LG(45, r); lg(45, v, 16); LG(45, n); lg(45, rc, n * sizeof *rc); }
static void M f_SetGraphicsRoot32BitConstant(CL* l, UINT i, UINT v, UINT at) { const u32 a[3] = { i, v, at }; LG(46, a); }
static ULONG M f_AddRef(CL* l) { lg(47, NULL, 0); return 7; }
/* the rest only say that they were called */
#define G(n_) static long long g_##n_(void) { lg(100 + n_, NULL, 0); return 0; }
G(0) G(1) G(2) G(3) G(4) G(5) G(6) G(7) G(8) G(9) G(10) G(11) G(12) G(13) G(14) G(15) G(16) G(17) G(18) G(19) G(20) G(21) G(22) G(23) G(24) G(25) G(26) G(27) G(28) G(29)
G(30) G(31) G(32) G(33) G(34) G(35) G(36) G(37) G(38) G(39) G(40) G(41) G(42) G(43) G(44) G(45) G(46) G(47) G(48) G(49) G(50) G(51) G(52) G(53) G(54) G(55) G(56) G(57) G(58) G(59)
#undef G
#define G(n_) (void*)g_##n_,
static void* const s_generic[60] = { G(0) G(1) G(2) G(3) G(4) G(5) G(6) G(7) G(8) G(9) G(10) G(11) G(12) G(13) G(14) G(15) G(16) G(17) G(18) G(19) G(20) G(21) G(22) G(23) G(24) G(25) G(26) G(27) G(28) G(29)
    G(30) G(31) G(32) G(33) G(34) G(35) G(36) G(37) G(38) G(39) G(40) G(41) G(42) G(43) G(44) G(45) G(46) G(47) G(48) G(49) G(50) G(51) G(52) G(53) G(54) G(55) G(56) G(57) G(58) G(59) };
static void M q_Execute(ID3D12CommandQueue* q, UINT n, ID3D12CommandList* const* l) { LG(30, n); lg(30, l, n * sizeof *l); }
static HRESULT M q_Signal(ID3D12CommandQueue* q, ID3D12Fence* f, UINT64 v) { LG(31, f); LG(31, v); return S_OK; }
static HRESULT M s_Present(IDXGISwapChain3* s, UINT interval, UINT flags) { const u32 a[2] = { interval, flags }; LG(32, a); return S_OK; }

static ID3D12GraphicsCommandListVtbl s_real_v; static ID3D12GraphicsCommandList s_real;
static ID3D12CommandQueueVtbl s_queue_v; static ID3D12CommandQueue s_queue;
static IDXGISwapChain3Vtbl s_chain_v; static IDXGISwapChain3 s_chain;

static u64 s_rng;
static u32 rnd(void) { s_rng ^= s_rng << 13; s_rng ^= s_rng >> 7; s_rng ^= s_rng << 17; return (u32)(s_rng >> 16); }
static void fill(void* p, size_t n) { u8* b = (u8*)p; for (size_t i = 0; i < n; i++) b[i] = (u8)rnd(); }
static void* ptr(void) { return (void*)(size_t)(0x10000u + rnd() * 16ull); }
#define SCRIB(v_) memset(&(v_), 0xEE, sizeof(v_))        /* what the call pointed at is gone */

/* One batch: every recorded method at least once, in an order that changes; with `others`, the other methods in between.
 * `mid`: called once all of the batch's calls are made and before it is closed. */
static void script(CL* L, u32 round, int others, int draws, void (*mid)(void))
{
    s_rng = 0x9E3779B97F4A7C15ull * (round + 1u);
    L->lpVtbl->Reset(L, ptr(), round & 1u ? ptr() : NULL);
    for (int k = 0; k < 40; k++) {
        switch (rnd() % 26u) {
        case 0: { D3D12_RESOURCE_BARRIER b[5]; const UINT n = 1 + rnd() % 5; fill(b, sizeof b); L->lpVtbl->ResourceBarrier(L, n, b); SCRIB(b); break; }
        case 1: { D3D12_TEXTURE_COPY_LOCATION d, s; D3D12_BOX box; fill(&d, sizeof d); fill(&s, sizeof s); fill(&box, sizeof box); const int boxed = rnd() & 1;
                  L->lpVtbl->CopyTextureRegion(L, &d, rnd(), rnd(), rnd(), &s, boxed ? &box : NULL); SCRIB(d); SCRIB(s); SCRIB(box); break; }
        case 2: L->lpVtbl->CopyResource(L, ptr(), ptr()); break;
        case 3: L->lpVtbl->CopyBufferRegion(L, ptr(), (u64)rnd() << 20 | rnd(), ptr(), (u64)rnd() << 24 | rnd(), rnd()); break;
        case 4: { D3D12_CPU_DESCRIPTOR_HANDLE rt[4], ds; fill(rt, sizeof rt); fill(&ds, sizeof ds); const u32 how = rnd() % 4u;
                  if (how == 0) L->lpVtbl->OMSetRenderTargets(L, 0, NULL, FALSE, &ds);            /* a depth-only pass */
                  else if (how == 1) L->lpVtbl->OMSetRenderTargets(L, 1 + rnd() % 4, rt, FALSE, rnd() & 1 ? &ds : NULL);
                  else if (how == 2) L->lpVtbl->OMSetRenderTargets(L, 1, rt, FALSE, &ds);
                  else L->lpVtbl->OMSetRenderTargets(L, 2 + rnd() % 3, rt, TRUE, NULL);          /* one handle for a row of descriptors */
                  SCRIB(rt); SCRIB(ds); break; }
        case 5: L->lpVtbl->SetGraphicsRootSignature(L, ptr()); break;
        case 6: { D3D12_GPU_DESCRIPTOR_HANDLE h; fill(&h, sizeof h); L->lpVtbl->SetGraphicsRootDescriptorTable(L, rnd() % 21u, h); break; }
        case 7: { ID3D12DescriptorHeap* h[2] = { ptr(), ptr() }; L->lpVtbl->SetDescriptorHeaps(L, 1 + rnd() % 2, h); SCRIB(h); break; }
        case 8: { D3D12_VIEWPORT v[3]; const UINT n = 1 + rnd() % 3; fill(v, sizeof v); L->lpVtbl->RSSetViewports(L, n, v); SCRIB(v); break; }
        case 9: { D3D12_RECT r[3]; const UINT n = 1 + rnd() % 3; fill(r, sizeof r); L->lpVtbl->RSSetScissorRects(L, n, r); SCRIB(r); break; }
        case 10: { D3D12_CPU_DESCRIPTOR_HANDLE h; FLOAT c[4]; D3D12_RECT r[2]; fill(&h, sizeof h); fill(c, sizeof c); fill(r, sizeof r); const UINT n = rnd() % 3;
                   L->lpVtbl->ClearRenderTargetView(L, h, c, n, n ? r : NULL); SCRIB(c); SCRIB(r); break; }
        case 11: { D3D12_CPU_DESCRIPTOR_HANDLE h; D3D12_RECT r[2]; FLOAT z; fill(&h, sizeof h); fill(r, sizeof r); fill(&z, sizeof z); const UINT n = rnd() % 3;
                   L->lpVtbl->ClearDepthStencilView(L, h, (D3D12_CLEAR_FLAGS)(1 + rnd() % 3), z, (UINT8)rnd(), n, n ? r : NULL); SCRIB(r); break; }
        case 12: L->lpVtbl->SetPipelineState(L, ptr()); break;
        case 13: L->lpVtbl->SetGraphicsRootConstantBufferView(L, rnd() % 21u, (u64)rnd() << 28 | rnd()); break;
        case 14: L->lpVtbl->SetGraphicsRootShaderResourceView(L, 20, (u64)rnd() << 28 | rnd()); break;
        case 15: { u32 v[16]; const UINT n = 1 + rnd() % 16; fill(v, sizeof v); L->lpVtbl->SetGraphicsRoot32BitConstants(L, rnd() % 4u, n, v, rnd() % 8u); SCRIB(v); break; }
        case 16: L->lpVtbl->DrawInstanced(L, rnd(), 1 + rnd() % 3, rnd(), rnd() % 5u); break;
        case 17: L->lpVtbl->DrawIndexedInstanced(L, rnd(), 1, rnd(), (INT)rnd() - 0x8000, 0); break;
        case 18: { D3D12_VERTEX_BUFFER_VIEW v[3]; const UINT n = 1 + rnd() % 3; fill(v, sizeof v); L->lpVtbl->IASetVertexBuffers(L, rnd() % 4u, n, v); SCRIB(v); break; }
        case 19: { D3D12_INDEX_BUFFER_VIEW v; fill(&v, sizeof v); L->lpVtbl->IASetIndexBuffer(L, &v); SCRIB(v); break; }
        case 20: L->lpVtbl->IASetPrimitiveTopology(L, (D3D12_PRIMITIVE_TOPOLOGY)(1 + rnd() % 5)); break;
        case 21: L->lpVtbl->EndQuery(L, ptr(), D3D12_QUERY_TYPE_TIMESTAMP, rnd() % 64u); break;
        case 22: L->lpVtbl->ResolveQueryData(L, ptr(), D3D12_QUERY_TYPE_TIMESTAMP, rnd() % 8u, 1 + rnd() % 8u, ptr(), (u64)rnd() * 8u); break;
        case 23: { FLOAT c[4]; fill(c, sizeof c); L->lpVtbl->OMSetBlendFactor(L, c); SCRIB(c); break; }
        case 24: L->lpVtbl->OMSetStencilRef(L, rnd() & 255u); break;
        default:
            if (!others) break;
            switch (rnd() % 12u) {
            case 0: L->lpVtbl->Dispatch(L, rnd(), rnd(), rnd()); break;
            case 1: L->lpVtbl->ClearState(L, ptr()); break;
            case 2: { u8 d[24]; fill(d, sizeof d); L->lpVtbl->SetMarker(L, rnd(), d, 24); SCRIB(d); break; }
            case 3: L->lpVtbl->ExecuteIndirect(L, ptr(), rnd(), ptr(), (u64)rnd() << 30 | rnd(), ptr(), (u64)rnd() << 31 | rnd()); break;   /* arguments beyond the registers */
            case 4: L->lpVtbl->SetGraphicsRootUnorderedAccessView(L, rnd() % 21u, (u64)rnd() << 28 | rnd()); break;
            case 5: { D3D12_GPU_DESCRIPTOR_HANDLE g; D3D12_CPU_DESCRIPTOR_HANDLE c; FLOAT v[4]; D3D12_RECT rc[2]; fill(&g, sizeof g); fill(&c, sizeof c); fill(v, sizeof v); fill(rc, sizeof rc);
                      L->lpVtbl->ClearUnorderedAccessViewFloat(L, g, c, ptr(), v, 2, rc); SCRIB(v); SCRIB(rc); break; }
            case 6: L->lpVtbl->SetGraphicsRoot32BitConstant(L, rnd() % 4u, rnd(), rnd() % 8u); break;
            case 7: L->lpVtbl->BeginEvent(L, rnd(), NULL, 0); break;
            case 8: L->lpVtbl->DiscardResource(L, NULL, NULL); break;
            case 9: L->lpVtbl->SOSetTargets(L, 0, 0, NULL); break;
            case 10: L->lpVtbl->EndEvent(L); break;
            default: L->lpVtbl->SetPredication(L, NULL, 0, D3D12_PREDICATION_OP_EQUAL_ZERO); break;
            }
        }
    }
    for (int i = 0; i < draws; i++) L->lpVtbl->DrawIndexedInstanced(L, (UINT)i, 1, rnd(), 0, 0);
    if (mid) mid();
    L->lpVtbl->Close(L);
    rec_execute();
    rec_signal(1000u + round);
    if (round % 3u) { if (s_rec.list) rec_present(round & 1u, round & 2u ? 512u : 0u); else s_chain.lpVtbl->Present(&s_chain, round & 1u, round & 2u ? 512u : 0u); }
}

static size_t s_mark; static u32 s_early;
static void nothing_yet(void) { if (s_len[s_w] != s_mark) s_early++; }
static DWORD WINAPI limit(LPVOID u) { (void)u; Sleep(120000); printf("FAILED: not done after 120 s: a call was lost, or two threads wait for each other\n"); fflush(stdout); ExitProcess(1); }

int main(void)
{
    enum { ROUNDS = 4000 };
    for (int i = 0; i < 3; i++) if (!(s_log[i] = (u8*)malloc(LOG_MAX))) return 2;
    CloseHandle(CreateThread(NULL, 0, limit, NULL, 0, NULL));
    int bad = 0;
    if (sizeof s_real_v / sizeof(void*) != 60) { printf("FAILED: the list has %u methods, this test knows 60\n", (unsigned)(sizeof s_real_v / sizeof(void*))); return 1; }
    memcpy(&s_real_v, s_generic, sizeof s_real_v);
#define F(n_) s_real_v.n_ = f_##n_
    F(ResourceBarrier); F(CopyTextureRegion); F(CopyResource); F(CopyBufferRegion); F(OMSetRenderTargets); F(SetGraphicsRootSignature); F(SetGraphicsRootDescriptorTable);
    F(SetDescriptorHeaps); F(RSSetViewports); F(RSSetScissorRects); F(ClearRenderTargetView); F(ClearDepthStencilView); F(SetPipelineState);
    F(SetGraphicsRootConstantBufferView); F(SetGraphicsRootShaderResourceView); F(SetGraphicsRoot32BitConstants); F(DrawInstanced); F(DrawIndexedInstanced);
    F(IASetVertexBuffers); F(IASetIndexBuffer); F(IASetPrimitiveTopology); F(EndQuery); F(ResolveQueryData); F(OMSetBlendFactor); F(OMSetStencilRef); F(Reset); F(Close);
    F(Dispatch); F(ClearState); F(SetMarker); F(ExecuteIndirect); F(SetGraphicsRootUnorderedAccessView); F(ClearUnorderedAccessViewFloat); F(SetGraphicsRoot32BitConstant); F(AddRef);
#undef F
    s_real.lpVtbl = &s_real_v;
    s_queue_v.ExecuteCommandLists = q_Execute; s_queue_v.Signal = q_Signal; s_queue.lpVtbl = &s_queue_v;
    s_chain_v.Present = (void*)s_Present; s_chain.lpVtbl = &s_chain_v;
    s_d3d.cmd_queue = &s_queue; s_d3d.swap_chain = &s_chain; s_d3d.fence = (ID3D12Fence*)(size_t)0xF00;
    s_d3d.cmd_list = &s_real;

    /* 0: the calls made on the list itself */
    s_w = 0;
    for (u32 r = 0; r < ROUNDS; r++) script(s_d3d.cmd_list, r, r % 4u == 3u, 0, NULL);
    script(s_d3d.cmd_list, ROUNDS, 0, 300000, NULL);

    _putenv("RSX_RECORD_THREAD="); _putenv("GFX_THREAD=1"); _putenv("RENDERDOC_DLL=");
    rec_start();
    if (!s_rec.list || s_rec.list != &s_real || s_d3d.cmd_list == &s_real || !s_rec.batch) { printf("FAILED: the recorder did not start a batch at a time\n"); return 1; }
    { void** v = (void**)s_d3d.cmd_list->lpVtbl; int holes = 0, twice = 0;
      for (int i = 0; i < 60; i++) { holes += !v[i]; for (int k = 0; k < i; k++) twice += v[i] == v[k]; }
      if (holes || twice) { printf("FAILED: %d methods without a stand-in, %d with another one's\n", holes, twice); bad++; } }

    /* 1: a batch at a time. A batch without other methods is not touched before it is submitted. */
    s_w = 1;
    for (u32 r = 0; r < ROUNDS; r++) {
        const int others = r % 4u == 3u;
        rec_sync(); s_mark = s_len[1];
        script(s_d3d.cmd_list, r, others, 0, others ? NULL : nothing_yet);
    }
    script(s_d3d.cmd_list, ROUNDS, 0, 300000, NULL);          /* more than the ring holds: handed over in parts */
    rec_sync();
    if (s_early) { printf("FAILED: %u batches were begun before they were submitted\n", s_early); bad++; }
    if (s_len[1] != s_len[0] || memcmp(s_log[0], s_log[1], s_len[0])) { printf("FAILED: a batch at a time, the list got other calls (%u bytes, %u expected)\n", (unsigned)s_len[1], (unsigned)s_len[0]); bad++; }

    /* 2: as the calls are made */
    s_rec.batch = 0; s_w = 2;
    for (u32 r = 0; r < ROUNDS; r++) script(s_d3d.cmd_list, r, r % 4u == 3u, 0, NULL);
    script(s_d3d.cmd_list, ROUNDS, 0, 300000, NULL);
    rec_sync();
    if (s_len[2] != s_len[0] || memcmp(s_log[0], s_log[2], s_len[0])) { printf("FAILED: as the calls are made, the list got other calls (%u bytes, %u expected)\n", (unsigned)s_len[2], (unsigned)s_len[0]); bad++; }

    /* A method that is about the object, not about what it records, goes straight on, and its result comes back. */
    rec_sync(); s_mark = s_len[2];
    if (s_d3d.cmd_list->lpVtbl->AddRef(s_d3d.cmd_list) != 7 || s_len[2] != s_mark + 8) { printf("FAILED: AddRef did not reach the list, or its result did not come back\n"); bad++; }

    printf("test_rsx_recorder: %u batches each way, %u KB of calls written down, %s\n", ROUNDS + 1u, (unsigned)(s_len[0] >> 10), bad ? "FAILED" : "PASS");
    return bad != 0;
}
#else
int main(void) { printf("test_rsx_recorder: Windows only\n"); return 0; }
#endif
