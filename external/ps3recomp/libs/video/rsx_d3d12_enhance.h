/*
 * ps3recomp - picture options on D3D12 (settings and shaders: rsx_enhance.h)
 *
 * Part of rsx_d3d12_backend.c, which includes it once, after its frame-sync
 * helpers and before its render targets.
 *
 * Render size. Only surfaces of exactly the display's size are enlarged, with
 * the depth surfaces drawn beside them and the display itself: the scene, the
 * tone-mapped picture and the HUD. Shadow maps, blur chains, exposure and
 * atlases keep the title's size, so they look as they did. Every size kept in
 * a record or a surface stays the title's; `s4` says how much larger the host
 * texture is. A pass of the title's size that reads an enlarged surface reads
 * its reduced copy (rt_low), which holds what the title would have drawn.
 *
 * Output. The display target is then a texture of its own, and the finished
 * picture is filtered into the swap chain, which follows the window.
 */

#define GX_PARTS   3        /* a part per batch in flight, and one for readbacks, which wait for the GPU */
#define GX_VIEWS   2048     /* descriptors a part has: two per pass */
enum { GX_POINT, GX_LINEAR, GX_BOX, GX_CUBIC, GX_FXAA, GX_SMAA_EDGE, GX_SMAA_WEIGHT, GX_SMAA_BLEND, GX_SHARPEN, GX_PROGRAMS };
static struct {
    int state;                          /* 0 = not made yet, 1 = ready, -1 = failed */
    ID3D12RootSignature* rs;
    ID3DBlob *vs, *ps[GX_PROGRAMS];
    struct { int prog; DXGI_FORMAT fmt; ID3D12PipelineState* pso; } pso[24]; int psos;
    ID3D12DescriptorHeap* views;        /* shader-visible */
    ID3D12DescriptorHeap* rtvs;         /* one per OffRT (its reduced copy), then the GX_TEX ones */
    u32 part, used[GX_PARTS], rtv_inc;
    int dirty;                          /* a pass ran: the caller's root signature, heaps and targets are gone */
} s_gx;

/* Textures of our own. */
enum { GX_TEX_POST, GX_TEX_EDGES, GX_TEX_WEIGHTS, GX_TEX_GUEST, GX_TEXES };
static struct { ID3D12Resource* res; u32 w, h; D3D12_RESOURCE_STATES st; } s_gxt[GX_TEXES];

static u32 gx_len(u32 v, u32 s4) { return v * s4 / 4u; }
static u32 rt_hw(const OffRT* r) { return gx_len(r->w, r->s4); }
static u32 rt_hh(const OffRT* r) { return gx_len(r->h, r->s4); }
/* How much larger a surface of this size is made. */
static u32 gx_scale_of(u32 w, u32 h)
{
    return (!w || w == s_d3d.width) && (!h || h == s_d3d.height) ? s_gfx.s4 : 4u;
}
static u32 dr_scale(const D3D12DrawRecord* dr)
{
    return !dr->rt_off && !dr->no_color ? s_gfx.s4 : gx_scale_of(dr->rt_w, dr->rt_h);
}
/* A pass of the title's size reads reduced copies, but not of depth: that is packed into the colour bytes, cannot be
 * averaged, and is read one texel at a time. */
static int dr_reads_low(const D3D12DrawRecord* dr, int u)
{
    return s_gfx.s4 != 4u && dr->tex_ds[u] < 0 && dr_scale(dr) == 4u;
}

static void gx_barrier(ID3D12GraphicsCommandList* cl, ID3D12Resource* res, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to)
{
    if (from == to) return;
    D3D12_RESOURCE_BARRIER b = {0};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = res; b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = from; b.Transition.StateAfter = to;
    cl->lpVtbl->ResourceBarrier(cl, 1, &b);
}

static ID3D12Resource* gx_texture(u32 w, u32 h, DXGI_FORMAT fmt, D3D12_RESOURCE_STATES st, const float* clear)
{
    D3D12_HEAP_PROPERTIES hp = {0}; hp.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC td = {0};
    td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    td.Width = w; td.Height = h; td.DepthOrArraySize = 1; td.MipLevels = 1;
    td.Format = fmt; td.SampleDesc.Count = 1; td.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    D3D12_CLEAR_VALUE cv = {0}; cv.Format = fmt;
    if (clear) memcpy(cv.Color, clear, sizeof cv.Color);
    ID3D12Resource* res = NULL;
    if (FAILED(s_d3d.device->lpVtbl->CreateCommittedResource(s_d3d.device, &hp, D3D12_HEAP_FLAG_NONE, &td, st, &cv,
                                                             &IID_ID3D12Resource, (void**)&res))) {
        static int n = 0; if (PS3_LOG_FIRST(n, 4)) fprintf(stderr, "[ENHANCE] no memory for a %ux%u texture\n", w, h);
        return NULL;
    }
    return res;
}

static D3D12_CPU_DESCRIPTOR_HANDLE gx_rtv(u32 i)
{
    D3D12_CPU_DESCRIPTOR_HANDLE h;
    s_gx.rtvs->lpVtbl->GetCPUDescriptorHandleForHeapStart(s_gx.rtvs, &h);
    h.ptr += (SIZE_T)i * s_gx.rtv_inc;
    return h;
}

/* One of our own textures at this size, in the state asked for. */
static ID3D12Resource* gx_tex(ID3D12GraphicsCommandList* cl, int i, u32 w, u32 h, DXGI_FORMAT fmt, D3D12_RESOURCE_STATES st)
{
    if (!s_gxt[i].res || s_gxt[i].w != w || s_gxt[i].h != h) {
        res_retire(s_gxt[i].res);
        s_gxt[i].res = gx_texture(w, h, fmt, st, NULL);
        if (!s_gxt[i].res) return NULL;
        s_gxt[i].w = w; s_gxt[i].h = h; s_gxt[i].st = st;
        s_d3d.device->lpVtbl->CreateRenderTargetView(s_d3d.device, s_gxt[i].res, NULL, gx_rtv(MAX_OFF_RTS + (u32)i));
    }
    gx_barrier(cl, s_gxt[i].res, s_gxt[i].st, st);
    s_gxt[i].st = st;
    return s_gxt[i].res;
}

static int gx_init(void)
{
    if (s_gx.state) return s_gx.state > 0;
    s_gx.state = -1;
    static const char* const entry[GX_PROGRAMS] = { "point_ps", "linear_ps", "box_ps", "cubic_ps", "fxaa_ps",
                                                    "smaa_edge_ps", "smaa_weight_ps", "smaa_blend_ps", "sharpen_ps" };
    for (int i = -1; i < GX_PROGRAMS; i++) {
        ID3DBlob* err = NULL;
        if (FAILED(D3DCompile(rsx_enhance_hlsl, sizeof rsx_enhance_hlsl - 1, "rsx_enhance", NULL, NULL, i < 0 ? "vs" : entry[i],
                              i < 0 ? "vs_5_0" : "ps_5_0", 0, 0, i < 0 ? &s_gx.vs : &s_gx.ps[i], &err))) {
            fprintf(stderr, "[ENHANCE] shader %s: %s\n", i < 0 ? "vs" : entry[i], err ? (const char*)err->lpVtbl->GetBufferPointer(err) : "?");
            return 0;
        }
        if (err) err->lpVtbl->Release(err);
    }
    D3D12_DESCRIPTOR_RANGE rg = {0};
    rg.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV; rg.NumDescriptors = 2;
    D3D12_ROOT_PARAMETER rp[2] = {0};
    rp[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    rp[0].Constants.Num32BitValues = 12;
    rp[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    rp[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    rp[1].DescriptorTable.NumDescriptorRanges = 1; rp[1].DescriptorTable.pDescriptorRanges = &rg;
    rp[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    D3D12_STATIC_SAMPLER_DESC sm[2] = {0};
    for (u32 i = 0; i < 2; i++) {
        sm[i].Filter = i ? D3D12_FILTER_MIN_MAG_MIP_POINT : D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT;
        sm[i].AddressU = sm[i].AddressV = sm[i].AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        sm[i].MaxAnisotropy = 1; sm[i].ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
        sm[i].MaxLOD = D3D12_FLOAT32_MAX; sm[i].ShaderRegister = i;
        sm[i].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    }
    D3D12_ROOT_SIGNATURE_DESC rd = {0};
    rd.NumParameters = 2; rd.pParameters = rp; rd.NumStaticSamplers = 2; rd.pStaticSamplers = sm;
    ID3DBlob *sig = NULL, *err = NULL;
    if (FAILED(D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1, &sig, &err)) ||
        FAILED(s_d3d.device->lpVtbl->CreateRootSignature(s_d3d.device, 0, sig->lpVtbl->GetBufferPointer(sig),
               sig->lpVtbl->GetBufferSize(sig), &IID_ID3D12RootSignature, (void**)&s_gx.rs))) return 0;
    sig->lpVtbl->Release(sig);
    D3D12_DESCRIPTOR_HEAP_DESC hd = {0};
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV; hd.NumDescriptors = GX_PARTS * GX_VIEWS;
    hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    if (FAILED(s_d3d.device->lpVtbl->CreateDescriptorHeap(s_d3d.device, &hd, &IID_ID3D12DescriptorHeap, (void**)&s_gx.views))) return 0;
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV; hd.NumDescriptors = MAX_OFF_RTS + GX_TEXES + FRAME_COUNT;
    hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
    if (FAILED(s_d3d.device->lpVtbl->CreateDescriptorHeap(s_d3d.device, &hd, &IID_ID3D12DescriptorHeap, (void**)&s_gx.rtvs))) return 0;
    s_gx.rtv_inc = s_d3d.device->lpVtbl->GetDescriptorHandleIncrementSize(s_d3d.device, D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    s_gx.state = 1;
    return 1;
}

static ID3D12PipelineState* gx_pso(int prog, DXGI_FORMAT fmt)
{
    for (int i = 0; i < s_gx.psos; i++) if (s_gx.pso[i].prog == prog && s_gx.pso[i].fmt == fmt) return s_gx.pso[i].pso;
    if (s_gx.psos == (int)(sizeof s_gx.pso / sizeof s_gx.pso[0])) return NULL;
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pd = {0};
    pd.pRootSignature = s_gx.rs;
    pd.VS.pShaderBytecode = s_gx.vs->lpVtbl->GetBufferPointer(s_gx.vs);
    pd.VS.BytecodeLength  = s_gx.vs->lpVtbl->GetBufferSize(s_gx.vs);
    pd.PS.pShaderBytecode = s_gx.ps[prog]->lpVtbl->GetBufferPointer(s_gx.ps[prog]);
    pd.PS.BytecodeLength  = s_gx.ps[prog]->lpVtbl->GetBufferSize(s_gx.ps[prog]);
    pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    pd.RasterizerState.DepthClipEnable = TRUE;
    pd.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    pd.SampleMask = UINT_MAX;
    pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pd.NumRenderTargets = 1; pd.RTVFormats[0] = fmt; pd.SampleDesc.Count = 1;
    ID3D12PipelineState* p = NULL;
    if (FAILED(s_d3d.device->lpVtbl->CreateGraphicsPipelineState(s_d3d.device, &pd, &IID_ID3D12PipelineState, (void**)&p))) p = NULL;
    if (!p) fprintf(stderr, "[ENHANCE] no pipeline for pass %d, format %d\n", prog, (int)fmt);
    s_gx.pso[s_gx.psos].prog = prog; s_gx.pso[s_gx.psos].fmt = fmt; s_gx.pso[s_gx.psos++].pso = p;
    return p;
}

/* One pass: the rectangle `from` of texture a (texels; NULL = all of it) onto the rectangle `to` of a target.
 * a and b must be readable by a pixel shader, the target writable. */
static int gx_pass(ID3D12GraphicsCommandList* cl, int prog, D3D12_CPU_DESCRIPTOR_HANDLE target, DXGI_FORMAT fmt, D3D12_RECT to,
                   ID3D12Resource* a, const D3D12_RECT* from, ID3D12Resource* b, float number)
{
    if (!gx_init() || !a) return 0;
    if (s_gx.used[s_gx.part] + 2 > GX_VIEWS) {
        static int n = 0; if (PS3_LOG_FIRST(n, 4)) fprintf(stderr, "[ENHANCE] more than %d passes in a batch: one is left out\n", GX_VIEWS / 2);
        return 0;
    }
    ID3D12PipelineState* pso = gx_pso(prog, fmt);
    if (!pso) return 0;
    const u32 at = s_gx.part * GX_VIEWS + s_gx.used[s_gx.part]; s_gx.used[s_gx.part] += 2;
    D3D12_CPU_DESCRIPTOR_HANDLE ch; D3D12_GPU_DESCRIPTOR_HANDLE gh;
    s_gx.views->lpVtbl->GetCPUDescriptorHandleForHeapStart(s_gx.views, &ch);
    s_gx.views->lpVtbl->GetGPUDescriptorHandleForHeapStart(s_gx.views, &gh);
    ch.ptr += (SIZE_T)at * s_d3d.srv_inc; gh.ptr += (u64)at * s_d3d.srv_inc;
    D3D12_RESOURCE_DESC rd; a->lpVtbl->GetDesc(a, &rd);
    D3D12_SHADER_RESOURCE_VIEW_DESC sv = {0};
    sv.Format = rd.Format; sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING; sv.Texture2D.MipLevels = 1;
    s_d3d.device->lpVtbl->CreateShaderResourceView(s_d3d.device, a, &sv, ch);
    ch.ptr += s_d3d.srv_inc;
    if (b) { D3D12_RESOURCE_DESC bd; b->lpVtbl->GetDesc(b, &bd); sv.Format = bd.Format; }
    s_d3d.device->lpVtbl->CreateShaderResourceView(s_d3d.device, b, &sv, ch);
    const float w = (float)rd.Width, h = (float)rd.Height;
    const D3D12_RECT all = { 0, 0, (LONG)rd.Width, (LONG)rd.Height };
    if (!from) from = &all;
    const float c[12] = { w, h, 1.0f / w, 1.0f / h, (float)from->left, (float)from->top,
                          (float)(from->right - from->left) / (float)(to.right - to.left),
                          (float)(from->bottom - from->top) / (float)(to.bottom - to.top),
                          (float)to.left, (float)to.top, number, 0.0f };
    const D3D12_VIEWPORT vp = { (float)to.left, (float)to.top, (float)(to.right - to.left), (float)(to.bottom - to.top), 0.0f, 1.0f };
    cl->lpVtbl->OMSetRenderTargets(cl, 1, &target, FALSE, NULL);
    cl->lpVtbl->RSSetViewports(cl, 1, &vp);
    cl->lpVtbl->RSSetScissorRects(cl, 1, &to);
    cl->lpVtbl->SetGraphicsRootSignature(cl, s_gx.rs);
    cl->lpVtbl->SetPipelineState(cl, pso);
    cl->lpVtbl->SetDescriptorHeaps(cl, 1, &s_gx.views);
    cl->lpVtbl->SetGraphicsRoot32BitConstants(cl, 0, 12, c, 0);
    cl->lpVtbl->SetGraphicsRootDescriptorTable(cl, 1, gh);
    cl->lpVtbl->IASetPrimitiveTopology(cl, D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    cl->lpVtbl->DrawInstanced(cl, 3, 1, 0, 0);
    s_gx.dirty = 1;
    return 1;
}

static D3D12_RECT gx_rect(u32 x, u32 y, u32 w, u32 h)
{
    const D3D12_RECT r = { (LONG)x, (LONG)y, (LONG)(x + w), (LONG)(y + h) };
    return r;
}

/* The reduced copy of an enlarged target, at the title's size: what a pass of the title's size samples, and what the
 * processor reads back. Made here, filled by rt_low_refresh once something is drawn into the target. */
static ID3D12Resource* rt_low(int slot)
{
    OffRT* r = &s_d3d.off_rt[slot];
    if (r->s4 == 4u) return r->res;
    if (r->low) return r->low;
    if (!gx_init()) return r->res;
    r->low = gx_texture(r->w, r->h, (DXGI_FORMAT)r->dxgi, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, NULL);
    if (!r->low) return r->res;
    r->low_st = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE; r->low_seq = 0;
    s_d3d.device->lpVtbl->CreateRenderTargetView(s_d3d.device, r->low, NULL, gx_rtv((u32)slot));
    return r->low;
}
static void rt_low_to(ID3D12GraphicsCommandList* cl, OffRT* r, D3D12_RESOURCE_STATES to)
{
    gx_barrier(cl, r->low, r->low_st, to); r->low_st = to;
}
static void rt_low_refresh(ID3D12GraphicsCommandList* cl, int slot)
{
    OffRT* r = &s_d3d.off_rt[slot];
    if (r->s4 == 4u || !rt_low(slot) || !r->low || r->low_seq == s_rt_wseq[slot]) return;
    const D3D12_RESOURCE_STATES was = r->st;
    gx_barrier(cl, r->res, was, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    rt_low_to(cl, r, D3D12_RESOURCE_STATE_RENDER_TARGET);
    gx_pass(cl, GX_BOX, gx_rtv((u32)slot), (DXGI_FORMAT)r->dxgi, gx_rect(0, 0, r->w, r->h), r->res, NULL, NULL, 0);
    rt_low_to(cl, r, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    gx_barrier(cl, r->res, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, was);
    r->low_seq = s_rt_wseq[slot];
}

/* ---------------------------------------------------------------------------
 * Edge smoothing and sharpening of the 3D picture
 *
 * They run on the surface the display is composed from, after the last
 * full-screen pass that builds the 3D picture in it and before the HUD is
 * drawn over it, so text and the scoreboard keep their own pixels.
 * -----------------------------------------------------------------------*/
static int gx_post_on(void) { return s_gfx.aa != RSX_AA_OFF || s_gfx.sharpen > 0; }

static void gx_post(int slot)
{
    OffRT* r = &s_d3d.off_rt[slot];
    ID3D12GraphicsCommandList* cl = s_d3d.cmd_list;
    const DXGI_FORMAT fmt = DXGI_FORMAT_R8G8B8A8_UNORM;
    const D3D12_RESOURCE_STATES RT = D3D12_RESOURCE_STATE_RENDER_TARGET, SRV = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    const u32 w = rt_hw(r), h = rt_hh(r);
    const D3D12_RECT all = gx_rect(0, 0, w, h);
    if (r->dxgi != (u32)fmt || !gx_init()) return;
    const D3D12_RESOURCE_STATES was = r->st;
    int in_post = 0;                    /* the picture so far is in GX_TEX_POST, not in the surface */
    off_rt_transition(slot, SRV);
    if (s_gfx.aa == RSX_AA_FXAA) {
        if (!gx_tex(cl, GX_TEX_POST, w, h, fmt, RT)) goto out;
        in_post = gx_pass(cl, GX_FXAA, gx_rtv(MAX_OFF_RTS + GX_TEX_POST), fmt, all, r->res, NULL, NULL, 0);
    } else if (s_gfx.aa == RSX_AA_SMAA) {
        if (!gx_tex(cl, GX_TEX_POST, w, h, fmt, RT) || !gx_tex(cl, GX_TEX_EDGES, w, h, DXGI_FORMAT_R8G8_UNORM, RT) ||
            !gx_tex(cl, GX_TEX_WEIGHTS, w, h, fmt, RT)) goto out;
        if (gx_pass(cl, GX_SMAA_EDGE, gx_rtv(MAX_OFF_RTS + GX_TEX_EDGES), DXGI_FORMAT_R8G8_UNORM, all, r->res, NULL, NULL, 0) &&
            gx_pass(cl, GX_SMAA_WEIGHT, gx_rtv(MAX_OFF_RTS + GX_TEX_WEIGHTS), fmt, all,
                    gx_tex(cl, GX_TEX_EDGES, w, h, DXGI_FORMAT_R8G8_UNORM, SRV), NULL, NULL, 0))
            in_post = gx_pass(cl, GX_SMAA_BLEND, gx_rtv(MAX_OFF_RTS + GX_TEX_POST), fmt, all, r->res, NULL,
                              gx_tex(cl, GX_TEX_WEIGHTS, w, h, fmt, SRV), 0);
    }
    if (s_gfx.sharpen > 0 && in_post) {
        ID3D12Resource* post = gx_tex(cl, GX_TEX_POST, w, h, fmt, SRV);
        off_rt_transition(slot, RT);
        if (gx_pass(cl, GX_SHARPEN, off_rt_rtv(slot), fmt, all, post, NULL, NULL, s_gfx.sharpen)) in_post = 0;
    } else if (s_gfx.sharpen > 0) {
        if (!gx_tex(cl, GX_TEX_POST, w, h, fmt, RT)) goto out;
        in_post = gx_pass(cl, GX_SHARPEN, gx_rtv(MAX_OFF_RTS + GX_TEX_POST), fmt, all, r->res, NULL, NULL, s_gfx.sharpen);
    }
    if (in_post) {
        ID3D12Resource* post = gx_tex(cl, GX_TEX_POST, w, h, fmt, D3D12_RESOURCE_STATE_COPY_SOURCE);
        off_rt_transition(slot, D3D12_RESOURCE_STATE_COPY_DEST);
        cl->lpVtbl->CopyResource(cl, r->res, post);
    }
    rt_note_write(slot);
out:
    off_rt_transition(slot, was);
}

/* Where in this batch to run them: the draw before which, or MAX_DRAWS for not in this batch. The picture is finished
 * by the last full-screen triangle that reads another target; the HUD starts at the first draw after the clear that
 * follows it (the title clears depth for its HUD). A batch can end between the two: then the next one runs them. */
static struct { u32 surface; int waiting; } s_post;
static u32 gx_post_at(int* slot)
{
    const u32 n = s_d3d.draw_count < MAX_DRAWS ? s_d3d.draw_count : MAX_DRAWS;
    u32 shown = MAX_DRAWS;
    *slot = -1;
    if (!gx_post_on()) return MAX_DRAWS;
    for (u32 d = 0; d < n && shown == MAX_DRAWS; d++) {
        const D3D12DrawRecord* dr = &s_d3d.draws[d];
        if (!dr->is_vp || dr->is_clear || dr->rt_off || dr->no_color || dr->tex_rt[0] < 0) continue;
        const OffRT* r = &s_d3d.off_rt[dr->tex_rt[0]];
        if (r->w == s_d3d.width && r->h == s_d3d.height && r->dxgi == DXGI_FORMAT_R8G8B8A8_UNORM) { shown = d; s_post.surface = r->off; }
    }
    if (!s_post.surface || (*slot = off_rt_find(s_post.surface)) < 0) return MAX_DRAWS;
    u32 from = MAX_DRAWS;               /* the draw after the one that finished the picture */
    for (u32 d = 0; d < n && d < shown; d++) {
        const D3D12DrawRecord* dr = &s_d3d.draws[d];
        if (!dr->is_vp || dr->is_clear || dr->no_color || dr->rt_off != s_post.surface || dr->vertex_count != 3) continue;
        for (int u = 0; u < 4; u++) if (dr->tex_rt[u] >= 0) { from = d + 1; break; }
    }
    if (from != MAX_DRAWS && shown == MAX_DRAWS) { s_post.waiting = 1; return MAX_DRAWS; }
    if (from == MAX_DRAWS) { if (!s_post.waiting) return MAX_DRAWS; from = 0; }
    u32 at = MAX_DRAWS;
    for (u32 d = from; d < n && d < shown; d++) {
        const D3D12DrawRecord* dr = &s_d3d.draws[d];
        if (!dr->is_vp || dr->rt_off != s_post.surface) continue;
        if (dr->is_clear) at = MAX_DRAWS; else if (at == MAX_DRAWS) at = d;
    }
    if (at == MAX_DRAWS) at = shown;
    if (at != MAX_DRAWS) s_post.waiting = 0;
    return at;
}

/* ---------------------------------------------------------------------------
 * Output: the finished picture into the swap chain
 * -----------------------------------------------------------------------*/
static struct {
    int on;                             /* the display target is a texture of ours */
    ID3D12Resource* bb[FRAME_COUNT];    /* the swap chain's buffers */
    u32 w, h, flags;
} s_out;

/* Before the swap chain is made. Returns 1 when the display target is to be a texture of ours. */
static int gx_out_begin(DXGI_SWAP_CHAIN_DESC1* sc)
{
    if (s_gfx.s4 == 4u && !s_gfx.out_w && !gx_post_on()) return 0;
    if (!gx_init()) {
        fprintf(stderr, "[ENHANCE] RSX_SCALE, RSX_AA, RSX_SHARPEN and RSX_OUTPUT are off: their shaders could not be made\n");
        s_gfx.s4 = 4; s_gfx.aa = RSX_AA_OFF; s_gfx.sharpen = 0; s_gfx.out_w = s_gfx.out_h = 0;
        s_d3d.hw = s_d3d.width; s_d3d.hh = s_d3d.height;
    }
    s_out.on = s_gfx.s4 != 4u || s_gfx.out_w;
    if (!s_out.on) return 0;
    const u32 win = (u32)s_window_size;
    s_out.w = s_gfx.out_w ? s_gfx.out_w : win >> 16 ? win >> 16 : s_d3d.hw;
    s_out.h = s_gfx.out_w ? s_gfx.out_h : win & 0xFFFFu ? win & 0xFFFFu : s_d3d.hh;
    s_out.flags = sc->Flags;
    sc->Width = s_out.w; sc->Height = s_out.h;
    return 1;
}

static int gx_out_buffers(void)
{
    for (u32 i = 0; i < FRAME_COUNT; i++) {
        if (FAILED(s_d3d.swap_chain->lpVtbl->GetBuffer(s_d3d.swap_chain, i, &IID_ID3D12Resource, (void**)&s_out.bb[i]))) return 0;
        s_d3d.device->lpVtbl->CreateRenderTargetView(s_d3d.device, s_out.bb[i], NULL, gx_rtv(MAX_OFF_RTS + GX_TEXES + i));
    }
    return 1;
}

/* The swap chain's buffers, and the display targets in their place. */
static int gx_out_targets(void)
{
    for (u32 i = 0; i < FRAME_COUNT; i++) {
        s_d3d.render_targets[i] = gx_texture(s_d3d.hw, s_d3d.hh, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_STATE_PRESENT, s_d3d.clear_color);
        if (!s_d3d.render_targets[i]) return 0;
    }
    return gx_out_buffers();
}

/* Between two frames: follow the window. */
static void gx_out_resize(void)
{
    const u32 want = (u32)s_window_size, w = want >> 16, h = want & 0xFFFFu;
    if (!s_out.on || s_gfx.out_w || !w || !h || (w == s_out.w && h == s_out.h)) return;
    wait_for_gpu();
    for (u32 i = 0; i < FRAME_COUNT; i++) if (s_out.bb[i]) { s_out.bb[i]->lpVtbl->Release(s_out.bb[i]); s_out.bb[i] = NULL; }
    const HRESULT hr = s_d3d.swap_chain->lpVtbl->ResizeBuffers(s_d3d.swap_chain, FRAME_COUNT, w, h, DXGI_FORMAT_R8G8B8A8_UNORM, s_out.flags);
    if (SUCCEEDED(hr)) { s_out.w = w; s_out.h = h; }
    else fprintf(stderr, "[ENHANCE] the swap chain stays %ux%u, not %ux%u (0x%08lX)\n", s_out.w, s_out.h, w, h, (unsigned long)hr);
    if (!gx_out_buffers()) device_lost_check("ResizeBuffers");
}

/* The display target must be readable by a pixel shader. The buffer is left ready to be copied from (keep) or shown. */
static void gx_out_draw(u32 fi, D3D12_RESOURCE_STATES after)
{
    static const float black[4] = { 0, 0, 0, 1 };
    ID3D12GraphicsCommandList* cl = s_d3d.cmd_list;
    const D3D12_CPU_DESCRIPTOR_HANDLE rtv = gx_rtv(MAX_OFF_RTS + GX_TEXES + fi);
    u32 x, y, w, h;
    if (!s_out.bb[fi]) return;
    rsx_enhance_fit(s_out.w, s_out.h, s_d3d.width, s_d3d.height, &x, &y, &w, &h);
    gx_barrier(cl, s_out.bb[fi], D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
    if (w != s_out.w || h != s_out.h) cl->lpVtbl->ClearRenderTargetView(cl, rtv, black, 0, NULL);
    gx_pass(cl, w == s_d3d.hw && h == s_d3d.hh ? GX_POINT : w < s_d3d.hw ? GX_BOX : GX_CUBIC, rtv, DXGI_FORMAT_R8G8B8A8_UNORM,
            gx_rect(x, y, w, h), s_d3d.render_targets[fi], NULL, NULL, 0);
    gx_barrier(cl, s_out.bb[fi], D3D12_RESOURCE_STATE_RENDER_TARGET, after);
}

/* A picture the processor made, in an upload buffer, onto an enlarged display target (which is a render target now). */
static void gx_show_upload(u32 fi, ID3D12Resource* up, u32 w, u32 h, u32 pitch)
{
    ID3D12GraphicsCommandList* cl = s_d3d.cmd_list;
    D3D12_CPU_DESCRIPTOR_HANDLE rtv;
    ID3D12Resource* tex = gx_tex(cl, GX_TEX_GUEST, w, h, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_STATE_COPY_DEST);
    if (!tex) return;
    D3D12_TEXTURE_COPY_LOCATION dl = {0}, sl = {0};
    dl.pResource = tex; dl.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    sl.pResource = up; sl.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    sl.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sl.PlacedFootprint.Footprint.Width = w; sl.PlacedFootprint.Footprint.Height = h;
    sl.PlacedFootprint.Footprint.Depth = 1; sl.PlacedFootprint.Footprint.RowPitch = pitch;
    cl->lpVtbl->CopyTextureRegion(cl, &dl, 0, 0, 0, &sl, NULL);
    gx_tex(cl, GX_TEX_GUEST, w, h, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    s_d3d.rtv_heap->lpVtbl->GetCPUDescriptorHandleForHeapStart(s_d3d.rtv_heap, &rtv);
    rtv.ptr += (SIZE_T)fi * s_d3d.rtv_descriptor_size;
    gx_pass(cl, GX_CUBIC, rtv, DXGI_FORMAT_R8G8B8A8_UNORM, gx_rect(0, 0, s_d3d.hw, s_d3d.hh), tex, NULL, NULL, 0);
}

/* The window's inside at the start: the picture's size, or the largest that fits the screen beside the taskbar. */
static void gx_window_size(u32* w, u32* h)
{
    const u32 pw = s_gfx.out_w ? s_gfx.out_w : s_d3d.hw, ph = s_gfx.out_w ? s_gfx.out_h : s_d3d.hh;
    u32 x, y;
    RECT area, frame = { 0, 0, 0, 0 };
    if (s_gfx.s4 == 4u && !s_gfx.out_w) return;
    /* Real pixels, or Windows would enlarge our picture itself on a screen set to more than 100%. */
    { typedef void* (WINAPI *ctx_fn)(void*);
      ctx_fn set = (ctx_fn)(void*)GetProcAddress(GetModuleHandleA("user32.dll"), "SetThreadDpiAwarenessContext");
      if (set) set((void*)(LONG_PTR)-4); }      /* per monitor, v2 */
    *w = pw; *h = ph;
    if (!SystemParametersInfoA(SPI_GETWORKAREA, 0, &area, 0)) return;
    AdjustWindowRect(&frame, WS_OVERLAPPEDWINDOW, FALSE);
    const LONG aw = area.right - area.left - (frame.right - frame.left), ah = area.bottom - area.top - (frame.bottom - frame.top);
    if (aw < 320 || ah < 180 || (pw <= (u32)aw && ph <= (u32)ah)) return;
    rsx_enhance_fit((u32)aw, (u32)ah, pw, ph, &x, &y, w, h);
}
