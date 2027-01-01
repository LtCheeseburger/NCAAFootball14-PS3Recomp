/* Ray tracing test on one recorded frame ("The small test", docs/history/pc-port-roadmap.md). A program of its own: nothing of it is in
 * the game. Reads a scene file (stadium, moving meshes, camera, sun and depth), builds the two acceleration structures, traces
 * one ray per pixel to the sun and prints the graphics card's time for each step.
 *
 *   raytest scene.bin shader.cso mask.bin [frames]
 */
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#pragma comment(lib, "d3d12")
#pragma comment(lib, "dxgi")

static void ok(HRESULT r, const char* what) { if (FAILED(r)) { fprintf(stderr, "%s failed: %08lX\n", what, r); exit(1); } }
static ID3D12Device5* dev; static ID3D12CommandQueue* queue; static ID3D12CommandAllocator* alloc; static ID3D12GraphicsCommandList4* cl;
static ID3D12Fence* fence; static UINT64 fence_at; static HANDLE done;

static ID3D12Resource* buffer(UINT64 size, D3D12_HEAP_TYPE heap, D3D12_RESOURCE_STATES st, bool uav = false)
{
    D3D12_HEAP_PROPERTIES hp = { heap }; D3D12_RESOURCE_DESC d = {};
    d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; d.Width = size; d.Height = d.DepthOrArraySize = d.MipLevels = 1; d.SampleDesc.Count = 1;
    d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR; d.Flags = uav ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS : D3D12_RESOURCE_FLAG_NONE;
    ID3D12Resource* r; ok(dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, st, nullptr, IID_PPV_ARGS(&r)), "buffer");
    return r;
}
static ID3D12InfoQueue* said;
static void tell()
{
    for (UINT64 i = 0; said && i < said->GetNumStoredMessages(); i++) {
        SIZE_T n = 0; said->GetMessage(i, nullptr, &n); std::vector<char> b(n); auto* m = (D3D12_MESSAGE*)b.data();
        if (SUCCEEDED(said->GetMessage(i, m, &n)) && m->Severity <= D3D12_MESSAGE_SEVERITY_WARNING) fprintf(stderr, "  %s\n", m->pDescription);
    }
    if (said) said->ClearStoredMessages();
}
static void run()
{
    const HRESULT closed = cl->Close(); tell(); ok(closed, "command list");
    ID3D12CommandList* l = cl; queue->ExecuteCommandLists(1, &l);
    ok(queue->Signal(fence, ++fence_at), "signal"); fence->SetEventOnCompletion(fence_at, done); WaitForSingleObject(done, INFINITE); tell();
    ok(dev->GetDeviceRemovedReason(), "device");
    ok(alloc->Reset(), "allocator"); ok(cl->Reset(alloc, nullptr), "list");
}
static void barrier(ID3D12Resource* r, D3D12_RESOURCE_STATES a, D3D12_RESOURCE_STATES b)
{
    D3D12_RESOURCE_BARRIER x = {}; x.Transition = { r, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, a, b }; cl->ResourceBarrier(1, &x);
}
static void uav(ID3D12Resource* r) { D3D12_RESOURCE_BARRIER x = {}; x.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV; x.UAV.pResource = r; cl->ResourceBarrier(1, &x); }
/* In the card's own memory, as the game's meshes would be. */
static ID3D12Resource* upload(const void* p, UINT64 n)
{
    ID3D12Resource *u = buffer(n, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ), *r = buffer(n, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON);
    void* m; ok(u->Map(0, nullptr, &m), "map"); memcpy(m, p, n); u->Unmap(0, nullptr);
    cl->CopyBufferRegion(r, 0, u, 0, n); barrier(r, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE); run(); u->Release();
    return r;
}

struct Accel {
    D3D12_RAYTRACING_GEOMETRY_DESC geo = {}; D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC b = {};
    ID3D12Resource *mem = nullptr, *scratch = nullptr; UINT64 size = 0;
    void make()
    {
        D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO i; dev->GetRaytracingAccelerationStructurePrebuildInfo(&b.Inputs, &i);
        size = i.ResultDataMaxSizeInBytes;
        mem = buffer(size, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE, true);
        scratch = buffer(std::max(i.ScratchDataSizeInBytes, i.UpdateScratchDataSizeInBytes), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON, true);
        b.DestAccelerationStructureData = mem->GetGPUVirtualAddress(); b.ScratchAccelerationStructureData = scratch->GetGPUVirtualAddress();
    }
    void mesh(ID3D12Resource* v, UINT nv, ID3D12Resource* t, UINT nt, D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAGS f)
    {
        geo.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES; geo.Flags = D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE;
        geo.Triangles.VertexBuffer = { v->GetGPUVirtualAddress(), 12 }; geo.Triangles.VertexCount = nv; geo.Triangles.VertexFormat = DXGI_FORMAT_R32G32B32_FLOAT;
        geo.Triangles.IndexBuffer = t->GetGPUVirtualAddress(); geo.Triangles.IndexCount = nt * 3; geo.Triangles.IndexFormat = DXGI_FORMAT_R32_UINT;
        b.Inputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL; b.Inputs.Flags = f; b.Inputs.NumDescs = 1;
        b.Inputs.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY; b.Inputs.pGeometryDescs = &geo; make();
    }
    void build()
    {
        cl->BuildRaytracingAccelerationStructure(&b, 0, nullptr); uav(mem);
    }
};

int main(int argc, char** argv)
{
    if (argc < 4) { fprintf(stderr, "raytest scene.bin shader.cso mask.bin [frames]\n"); return 2; }
    const int frames = argc > 4 ? atoi(argv[4]) : 200;
    FILE* f = fopen(argv[1], "rb"); if (!f) { perror(argv[1]); return 1; }
    UINT h[6]; float cam[24]; if (fread(h, 4, 6, f) != 6 || fread(cam, 4, 24, f) != 24) return 1;
    std::vector<float> sv(h[0] * 3), dv(h[2] * 3), z((size_t)h[4] * h[5]); std::vector<UINT> st(h[1] * 3), dt(h[3] * 3);
    bool whole = true;      /* one after the other: the order inside one expression is not fixed */
    auto take = [&](void* p, size_t n) { whole = whole && fread(p, 4, n, f) == n; };
    take(sv.data(), sv.size()); take(st.data(), st.size()); take(dv.data(), dv.size()); take(dt.data(), dt.size()); take(z.data(), z.size()); fclose(f);
    for (UINT i : st) whole = whole && i < h[0];
    for (UINT i : dt) whole = whole && i < h[2];
    if (!whole) { fprintf(stderr, "%s: short, or an index out of range\n", argv[1]); return 1; }     /* a wrong index can hang the card */
    std::vector<char> code; f = fopen(argv[2], "rb"); if (!f) { perror(argv[2]); return 1; }
    fseek(f, 0, SEEK_END); code.resize(ftell(f)); rewind(f); if (fread(code.data(), 1, code.size(), f) != code.size()) return 1; fclose(f);
    const UINT W = h[4], H = h[5];

    if (getenv("RAYTEST_DEBUG")) { ID3D12Debug* d; if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&d)))) { d->EnableDebugLayer(); ID3D12Debug1* v; if (getenv("RAYTEST_WARP") && SUCCEEDED(d->QueryInterface(IID_PPV_ARGS(&v)))) v->SetEnableGPUBasedValidation(TRUE); } else fprintf(stderr, "no debug layer\n"); }
    IDXGIFactory6* fac; ok(CreateDXGIFactory2(0, IID_PPV_ARGS(&fac)), "factory");
    IDXGIAdapter1* ad; ok(getenv("RAYTEST_WARP") ? fac->EnumWarpAdapter(IID_PPV_ARGS(&ad)) : fac->EnumAdapterByGpuPreference(0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&ad)), "adapter");
    DXGI_ADAPTER_DESC1 desc; ad->GetDesc1(&desc);
    ok(D3D12CreateDevice(ad, D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&dev)), "device"); dev->QueryInterface(IID_PPV_ARGS(&said));
    D3D12_FEATURE_DATA_D3D12_OPTIONS5 o5 = {}; dev->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &o5, sizeof o5);
    if (o5.RaytracingTier < D3D12_RAYTRACING_TIER_1_1) { printf("{\"card\": \"%ls\", \"raytracing\": false}\n", desc.Description); return 3; }
    D3D12_COMMAND_QUEUE_DESC qd = {}; ok(dev->CreateCommandQueue(&qd, IID_PPV_ARGS(&queue)), "queue");
    ok(dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&alloc)), "allocator");
    ok(dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc, nullptr, IID_PPV_ARGS(&cl)), "list");
    ok(dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)), "fence"); done = CreateEvent(nullptr, FALSE, FALSE, nullptr);

    ID3D12Resource *bsv = upload(sv.data(), sv.size() * 4), *bst = upload(st.data(), st.size() * 4), *bdv = upload(dv.data(), dv.size() * 4), *bdt = upload(dt.data(), dt.size() * 4);
    typedef D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAGS BF;
    Accel stadium, moving, refit, top;
    stadium.mesh(bsv, h[0], bst, h[1], D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE);
    moving.mesh(bdv, h[2], bdt, h[3], D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_BUILD);
    refit.mesh(bdv, h[2], bdt, h[3], (BF)(D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE | D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_ALLOW_UPDATE));
    D3D12_RAYTRACING_INSTANCE_DESC in[2] = {};
    for (int i = 0; i < 2; i++) { in[i].Transform[0][0] = in[i].Transform[1][1] = in[i].Transform[2][2] = 1; in[i].InstanceMask = 0xFF; in[i].InstanceID = i; }
    in[0].AccelerationStructure = stadium.mem->GetGPUVirtualAddress(); in[1].AccelerationStructure = moving.mem->GetGPUVirtualAddress();
    ID3D12Resource* bin = upload(in, sizeof in);
    top.b.Inputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL; top.b.Inputs.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;
    top.b.Inputs.NumDescs = 2; top.b.Inputs.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY; top.b.Inputs.InstanceDescs = bin->GetGPUVirtualAddress(); top.make();

    /* The depth picture and the mask. */
    D3D12_HEAP_PROPERTIES def = { D3D12_HEAP_TYPE_DEFAULT }; D3D12_RESOURCE_DESC td = {};
    td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; td.Width = W; td.Height = H; td.DepthOrArraySize = td.MipLevels = 1; td.SampleDesc.Count = 1; td.Format = DXGI_FORMAT_R32_FLOAT;
    ID3D12Resource *dep, *mask; ok(dev->CreateCommittedResource(&def, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&dep)), "depth");
    td.Format = DXGI_FORMAT_R8_UINT; td.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    ok(dev->CreateCommittedResource(&def, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, nullptr, IID_PPV_ARGS(&mask)), "mask");
    const UINT zp = (W * 4 + 255) & ~255u, mp = (W + 255) & ~255u; void* m;
    ID3D12Resource *up = buffer((UINT64)zp * H, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ), *back = buffer((UINT64)mp * H, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
    ok(up->Map(0, nullptr, &m), "map"); for (UINT y = 0; y < H; y++) memcpy((char*)m + (size_t)y * zp, &z[(size_t)y * W], W * 4); up->Unmap(0, nullptr);
    D3D12_TEXTURE_COPY_LOCATION a = {}, b = {}; a.pResource = dep; b.pResource = up; b.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; b.PlacedFootprint.Footprint = { DXGI_FORMAT_R32_FLOAT, W, H, 1, zp };
    cl->CopyTextureRegion(&a, 0, 0, 0, &b, nullptr); barrier(dep, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE); run();

    D3D12_DESCRIPTOR_RANGE dr[2] = { { D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 1, 0, 0 }, { D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 1, 0, 0, 1 } };
    D3D12_ROOT_PARAMETER rp[3] = {}; rp[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
    rp[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE; rp[1].DescriptorTable = { 2, dr };
    rp[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS; rp[2].Constants.Num32BitValues = 28;
    D3D12_ROOT_SIGNATURE_DESC rs = { 3, rp }; ID3DBlob *blob, *err; ok(D3D12SerializeRootSignature(&rs, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &err), "root signature");
    ID3D12RootSignature* root; ok(dev->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&root)), "root signature");
    D3D12_COMPUTE_PIPELINE_STATE_DESC pd = {}; pd.pRootSignature = root; pd.CS = { code.data(), code.size() };
    ID3D12PipelineState* pso; ok(dev->CreateComputePipelineState(&pd, IID_PPV_ARGS(&pso)), "pipeline");
    D3D12_DESCRIPTOR_HEAP_DESC hd = { D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 2, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE }; ID3D12DescriptorHeap* heap; ok(dev->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&heap)), "heap");
    auto cpu = heap->GetCPUDescriptorHandleForHeapStart(); dev->CreateShaderResourceView(dep, nullptr, cpu);
    cpu.ptr += dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV); dev->CreateUnorderedAccessView(mask, nullptr, nullptr, cpu);

    D3D12_QUERY_HEAP_DESC qh = { D3D12_QUERY_HEAP_TYPE_TIMESTAMP, 8 }; ID3D12QueryHeap* q; ok(dev->CreateQueryHeap(&qh, IID_PPV_ARGS(&q)), "queries");
    ID3D12Resource* times = buffer(64, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST); UINT64 freq; queue->GetTimestampFrequency(&freq);
    if (const char* e = getenv("RAYTEST_STEP")) {      /* one step at a time, to find a fault */
        const int n = atoi(e); if (n < 0) { moving.build(); run(); fputs("moving alone\n", stderr); return 0; } if (n > 0) { stadium.build(); run(); puts("stadium"); } if (n > 1) { moving.build(); run(); puts("moving"); } if (n > 2) { top.build(); run(); puts("top"); }
        if (n < 4) return 0;
    }
    std::vector<double> t[6]; /* stadium, moving built, moving refitted, top, trace, whole frame */
    refit.build(); run();
    refit.b.Inputs.Flags = (BF)(refit.b.Inputs.Flags | D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PERFORM_UPDATE); refit.b.SourceAccelerationStructureData = refit.b.DestAccelerationStructureData;
    struct { float cam[24]; UINT w, h, every; float lift; } c; memcpy(c.cam, cam, sizeof cam); c.w = W; c.h = H; c.every = 1; c.lift = 0.01f;
    for (int i = -20; i < frames; i++) {
        cl->EndQuery(q, D3D12_QUERY_TYPE_TIMESTAMP, 0); stadium.build();
        cl->EndQuery(q, D3D12_QUERY_TYPE_TIMESTAMP, 1); refit.build();
        cl->EndQuery(q, D3D12_QUERY_TYPE_TIMESTAMP, 2); moving.build();
        cl->EndQuery(q, D3D12_QUERY_TYPE_TIMESTAMP, 3); top.build();
        cl->EndQuery(q, D3D12_QUERY_TYPE_TIMESTAMP, 4);
        cl->SetComputeRootSignature(root); cl->SetPipelineState(pso); cl->SetDescriptorHeaps(1, &heap);
        cl->SetComputeRootShaderResourceView(0, top.mem->GetGPUVirtualAddress()); cl->SetComputeRootDescriptorTable(1, heap->GetGPUDescriptorHandleForHeapStart());
        cl->SetComputeRoot32BitConstants(2, sizeof c / 4, &c, 0); cl->Dispatch((W + 7) / 8, (H + 7) / 8, 1); uav(mask);
        cl->EndQuery(q, D3D12_QUERY_TYPE_TIMESTAMP, 5); cl->ResolveQueryData(q, D3D12_QUERY_TYPE_TIMESTAMP, 0, 6, times, 0); run();
        UINT64* s; ok(times->Map(0, nullptr, (void**)&s), "map"); auto ms = [&](int x, int y) { return (double)(s[y] - s[x]) * 1000.0 / freq; };
        if (i >= 0) { t[0].push_back(ms(0, 1)); t[2].push_back(ms(1, 2)); t[1].push_back(ms(2, 3)); t[3].push_back(ms(3, 4)); t[4].push_back(ms(4, 5)); t[5].push_back(ms(2, 5)); }
        times->Unmap(0, nullptr);
    }
    barrier(mask, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
    a = {}; b = {}; a.pResource = back; a.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; a.PlacedFootprint.Footprint = { DXGI_FORMAT_R8_UINT, W, H, 1, mp }; b.pResource = mask;
    cl->CopyTextureRegion(&a, 0, 0, 0, &b, nullptr); run();
    ok(back->Map(0, nullptr, &m), "map"); f = fopen(argv[3], "wb"); if (!f) { perror(argv[3]); return 1; } fwrite(h + 4, 4, 2, f); for (UINT y = 0; y < H; y++) fwrite((char*)m + (size_t)y * mp, 1, W, f); fclose(f);
    auto mid = [&](int k, double at) { std::sort(t[k].begin(), t[k].end()); return t[k][(size_t)(at * (t[k].size() - 1))]; };
    printf("{\"card\": \"%ls\", \"size\": \"%ux%u\", \"stadium_triangles\": %u, \"moving_triangles\": %u, \"frames\": %d, \"stadium_ms\": %.3f, \"moving_build_ms\": %.3f, \"moving_refit_ms\": %.3f, "
           "\"top_ms\": %.3f, \"trace_ms\": %.3f, \"frame_ms\": %.3f, \"frame_p95_ms\": %.3f, \"stadium_mb\": %.1f, \"moving_mb\": %.1f}\n",
           desc.Description, W, H, h[1], h[3], frames, mid(0, .5), mid(1, .5), mid(2, .5), mid(3, .5), mid(4, .5), mid(5, .5), mid(5, .95), stadium.size / 1048576.0, moving.size / 1048576.0);
    return 0;
}
