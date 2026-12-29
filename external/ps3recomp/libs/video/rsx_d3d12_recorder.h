/* rsx_d3d12_recorder.h: records the command list on a second thread. Part of rsx_d3d12_backend.c.
 *
 * The backend calls s_d3d.cmd_list as before. With the recorder on, that is a stand-in: each call is copied into a ring,
 * and one thread makes the same calls, in the same order, on the real list. Submitting a list and signalling the fence go
 * through the ring as well, so a wait for the fence also waits for the recorder. So does showing the picture: the calling
 * thread goes on with the next frame at once, and frame_settle() (rsx_d3d12_backend.c) takes in what comes of it.
 *
 * What a call points at is copied (barriers, viewports, rectangles, colours). Three things are not:
 *   - Descriptors of render targets and depth buffers are read when a call is recorded. Before one is written again:
 *     rec_sync().
 *   - Resources, heaps and pipelines must live until the GPU is done with the list, as D3D12 asks for anyway.
 *   - A call this file does not know stops the program with its name, so a new one cannot go by the ring.
 *
 * RSX_RECORD_THREAD=1: on. Without it everything is recorded on the calling thread, as before. */

#define REC_SIZE (4u << 20)
enum { REC_SKIP, REC_BARRIER, REC_COPYTEX, REC_COPYRES, REC_COPYBUF, REC_TARGETS, REC_ROOTSIG, REC_TABLE, REC_HEAPS, REC_VIEWPORTS,
       REC_SCISSORS, REC_CLEARRT, REC_CLEARDS, REC_PSO, REC_CBV, REC_SRV, REC_CONSTS, REC_DRAW, REC_DRAWI, REC_VB, REC_IB, REC_TOPO,
       REC_QUERY, REC_RESOLVE, REC_BLEND, REC_STENCIL, REC_RESET, REC_CLOSE, REC_EXECUTE, REC_SIGNAL, REC_PRESENT };
typedef struct { u32 op, size; } RecHead;
typedef struct { u32 n; D3D12_RESOURCE_BARRIER b[1]; } RecBarrier;
typedef struct { D3D12_TEXTURE_COPY_LOCATION dst, src; u32 x, y, z, boxed; D3D12_BOX box; } RecCopyTex;
typedef struct { ID3D12Resource *dst, *src; u64 dst_at, src_at, bytes; } RecCopy;
typedef struct { u32 n, single, depth; D3D12_CPU_DESCRIPTOR_HANDLE rt[8], ds; } RecTargets;
typedef struct { u64 v; u32 a, b, c, d, e; } RecArgs;
typedef struct { u32 n; ID3D12DescriptorHeap* h[2]; } RecHeaps;
typedef struct { u32 n; D3D12_VIEWPORT v[1]; } RecViewports;
typedef struct { u32 n; D3D12_RECT r[1]; } RecRects;
typedef struct { D3D12_CPU_DESCRIPTOR_HANDLE h; float c[4]; u32 flags, stencil, n; D3D12_RECT r[1]; } RecClear;
typedef struct { u32 param, n, at, v[1]; } RecConsts;
typedef struct { u32 slot, n; D3D12_VERTEX_BUFFER_VIEW v[1]; } RecVB;
typedef struct { ID3D12QueryHeap* h; ID3D12Resource* to; u64 at; u32 type, first, n; } RecQuery;

static struct {
    ID3D12GraphicsCommandList* list;       /* the real one; NULL: the recorder is off */
    u8* ring; HANDLE wake;
    u64 at, told;                          /* the calling thread's: written so far, published so far */
    __declspec(align(64)) volatile LONG64 head;
    __declspec(align(64)) volatile LONG64 tail;
    __declspec(align(64)) volatile LONG asleep;
    HRESULT shown;                         /* what the last Present returned; valid after rec_sync() */
} s_rec;

static void rec_publish(void)
{
    s_rec.told = s_rec.at;
    WriteRelease64(&s_rec.head, (LONG64)s_rec.at);
    MemoryBarrier();                       /* the thread says it sleeps, then looks at head once more */
    if (ReadNoFence(&s_rec.asleep) && InterlockedExchange(&s_rec.asleep, 0)) SetEvent(s_rec.wake);
}
/* The window belongs to the calling thread, and a Present may send it a message and wait for the answer. */
static void rec_wait(void) { MSG m; PeekMessageA(&m, NULL, 0, 0, PM_NOREMOVE | PM_QS_SENDMESSAGE); SwitchToThread(); }
/* Everything called so far is in the real list or with the GPU. */
static void rec_sync(void)
{
    if (!s_rec.list) return;
    rec_publish();
    for (u32 n = 0; (u64)ReadAcquire64(&s_rec.tail) != s_rec.at; n++) if (n < 20000u) YieldProcessor(); else rec_wait();
}
static void* rec_put(u32 op, size_t bytes)
{
    const u32 size = (u32)((sizeof(RecHead) + bytes + 15u) & ~(size_t)15u);
    const u32 pos = (u32)(s_rec.at & (REC_SIZE - 1u)), pad = pos + size > REC_SIZE ? REC_SIZE - pos : 0u;
    if (s_rec.at + pad + size - (u64)ReadAcquire64(&s_rec.tail) > REC_SIZE) {
        rec_publish();
        while (s_rec.at + pad + size - (u64)ReadAcquire64(&s_rec.tail) > REC_SIZE) rec_wait();
    }
    if (pad) { RecHead* s = (RecHead*)(s_rec.ring + pos); s->op = REC_SKIP; s->size = pad; s_rec.at += pad; }
    RecHead* h = (RecHead*)(s_rec.ring + (s_rec.at & (REC_SIZE - 1u)));
    h->op = op; h->size = size;
    return h + 1;
}
static void rec_done(void)                 /* the call rec_put made room for is complete */
{
    s_rec.at += ((RecHead*)(s_rec.ring + (s_rec.at & (REC_SIZE - 1u))))->size;
    if (s_rec.at - s_rec.told >= 2048u) rec_publish();
}
#define REC_LIST ID3D12GraphicsCommandList* l_
#define REC_ARGS(op_) (void)l_; RecArgs* p = (RecArgs*)rec_put(op_, sizeof *p)

static void STDMETHODCALLTYPE rec_ResourceBarrier(REC_LIST, UINT n, const D3D12_RESOURCE_BARRIER* b)
{ (void)l_; RecBarrier* p = (RecBarrier*)rec_put(REC_BARRIER, offsetof(RecBarrier, b) + n * sizeof *b); p->n = n; memcpy(p->b, b, n * sizeof *b); rec_done(); }
static void STDMETHODCALLTYPE rec_CopyTextureRegion(REC_LIST, const D3D12_TEXTURE_COPY_LOCATION* d, UINT x, UINT y, UINT z, const D3D12_TEXTURE_COPY_LOCATION* s, const D3D12_BOX* box)
{ (void)l_; RecCopyTex* p = (RecCopyTex*)rec_put(REC_COPYTEX, sizeof *p); p->dst = *d; p->src = *s; p->x = x; p->y = y; p->z = z; p->boxed = box != NULL; if (box) p->box = *box; rec_done(); }
static void STDMETHODCALLTYPE rec_CopyResource(REC_LIST, ID3D12Resource* d, ID3D12Resource* s)
{ (void)l_; RecCopy* p = (RecCopy*)rec_put(REC_COPYRES, sizeof *p); p->dst = d; p->src = s; rec_done(); }
static void STDMETHODCALLTYPE rec_CopyBufferRegion(REC_LIST, ID3D12Resource* d, UINT64 da, ID3D12Resource* s, UINT64 sa, UINT64 n)
{ (void)l_; RecCopy* p = (RecCopy*)rec_put(REC_COPYBUF, sizeof *p); p->dst = d; p->src = s; p->dst_at = da; p->src_at = sa; p->bytes = n; rec_done(); }
static void STDMETHODCALLTYPE rec_OMSetRenderTargets(REC_LIST, UINT n, const D3D12_CPU_DESCRIPTOR_HANDLE* rt, BOOL single, const D3D12_CPU_DESCRIPTOR_HANDLE* ds)
{ (void)l_; RecTargets* p = (RecTargets*)rec_put(REC_TARGETS, sizeof *p); p->n = n; p->single = single; p->depth = ds != NULL;
  for (u32 i = 0; i < (single && n ? 1u : n); i++) p->rt[i] = rt[i]; if (ds) p->ds = *ds; rec_done(); }
static void STDMETHODCALLTYPE rec_SetGraphicsRootSignature(REC_LIST, ID3D12RootSignature* r) { REC_ARGS(REC_ROOTSIG); p->v = (u64)(size_t)r; rec_done(); }
static void STDMETHODCALLTYPE rec_SetGraphicsRootDescriptorTable(REC_LIST, UINT i, D3D12_GPU_DESCRIPTOR_HANDLE h) { REC_ARGS(REC_TABLE); p->a = i; p->v = h.ptr; rec_done(); }
static void STDMETHODCALLTYPE rec_SetDescriptorHeaps(REC_LIST, UINT n, ID3D12DescriptorHeap* const* h)
{ (void)l_; RecHeaps* p = (RecHeaps*)rec_put(REC_HEAPS, sizeof *p); p->n = n; for (u32 i = 0; i < n && i < 2u; i++) p->h[i] = h[i]; rec_done(); }
static void STDMETHODCALLTYPE rec_RSSetViewports(REC_LIST, UINT n, const D3D12_VIEWPORT* v)
{ (void)l_; RecViewports* p = (RecViewports*)rec_put(REC_VIEWPORTS, offsetof(RecViewports, v) + n * sizeof *v); p->n = n; memcpy(p->v, v, n * sizeof *v); rec_done(); }
static void STDMETHODCALLTYPE rec_RSSetScissorRects(REC_LIST, UINT n, const D3D12_RECT* r)
{ (void)l_; RecRects* p = (RecRects*)rec_put(REC_SCISSORS, offsetof(RecRects, r) + n * sizeof *r); p->n = n; memcpy(p->r, r, n * sizeof *r); rec_done(); }
static void STDMETHODCALLTYPE rec_ClearRenderTargetView(REC_LIST, D3D12_CPU_DESCRIPTOR_HANDLE h, const FLOAT c[4], UINT n, const D3D12_RECT* r)
{ (void)l_; RecClear* p = (RecClear*)rec_put(REC_CLEARRT, offsetof(RecClear, r) + n * sizeof *r); p->h = h; memcpy(p->c, c, sizeof p->c); p->n = n; if (n) memcpy(p->r, r, n * sizeof *r); rec_done(); }
static void STDMETHODCALLTYPE rec_ClearDepthStencilView(REC_LIST, D3D12_CPU_DESCRIPTOR_HANDLE h, D3D12_CLEAR_FLAGS f, FLOAT z, UINT8 s, UINT n, const D3D12_RECT* r)
{ (void)l_; RecClear* p = (RecClear*)rec_put(REC_CLEARDS, offsetof(RecClear, r) + n * sizeof *r); p->h = h; p->flags = (u32)f; p->c[0] = z; p->stencil = s; p->n = n; if (n) memcpy(p->r, r, n * sizeof *r); rec_done(); }
static void STDMETHODCALLTYPE rec_SetPipelineState(REC_LIST, ID3D12PipelineState* s) { REC_ARGS(REC_PSO); p->v = (u64)(size_t)s; rec_done(); }
static void STDMETHODCALLTYPE rec_SetGraphicsRootConstantBufferView(REC_LIST, UINT i, D3D12_GPU_VIRTUAL_ADDRESS a) { REC_ARGS(REC_CBV); p->a = i; p->v = a; rec_done(); }
static void STDMETHODCALLTYPE rec_SetGraphicsRootShaderResourceView(REC_LIST, UINT i, D3D12_GPU_VIRTUAL_ADDRESS a) { REC_ARGS(REC_SRV); p->a = i; p->v = a; rec_done(); }
static void STDMETHODCALLTYPE rec_SetGraphicsRoot32BitConstants(REC_LIST, UINT i, UINT n, const void* v, UINT at)
{ (void)l_; RecConsts* p = (RecConsts*)rec_put(REC_CONSTS, offsetof(RecConsts, v) + n * 4u); p->param = i; p->n = n; p->at = at; memcpy(p->v, v, n * 4u); rec_done(); }
static void STDMETHODCALLTYPE rec_DrawInstanced(REC_LIST, UINT n, UINT inst, UINT first, UINT ifirst) { REC_ARGS(REC_DRAW); p->a = n; p->b = inst; p->c = first; p->d = ifirst; rec_done(); }
static void STDMETHODCALLTYPE rec_DrawIndexedInstanced(REC_LIST, UINT n, UINT inst, UINT first, INT base, UINT ifirst) { REC_ARGS(REC_DRAWI); p->a = n; p->b = inst; p->c = first; p->d = (u32)base; p->e = ifirst; rec_done(); }
static void STDMETHODCALLTYPE rec_IASetVertexBuffers(REC_LIST, UINT slot, UINT n, const D3D12_VERTEX_BUFFER_VIEW* v)
{ (void)l_; RecVB* p = (RecVB*)rec_put(REC_VB, offsetof(RecVB, v) + n * sizeof *v); p->slot = slot; p->n = n; memcpy(p->v, v, n * sizeof *v); rec_done(); }
static void STDMETHODCALLTYPE rec_IASetIndexBuffer(REC_LIST, const D3D12_INDEX_BUFFER_VIEW* v) { (void)l_; D3D12_INDEX_BUFFER_VIEW* p = (D3D12_INDEX_BUFFER_VIEW*)rec_put(REC_IB, sizeof *p); *p = *v; rec_done(); }
static void STDMETHODCALLTYPE rec_IASetPrimitiveTopology(REC_LIST, D3D12_PRIMITIVE_TOPOLOGY t) { REC_ARGS(REC_TOPO); p->a = (u32)t; rec_done(); }
static void STDMETHODCALLTYPE rec_EndQuery(REC_LIST, ID3D12QueryHeap* h, D3D12_QUERY_TYPE t, UINT i)
{ (void)l_; RecQuery* p = (RecQuery*)rec_put(REC_QUERY, sizeof *p); p->h = h; p->type = (u32)t; p->first = i; rec_done(); }
static void STDMETHODCALLTYPE rec_ResolveQueryData(REC_LIST, ID3D12QueryHeap* h, D3D12_QUERY_TYPE t, UINT first, UINT n, ID3D12Resource* to, UINT64 at)
{ (void)l_; RecQuery* p = (RecQuery*)rec_put(REC_RESOLVE, sizeof *p); p->h = h; p->type = (u32)t; p->first = first; p->n = n; p->to = to; p->at = at; rec_done(); }
static void STDMETHODCALLTYPE rec_OMSetBlendFactor(REC_LIST, const FLOAT c[4]) { (void)l_; float* p = (float*)rec_put(REC_BLEND, 16); memcpy(p, c, 16); rec_done(); }
static void STDMETHODCALLTYPE rec_OMSetStencilRef(REC_LIST, UINT v) { REC_ARGS(REC_STENCIL); p->a = v; rec_done(); }
static HRESULT STDMETHODCALLTYPE rec_Reset(REC_LIST, ID3D12CommandAllocator* a, ID3D12PipelineState* s)
{ (void)l_; RecCopy* p = (RecCopy*)rec_put(REC_RESET, sizeof *p); p->dst = (ID3D12Resource*)a; p->src = (ID3D12Resource*)s; rec_done(); rec_publish(); return S_OK; }
static HRESULT STDMETHODCALLTYPE rec_Close(REC_LIST) { REC_ARGS(REC_CLOSE); p->a = 0; rec_done(); return S_OK; }

static void rec_play(const RecHead* h)
{
    ID3D12GraphicsCommandList* const L = s_rec.list; const void* d = h + 1; const RecArgs* a = (const RecArgs*)d;
    switch (h->op) {
    case REC_SKIP: break;
    case REC_BARRIER: { const RecBarrier* p = (const RecBarrier*)d; L->lpVtbl->ResourceBarrier(L, p->n, p->b); break; }
    case REC_COPYTEX: { const RecCopyTex* p = (const RecCopyTex*)d; L->lpVtbl->CopyTextureRegion(L, &p->dst, p->x, p->y, p->z, &p->src, p->boxed ? &p->box : NULL); break; }
    case REC_COPYRES: { const RecCopy* p = (const RecCopy*)d; L->lpVtbl->CopyResource(L, p->dst, p->src); break; }
    case REC_COPYBUF: { const RecCopy* p = (const RecCopy*)d; L->lpVtbl->CopyBufferRegion(L, p->dst, p->dst_at, p->src, p->src_at, p->bytes); break; }
    case REC_TARGETS: { const RecTargets* p = (const RecTargets*)d; L->lpVtbl->OMSetRenderTargets(L, p->n, p->n ? p->rt : NULL, p->single, p->depth ? &p->ds : NULL); break; }
    case REC_ROOTSIG: L->lpVtbl->SetGraphicsRootSignature(L, (ID3D12RootSignature*)(size_t)a->v); break;
    case REC_TABLE: { D3D12_GPU_DESCRIPTOR_HANDLE g; g.ptr = a->v; L->lpVtbl->SetGraphicsRootDescriptorTable(L, a->a, g); break; }
    case REC_HEAPS: { const RecHeaps* p = (const RecHeaps*)d; L->lpVtbl->SetDescriptorHeaps(L, p->n, p->h); break; }
    case REC_VIEWPORTS: { const RecViewports* p = (const RecViewports*)d; L->lpVtbl->RSSetViewports(L, p->n, p->v); break; }
    case REC_SCISSORS: { const RecRects* p = (const RecRects*)d; L->lpVtbl->RSSetScissorRects(L, p->n, p->r); break; }
    case REC_CLEARRT: { const RecClear* p = (const RecClear*)d; L->lpVtbl->ClearRenderTargetView(L, p->h, p->c, p->n, p->n ? p->r : NULL); break; }
    case REC_CLEARDS: { const RecClear* p = (const RecClear*)d; L->lpVtbl->ClearDepthStencilView(L, p->h, (D3D12_CLEAR_FLAGS)p->flags, p->c[0], (UINT8)p->stencil, p->n, p->n ? p->r : NULL); break; }
    case REC_PSO: L->lpVtbl->SetPipelineState(L, (ID3D12PipelineState*)(size_t)a->v); break;
    case REC_CBV: L->lpVtbl->SetGraphicsRootConstantBufferView(L, a->a, a->v); break;
    case REC_SRV: L->lpVtbl->SetGraphicsRootShaderResourceView(L, a->a, a->v); break;
    case REC_CONSTS: { const RecConsts* p = (const RecConsts*)d; L->lpVtbl->SetGraphicsRoot32BitConstants(L, p->param, p->n, p->v, p->at); break; }
    case REC_DRAW: L->lpVtbl->DrawInstanced(L, a->a, a->b, a->c, a->d); break;
    case REC_DRAWI: L->lpVtbl->DrawIndexedInstanced(L, a->a, a->b, a->c, (INT)a->d, a->e); break;
    case REC_VB: { const RecVB* p = (const RecVB*)d; L->lpVtbl->IASetVertexBuffers(L, p->slot, p->n, p->v); break; }
    case REC_IB: L->lpVtbl->IASetIndexBuffer(L, (const D3D12_INDEX_BUFFER_VIEW*)d); break;
    case REC_TOPO: L->lpVtbl->IASetPrimitiveTopology(L, (D3D12_PRIMITIVE_TOPOLOGY)a->a); break;
    case REC_QUERY: { const RecQuery* p = (const RecQuery*)d; L->lpVtbl->EndQuery(L, p->h, (D3D12_QUERY_TYPE)p->type, p->first); break; }
    case REC_RESOLVE: { const RecQuery* p = (const RecQuery*)d; L->lpVtbl->ResolveQueryData(L, p->h, (D3D12_QUERY_TYPE)p->type, p->first, p->n, p->to, p->at); break; }
    case REC_BLEND: L->lpVtbl->OMSetBlendFactor(L, (const float*)d); break;
    case REC_STENCIL: L->lpVtbl->OMSetStencilRef(L, a->a); break;
    case REC_RESET: { const RecCopy* p = (const RecCopy*)d; L->lpVtbl->Reset(L, (ID3D12CommandAllocator*)p->dst, (ID3D12PipelineState*)p->src); break; }
    case REC_CLOSE: { const HRESULT hr = L->lpVtbl->Close(L); static int told; if (FAILED(hr) && told++ < 8) fprintf(stderr, "[D3D12] recorder: the command list did not close, 0x%08lX\n", (unsigned long)hr); break; }
    case REC_EXECUTE: { ID3D12CommandList* c[] = { (ID3D12CommandList*)L }; s_d3d.cmd_queue->lpVtbl->ExecuteCommandLists(s_d3d.cmd_queue, 1, c); break; }
    case REC_PRESENT: s_rec.shown = s_d3d.swap_chain->lpVtbl->Present(s_d3d.swap_chain, a->a, a->b); break;
    case REC_SIGNAL: s_d3d.cmd_queue->lpVtbl->Signal(s_d3d.cmd_queue, s_d3d.fence, a->v); break;
    }
}
static DWORD WINAPI rec_thread(LPVOID unused)
{
    (void)unused; SetThreadDescription(GetCurrentThread(), L"RSX recorder"); SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
    u64 at = 0; u32 idle = 0;
    for (;;) {
        const u64 to = (u64)ReadAcquire64(&s_rec.head);
        if (at != to) {
            while (at != to) { const RecHead* h = (const RecHead*)(s_rec.ring + (at & (REC_SIZE - 1u))); const u32 size = h->size; rec_play(h); at += size; WriteRelease64(&s_rec.tail, (LONG64)at); }
            idle = 0; continue;
        }
        if (++idle < 4000u) { YieldProcessor(); continue; }       /* about 50 us: calls come close together while a frame is recorded */
        idle = 0; InterlockedExchange(&s_rec.asleep, 1);
        if ((u64)ReadAcquire64(&s_rec.head) == at) WaitForSingleObject(s_rec.wake, INFINITE);
        else if (!InterlockedExchange(&s_rec.asleep, 0)) WaitForSingleObject(s_rec.wake, INFINITE);    /* the wake-up is on its way: take it */
    }
}
static void STDMETHODCALLTYPE rec_unknown(void) { fprintf(stderr, "[D3D12] recorder: a command list call that rsx_d3d12_recorder.h does not know\n"); fflush(stderr); abort(); }

/* After the list is made, closed and nobody uses it yet. */
static void rec_start(void)
{
    const char* e = getenv("RSX_RECORD_THREAD"); if (!e || e[0] == '0') return;
    static ID3D12GraphicsCommandListVtbl v; static ID3D12GraphicsCommandList stand_in;
    void** f = (void**)&v; for (size_t i = 0; i < sizeof v / sizeof *f; i++) f[i] = (void*)rec_unknown;
#define REC_CALL(n_) v.n_ = rec_##n_
    REC_CALL(ResourceBarrier); REC_CALL(CopyTextureRegion); REC_CALL(CopyResource); REC_CALL(CopyBufferRegion); REC_CALL(OMSetRenderTargets);
    REC_CALL(SetGraphicsRootSignature); REC_CALL(SetGraphicsRootDescriptorTable); REC_CALL(SetDescriptorHeaps); REC_CALL(RSSetViewports);
    REC_CALL(RSSetScissorRects); REC_CALL(ClearRenderTargetView); REC_CALL(ClearDepthStencilView); REC_CALL(SetPipelineState);
    REC_CALL(SetGraphicsRootConstantBufferView); REC_CALL(SetGraphicsRootShaderResourceView); REC_CALL(SetGraphicsRoot32BitConstants);
    REC_CALL(DrawInstanced); REC_CALL(DrawIndexedInstanced); REC_CALL(IASetVertexBuffers); REC_CALL(IASetIndexBuffer); REC_CALL(IASetPrimitiveTopology);
    REC_CALL(EndQuery); REC_CALL(ResolveQueryData); REC_CALL(OMSetBlendFactor); REC_CALL(OMSetStencilRef); REC_CALL(Reset); REC_CALL(Close);
#undef REC_CALL
    s_rec.ring = (u8*)VirtualAlloc(NULL, REC_SIZE, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE); s_rec.wake = CreateEventA(NULL, FALSE, FALSE, NULL);
    if (!s_rec.ring || !s_rec.wake) return;
    s_rec.list = s_d3d.cmd_list;
    HANDLE t = CreateThread(NULL, 1 << 20, rec_thread, NULL, 0, NULL);
    if (!t) { s_rec.list = NULL; return; }
    CloseHandle(t); stand_in.lpVtbl = &v; s_d3d.cmd_list = &stand_in;
    fprintf(stderr, "[D3D12] the command list is recorded on a thread of its own\n");
}

/* The list just closed goes to the GPU. */
static void rec_execute(void)
{
    if (s_rec.list) { (void)rec_put(REC_EXECUTE, 0); rec_done(); return; }
    ID3D12CommandList* c[] = { (ID3D12CommandList*)s_d3d.cmd_list }; s_d3d.cmd_queue->lpVtbl->ExecuteCommandLists(s_d3d.cmd_queue, 1, c);
}
static void rec_signal(u64 v)
{
    if (s_rec.list) { RecArgs* p = (RecArgs*)rec_put(REC_SIGNAL, sizeof *p); p->v = v; rec_done(); rec_publish(); return; }
    s_d3d.cmd_queue->lpVtbl->Signal(s_d3d.cmd_queue, s_d3d.fence, v);
}
static void rec_present(UINT interval, UINT flags)
{
    RecArgs* p = (RecArgs*)rec_put(REC_PRESENT, sizeof *p); p->a = interval; p->b = flags; rec_done(); rec_publish();
}
