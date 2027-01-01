/*
 * ps3recomp - picture options on D3D12 (settings and shaders: rsx_enhance.h)
 *
 * Part of rsx_d3d12_backend.c, which includes it once, after its frame-sync
 * helpers and before its render targets.
 *
 * Render size. Only surfaces of exactly the display's size are enlarged, with
 * the depth surfaces drawn beside them and the display itself: the scene, the
 * tone-mapped picture and the HUD. Shadow maps, blur chains, exposure and
 * atlases keep the title's size, so they look as they did (shadow maps have
 * RSX_SHADOWS, a scale of their own). Every size kept in
 * a record or a surface stays the title's; `s4` says how much larger the host
 * texture is. A pass of the title's size that reads an enlarged surface reads
 * its reduced copy (rt_low), which holds what the title would have drawn.
 *
 * Picture shape (RSX_ASPECT). The same surfaces are then wider on the host than
 * `s4` alone makes them: their s4 carries GX_WIDE, and what was gx_len for an x
 * or a width is gx_len_x. Their reduced copies are still the title's size, so
 * a pass of the title's size sees the wide picture pressed into 16:9, which is
 * what its own pixels cover.
 *
 * Output. The display target is then a texture of its own, and the finished
 * picture is filtered into the swap chain, which follows the window.
 *
 * The title's effects. A frame has no names in it, so the passes that make the
 * glow, the flares and the depth of field are known by their shape: a
 * full-screen triangle, the size of its target and of the surfaces its shader
 * samples. The pass that applies the tone curve is the one that samples the
 * scene in 16-bit float: ambient occlusion goes onto the scene just before it.
 */

#define GX_PARTS   3        /* a part per batch in flight, and one for readbacks, which wait for the GPU */
#define GX_VIEWS   3072     /* descriptors a part has: three per pass */
#define GX_CBS     16       /* one per scene: more than the frames in flight */
#define GX_CB_SIZE 2048u
enum { GX_POINT, GX_LINEAR, GX_BOX, GX_CUBIC, GX_FXAA, GX_SMAA_EDGE, GX_SMAA_WEIGHT, GX_SMAA_BLEND, GX_SHARPEN,
       GX_EASU, GX_RCAS, GX_BLACK, GX_AO, GX_AO_BLUR, GX_AO_APPLY, GX_GAIN, GX_GLOW, GX_EXTRA, GX_HDR, GX_FOG, GX_FOG_BLUR, GX_FOG_ADD,
       GX_OUT_POINT, GX_OUT_BOX, GX_OUT_CUBIC, GX_OUT_RCAS,     /* the same passes with FINISH defined */
       GX_PROGRAMS };
static const char* const s_gx_entry[GX_PROGRAMS] = {
    "point_ps", "linear_ps", "box_ps", "cubic_ps", "fxaa_ps", "smaa_edge_ps", "smaa_weight_ps", "smaa_blend_ps", "sharpen_ps",
    "easu_ps", "rcas_ps", "black_ps", "ao_ps", "ao_blur_ps", "ao_apply_ps", "gain_ps", "glow_ps", "extra_ps", "hdr_ps", "fog_ps", "fog_blur_ps", "fog_add_ps",
    "point_ps", "box_ps", "cubic_ps", "rcas_ps" };
/* How a pass meets what its target holds. */
enum { GX_SET, GX_MIX /* colours only: the pass at `mix`, the target at 1 - mix */, GX_TIMES /* colours only */, GX_ALPHA /* alpha only */, GX_ADD /* colours only */ };
static struct {
    int state;                          /* 0 = not made yet, 1 = ready, -1 = failed */
    ID3D12RootSignature* rs;
    ID3DBlob *vs, *ps[GX_PROGRAMS];
    struct { int prog, blend; DXGI_FORMAT fmt; ID3D12PipelineState* pso; } pso[64]; int psos;
    ID3D12Resource* cb; u8* cb_at; u32 cb_next;     /* constants of fog_ps: GX_CBS blocks of GX_CB_SIZE, used in turn */
    ID3D12DescriptorHeap* views;        /* shader-visible */
    ID3D12DescriptorHeap* rtvs;         /* one per OffRT (its reduced copy), then the GX_TEX ones */
    u32 part, used[GX_PARTS], rtv_inc;
    int dirty;                          /* a pass ran: the caller's root signature, heaps and targets are gone */
} s_gx;

/* Textures of our own. */
enum { GX_TEX_POST, GX_TEX_EDGES, GX_TEX_WEIGHTS, GX_TEX_GUEST, GX_TEX_UP, GX_TEX_AO, GX_TEX_AO2, GX_TEX_GAIN, GX_TEX_GAIN2, GX_TEX_EXTRA,
       GX_TEX_HDR, GX_TEX_SHOT, GX_TEX_FOG, GX_TEX_FOG2, GX_TEX_DUMP, GX_TEXES };
static struct { ID3D12Resource* res; u32 w, h; DXGI_FORMAT fmt; D3D12_RESOURCE_STATES st; } s_gxt[GX_TEXES];

/* The window's side (see gx_out_begin). */
static struct {
    int on;                             /* the display target is a texture of ours */
    int hdr;                            /* the swap chain is in HDR now */
    float peak;                         /* nits, with hdr */
    IDXGIFactory1* factory; HMONITOR monitor;       /* what hdr was decided on */
    ID3D12Resource* bb[FRAME_COUNT];    /* the swap chain's buffers */
    u32 w, h, flags;
} s_out;

static u32 gx_len(u32 v, u32 s4) { return v * (s4 & 0xFFu) / 4u; }
static float gx_up(u32 s4) { return (float)(s4 & 0xFFu) / 4.0f; }
/* Across a surface: as gx_len, but on a wide one (GX_WIDE in s4) to the nearest of its host pixels. An edge is rounded,
 * not a size, so that rectangles that touch still touch. */
static u32 gx_len_x(u32 v, u32 s4)
{
    return s4 & GX_WIDE ? (u32)(((u64)v * s_d3d.hw + s_d3d.width / 2u) / s_d3d.width) : gx_len(v, s4);
}
static u32 rt_hw(const OffRT* r) { return gx_len_x(r->w, r->s4); }
static u32 rt_hh(const OffRT* r) { return gx_len(r->h, r->s4); }
static int gx_shown_size(u32 w, u32 h) { return w == s_d3d.width && h == s_d3d.height; }
/* How much larger a surface of this size is made: one of the display's size by RSX_SCALE, a shadow map by RSX_SHADOWS.
 * A shadow map is a large square that only depth is drawn into, or one of colour (NCAA 14 draws the players' shadows
 * on the field into 640x640) whose side is not a power of two: those hold textures the title makes. */
static u32 gx_scale_of(u32 w, u32 h, int depth_only)
{
    if ((!w || w == s_d3d.width) && (!h || h == s_d3d.height)) return gx_shown();
    return w == h && w >= 512u && w <= 2048u && (depth_only || (w & (w - 1u))) ? s_gfx.shadow4 : 4u;
}
static int gx_scaled(void) { return s_gfx.s4 != 4u || s_gfx.shadow4 != 4u || s_wide.on; }
static u32 dr_scale(const D3D12DrawRecord* dr)
{
    return !dr->rt_off && !dr->no_color ? gx_shown() : gx_scale_of(dr->rt_w, dr->rt_h, dr->no_color);
}
/* A pass of the title's size reads reduced copies, but not of shadow maps, and not of depth: that is packed into the
 * colour bytes, cannot be averaged, and is read one texel at a time. */
static int dr_reads_low(const D3D12DrawRecord* dr, int u)
{
    const OffRT* r = &s_d3d.off_rt[dr->tex_rt[u]];
    return gx_shown() != 4u && dr->tex_ds[u] < 0 && dr_scale(dr) == 4u && gx_shown_size(r->w, r->h);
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
    if (!s_gxt[i].res || s_gxt[i].w != w || s_gxt[i].h != h || s_gxt[i].fmt != fmt) {
        res_retire(s_gxt[i].res);
        s_gxt[i].res = gx_texture(w, h, fmt, st, NULL);
        if (!s_gxt[i].res) return NULL;
        s_gxt[i].w = w; s_gxt[i].h = h; s_gxt[i].fmt = fmt; s_gxt[i].st = st;
        rec_sync(); s_d3d.device->lpVtbl->CreateRenderTargetView(s_d3d.device, s_gxt[i].res, NULL, gx_rtv(MAX_OFF_RTS + (u32)i));
    }
    gx_barrier(cl, s_gxt[i].res, s_gxt[i].st, st);
    s_gxt[i].st = st;
    return s_gxt[i].res;
}

static int gx_compile(int i)           /* a program, or -1 = the vertex shader */
{
    static const D3D_SHADER_MACRO finish[2] = { { "FINISH", "1" }, { NULL, NULL } };
    ID3DBlob *err = NULL, **out = i < 0 ? &s_gx.vs : &s_gx.ps[i];
    if (*out) return 1;
    if (FAILED(D3DCompile(rsx_enhance_hlsl, sizeof rsx_enhance_hlsl - 1, "rsx_enhance", i >= GX_OUT_POINT ? finish : NULL, NULL,
                          i < 0 ? "vs" : s_gx_entry[i], i < 0 ? "vs_5_0" : "ps_5_0", 0, 0, out, &err))) {
        fprintf(stderr, "[ENHANCE] shader %s: %s\n", i < 0 ? "vs" : s_gx_entry[i], err ? (const char*)err->lpVtbl->GetBufferPointer(err) : "?");
        *out = NULL;
    }
    if (err) err->lpVtbl->Release(err);
    return *out != NULL;
}

static int gx_init(void)
{
    if (s_gx.state) return s_gx.state > 0;
    s_gx.state = -1;
    /* What the settings may use, so that nothing is compiled during a game. */
    const int ao = s_gfx.ao > 0, fog = s_gfx.fog > 0, fade = s_gfx.bloom < 1 || s_gfx.glare < 1 || s_gfx.dof < 1, end = s_gfx.hdr || rsx_enhance_grades(&s_gfx);
    const int want[GX_PROGRAMS] = { 1, 1, 1, 1, s_gfx.aa == RSX_AA_FXAA, s_gfx.aa == RSX_AA_SMAA, s_gfx.aa == RSX_AA_SMAA,
        s_gfx.aa == RSX_AA_SMAA, s_gfx.sharpen > 0, s_gfx.fsr, s_gfx.fsr, fade || s_gfx.hdr, ao, ao, ao, s_gfx.hdr, s_gfx.hdr, s_gfx.hdr, s_gfx.hdr,
        fog, fog, fog, end, end, end, end && s_gfx.fsr };
    for (int i = -1; i < GX_PROGRAMS; i++) if ((i < 0 || want[i]) && !gx_compile(i)) return 0;
    D3D12_DESCRIPTOR_RANGE rg = {0};
    rg.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV; rg.NumDescriptors = 3;
    D3D12_ROOT_PARAMETER rp[3] = {0};
    rp[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    rp[0].Constants.Num32BitValues = 20;
    rp[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    rp[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    rp[1].DescriptorTable.NumDescriptorRanges = 1; rp[1].DescriptorTable.pDescriptorRanges = &rg;
    rp[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    rp[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV; rp[2].Descriptor.ShaderRegister = 1;
    rp[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    D3D12_STATIC_SAMPLER_DESC sm[2] = {0};
    for (u32 i = 0; i < 2; i++) {
        sm[i].Filter = i ? D3D12_FILTER_MIN_MAG_MIP_POINT : D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT;
        sm[i].AddressU = sm[i].AddressV = sm[i].AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        sm[i].MaxAnisotropy = 1; sm[i].ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
        sm[i].MaxLOD = D3D12_FLOAT32_MAX; sm[i].ShaderRegister = i;
        sm[i].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    }
    D3D12_ROOT_SIGNATURE_DESC rd = {0};
    rd.NumParameters = fog ? 3 : 2; rd.pParameters = rp; rd.NumStaticSamplers = 2; rd.pStaticSamplers = sm;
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
    if (fog) {
        D3D12_HEAP_PROPERTIES hp = {0}; hp.Type = D3D12_HEAP_TYPE_UPLOAD;
        D3D12_RESOURCE_DESC bd = {0}; const D3D12_RANGE none = { 0, 0 };
        bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; bd.Width = GX_CBS * GX_CB_SIZE; bd.Height = 1; bd.DepthOrArraySize = 1;
        bd.MipLevels = 1; bd.SampleDesc.Count = 1; bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if (FAILED(s_d3d.device->lpVtbl->CreateCommittedResource(s_d3d.device, &hp, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_GENERIC_READ,
                                                                 NULL, &IID_ID3D12Resource, (void**)&s_gx.cb)) ||
            FAILED(s_gx.cb->lpVtbl->Map(s_gx.cb, 0, &none, (void**)&s_gx.cb_at))) return 0;
    }
    s_gx.rtv_inc = s_d3d.device->lpVtbl->GetDescriptorHandleIncrementSize(s_d3d.device, D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    s_gx.state = 1;
    return 1;
}

static ID3D12PipelineState* gx_pso(int prog, DXGI_FORMAT fmt, int blend)
{
    for (int i = 0; i < s_gx.psos; i++)
        if (s_gx.pso[i].prog == prog && s_gx.pso[i].fmt == fmt && s_gx.pso[i].blend == blend) return s_gx.pso[i].pso;
    if (s_gx.psos == (int)(sizeof s_gx.pso / sizeof s_gx.pso[0]) || !gx_compile(prog)) return NULL;
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pd = {0};
    pd.pRootSignature = s_gx.rs;
    pd.VS.pShaderBytecode = s_gx.vs->lpVtbl->GetBufferPointer(s_gx.vs);
    pd.VS.BytecodeLength  = s_gx.vs->lpVtbl->GetBufferSize(s_gx.vs);
    pd.PS.pShaderBytecode = s_gx.ps[prog]->lpVtbl->GetBufferPointer(s_gx.ps[prog]);
    pd.PS.BytecodeLength  = s_gx.ps[prog]->lpVtbl->GetBufferSize(s_gx.ps[prog]);
    pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    pd.RasterizerState.DepthClipEnable = TRUE;
    D3D12_RENDER_TARGET_BLEND_DESC* bd = &pd.BlendState.RenderTarget[0];
    bd->RenderTargetWriteMask = blend == GX_SET ? D3D12_COLOR_WRITE_ENABLE_ALL : blend == GX_ALPHA ? D3D12_COLOR_WRITE_ENABLE_ALPHA :
                                D3D12_COLOR_WRITE_ENABLE_RED | D3D12_COLOR_WRITE_ENABLE_GREEN | D3D12_COLOR_WRITE_ENABLE_BLUE;
    if (blend == GX_MIX || blend == GX_TIMES || blend == GX_ADD) {
        bd->BlendEnable = TRUE;
        bd->SrcBlend  = blend == GX_MIX ? D3D12_BLEND_BLEND_FACTOR : blend == GX_ADD ? D3D12_BLEND_ONE : D3D12_BLEND_ZERO;
        bd->DestBlend = blend == GX_MIX ? D3D12_BLEND_INV_BLEND_FACTOR : blend == GX_ADD ? D3D12_BLEND_ONE : D3D12_BLEND_SRC_COLOR;
        bd->BlendOp = bd->BlendOpAlpha = D3D12_BLEND_OP_ADD;
        bd->SrcBlendAlpha = D3D12_BLEND_ZERO; bd->DestBlendAlpha = D3D12_BLEND_ONE;
    }
    pd.SampleMask = UINT_MAX;
    pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pd.NumRenderTargets = 1; pd.RTVFormats[0] = fmt; pd.SampleDesc.Count = 1;
    ID3D12PipelineState* p = NULL;
    if (FAILED(s_d3d.device->lpVtbl->CreateGraphicsPipelineState(s_d3d.device, &pd, &IID_ID3D12PipelineState, (void**)&p))) p = NULL;
    if (!p) fprintf(stderr, "[ENHANCE] no pipeline for pass %d, format %d\n", prog, (int)fmt);
    s_gx.pso[s_gx.psos].prog = prog; s_gx.pso[s_gx.psos].blend = blend; s_gx.pso[s_gx.psos].fmt = fmt; s_gx.pso[s_gx.psos++].pso = p;
    return p;
}

typedef struct {
    ID3D12Resource *a, *b;              /* t0, t1: readable by a pixel shader */
    const D3D12_RECT* from;             /* the part of a that is read, in texels; NULL = all of it */
    float number;                       /* c2.z */
    float more[8];                      /* c3, c4 */
    int blend; float mix;               /* GX_SET ... */
    ID3D12Resource* c;                  /* t2 */
    u64 cb;                             /* fog_ps: its constants */
} gx_input;

/* The view of a resource a pass samples. Of a depth surface: its depth. */
static void gx_view(ID3D12Resource* res, DXGI_FORMAT other, D3D12_CPU_DESCRIPTOR_HANDLE at)
{
    D3D12_SHADER_RESOURCE_VIEW_DESC sv = {0};
    D3D12_RESOURCE_DESC rd;
    if (res) { res->lpVtbl->GetDesc(res, &rd); other = rd.Format; }
    sv.Format = other == DXGI_FORMAT_R24G8_TYPELESS ? DXGI_FORMAT_R24_UNORM_X8_TYPELESS : other;
    sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING; sv.Texture2D.MipLevels = 1;
    s_d3d.device->lpVtbl->CreateShaderResourceView(s_d3d.device, res, &sv, at);
}

/* One pass onto the rectangle `to` of a target, which must be writable. */
static int gx_draw(ID3D12GraphicsCommandList* cl, int prog, D3D12_CPU_DESCRIPTOR_HANDLE target, DXGI_FORMAT fmt, D3D12_RECT to, const gx_input* in)
{
    if (!gx_init() || (!in->a && prog != GX_BLACK)) return 0;
    if (s_gx.used[s_gx.part] + 3 > GX_VIEWS) {
        static int n = 0; if (PS3_LOG_FIRST(n, 4)) fprintf(stderr, "[ENHANCE] more than %d passes in a batch: one is left out\n", GX_VIEWS / 3);
        return 0;
    }
    ID3D12PipelineState* pso = gx_pso(prog, fmt, in->blend);
    if (!pso) return 0;
    const u32 at = s_gx.part * GX_VIEWS + s_gx.used[s_gx.part]; s_gx.used[s_gx.part] += 3;
    D3D12_CPU_DESCRIPTOR_HANDLE ch; D3D12_GPU_DESCRIPTOR_HANDLE gh;
    s_gx.views->lpVtbl->GetCPUDescriptorHandleForHeapStart(s_gx.views, &ch);
    s_gx.views->lpVtbl->GetGPUDescriptorHandleForHeapStart(s_gx.views, &gh);
    ch.ptr += (SIZE_T)at * s_d3d.srv_inc; gh.ptr += (u64)at * s_d3d.srv_inc;
    D3D12_RESOURCE_DESC rd = {0}; rd.Width = rd.Height = 1; rd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    if (in->a) in->a->lpVtbl->GetDesc(in->a, &rd);
    gx_view(in->a, rd.Format, ch); ch.ptr += s_d3d.srv_inc;
    gx_view(in->b, rd.Format, ch); ch.ptr += s_d3d.srv_inc;
    gx_view(in->c, rd.Format, ch);
    const float w = (float)rd.Width, h = (float)rd.Height;
    const D3D12_RECT all = { 0, 0, (LONG)rd.Width, (LONG)rd.Height }, *from = in->from ? in->from : &all;
    float c[20] = { w, h, 1.0f / w, 1.0f / h, (float)from->left, (float)from->top,
                    (float)(from->right - from->left) / (float)(to.right - to.left),
                    (float)(from->bottom - from->top) / (float)(to.bottom - to.top),
                    (float)to.left, (float)to.top, in->number, 0.0f };
    memcpy(c + 12, in->more, sizeof in->more);
    const D3D12_VIEWPORT vp = { (float)to.left, (float)to.top, (float)(to.right - to.left), (float)(to.bottom - to.top), 0.0f, 1.0f };
    cl->lpVtbl->OMSetRenderTargets(cl, 1, &target, FALSE, NULL);
    cl->lpVtbl->RSSetViewports(cl, 1, &vp);
    cl->lpVtbl->RSSetScissorRects(cl, 1, &to);
    cl->lpVtbl->SetGraphicsRootSignature(cl, s_gx.rs);
    cl->lpVtbl->SetPipelineState(cl, pso);
    cl->lpVtbl->SetDescriptorHeaps(cl, 1, &s_gx.views);
    cl->lpVtbl->SetGraphicsRoot32BitConstants(cl, 0, 20, c, 0);
    cl->lpVtbl->SetGraphicsRootDescriptorTable(cl, 1, gh);
    if (in->cb) cl->lpVtbl->SetGraphicsRootConstantBufferView(cl, 2, in->cb);
    cl->lpVtbl->IASetPrimitiveTopology(cl, D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    const float mix[4] = { in->mix, in->mix, in->mix, in->mix }, one[4] = { 1, 1, 1, 1 };
    if (in->blend == GX_MIX) cl->lpVtbl->OMSetBlendFactor(cl, mix);
    cl->lpVtbl->DrawInstanced(cl, 3, 1, 0, 0);
    if (in->blend == GX_MIX) cl->lpVtbl->OMSetBlendFactor(cl, one);      /* what a command list starts with */
    s_gx.dirty = 1;
    return 1;
}
/* The usual one: a (the part `from`), b and a number, over what was there. */
static int gx_pass(ID3D12GraphicsCommandList* cl, int prog, D3D12_CPU_DESCRIPTOR_HANDLE target, DXGI_FORMAT fmt, D3D12_RECT to,
                   ID3D12Resource* a, const D3D12_RECT* from, ID3D12Resource* b, float number)
{
    const gx_input in = { a, b, from, number };
    return gx_draw(cl, prog, target, fmt, to, &in);
}

static D3D12_RECT gx_rect(u32 x, u32 y, u32 w, u32 h)
{
    const D3D12_RECT r = { (LONG)x, (LONG)y, (LONG)(x + w), (LONG)(y + h) };
    return r;
}
/* The host rectangle of a rectangle in the title's pixels on a surface with that s4. */
static D3D12_RECT gx_rect_of(u32 x, u32 y, u32 w, u32 h, u32 s4)
{
    if (!(s4 & GX_WIDE)) return gx_rect(gx_len(x, s4), gx_len(y, s4), gx_len(w, s4), gx_len(h, s4));
    const D3D12_RECT r = { (LONG)gx_len_x(x, s4), (LONG)gx_len(y, s4), (LONG)gx_len_x(x + w, s4), (LONG)(gx_len(y, s4) + gx_len(h, s4)) };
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
    rec_sync(); s_d3d.device->lpVtbl->CreateRenderTargetView(s_d3d.device, r->low, NULL, gx_rtv((u32)slot));
    return r->low;
}
static void rt_low_to(ID3D12GraphicsCommandList* cl, OffRT* r, D3D12_RESOURCE_STATES to)
{
    gx_barrier(cl, r->low, r->low_st, to); r->low_st = to;
}
static void rt_low_refresh(ID3D12GraphicsCommandList* cl, int slot)
{
    OffRT* r = &s_d3d.off_rt[slot];
    if (r->s4 == 4u || !rt_low(slot) || !r->low) return;
    if (cl == s_d3d.cmd_list) BT_USE(BT_LOW + slot, r->low_seq == s_rt_wseq[slot] ? BT_OLD : BT_WHOLE);
    if (r->low_seq == s_rt_wseq[slot]) return;
    const D3D12_RESOURCE_STATES was = r->st;
    gx_barrier(cl, r->res, was, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    rt_low_to(cl, r, D3D12_RESOURCE_STATE_RENDER_TARGET);
    gx_pass(cl, GX_BOX, gx_rtv((u32)slot), (DXGI_FORMAT)r->dxgi, gx_rect(0, 0, r->w, r->h), r->res, NULL, NULL, 0);
    rt_low_to(cl, r, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    gx_barrier(cl, r->res, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, was);
    r->low_seq = s_rt_wseq[slot];
}

/* ---------------------------------------------------------------------------
 * The title's effects, ambient occlusion, and what HDR needs of the scene
 * -----------------------------------------------------------------------*/
static struct {
    u64 done[MAX_OFF_RTS];              /* a surface's place in the write order after we changed it: not twice */
    float lens[4]; int has_lens;        /* the scene's projection (rsx_enhance_projection) */
    int lens_at, looked, tried;         /* the constant it was found at; this scene's is known; draws searched */
    int gain, extra;                    /* the texture that holds this frame's gain (0 = none); GX_TEX_EXTRA is this frame's */
} s_fx;
static void off_ds_transition(int i, D3D12_RESOURCE_STATES to);
static int gx_light_on(void);
static int gx_fx_on(void) { return s_gfx.bloom < 1 || s_gfx.glare < 1 || s_gfx.dof < 1 || s_gfx.ao > 0 || s_out.hdr || gx_light_on(); }

/* Keep this much of what a surface holds. */
static void gx_fade(int slot, float keep, const char* what)
{
    OffRT* r = &s_d3d.off_rt[slot];
    if (s_fx.done[slot] == s_rt_wseq[slot]) return;
    { static int n = 0; if (PS3_LOG_FIRST(n, 6)) fprintf(stderr, "[ENHANCE] %s: 0x%08X %ux%u\n", what, r->off, r->w, r->h); }
    const D3D12_RESOURCE_STATES was = r->st;
    off_rt_transition(slot, D3D12_RESOURCE_STATE_RENDER_TARGET);
    const gx_input in = { .blend = GX_MIX, .mix = 1.0f - keep };
    gx_draw(s_d3d.cmd_list, GX_BLACK, off_rt_rtv(slot), (DXGI_FORMAT)r->dxgi, gx_rect(0, 0, rt_hw(r), rt_hh(r)), &in);
    off_rt_transition(slot, was);
    rt_note_write(slot); s_fx.done[slot] = s_rt_wseq[slot];
}

/* The scene's projection, from the vertex constants of its first draws that write depth. They are read out of an upload
 * buffer, which is slow: at the place found last time, then a few full searches at most. */
static void gx_look(const D3D12DrawRecord* dr, const OffRT* target)
{
    if (s_fx.looked || !target || target->dxgi != (u32)DXGI_FORMAT_R16G16B16A16_FLOAT || !gx_shown_size(target->w, target->h) ||
        DR_NVERTS(dr) <= 6 || (dr->zs_key & 3u) != 3u || !s_d3d.vp_cb_mapped) return;
    const float* c = (const float*)((const char*)s_d3d.vp_cb_mapped + ((u64)s_d3d.vp_parity * MAX_DRAWS + dr->cb_slot) * VP_CB_STRIDE);
    float m[RSX_MAX_VERTEX_CONSTANTS * 4], p[4];
    if (s_fx.has_lens) {
        memcpy(m, c + s_fx.lens_at * 4, 16 * sizeof(float));
        if (rsx_enhance_projection(m, p)) { memcpy(s_fx.lens, p, sizeof p); s_fx.looked = 1; return; }
    }
    if (s_fx.tried >= 6) return;
    s_fx.tried++;
    memcpy(m, c, sizeof m);
    for (int i = 0, best = 0; i + 4 <= RSX_MAX_VERTEX_CONSTANTS && best < 2; i++) {
        const int is = rsx_enhance_projection(m + i * 4, p);
        if (is <= best) continue;
        memcpy(s_fx.lens, p, sizeof p); s_fx.lens_at = i; s_fx.has_lens = s_fx.looked = 1; best = is;
    }
    { static int n = 0; if (s_fx.looked && PS3_LOG_FIRST(n, 2))
        fprintf(stderr, "[ENHANCE] projection at c[%d]: %.6f %.6f, lens %.4f %.4f\n", s_fx.lens_at, (double)s_fx.lens[0],
                (double)s_fx.lens[1], (double)s_fx.lens[2], (double)s_fx.lens[3]); }
}

#define GX_AO_RADIUS 0.9f       /* in the title's units, which are yards */
static void gx_ao(int slot, int ds)
{
    OffRT* r = &s_d3d.off_rt[slot]; OffDS* z = &s_d3d.off_ds[ds];
    ID3D12GraphicsCommandList* cl = s_d3d.cmd_list;
    const D3D12_RESOURCE_STATES RT = D3D12_RESOURCE_STATE_RENDER_TARGET, SRV = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    const DXGI_FORMAT fmt = DXGI_FORMAT_R8_UNORM;
    if (!s_fx.has_lens || z->w != r->w || z->h != r->h || z->s4 != r->s4 || s_fx.done[slot] == s_rt_wseq[slot]) return;
    const u32 w = rt_hw(r), h = rt_hh(r), part = (r->s4 & 0xFFu) >= 8u ? 2u : 1u, aw = (w + part - 1) / part, ah = (h + part - 1) / part;
    const D3D12_RECT all = gx_rect(0, 0, aw, ah);
    const D3D12_RESOURCE_STATES was = r->st, zwas = z->st;
    gx_input in = { z->res, .more = { s_fx.lens[0], s_fx.lens[1], 1.0f / s_fx.lens[2], 1.0f / s_fx.lens[3],
                                      GX_AO_RADIUS, GX_AO_RADIUS * s_fx.lens[2] * (float)w * 0.5f, s_gfx.ao, (float)part } };
    off_ds_transition(ds, SRV);
    if (gx_tex(cl, GX_TEX_AO, aw, ah, fmt, RT) && gx_tex(cl, GX_TEX_AO2, aw, ah, fmt, RT) &&
        gx_draw(cl, GX_AO, gx_rtv(MAX_OFF_RTS + GX_TEX_AO), fmt, all, &in)) {
        in.b = z->res;
        in.a = gx_tex(cl, GX_TEX_AO, aw, ah, fmt, SRV); in.number = 0;
        gx_draw(cl, GX_AO_BLUR, gx_rtv(MAX_OFF_RTS + GX_TEX_AO2), fmt, all, &in);
        in.a = gx_tex(cl, GX_TEX_AO2, aw, ah, fmt, SRV); in.number = 1; gx_tex(cl, GX_TEX_AO, aw, ah, fmt, RT);
        gx_draw(cl, GX_AO_BLUR, gx_rtv(MAX_OFF_RTS + GX_TEX_AO), fmt, all, &in);
        in.a = gx_tex(cl, GX_TEX_AO, aw, ah, fmt, SRV); in.blend = GX_TIMES;
        off_rt_transition(slot, RT);        /* colours only: the title keeps a mask of its own in the scene's alpha */
        gx_draw(cl, GX_AO_APPLY, off_rt_rtv(slot), (DXGI_FORMAT)r->dxgi, gx_rect(0, 0, w, h), &in);
        off_rt_transition(slot, was);
        rt_note_write(slot); s_fx.done[slot] = s_rt_wseq[slot];
    }
    off_ds_transition(ds, zwas);
}

/* ---------------------------------------------------------------------------
 * The camera, the sun and the lamps (rsx_light.h)
 *
 * Read while the title's draws are recorded, when its constants are in ordinary memory. A frame's scene, its lamps and
 * its tone curve pass are recorded in that order and drawn before the next frame's, so the last ones read are the ones
 * the tone curve pass belongs to.
 * -----------------------------------------------------------------------*/
static struct {
    rsx_light l;
    float last[56];                     /* the constants l was read from */
    u32 lamps;                          /* vertices of the lamps' draw taken so far */
    int map_tex, map_rt; u64 map_uid;   /* the stadium's shadow map: a VPTexSlot or an OffRT, -1 = not seen in this frame */
} s_lit = { .map_tex = -1, .map_rt = -1 };

/* RSX_LIGHT_DUMP=folder[,first[,every[,count]]]: a file per scene with what was read and the scene's depth and colours,
 * for tools/check_light.py. Scenes are counted from 0. */
static struct {
    int on; u32 first, every, left, scenes, n; char dir[400];
    ID3D12Resource* buf[3]; u32 w[3], h[3], pitch[3], bytes[3]; int waiting; rsx_light l;
} s_ld = { .on = -1 };
static int gx_dump_on(void)
{
    if (s_ld.on < 0) {
        const char* e = getenv("RSX_LIGHT_DUMP");
        s_ld.on = e && *e; s_ld.first = 2; s_ld.every = 1; s_ld.left = 1;
        if (s_ld.on) {
            snprintf(s_ld.dir, sizeof s_ld.dir, "%s", e);
            char* c = strchr(s_ld.dir, ',');
            if (c) { *c = 0; sscanf(c + 1, "%u,%u,%u", &s_ld.first, &s_ld.every, &s_ld.left); }
            if (!s_ld.every) s_ld.every = 1;
        }
    }
    return s_ld.on;
}
static int gx_light_on(void) { return gx_dump_on() || s_gfx.fog > 0; }

static void gx_light_record(u32 slot, const D3D12DrawRecord* dr, const rsx_state* st)
{
    const float (*c)[4] = st->vertex_constants;
    s_d3d.draws[slot].light = 0;
    if (!dr->rt_off || dr->no_color || (dr->rt_fmt & 0x1Fu) != 0xBu || !gx_shown_size(dr->rt_w, dr->rt_h)) return;
    if (memcmp(s_lit.last, c + 160, 48 * sizeof(float)) || memcmp(s_lit.last + 48, c + 204, 8 * sizeof(float))) {
        if (!rsx_light_read(&s_lit.l, c)) return;
        memcpy(s_lit.last, c + 160, 48 * sizeof(float)); memcpy(s_lit.last + 48, c + 204, 8 * sizeof(float));
    }
    if (rsx_light_ground(&s_lit.l, c)) s_d3d.draws[slot].light = 1;
}

/* The lamps: four corners each, all at the lamp's place. */
static void gx_lamp_quads(const rsx_state* st, u32 first, u32 count)
{
    rsx_light* l = &s_lit.l;
    const rsx_vertex_attrib *p = &st->vertex_attribs[0], *n = &st->vertex_attribs[8];
    if (st->surface_clip_w != st->surface_clip_h || !p->enabled || p->size != 4 || !n->enabled || !st->blend_enable ||
        !l->camera) return;
    if (!rsx_light_lamps(l, st->vertex_constants)) {    /* the last step has their colour */
        const float (*c)[4] = st->vertex_constants;
        if (l->lamps && c[464][0] == 0.0f && c[459][3] == 1.0f && c[460][0] == l->lamp_raw && !memcmp(c + 260, c + 164, 16 * sizeof(float)) &&
            c[459][0] >= 0 && c[459][1] >= 0 && c[459][2] >= 0 && c[459][0] <= 4 && c[459][1] <= 4 && c[459][2] <= 4)
            memcpy(l->lamp_color, c[459], sizeof l->lamp_color);
        return;
    }
    if (!first) s_lit.lamps = 0;
    if (first != s_lit.lamps) return;
    for (u32 v = first; v + 4 <= first + count && v / 4 < RSX_MAX_LAMPS; v += 4) {
        float out[4];
        rsx_fetch_attrib(st, 0, v, l->lamp[v / 4]);
        rsx_fetch_attrib(st, 8, v, out);
        memcpy(l->lamp_out[v / 4], out, sizeof l->lamp_out[0]);
    }
    s_lit.lamps = first + count;
    l->lamps = (int)(s_lit.lamps / 4 < RSX_MAX_LAMPS ? s_lit.lamps / 4 : RSX_MAX_LAMPS);
    l->lamp_raw = st->vertex_constants[453][0]; l->lamp_level = l->lamp_raw / 8.0f;
    if (l->lamp_level > 1.0f) l->lamp_level = 1.0f;
}

/* A draw that reads the stadium's shadow map: which texture is it? */
static void gx_light_map(const D3D12DrawRecord* dr, u32 sampled)
{
    if (s_lit.map_tex >= 0 || s_lit.map_rt >= 0) return;
    for (int u = 0; u < 16; u++) {
        if (!((sampled >> u) & 1u) || !TEX_ON(dr, u) || dr->tex[u].w != 512 || dr->tex[u].h != 512 || (dr->tex[u].fmt & 0x9Fu) != 0x85u) continue;
        /* In a match the title has drawn it, and its smaller sizes with it. In a recorded frame it comes from memory. */
        if (dr->tex_chain[u] >= 0) { s_lit.map_rt = mip_chain_base(dr->tex_chain[u]); return; }
        if (dr->tex_rt[u] >= 0) { s_lit.map_rt = dr->tex_rt[u]; return; }
        for (int i = 0; i < VP_TEX_SLOTS; i++) {
            const VPTexSlot* t = &s_d3d.vp_tex[i];
            if (t->res && t->key == dr->tex[u].off && t->w == 512 && t->h == 512) { s_lit.map_tex = i; s_lit.map_uid = t->uid; return; }
        }
    }
}
/* That texture, readable by a pixel shader, or NULL. */
static ID3D12Resource* gx_light_ground_map(void)
{
    if (s_lit.map_rt >= 0) { off_rt_transition(s_lit.map_rt, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE); return s_d3d.off_rt[s_lit.map_rt].res; }
    if (s_lit.map_tex < 0 || s_d3d.vp_tex[s_lit.map_tex].uid != s_lit.map_uid) return NULL;
    return s_d3d.vp_tex[s_lit.map_tex].res;
}

/* Light in the air, onto the scene. Only where the stadium is: a scene whose field reads the shadow map (a menu's
 * helmets do not). The lamps are not drawn in every frame, so the last ones hold while the stadium does. */
#define GX_FOG_HAZE 0.003f      /* light a yard of haze sends on, of the light that reaches it, at full strength */
#define GX_FOG_SUN  1.6f        /* the sun on the ground, in the scene's light: turf in seven recorded frames gave 1.5 to 1.7 times 1 - night */
#define GX_FOG_LAMP 1.4f        /* the lamps on the middle of the field. Chosen by eye in a live night match: at 50 the stands under the lamps stay clear */
static void gx_fog(int slot, int ds)
{
    static rsx_lamp_bank bank[RSX_MAX_BANKS]; static float known[8]; static int banks, away;
    OffRT* r = &s_d3d.off_rt[slot]; OffDS* z = &s_d3d.off_ds[ds]; rsx_light* l = &s_lit.l;
    ID3D12GraphicsCommandList* cl = s_d3d.cmd_list;
    const D3D12_RESOURCE_STATES RT = D3D12_RESOURCE_STATE_RENDER_TARGET, SRV = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    const DXGI_FORMAT fmt = DXGI_FORMAT_R16G16B16A16_FLOAT;
    const D3D12_RESOURCE_STATES mwas = s_lit.map_rt >= 0 ? s_d3d.off_rt[s_lit.map_rt].st : SRV;
    ID3D12Resource* map = gx_light_ground_map();
    if (!map) { if (++away > 60) l->lamps = 0; return; }
    away = 0;
    if (!l->camera || z->w != r->w || z->h != r->h || z->s4 != r->s4 || !gx_init()) return;
    if (l->lamps && (known[0] != (float)l->lamps || memcmp(known + 1, l->lamp[l->lamps - 1], 4 * sizeof(float)) || memcmp(known + 5, l->lamp[0], 3 * sizeof(float)))) {
        banks = rsx_light_banks(l, bank);
        known[0] = (float)l->lamps; memcpy(known + 1, l->lamp[l->lamps - 1], 4 * sizeof(float)); memcpy(known + 5, l->lamp[0], 3 * sizeof(float));
        { static int n = 0; if (PS3_LOG_FIRST(n, 8)) fprintf(stderr, "[ENHANCE] light in the air: %d lamps in %d banks\n", l->lamps, banks); }
    }
    const u32 w = rt_hw(r), h = rt_hh(r), part = (r->s4 & 0xFFu) / 2u, aw = (w + part - 1) / part, ah = (h + part - 1) / part;
    const float lamps = l->lamps ? l->lamp_level * GX_FOG_LAMP * GX_FOG_HAZE : 0.0f, sun = l->sun ? l->day * (1.0f - l->night) * GX_FOG_SUN * GX_FOG_HAZE : 0.0f;
    if (lamps <= 0 && sun <= 0) return;
    struct { float world[4][4], lens[4], sun[4], color[4], more[4], lamp[4]; rsx_lamp_bank bank[RSX_MAX_BANKS]; } c = {
        .lens = { l->lens[0], l->lens[1], 1.0f / l->lens[2], 1.0f / l->lens[3] }, .sun = { l->to_sun[0], l->to_sun[1], l->to_sun[2], sun },
        .color = { l->color[0], l->color[1], l->color[2], (float)part }, .more = { lamps > 0 ? (float)banks : 0.0f, lamps, 260.0f, 45.0f }, .lamp = { 1, 1, 1, 50.0f } };
    if (l->lamp_color[0] + l->lamp_color[1] + l->lamp_color[2] > 0) memcpy(c.lamp, l->lamp_color, sizeof l->lamp_color);
    _Static_assert(sizeof c <= GX_CB_SIZE, "fog_ps constants");
    memcpy(c.world, l->world, sizeof c.world); memcpy(c.bank, bank, sizeof c.bank);
    const u32 at = s_gx.cb_next++ % GX_CBS * GX_CB_SIZE;
    memcpy(s_gx.cb_at + at, &c, sizeof c);
    const D3D12_RECT all = gx_rect(0, 0, aw, ah);
    const D3D12_RESOURCE_STATES was = r->st, zwas = z->st;
    gp_pass_begin(0xBEA3u, aw, ah, 0);          /* a line of its own under GPU_PASSES=1 */
    gx_input in = { z->res, map, .cb = s_gx.cb->lpVtbl->GetGPUVirtualAddress(s_gx.cb) + at };
    off_ds_transition(ds, SRV);
    if (gx_tex(cl, GX_TEX_FOG, aw, ah, fmt, RT) && gx_tex(cl, GX_TEX_FOG2, aw, ah, fmt, RT) &&
        gx_draw(cl, GX_FOG, gx_rtv(MAX_OFF_RTS + GX_TEX_FOG), fmt, all, &in)) {
        gx_input on = { gx_tex(cl, GX_TEX_FOG, aw, ah, fmt, SRV), z->res, .more = { c.lens[0], c.lens[1], 0, 0, (float)w, (float)h, 0, (float)part } };
        gx_draw(cl, GX_FOG_BLUR, gx_rtv(MAX_OFF_RTS + GX_TEX_FOG2), fmt, all, &on);
        on.a = gx_tex(cl, GX_TEX_FOG2, aw, ah, fmt, SRV); on.number = 1; gx_tex(cl, GX_TEX_FOG, aw, ah, fmt, RT);
        gx_draw(cl, GX_FOG_BLUR, gx_rtv(MAX_OFF_RTS + GX_TEX_FOG), fmt, all, &on);
        on.a = gx_tex(cl, GX_TEX_FOG, aw, ah, fmt, SRV); on.number = s_gfx.fog; on.blend = GX_ADD;
        off_rt_transition(slot, RT);
        gx_draw(cl, GX_FOG_ADD, off_rt_rtv(slot), (DXGI_FORMAT)r->dxgi, gx_rect(0, 0, w, h), &on);
        off_rt_transition(slot, was);
        rt_note_write(slot);
    }
    off_ds_transition(ds, zwas);
    if (s_lit.map_rt >= 0) off_rt_transition(s_lit.map_rt, mwas);
}

static void gx_dump_write(void)
{
    char path[480];
    snprintf(path, sizeof path, "%s/light_%04u.bin", s_ld.dir, s_ld.n++);
    FILE* f = fopen(path, "wb");
    s_ld.waiting = 0;
    if (!f) { fprintf(stderr, "[LIGHT] cannot write %s\n", path); s_ld.left = 0; return; }
    const u32 head[4] = { 0x3154474Cu, (u32)sizeof(rsx_light), 3, s_ld.scenes };
    fwrite(head, sizeof head, 1, f); fwrite(&s_ld.l, sizeof s_ld.l, 1, f);
    for (int i = 0; i < 3; i++) {
        const u32 size[3] = { s_ld.buf[i] ? s_ld.w[i] : 0, s_ld.h[i], s_ld.bytes[i] };
        void* m = NULL; const D3D12_RANGE none = { 0, 0 };
        fwrite(size, sizeof size, 1, f);
        if (!size[0]) continue;
        if (SUCCEEDED(s_ld.buf[i]->lpVtbl->Map(s_ld.buf[i], 0, NULL, &m)) && m) {
            for (u32 y = 0; y < s_ld.h[i]; y++) fwrite((const u8*)m + (u64)y * s_ld.pitch[i], s_ld.bytes[i], s_ld.w[i], f);
            s_ld.buf[i]->lpVtbl->Unmap(s_ld.buf[i], 0, &none);
        }
        s_ld.buf[i]->lpVtbl->Release(s_ld.buf[i]); s_ld.buf[i] = NULL;
    }
    fclose(f);
}
static void gx_dump_copy(int i, ID3D12Resource* from, D3D12_RECT part, u32 w, u32 h, DXGI_FORMAT fmt, u32 bytes)
{
    ID3D12GraphicsCommandList* cl = s_d3d.cmd_list;
    s_ld.buf[i] = NULL; s_ld.w[i] = w; s_ld.h[i] = h; s_ld.bytes[i] = bytes; s_ld.pitch[i] = (w * bytes + 255u) & ~255u;
    if (!from || !gx_tex(cl, GX_TEX_DUMP, w, h, fmt, D3D12_RESOURCE_STATE_RENDER_TARGET) ||
        !gx_pass(cl, GX_POINT, gx_rtv(MAX_OFF_RTS + GX_TEX_DUMP), fmt, gx_rect(0, 0, w, h), from, &part, NULL, 0)) return;
    D3D12_HEAP_PROPERTIES hp = {0}; hp.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC rd = {0};
    rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; rd.Width = (u64)s_ld.pitch[i] * h; rd.Height = 1; rd.DepthOrArraySize = 1;
    rd.MipLevels = 1; rd.SampleDesc.Count = 1; rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    if (FAILED(s_d3d.device->lpVtbl->CreateCommittedResource(s_d3d.device, &hp, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_COPY_DEST, NULL,
                                                             &IID_ID3D12Resource, (void**)&s_ld.buf[i]))) { s_ld.buf[i] = NULL; return; }
    D3D12_TEXTURE_COPY_LOCATION dl = {0}, sl = {0};
    sl.pResource = gx_tex(cl, GX_TEX_DUMP, w, h, fmt, D3D12_RESOURCE_STATE_COPY_SOURCE); sl.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    dl.pResource = s_ld.buf[i]; dl.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    dl.PlacedFootprint.Footprint.Format = fmt; dl.PlacedFootprint.Footprint.Width = w; dl.PlacedFootprint.Footprint.Height = h;
    dl.PlacedFootprint.Footprint.Depth = 1; dl.PlacedFootprint.Footprint.RowPitch = s_ld.pitch[i];
    cl->lpVtbl->CopyTextureRegion(cl, &dl, 0, 0, 0, &sl, NULL);
    res_retire(s_gxt[GX_TEX_DUMP].res); s_gxt[GX_TEX_DUMP].res = NULL;      /* the next one has another format */
}
static void gx_dump(int slot, int ds)
{
    const u32 at = s_ld.scenes++;
    if (s_ld.waiting && at >= (u32)s_ld.waiting) gx_dump_write();       /* a few frames later: the GPU is done with it */
    if (!s_ld.left || s_ld.waiting || at < s_ld.first || (at - s_ld.first) % s_ld.every) return;
    OffRT* r = &s_d3d.off_rt[slot]; OffDS* z = &s_d3d.off_ds[ds];
    const D3D12_RESOURCE_STATES SRV = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, was = r->st, zwas = z->st;
    const D3D12_RECT all = gx_rect(0, 0, rt_hw(r), rt_hh(r)), map = gx_rect(0, 0, 512, 512);
    off_ds_transition(ds, SRV); off_rt_transition(slot, SRV);
    gx_dump_copy(0, z->res, all, rt_hw(r), rt_hh(r), DXGI_FORMAT_R32_FLOAT, 4);
    gx_dump_copy(1, r->res, all, rt_hw(r), rt_hh(r), DXGI_FORMAT_R16G16B16A16_FLOAT, 8);
    gx_dump_copy(2, gx_light_ground_map(), map, 512, 512, DXGI_FORMAT_R8G8B8A8_UNORM, 4);
    off_ds_transition(ds, zwas); off_rt_transition(slot, was);
    s_ld.l = s_lit.l; s_ld.waiting = (int)at + 4; s_ld.left--;
}

/* HDR: how much brighter than the title makes it each pixel should be. First from the scene, at the tone curve. */
static void gx_gain(int slot, int exposure, int flares)
{
    OffRT *r = &s_d3d.off_rt[slot], *e = &s_d3d.off_rt[exposure], *f = flares >= 0 ? &s_d3d.off_rt[flares] : NULL;
    ID3D12GraphicsCommandList* cl = s_d3d.cmd_list;
    const u32 w = rt_hw(r), h = rt_hh(r);
    const D3D12_RESOURCE_STATES SRV = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, was = r->st, ewas = e->st, fwas = f ? f->st : SRV;
    s_fx.gain = 0;
    if (!gx_tex(cl, GX_TEX_GAIN, w, h, DXGI_FORMAT_R16_FLOAT, D3D12_RESOURCE_STATE_RENDER_TARGET)) return;
    off_rt_transition(slot, SRV); off_rt_transition(exposure, SRV); if (f) off_rt_transition(flares, SRV);
    const gx_input in = { r->res, e->res, .more = { powf(s_out.peak / s_gfx.hdr_white, 1.0f / 1.1f) }, .c = f ? f->res : NULL };
    if (gx_draw(cl, GX_GAIN, gx_rtv(MAX_OFF_RTS + GX_TEX_GAIN), DXGI_FORMAT_R16_FLOAT, gx_rect(0, 0, w, h), &in)) s_fx.gain = GX_TEX_GAIN;
    if (f) off_rt_transition(flares, fwas);
    off_rt_transition(exposure, ewas);
    off_rt_transition(slot, was);
}
/* Then with the glow around lights, just before the title lays it over the picture in `slot`. */
static void gx_glow(int slot, int glow)
{
    OffRT *r = &s_d3d.off_rt[slot], *g = &s_d3d.off_rt[glow];
    ID3D12GraphicsCommandList* cl = s_d3d.cmd_list;
    const u32 w = rt_hw(r), h = rt_hh(r);
    const int from = s_fx.gain, to = from == GX_TEX_GAIN ? GX_TEX_GAIN2 : GX_TEX_GAIN;
    const D3D12_RESOURCE_STATES SRV = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, was = r->st, gwas = g->st;
    if (s_gxt[from].w != w || s_gxt[from].h != h || !gx_tex(cl, to, w, h, DXGI_FORMAT_R16_FLOAT, D3D12_RESOURCE_STATE_RENDER_TARGET)) return;
    off_rt_transition(slot, SRV); off_rt_transition(glow, SRV);
    const gx_input in = { r->res, gx_tex(cl, from, w, h, DXGI_FORMAT_R16_FLOAT, SRV), .c = g->res };
    if (gx_draw(cl, GX_GLOW, gx_rtv(MAX_OFF_RTS + to), DXGI_FORMAT_R16_FLOAT, gx_rect(0, 0, w, h), &in)) s_fx.gain = to;
    off_rt_transition(glow, gwas);
    off_rt_transition(slot, was);
}

/* Before a draw: is it the one that applies the tone curve? It samples the scene, its depth, a texel of exposure, and
 * the surface the flares were drawn into, which is a shadow map earlier in the frame. */
static void gx_before(const D3D12DrawRecord* dr, u32 sampled)
{
    const int t = dr->rt_off && !dr->no_color ? off_rt_find(dr->rt_off) : -1;
    const OffRT* target = t >= 0 ? &s_d3d.off_rt[t] : NULL;
    int scene = -1, depth = -1, exposure = -1, flares = -1, glow = -1;
    if (s_gfx.ao > 0) gx_look(dr, target);
    if (dr->light) gx_light_map(dr, sampled);
    if (!target || DR_NVERTS(dr) != 3 || target->dxgi != (u32)DXGI_FORMAT_R8G8B8A8_UNORM || !gx_shown_size(target->w, target->h)) return;
    for (int u = 0; u < 16; u++) {
        const int i = dr->tex_rt[u];
        if (i < 0 || !((sampled >> u) & 1u)) continue;
        const OffRT* r = &s_d3d.off_rt[i];
        const int shown = gx_shown_size(r->w, r->h);
        if (dr->tex_ds[u] >= 0) { if (shown) depth = dr->tex_ds[u]; }
        else if (shown && r->dxgi == (u32)DXGI_FORMAT_R16G16B16A16_FLOAT) scene = i;
        else if (r->w == 1 && r->h == 1) exposure = i;
        else if (r->w * 8 == s_d3d.width && r->h * 8 == s_d3d.height) glow = i;
        else if (!shown && r->w >= 64 && r->dxgi == (u32)DXGI_FORMAT_R8G8B8A8_UNORM) flares = i;
    }
    if (scene < 0) {
        if (glow >= 0 && s_fx.gain && (dr->blend_key & 1u)) gx_glow(t, glow);
        return;
    }
    if (flares >= 0 && s_gfx.glare < 1) gx_fade(flares, s_gfx.glare, "glare");
    const int again = s_fx.done[scene] == s_rt_wseq[scene];
    if (depth >= 0 && s_gfx.ao > 0) gx_ao(scene, depth);
    if (depth >= 0 && s_gfx.fog > 0 && !again) { gx_fog(scene, depth); s_fx.done[scene] = s_rt_wseq[scene]; }
    if (depth >= 0 && s_ld.on > 0) gx_dump(scene, depth);
    if (exposure >= 0 && s_out.hdr) gx_gain(scene, exposure, flares);
    s_fx.looked = s_fx.tried = 0;
    s_lit.map_tex = s_lit.map_rt = -1;
}

/* After a draw: the glow around lights is a blur at an eighth of the display's size. Depth of field ends in a pass that
 * mixes the picture with it at a half and at a quarter of its size. */
static void gx_after(const D3D12DrawRecord* dr, u32 sampled)
{
    if (DR_NVERTS(dr) != 3 || !dr->rt_off || dr->no_color || (s_gfx.bloom >= 1 && s_gfx.dof >= 1)) return;
    const int t = off_rt_find(dr->rt_off);
    const u32 W = s_d3d.width, H = s_d3d.height;
    int same = 0, half = 0, quarter = 0, full = -1;
    if (t < 0 || s_d3d.off_rt[t].dxgi != (u32)DXGI_FORMAT_R8G8B8A8_UNORM) return;
    OffRT* to = &s_d3d.off_rt[t];
    for (int u = 0; u < 16; u++) {
        const int i = dr->tex_rt[u];
        if (i < 0 || i == t || dr->tex_ds[u] >= 0 || !((sampled >> u) & 1u)) continue;
        const OffRT* r = &s_d3d.off_rt[i];
        same    |= r->w == to->w && r->h == to->h;
        half    |= r->w * 2 == W && r->h * 2 == H;
        quarter |= r->w * 4 == W && r->h * 4 == H;
        if (gx_shown_size(r->w, r->h) && r->dxgi == to->dxgi) full = i;
    }
    if (s_gfx.bloom < 1 && same && to->w * 8 == W && to->h * 8 == H) gx_fade(t, s_gfx.bloom, "bloom");
    if (s_gfx.dof < 1 && half && quarter && full >= 0 && gx_shown_size(to->w, to->h)) {
        const D3D12_RESOURCE_STATES was = to->st, fwas = s_d3d.off_rt[full].st;
        off_rt_transition(full, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        off_rt_transition(t, D3D12_RESOURCE_STATE_RENDER_TARGET);
        const gx_input in = { s_d3d.off_rt[full].res, .blend = GX_MIX, .mix = 1.0f - s_gfx.dof };
        gx_draw(s_d3d.cmd_list, GX_POINT, off_rt_rtv(t), DXGI_FORMAT_R8G8B8A8_UNORM, gx_rect(0, 0, rt_hw(to), rt_hh(to)), &in);
        off_rt_transition(t, was);
        off_rt_transition(full, fwas);
        rt_note_write(t);
    }
}

/* ---------------------------------------------------------------------------
 * Edge smoothing and sharpening of the 3D picture
 *
 * They run on the surface the display is composed from, after the last
 * full-screen pass that builds the 3D picture in it and before the HUD is
 * drawn over it, so text and the scoreboard keep their own pixels.
 * -----------------------------------------------------------------------*/
static int gx_post_on(void) { return s_gfx.aa != RSX_AA_OFF || s_gfx.sharpen > 0; }

/* HDR: what it adds to the picture as it is now goes into a texture of its own, and the surface's alpha starts at 0, so
 * that at the end it says how much of each pixel the HUD covers (gx_hud_keys). The HUD itself stays as it is. */
static void gx_hud_begin(int slot)
{
    OffRT* r = &s_d3d.off_rt[slot];
    ID3D12GraphicsCommandList* cl = s_d3d.cmd_list;
    const u32 w = rt_hw(r), h = rt_hh(r);
    const D3D12_RESOURCE_STATES was = r->st;
    const int from = s_fx.gain;
    if (!s_out.hdr || !from || s_gxt[from].w != w || s_gxt[from].h != h) return;
    s_fx.gain = 0;
    if (!gx_tex(cl, GX_TEX_EXTRA, w, h, DXGI_FORMAT_R16G16B16A16_FLOAT, D3D12_RESOURCE_STATE_RENDER_TARGET)) return;
    off_rt_transition(slot, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    ID3D12Resource* gain = gx_tex(cl, from, w, h, DXGI_FORMAT_R16_FLOAT, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    s_fx.extra = gx_pass(cl, GX_EXTRA, gx_rtv(MAX_OFF_RTS + GX_TEX_EXTRA), DXGI_FORMAT_R16G16B16A16_FLOAT, gx_rect(0, 0, w, h), r->res, NULL, gain, 0);
    off_rt_transition(slot, D3D12_RESOURCE_STATE_RENDER_TARGET);
    const gx_input in = { .blend = GX_ALPHA };
    gx_draw(cl, GX_BLACK, off_rt_rtv(slot), DXGI_FORMAT_R8G8B8A8_UNORM, gx_rect(0, 0, w, h), &in);
    off_rt_transition(slot, was);
    rt_note_write(slot);
}

static void gx_post(int slot)
{
    OffRT* r = &s_d3d.off_rt[slot];
    ID3D12GraphicsCommandList* cl = s_d3d.cmd_list;
    const DXGI_FORMAT fmt = DXGI_FORMAT_R8G8B8A8_UNORM;
    const D3D12_RESOURCE_STATES RT = D3D12_RESOURCE_STATE_RENDER_TARGET, SRV = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    const u32 w = rt_hw(r), h = rt_hh(r);
    const D3D12_RECT all = gx_rect(0, 0, w, h);
    if (r->dxgi != (u32)fmt || !gx_init()) return;
    if (!gx_post_on()) { gx_hud_begin(slot); return; }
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
    gx_hud_begin(slot);
}

/* Where in this batch to run them: the draw before which, or MAX_DRAWS for not in this batch. The picture is finished
 * by the last full-screen triangle that reads another target; the HUD starts at the first draw after the clear that
 * follows it (the title clears depth for its HUD). A batch can end between the two: then the next one runs them. */
static struct { u32 surface; int waiting; int hud; } s_post;
static u32 gx_post_at(int* slot)
{
    const u32 n = s_d3d.draw_count < MAX_DRAWS ? s_d3d.draw_count : MAX_DRAWS;
    u32 shown = MAX_DRAWS;
    *slot = -1;
    if (!gx_post_on() && !s_out.hdr) return MAX_DRAWS;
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
        if (!dr->is_vp || dr->is_clear || dr->no_color || dr->rt_off != s_post.surface || DR_NVERTS(dr) != 3) continue;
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

/* HDR: the HUD's draws add up the cover in the surface's alpha, whatever they did to it before: nothing reads it. They
 * run from the draw gx_post_at found, perhaps an earlier batch's, to the one that shows the surface. Returns 1 when a
 * pipeline has to be looked up again. */
static int gx_hud_keys(u32 post_at)
{
    int changed = 0;
    for (u32 d = 0; d < s_d3d.draw_count && d < MAX_DRAWS && s_out.hdr; d++) {
        D3D12DrawRecord* dr = &s_d3d.draws[d];
        if (d == post_at) s_post.hud = 1;
        if (!s_post.hud || !dr->is_vp || dr->is_clear || dr->no_color) continue;
        if (!dr->rt_off && dr->tex_rt[0] >= 0 && s_d3d.off_rt[dr->tex_rt[0]].off == s_post.surface) { s_post.hud = 0; continue; }
        if (dr->rt_off != s_post.surface || !(dr->blend_key & 1u) || !dr->fp_addr) continue;
        const u32 adds = ((dr->blend_key >> 6) & 0x1Fu) == (u32)D3D12_BLEND_ONE;     /* light, not cover */
        dr->blend_key = (dr->blend_key & ~(0x1Fu << 11 | 0x1Fu << 16 | 7u << 24)) | (u32)(adds ? D3D12_BLEND_ZERO : D3D12_BLEND_ONE) << 11 |
                        (u32)(adds ? D3D12_BLEND_ONE : D3D12_BLEND_INV_SRC_ALPHA) << 16 | (u32)D3D12_BLEND_OP_ADD << 24;
        dr->pso_pending = 1; changed = 1;
    }
    return changed;
}

/* ---------------------------------------------------------------------------
 * Output: the finished picture into the swap chain
 * -----------------------------------------------------------------------*/
static DXGI_FORMAT gx_out_format(void) { return s_out.hdr ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_R8G8B8A8_UNORM; }

/* Is the display the window is on in HDR now? It is asked again only when the window is on another one or DXGI says that
 * something about the displays has changed. */
static int gx_hdr_display(void)
{
    const HMONITOR m = MonitorFromWindow(s_d3d.hwnd, MONITOR_DEFAULTTONEAREST);
    if (s_out.factory && m == s_out.monitor && s_out.factory->lpVtbl->IsCurrent(s_out.factory)) return s_out.hdr;
    int hdr = 0; float peak = 0;
    if (s_out.factory) s_out.factory->lpVtbl->Release(s_out.factory);
    s_out.factory = NULL; s_out.monitor = m;
    if (FAILED(CreateDXGIFactory1(&IID_IDXGIFactory1, (void**)&s_out.factory))) { s_out.factory = NULL; return 0; }
    IDXGIAdapter1* ad = NULL;
    for (UINT a = 0; s_out.factory->lpVtbl->EnumAdapters1(s_out.factory, a, &ad) == S_OK; a++) {
        IDXGIOutput* o = NULL;
        for (UINT i = 0; ad->lpVtbl->EnumOutputs(ad, i, &o) == S_OK; i++) {
            IDXGIOutput6* o6 = NULL; DXGI_OUTPUT_DESC1 od;
            if (SUCCEEDED(o->lpVtbl->QueryInterface(o, &IID_IDXGIOutput6, (void**)&o6))) {
                if (SUCCEEDED(o6->lpVtbl->GetDesc1(o6, &od)) && od.Monitor == m) {
                    hdr = od.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020; peak = od.MaxLuminance;
                }
                o6->lpVtbl->Release(o6);
            }
            o->lpVtbl->Release(o);
        }
        ad->lpVtbl->Release(ad);
    }
    if (s_gfx.hdr_peak > 0) peak = s_gfx.hdr_peak;
    else if (peak < 400.0f || peak > 10000.0f) peak = 1000.0f;       /* not reported, or not to be believed */
    if (peak < s_gfx.hdr_white * 1.25f) peak = s_gfx.hdr_white * 1.25f;
    s_out.peak = peak;
    fprintf(stderr, "[ENHANCE] HDR: the display is %sin HDR; %s\n", hdr ? "" : "not ",
            hdr || s_gfx.hdr == RSX_HDR_FORCE ? "HDR output" : "ordinary output");
    if (hdr || s_gfx.hdr == RSX_HDR_FORCE) fprintf(stderr, "[ENHANCE] HDR: white %.0f nits, peak %.0f\n", s_gfx.hdr_white, peak);
    return hdr || s_gfx.hdr == RSX_HDR_FORCE;
}

/* The finished picture goes through a pass of ours on its way to the window. */
static int gx_out_wanted(void) { return s_bt_on || s_gfx.s4 != 4u || s_gfx.out_w || s_gfx.fsr || s_gfx.hdr || rsx_enhance_grades(&s_gfx) || s_wide.on || s_gfx.fullscreen; }

static const char* gx_no_settings(const char* name) { (void)name; return NULL; }

/* Before the swap chain is made. Returns 1 when the display target is to be a texture of ours. */
static int gx_out_begin(DXGI_SWAP_CHAIN_DESC1* sc)
{
    if (!gx_out_wanted() && !gx_post_on() && !gx_fx_on() && !gx_scaled()) return 0;
    if (!gx_init()) {
        char bad[8];
        fprintf(stderr, "[ENHANCE] every picture option but RSX_ANISO is off: their shaders could not be made\n");
        const unsigned aniso = s_gfx.aniso;
        rsx_enhance_parse(&s_gfx, gx_no_settings, bad, sizeof bad); s_gfx.aniso = aniso;
        s_d3d.hw = s_d3d.width; s_d3d.hh = s_d3d.height;
        s_wide.on = 0; s_wide.k = 1.0f;         /* the camera's hook stays, and copies the camera as it is */
    }
    s_out.on = gx_out_wanted();
    if (!s_out.on) return 0;
    s_out.hdr = s_gfx.hdr && gx_hdr_display();
    const u32 win = (u32)s_window_size;
    s_out.w = s_gfx.out_w ? s_gfx.out_w : win >> 16 ? win >> 16 : s_d3d.hw;
    s_out.h = s_gfx.out_w ? s_gfx.out_h : win & 0xFFFFu ? win & 0xFFFFu : s_d3d.hh;
    s_out.flags = sc->Flags;
    sc->Width = s_out.w; sc->Height = s_out.h; sc->Format = gx_out_format();
    return 1;
}

static int gx_out_buffers(void)
{
    if (s_gfx.hdr) {                    /* 16-bit float: light, 1.0 = 80 nits; or as always */
        const DXGI_COLOR_SPACE_TYPE cs = s_out.hdr ? DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709 : DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709;
        const HRESULT hr = s_d3d.swap_chain->lpVtbl->SetColorSpace1(s_d3d.swap_chain, cs);
        if (FAILED(hr)) fprintf(stderr, "[ENHANCE] HDR: colour space %d refused (0x%08lX)\n", (int)cs, (unsigned long)hr);
    }
    if (s_bt_on && !bt_buffers()) return 0;
    for (u32 i = 0; i < FRAME_COUNT; i++) {
        if (s_bt_on) { if (!(s_out.bb[i] = gx_texture(s_out.w, s_out.h, gx_out_format(), D3D12_RESOURCE_STATE_PRESENT, NULL))) return 0; }     /* copied into the swap chain by another thread */
        else if (FAILED(s_d3d.swap_chain->lpVtbl->GetBuffer(s_d3d.swap_chain, i, &IID_ID3D12Resource, (void**)&s_out.bb[i]))) return 0;
        rec_sync(); s_d3d.device->lpVtbl->CreateRenderTargetView(s_d3d.device, s_out.bb[i], NULL, gx_rtv(MAX_OFF_RTS + GX_TEXES + i));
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

/* Between two frames: follow the window, and the display it is on into and out of HDR. */
static void gx_out_resize(void)
{
    const u32 want = (u32)s_window_size;
    if (!s_out.on) return;
    const int hdr = s_gfx.hdr && gx_hdr_display();
    const u32 w = !s_gfx.out_w && want >> 16 ? want >> 16 : s_out.w, h = !s_gfx.out_w && (want & 0xFFFFu) ? want & 0xFFFFu : s_out.h;
    if (w == s_out.w && h == s_out.h && hdr == s_out.hdr) return;
    wait_for_gpu(); bt_chain(1);
    for (u32 i = 0; i < FRAME_COUNT; i++) if (s_out.bb[i]) { s_out.bb[i]->lpVtbl->Release(s_out.bb[i]); s_out.bb[i] = NULL; }
    const int before = s_out.hdr; s_out.hdr = hdr;
    const HRESULT hr = s_d3d.swap_chain->lpVtbl->ResizeBuffers(s_d3d.swap_chain, s_bt_on ? BT_BUFFERS : FRAME_COUNT, w, h, gx_out_format(), s_out.flags);
    if (SUCCEEDED(hr)) { s_out.w = w; s_out.h = h; }
    else {
        s_out.hdr = before;
        fprintf(stderr, "[ENHANCE] the swap chain stays %ux%u, not %ux%u (0x%08lX)\n", s_out.w, s_out.h, w, h, (unsigned long)hr);
    }
    s_fx.gain = s_fx.extra = s_post.hud = 0;
    if (!gx_out_buffers()) device_lost_check("ResizeBuffers");
    bt_chain(0);
}

/* Options that change while the title runs. A change waits here, in one word each, for the graphics thread, which takes it
 * between two frames (gx_options_take). `out`: only the output pass uses it, and that is there or not from the start on. The
 * programs they need are compiled at their first use (gx_pso). Everything else is built into textures, pipelines or the
 * swap chain, and needs a new start. */
static const struct { const char* name; unsigned at; int out; } s_gx_live[] = {
    { "RSX_BRIGHTNESS", offsetof(rsx_enhance, brightness), 1 }, { "RSX_CONTRAST", offsetof(rsx_enhance, contrast), 1 },
    { "RSX_SATURATION", offsetof(rsx_enhance, saturation), 1 }, { "RSX_UPSCALE", offsetof(rsx_enhance, fsr), 1 },
    { "RSX_HDR_WHITE", offsetof(rsx_enhance, hdr_white), 1 }, { "RSX_AA", offsetof(rsx_enhance, aa), 0 },
    { "RSX_SHARPEN", offsetof(rsx_enhance, sharpen), 0 }, { "RSX_BLOOM", offsetof(rsx_enhance, bloom), 0 },
    { "RSX_GLARE", offsetof(rsx_enhance, glare), 0 }, { "RSX_DOF", offsetof(rsx_enhance, dof), 0 },
    { "RSX_AO", offsetof(rsx_enhance, ao), 0 } };
#define GX_LIVE (int)(sizeof s_gx_live / sizeof s_gx_live[0])
static volatile LONG s_gx_new[sizeof s_gx_live / sizeof s_gx_live[0]], s_gx_news;       /* the values; a bit for each that waits */
static __declspec(thread) const char *s_gx_name, *s_gx_value;
static const char* gx_one_setting(const char* name) { return strcmp(name, s_gx_name) ? NULL : s_gx_value; }

int rsx_d3d12_backend_option(const char* name, const char* value)
{
    rsx_enhance s; char bad[64]; LONG word;
    s_gx_name = name; s_gx_value = value;
    rsx_enhance_parse(&s, gx_one_setting, bad, sizeof bad);
    if (bad[0] || !s_d3d.hwnd) return 0;
    if (!strcmp(name, "RSX_FULLSCREEN")) return PostMessageA(s_d3d.hwnd, WM_GX_FULLSCREEN, (WPARAM)s.fullscreen, 0) != 0;
    for (int i = 0; i < GX_LIVE; i++) {
        if (strcmp(name, s_gx_live[i].name)) continue;
        if (s_gx.state < 0 || (s_gx_live[i].out && !s_out.on)) return 0;
        memcpy(&word, (const char*)&s + s_gx_live[i].at, sizeof word);
        InterlockedExchange(&s_gx_new[i], word); InterlockedOr(&s_gx_news, 1L << i);
        return 1;
    }
    return 0;
}

static void gx_options_take(void)
{
    if (!s_gx_news) return;
    const LONG news = InterlockedExchange(&s_gx_news, 0);
    for (int i = 0; i < GX_LIVE; i++) if (news >> i & 1) {
        const LONG word = s_gx_new[i];
        memcpy((char*)&s_gfx + s_gx_live[i].at, &word, sizeof word);
    }
}

/* The display target must be readable by a pixel shader. The buffer is left ready to be shown. With `save`, returns a
 * texture ready to be copied from that holds the picture in 8 bits: the buffer, or in HDR one of ours. */
static ID3D12Resource* gx_out_draw(u32 fi, int save)
{
    static const float black[4] = { 0, 0, 0, 1 };
    static int dump = -1; if (dump < 0) { const char* e = getenv("RSX_HDR_DUMP"); dump = e && *e == '1' ? 2 : 1; }
    ID3D12GraphicsCommandList* cl = s_d3d.cmd_list;
    const D3D12_RESOURCE_STATES RT = D3D12_RESOURCE_STATE_RENDER_TARGET, SRV = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    const DXGI_FORMAT half = DXGI_FORMAT_R16G16B16A16_FLOAT, bytes = DXGI_FORMAT_R8G8B8A8_UNORM;
    D3D12_CPU_DESCRIPTOR_HANDLE rtv = gx_rtv(MAX_OFF_RTS + GX_TEXES + fi);
    u32 x, y, w, h;
    if (!s_out.bb[fi]) return NULL;
    if (s_wide.on) rsx_enhance_fit(s_out.w, s_out.h, s_d3d.hw, s_d3d.hh, &x, &y, &w, &h);      /* the picture's own shape */
    else rsx_enhance_fit(s_out.w, s_out.h, s_d3d.width, s_d3d.height, &x, &y, &w, &h);
    gx_input in = { s_d3d.render_targets[fi], .number = 0.87f,      /* rcas_ps: 0.2 stops below its most */
                    .more = { exp2f((1.0f - s_gfx.brightness) * 1.5f), s_gfx.contrast, s_gfx.saturation, (float)rsx_enhance_grades(&s_gfx), 0, 1 } };
    if (s_out.hdr) {                    /* its brightest is 1.0 until the last pass, which FSR's sharpening needs */
        const float top = powf(s_out.peak / s_gfx.hdr_white, 1.0f / 2.2f);
        ID3D12Resource* extra = s_fx.extra ? gx_tex(cl, GX_TEX_EXTRA, s_d3d.hw, s_d3d.hh, half, SRV) : NULL;
        if (gx_tex(cl, GX_TEX_HDR, s_d3d.hw, s_d3d.hh, half, RT) &&
            gx_pass(cl, GX_HDR, gx_rtv(MAX_OFF_RTS + GX_TEX_HDR), half, gx_rect(0, 0, s_d3d.hw, s_d3d.hh), in.a, NULL, extra, 1.0f / top)) {
            in.a = gx_tex(cl, GX_TEX_HDR, s_d3d.hw, s_d3d.hh, half, SRV);
            in.more[5] = top;
        }
        in.more[4] = s_gfx.hdr_white / 80.0f; in.more[6] = s_out.peak / 80.0f;
    }
    int prog = w == s_d3d.hw && h == s_d3d.hh ? GX_POINT : w < s_d3d.hw ? GX_BOX : GX_CUBIC;
    if (prog == GX_CUBIC && s_gfx.fsr) {
        const DXGI_FORMAT f = s_out.hdr ? half : bytes;
        if (gx_tex(cl, GX_TEX_UP, w, h, f, RT) && gx_draw(cl, GX_EASU, gx_rtv(MAX_OFF_RTS + GX_TEX_UP), f, gx_rect(0, 0, w, h), &in)) {
            in.a = gx_tex(cl, GX_TEX_UP, w, h, f, SRV); prog = GX_RCAS;
        }
    }
    if (s_out.hdr || in.more[3] > 0)
        prog = prog == GX_POINT ? GX_OUT_POINT : prog == GX_BOX ? GX_OUT_BOX : prog == GX_CUBIC ? GX_OUT_CUBIC : GX_OUT_RCAS;
    gx_barrier(cl, s_out.bb[fi], D3D12_RESOURCE_STATE_PRESENT, RT);
    if (w != s_out.w || h != s_out.h) cl->lpVtbl->ClearRenderTargetView(cl, rtv, black, 0, NULL);
    gx_draw(cl, prog, rtv, gx_out_format(), gx_rect(x, y, w, h), &in);
    if (s_present_this_frame) s_fx.extra = s_post.hud = 0;
    if (save && s_out.hdr) {
        gx_barrier(cl, s_out.bb[fi], RT, D3D12_RESOURCE_STATE_PRESENT);
        if (!gx_tex(cl, GX_TEX_SHOT, s_out.w, s_out.h, bytes, RT)) return NULL;
        rtv = gx_rtv(MAX_OFF_RTS + GX_TEX_SHOT); in.more[7] = (float)dump;
        cl->lpVtbl->ClearRenderTargetView(cl, rtv, black, 0, NULL);
        gx_draw(cl, prog, rtv, bytes, gx_rect(x, y, w, h), &in);
        return gx_tex(cl, GX_TEX_SHOT, s_out.w, s_out.h, bytes, D3D12_RESOURCE_STATE_COPY_SOURCE);
    }
    gx_barrier(cl, s_out.bb[fi], RT, save ? D3D12_RESOURCE_STATE_COPY_SOURCE : D3D12_RESOURCE_STATE_PRESENT);
    return s_out.bb[fi];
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
    if (s_wide.on) {                    /* in its own shape, in the middle of the wider picture */
        static const float black[4] = { 0, 0, 0, 1 };
        u32 x, y, fw, fh;
        rsx_enhance_fit(s_d3d.hw, s_d3d.hh, w, h, &x, &y, &fw, &fh);
        cl->lpVtbl->ClearRenderTargetView(cl, rtv, black, 0, NULL);
        gx_pass(cl, GX_CUBIC, rtv, DXGI_FORMAT_R8G8B8A8_UNORM, gx_rect(x, y, fw, fh), tex, NULL, NULL, 0);
        return;
    }
    gx_pass(cl, GX_CUBIC, rtv, DXGI_FORMAT_R8G8B8A8_UNORM, gx_rect(0, 0, s_d3d.hw, s_d3d.hh), tex, NULL, NULL, 0);
}

/* The window's inside at the start: the picture's size, or the largest that fits the screen beside the taskbar. */
static void gx_window_size(u32* w, u32* h)
{
    const u32 pw = s_gfx.out_w ? s_gfx.out_w : s_d3d.hw, ph = s_gfx.out_w ? s_gfx.out_h : s_d3d.hh;
    u32 x, y;
    RECT area, frame = { 0, 0, 0, 0 };
    if (!gx_out_wanted()) return;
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
