/* rsx_d3d12_texmem.h: video memory for guest textures, taken from Windows in advance. Part of rsx_d3d12_backend.c.
 *
 * A texture with an allocation of its own costs a call into the kernel. A cut to a new scene brings a hundred new textures in one
 * frame, and those calls alone took 20 ms of it. Here a thread takes blocks of 64 MB, one ahead of need, and a new texture is
 * placed in one, first fit in units of 64 KB. When no block is ready, or the texture is large, it gets its own allocation as before.
 *
 * RSX_TEX_BLOCKS=0: every texture has its own allocation. RSX_TEX_TIMES=1: a line for each batch that had new textures. */
#define TM_BLOCK (64ull << 20)
#define TM_UNIT  65536ull
#define TM_UNITS ((u32)(TM_BLOCK / TM_UNIT))
#define TM_MAX   32u
static struct { ID3D12Heap* heap[TM_MAX]; u8 taken[TM_MAX][TM_UNITS]; u32 free[TM_MAX]; volatile LONG n; HANDLE want; int on; } s_tm;

static DWORD WINAPI tm_thread(LPVOID unused)
{
    (void)unused; SetThreadDescription(GetCurrentThread(), L"RSX texture memory");
    while (s_tm.n < (LONG)TM_MAX) {
        D3D12_HEAP_DESC d = {0}; d.SizeInBytes = TM_BLOCK; d.Properties.Type = D3D12_HEAP_TYPE_DEFAULT;
        d.Flags = D3D12_HEAP_FLAG_ALLOW_ONLY_NON_RT_DS_TEXTURES; ID3D12Heap* h = NULL;
        if (FAILED(s_d3d.device->lpVtbl->CreateHeap(s_d3d.device, &d, &IID_ID3D12Heap, (void**)&h)) || !h) break;      /* no more: textures go on as before */
        s_tm.heap[s_tm.n] = h; s_tm.free[s_tm.n] = TM_UNITS;
        WriteRelease(&s_tm.n, s_tm.n + 1);
        if (s_tm.n >= 2) WaitForSingleObject(s_tm.want, INFINITE);
    }
    return 0;
}
static void tm_start(void)
{
    const char* e = getenv("RSX_TEX_BLOCKS"); if (e && *e == '0') return;
    if ((s_tm.want = CreateEventA(NULL, FALSE, FALSE, NULL)) == NULL) return;
    HANDLE t = CreateThread(NULL, 0, tm_thread, NULL, 0, NULL); if (t) { CloseHandle(t); s_tm.on = 1; }
}
static void tm_free(TexMem m)
{
    if (!m.first) return;
    const u32 b = (m.first - 1u) / TM_UNITS; memset(s_tm.taken[b] + (m.first - 1u) % TM_UNITS, 0, m.units); s_tm.free[b] += m.units;
}
/* The graphics thread only: a texture in state COPY_DEST, or NULL. */
static ID3D12Resource* tm_texture(const D3D12_RESOURCE_DESC* td, TexMem* m)
{
    m->first = m->units = 0; if (!s_tm.on) return NULL;
    D3D12_RESOURCE_ALLOCATION_INFO ai; const u32 n = (u32)ReadAcquire(&s_tm.n);
    s_d3d.device->lpVtbl->GetResourceAllocationInfo(s_d3d.device, &ai, 0, 1, td);
    if (!ai.SizeInBytes || ai.SizeInBytes > TM_BLOCK / 4 || ai.Alignment > TM_UNIT) return NULL;
    const u32 need = (u32)((ai.SizeInBytes + TM_UNIT - 1u) / TM_UNIT); ID3D12Resource* r = NULL;
    for (u32 b = 0; b < n; b++) {
        if (s_tm.free[b] < need) continue;
        const u8* const t = s_tm.taken[b];
        for (u32 i = 0, run = 0; i < TM_UNITS; i++) {
            run = t[i] ? 0 : run + 1u; if (run < need) continue;
            const u32 at = i + 1u - need;
            if (FAILED(s_d3d.device->lpVtbl->CreatePlacedResource(s_d3d.device, s_tm.heap[b], at * TM_UNIT, td, D3D12_RESOURCE_STATE_COPY_DEST, NULL, &IID_ID3D12Resource, (void**)&r))) return NULL;
            memset(s_tm.taken[b] + at, 1, need); s_tm.free[b] -= need; m->first = b * TM_UNITS + at + 1u; m->units = need;
            if (b + 1u == n && s_tm.free[b] < TM_UNITS / 2u) SetEvent(s_tm.want);         /* the last block is half full: the next */
            return r;
        }
    }
    SetEvent(s_tm.want);
    return NULL;
}

static struct { int on; u32 n, placed; u64 ticks; } s_tmt = { -1 };
static u64 tm_clock(void) { LARGE_INTEGER t; if (s_tmt.on <= 0) return 0; QueryPerformanceCounter(&t); return (u64)t.QuadPart; }
static void tm_count(u64 t0, int placed) { if (s_tmt.on > 0) { s_tmt.ticks += tm_clock() - t0; s_tmt.n++; s_tmt.placed += (u32)placed; } }
static void tm_report(void)        /* the batch before this one */
{
    if (s_tmt.on < 0) s_tmt.on = getenv("RSX_TEX_TIMES") != NULL;
    if (!s_tmt.n) return;
    extern unsigned cellGcm_flip_request_count(void);
    LARGE_INTEGER f; QueryPerformanceFrequency(&f);
    fprintf(stderr, "[TEXMEM] flip %u: %u new textures, %u in blocks, %.2f ms\n", cellGcm_flip_request_count(), s_tmt.n, s_tmt.placed, (double)s_tmt.ticks * 1000.0 / (double)f.QuadPart);
    s_tmt.n = s_tmt.placed = 0; s_tmt.ticks = 0;
}
