/*
 * ps3recomp - D3D12 RSX Backend
 *
 * Translates RSX GPU state to D3D12 rendering commands.
 *
 * Phase 1 implementation:
 *   - Win32 window + D3D12 device + swap chain
 *   - Clear render target to RSX clear color
 *   - Present with vsync
 *   - Basic vertex-colored triangle rendering
 *
 * This file is C with COM calls (D3D12 is a COM API).
 * We use the C interface (__uuidof not available in C, so we
 * define GUIDs manually).
 */

#ifdef _WIN32

#include <time.h>
#include <stdarg.h>
#include "../system/host_ui.h"   /* ps3_ui_open */
#include "ps3emu/log_first.h"
#include "rsx_frame_stats.h"
#include "rsx_d3d12_backend.h"
#include "rsx_present_policy.h"
#include "rsx_primitives.h"
#include "rsx_vertex_fetch.h"
#include "rsx_gpu_fetch.h"
#include "../../runtime/memory/vm_watch.h"
#include "rsx_texture_layout.h"
#include "rsx_enhance.h"
#include "rsx_light.h"
#include "rsx_grass.h"
#include "../filesystem/edat.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include <emmintrin.h>
#ifdef __SSSE3__
#include <tmmintrin.h>
#endif

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

/* We need these GUIDs — define them here to avoid uuid.lib dependency.
 * initguid.h only turns DEFINE_GUID into a definition for headers included
 * after it, so it has to come first. */
#include <initguid.h>

/* D3D12 headers */
#include <d3d12.h>
#include <d3d12sdklayers.h>   /* ID3D12Debug / ID3D12InfoQueue */
#include <dxgi1_4.h>
#include <dxgi1_6.h>
#include <d3dcompiler.h>
#include <ctype.h>
#include "rsx_d3d12_device.h"

/* RSX_FPS (rsx_d3d12_between.h) follows the state of every texture through the frame's command list. */
static int s_bt_on;
static double s_bt_gpu_ms;      /* the last batch's time on the graphics card */
static void bt_odd(const char* why, int k);     /* this batch cannot be drawn again */
enum { BT_BIND = 1, BT_WHOLE, BT_OLD, BT_NEW };
static void bt_touch(int k, int how);
static void bt_cancel(void);
static int  bt_buffers(void);
static void bt_begin(void);
static int  bt_start(void);
#define BT_BUFFERS 3
static void bt_chain(int hold);
static ID3D12GraphicsCommandList* bt_note(ID3D12GraphicsCommandList* l, UINT n, const D3D12_RESOURCE_BARRIER* b);
#define ResourceBarrier(l_, ...) ResourceBarrier(bt_note(l_, __VA_ARGS__), __VA_ARGS__)
#define BT_SCREEN (MAX_OFF_RTS + MAX_OFF_DS + MIPCHAIN_MAX)      /* s_screen_copy, after the surfaces */
#define BT_LOW (BT_SCREEN + 1)          /* then the reduced copy of each target */
static u64 s_screen_seq;
#define BT_USE(k_, how_) do { if (s_bt_on) bt_touch(k_, how_); } while (0)
#define RSX_PIPE_INTERNAL
#include "rsx_d3d12_pipelines.h"
extern u32 cellGcm_flip_request_count(void);   /* cellGcmSys.c; RSX_CAP_KEY_CLOCK=flips */

/* Link libraries */
#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3dcompiler.lib")

static void pipe_start(void);

/* ---------------------------------------------------------------------------
 * Constants
 * -----------------------------------------------------------------------*/

#define FRAME_COUNT         2   /* double buffering */
#define MAX_VERTICES    393216  /* per-frame vertex buffer; overflow is handled by the mid-frame flush (d3d12_flush_if_full) -- NCAA 14 in-game filled it mid-frame and, before the flush, dropped every later draw (dbgfont submits
                                 * ~7.5k verts/frame; leave generous headroom) */
#define VP_MAX_INDICES  (1u << 21)  /* per-frame index buffer of indexed VP draws, x2 parity */
#define MAX_DRAWS         4096  /* per-frame draw records (NCAA 14 in-game: ~2,240). Sized from the
                                 * measured worst case (~1841, FRAME_BUDGET);
                                 * the per-draw constant buffer is
                                 * VP_CB_STRIDE * MAX_DRAWS * 2 bytes, so 16384
                                 * asked for a 264 MB upload allocation. */
/* Per-draw VP constant-buffer slot: vp_c[512] + posscale + posoffset
 * (514 vec4 = 8224 B) rounded up to D3D12's 256-byte CBV alignment.
 * Constants are snapshotted at RECORD time -- wave's passes each set their
 * own texScale/offset uniforms, so one per-frame snapshot ran every pass
 * with the LAST pass's constants. */
#define VP_CB_STRIDE      8448
/* b1 per-draw FP slot: rsx_texscale[4] + rsx_alphatest + fp_k[FP_K_MAX]
 * = 261 float4 = 4176 B, rounded to D3D12's 256-byte CBV alignment.
 * 64 constants was too few: NCAA 14's player, jersey and field programs carry
 * 65-170, fell back to literal constants, and since the pipeline cache is
 * keyed on the code without its constants, every draw of such a program used
 * the constants of the first draw compiled -- one team's palette row and one
 * material's tint for all (black Alabama jerseys, grey grass). */
#define FP_K_MAX          256u
#define VP_FPCB_STRIDE    4352
#define VP_VERT_STRIDE      (16u * 4u * sizeof(float)) /* 16 float4 attributes */
#define VERTEX_STRIDE       36  /* bytes per host vertex: pos3 + col4 + uv2 */

typedef struct {
    u32 ui_trace_hash, ui_trace_bytes; /* opt-in font mutation diagnostic */
    u32 vb_byte_offset; /* offset into vb_mapped where this draw's verts live */
    u32 vertex_count;
    u32 topology;       /* rsx_topology (NOT a D3D value; see topo_to_d3d) */
    int textured;       /* 1 = sample the bound font/atlas texture (dbgfont) */
    int is_vp;          /* 1 = real VP path: vb_byte_offset indexes vp_vb (float4) */
    /* VP path per-draw shader/texture state, captured at draw_arrays time. */
    u32 fp_addr;        /* SET_SHADER_PROGRAM value (guest FP ucode location)   */
    u32 fp_ctrl;        /* SET_SHADER_CONTROL export bits at draw time (FP_CTRL_BITS) */
    u32 alpha_ctl;      /* alpha test: enable<<16 | (func&0xFF)<<8 | ref */
    u32 begin_epoch;    /* SET_BEGIN_END generation, for batch concatenation */
    u32 zb_scale, zb_bias;   /* polygon offset (float bits) when FILL is enabled, else 0 */
    u32 cull;           /* packed face culling: bit0 enable, bit1 cull FRONT
                         * (else BACK), bit2 front face is CCW. RSX culls back
                         * faces on most solid geometry; rendering everything
                         * double-sided lets a shell's interior faces show
                         * through and shade unlit (black). */
    u64 zs_key;         /* packed guest depth/stencil state (rsx_zs_key), PSO key */
    u32 stencil_ref;    /* guest stencil reference at draw time (dynamic state) */
    u32 cmask;          /* D3D write mask from SET_COLOR_MASK at draw time
                         * (wave's sim passes write single lanes of the height
                         * maps; ignoring the mask stomped persistent state) */
    /* Per-unit textures (t0-t3): decompiled FPs sample up to 4 units
     * (demosaic's interpolation passes read 3). Captured at draw time. */
    struct {
        u32 off;        /* resolved vm offset (guest upload source), 0 = none */
        u32 raw;        /* raw RSX offset (offscreen-RT matching) */
        u32 w, h, fmt;  /* dims + RSX base format */
        u32 ctrl1;      /* NV4097 TEXTURE_CONTROL1: component remap crossbar */
        u32 mips;       /* SET_TEXTURE_FORMAT bits 16..31: mipmap level count.
                         * Cube faces sit one whole mip pyramid apart, so this
                         * is what sets the face stride. */
        u32 pitch;      /* SET_TEXTURE_CONTROL3 bits 0..19: row pitch for linear textures */
        int cube;       /* SET_TEXTURE_FORMAT bit 2: a cube texture. Sampled
                         * with a 3-component direction, not a 2D uv -- treating
                         * one as 2D is what makes an environment-mapped chrome
                         * surface come out with black patches and banding. */
        int set;
        u32 addr, filter, ctrl0, border;   /* TEXTURE_ADDRESS/FILTER/CONTROL0/BORDER_COLOR */
        u32 vol;        /* SET_TEXTURE_FORMAT dimension 3: depth (CONTROL3 bits 20..31), else 0 */
    } tex[16];
    /* The units that have a texture, a bit each (rec_textures). Most draws have three or four. The entries of the others are not
     * written, and hold what an older draw left: ask TEX_ON or use FOR_TEX, never tex[u].set. Their tex_rt, tex_ds and tex_chain
     * are -1. */
    u32 tex_mask;
    u32 tex_same;       /* an earlier draw of the batch has the same textures and targets: that draw + 1 (tex_same_find) */
    int tex_own;        /* a unit has a surface that the draw writes: its window is changed while drawing, nobody else may use it */
    int tex_rt[16];     /* pre-pass: OffRT index sampled by unit, -1 = none */
    int tex_ds[16];     /* pre-pass: OffDS read through unit u (its colour copy is tex_rt), -1 = none */
    int tex_chain[16];  /* pre-pass: MipChain sampled by unit u (levels are render targets), -1 = none */
    int tex_slot;       /* legacy single-slot path (atlas); -1 = none */
    int vs_idx;         /* VPVSEntry slot for this draw's vertex program (-1 = primary) */
    int blend;          /* guest blend enable at draw time */
    u32 blend_key;      /* packed guest blend state (factors+equation), PSO key */
    /* Render-to-texture: which colour surface this op targets. 0 = a display
     * buffer (the swap-chain backbuffer); else the resolved vm offset of an
     * offscreen surface (demosaic chains its effect passes through local-
     * memory buffers and composites from them). */
    u32 rt_off;
    /* Which per-draw constant slot this record's constants were written to.
     * vp_record_cb writes them keyed by the RECORD index, so any pass that
     * reorders or compacts s_d3d.draws (DRAW_KEEP_TEX, DRAW_LAST_TEX,
     * DRAW_LIMIT) would otherwise make every surviving draw read some other
     * object's MVP -- silently transforming it somewhere else entirely. */
    u32 cb_slot;
    u32 vc_from;        /* its vertex constants are those of an earlier draw: that slot + 1, 0 = in its own (vc_store) */
    u32 rt_mrt[3];      /* colour targets B,C,D (MRT1/2/3), 0 = none. Deferred
                         * shading G-buffers write 3-4 targets in one pass. */
    u32 rt_w, rt_h;     /* surface clip dims at record time (offscreen RT size) */
    u32 rt_fmt;         /* RSX surface colour format (SET_SURFACE_FORMAT [4:0]) */
    u32 zeta_off;       /* depth surface (SET_SURFACE_ZETA_OFFSET) when the surface has one */
    int no_color;       /* colour target NONE with a depth surface: a depth-only pass */
    /* Guest viewport rect at draw time (target pixels). Sub-viewport layouts
     * (wave's debug tiles) position quads with this, not with constants --
     * forcing full-target viewports drew every tile window-sized. */
    u32 vp_x, vp_y, vp_w, vp_h;
    /* Ordered clear op (offscreen surfaces only; display clears stay the
     * frame-start backbuffer clear). is_clear records also set is_vp so the
     * legacy replay pass skips them. */
    int   is_clear;
    float cc[4];
    u32   clear_mask;   /* CLEAR_SURFACE bits: 0x01 depth, 0x02 stencil, 0xF0 colour */
    float clear_z;
    u8    clear_s;
    u32   clr_sx, clr_sy, clr_sw, clr_sh;   /* guest scissor at CLEAR_SURFACE: the hardware clears only this rect */
    /* Indexed VP draw (upload_tris_vp_ix): ib_first/index_count are u32
     * indices into vp_ib, relative to the vertex at vb_byte_offset. */
    int   indexed;
    u32   ib_first, index_count;
    int   mesh;         /* 1 = vertices and indices are in the mesh cache's buffer, not in vp_vb / vp_ib */
    /* GPU_VTX: the VS fetches and decodes the guest attributes itself from the
     * raw-bytes buffer (t20) using this draw's descriptors (b2, slot cb_slot);
     * ib_first/index_count hold RSX vertex ids, not expanded vertices. */
    int   gpufetch;
    u32   gf_desc1;     /* 1 + where in the mesh buffer this draw's attribute lines lie; 0 = in s_gf_cb at cb_slot */
    /* Fragment program bytes as they were when the draw was recorded (offset+1
     * into s_fps_arena, 0 = none). NCAA 14 writes patched programs into a ring
     * and reuses an address for later draws in the same frame: read at render
     * time, an earlier draw compiled a later draw's program. */
    u32   fp_snap;
    u32   rt_pitch[4];   /* guest pitch of rt_off and rt_mrt[0..2] */
    /* The pipeline render_frame's first pass found, for its second; good while pso_gen is still s_pso_gen. */
    ID3D12PipelineState* pso;
    u32   pso_gen;
    int   pso_pending;              /* asked for, not built yet */
    u32   light;                    /* reads the stadium's shadow map (gx_light_record) */
    u32   fp_scan_at, fp_scan_id;   /* fp_scan's entry for the bytes at fp_snap; good while the entry has this id */
} D3D12DrawRecord;
#define TEX_ON(r, u) ((r)->tex_mask >> (u) & 1u)
/* for each unit u with a texture; `continue` goes to the next one, `break` does too */
#define FOR_TEX(r, u) for (u32 _tm = (r)->tex_mask; _tm; _tm &= _tm - 1u) for (int u = __builtin_ctz(_tm), _t1 = 1; _t1; _t1 = 0)
/* The vertices a draw sends to the rasterizer, for the rules that know a pass by its shape (three for a full-screen
 * triangle). vertex_count of a GPU_VTX record is its highest vertex number + 1, whatever it starts at. */
#define DR_NVERTS(r) ((r)->gpufetch ? (r)->index_count : (r)->vertex_count)
/* An indexed run (upload_tris_vp_ix) may take the next batch; cleared with the records. */
static int s_ix_run_valid;
/* GPU_VTX raw vertex-bytes ring (per parity) and per-draw fetch descriptors. The ring is 96 MB a half; GVF_RING_MB=<16-256>
 * sets another size, and a PC that cannot give that much gets half, down to 16 (gvf_buffers). */
static u32 s_gf_raw_size = 96u << 20;
#define GF_RAW_SIZE   s_gf_raw_size
#define GF_CB_STRIDE  768u      /* fa[16], fdef[16], flim: 528 bytes, in whole 256s */
#define GF_VS_XOR     0x6A09E667u   /* a vertex program's hash ^ this names its form that fetches its own vertices */
static ID3D12Resource* s_gf_raw;  static u8* s_gf_raw_mapped;  static u32 s_gf_raw_off;
static ID3D12Resource* s_gf_cb;   static u8* s_gf_cb_mapped;
static u32 s_gf_rawgen;   /* bumped whenever the raw ring is reset */
/* Largest fragment program read. 4096 truncated NCAA 14's auto-exposure
 * reduction (20 unrolled column loops with inline constants): the decompiled
 * shader lost its output and wrote 0, so the 3D view tone-mapped dark. */
#define FP_MAX_BYTES 32768u
#define FPS_ARENA_SIZE (16u << 20)
static u8* s_fps_arena; static u32 s_fps_off; static u32 s_fps_last;   /* s_fps_last: offset+1 of the newest snapshot */
#define FP_CTRL_SRGB_OUT 0x80000000u  /* fp_ctrl: sRGB colour output (rec_fp_ctrl) */
static const u8* s_fp_ucode_override;   /* vp_get_fp_pso: read this instead of guest memory */
static u32 s_cap_fpsnap[4096];   /* rsxcap: the last batch's fp_snap, kept past the reset */
static int s_fp_dump_tiny;   /* vp_get_fp_pso: this draw renders to a 1x1 target */

/* Offscreen render target (render-to-texture). Persistent across frames --
 * pass N's output is sampled by pass N+1 and possibly by later frames. */
typedef struct {
    ID3D12Resource*       res;
    ID3D12Resource*       up;          /* init-upload staging (kept alive) */
    u32                   off, w, h;   /* raw RSX offset + dims */
    u32                   pitch;       /* guest bytes per row (SET_SURFACE_PITCH), 0 = unknown */
    u32                   dxgi;        /* DXGI_FORMAT of the resource */
    D3D12_RESOURCE_STATES st;          /* tracked resource state */
    int                   used;        /* referenced this frame */
    u32                   last_flip;   /* guest flip of the last bind or sample (LRU eviction) */
    /* Fingerprint of the guest bytes under the surface, taken once per flip in
     * which the title draws into it (rt_alias_reject). */
    u32                   gsnap, gbytes, snap_flip, chk_flip;
    int                   gsnap_ok, chk_alias;
    /* RSX_SCALE (rsx_d3d12_enhance.h): the host texture is s4 / 4 times w x h, and low is its reduced copy. With GX_WIDE
     * in s4 (RSX_ASPECT) it is wider than that: rt_hw. */
    u32                   s4;
    ID3D12Resource*       low;
    D3D12_RESOURCE_STATES low_st;
    u64                   low_seq;
} OffRT;
static u32 mip_chain_levels_of(int c);   /* RT_MIPCHAIN: levels of the chain a unit samples, 0 = none */
#define MAX_OFF_RTS  160 /* titles with bloom pyramids and cubemap RTT passes allocate 20+ surfaces; NCAA 14's
                           * in-game frame holds 64 (about 45 of them 128..16 px mip chains), and with the pool
                           * full every new target evicted one the frame had not used yet -- the occasionally
                           * rendered 512x512 lighting target among them -- or was dropped. */

/* Depth surface, one per guest zeta offset. The pass chain keeps several
 * (God of War HD: the scene's 2x-AA depth at 0x17F0000 and the resolved depth
 * at 0x2240000) and reads one back as a texture, so they cannot share the one
 * depth buffer that is reset whenever a pass changes targets. */
typedef struct {
    ID3D12Resource*       res;         /* R24G8_TYPELESS: a D24S8 DSV and two SRVs */
    u32                   off, w, h;
    D3D12_RESOURCE_STATES st;
    int                   cleared;     /* initialised to 1.0/0 on first use */
    u32                   gen;         /* bumped by every draw or clear that writes it */
    u32                   conv_gen;    /* gen its colour copy was made from */
    u64                   last_frame;  /* frame_count of the last pass that bound it */
    u32                   s4;          /* RSX_SCALE: the host texture is s4 / 4 times w x h; wider with GX_WIDE in it */
} OffDS;
#define MAX_OFF_DS   12
#define MIPCHAIN_MAX 32
#define OFF_DS_USED  (s_gfx.s4 == 4u && s_gfx.shadow4 == 4u && !s_wide.on ? 6 : MAX_OFF_DS)   /* enlarged and other passes on one offset have a surface each */
#define RT_SRV_BASE  5   /* SRV heap slots 5..164 hold offscreen-RT SRVs */
#define DS_SRV_BASE  (RT_SRV_BASE + MAX_OFF_RTS + 1)  /* then depth + stencil SRVs (2 per OffDS) */
/* Per-draw SRV windows: each VP draw gets 16 consecutive descriptors (t0-t15)
 * so multi-unit fragment programs see all their textures. */
#define DRAW_SRV_BASE 256
#define DRAW_SRV_STRIDE 16
#define SRV_HEAP_SIZE (DRAW_SRV_BASE + 2 * MAX_DRAWS * DRAW_SRV_STRIDE)     /* one set of windows per half, see gpu_overlap */
static u64 s_srv_key[2 * MAX_DRAWS * DRAW_SRV_STRIDE];     /* which view each slot of the windows holds: srv_write_key */
_Static_assert(DS_SRV_BASE + 2 * MAX_OFF_DS <= DRAW_SRV_BASE, "RT + DS SRV slots overlap the per-draw windows");

/* Per-frame VP texture slot: a guest texture uploaded for this frame's VP
 * draws (re-uploaded every frame -- gcm/cube's plasma animates in guest
 * memory). Each draw that samples it writes its own SRV into its window at
 * DRAW_SRV_BASE. */
typedef struct { u32 first, units; } TexMem;           /* first: a unit's number + 1 over all blocks, 0 = not from a block */
typedef struct {
    ID3D12Resource* res;
    ID3D12Resource* up;
    u32 off, w, h, fmt; /* current contents (resource reused when dims match) */
    u32 pitch;
    u32 mips;          /* uploaded level count, part of the resource/cache key */
    u32 csum;           /* checksum of the source bytes last uploaded: the parts read at every check, */
    u32 csum_part[4];   /* and four sets of samples of the large levels, of which a check reads one */
    u32 csum_turn;
    int cube;           /* resource is a 6-face cube, sampled as TextureCube */
    int vol;            /* resource is a 3D texture of this depth (0 = not) */
    u32 key;            /* the ORIGINAL bound offset -- the cache lookup key.
                         * off is the RESOLVED source after TEX_OFF_BIAS/TEX_REMAP
                         * shift it, so keying on off never matches the raw offset
                         * a later draw arrives with, and every draw re-uploads. */
    int used;           /* referenced this frame */
    u32 last_frame;     /* frame_count when last referenced: the slot least
                         * recently used is the one given to a new texture */
    u32 csum_epoch;     /* s_tex_epoch when the checksum last matched */
    u32 mips_arg;       /* the level count asked for, before the format's own limit */
    u64 uid;            /* of res: never the same for two resources (srv_write_key) */
    TexMem mem;         /* where in a block res lies (rsx_d3d12_texmem.h) */
    vm_watch_mark mark; /* its pages' write counts when the checksum last matched, while watched */
    u16 stable; u8 watched;     /* matches in a row; its source pages are read-only (tex_unwritten) */
    u8 proven; u32 early;       /* batches without a change, up to TE_PROVEN; the batch that compared it at its draw (rsx_d3d12_texearly.h) */
} VPTexSlot;
/* Distinct textures uploadable per frame. */
#define VP_TEX_SLOTS 1024   /* NCAA 14 in-game: 256 thrashed, ~95 evict+re-decode per frame */
/* Guest texture uploads are staged in one persistently mapped upload buffer,
 * a part per frame in flight, reset when that frame's command allocator is
 * (the GPU has finished its copies by then). A committed upload buffer per
 * texture cost about two thirds of a texture burst in God of War HD: 50 new
 * textures in one report interval spent 41 ms creating their upload buffers.
 * A texture that does not fit in what is left of the part uses its own buffer,
 * as before. */
#define TEX_RING_PART (32u << 20)

/* Decompiled-VS cache: one entry per distinct vertex-program ucode seen at
 * draw time (hashed). Apps switch VPs between draws (gcm/cube: its MVP cube VP
 * vs dbgfont-gcm's text VP); compiling only the first left later draws
 * transformed by the wrong program (text offscreen). */
typedef struct {
    u32 hash;               /* FNV-1a of the ucode; names the program in rsx_d3d12_pipelines.c, which has the shader */
    int uses_c03;
    u32 in_mask;            /* ATTRn the program reads (input.aN in its HLSL) */
    u32 c_used[16];         /* the constants it reads, a bit each */
    int c_indexed;          /* it also reads some through an address register: the first of them + 1, 0 = none */
    int gf_state;           /* GPU_VTX, the form that fetches its vertices: 1 its shader is compiled, -1 it does not compile, 0 not known yet */
    u32 gf_asked;           /* the batch that last asked (gvf_vs) */
} VPVSEntry;
#define VP_VS_CACHE 1024 /* NCAA 14 in-game: >128. wave uses 5+ distinct VPs; at 4 the cache
                         * thrashed every frame and eviction shifted slots
                         * under recorded vs_idx values -- the display mesh
                         * drew with the WRONG vertex program (sub-rect +
                         * edge slivers instead of fullscreen). A fight in
                         * SoulCalibur II HD uses more than 16. */

/* Compiled guest-FP pipeline cache: decompiled VS (by cache slot) + decompiled
 * PS (fragment ucode at fp_addr). */
typedef struct {
    u32 fp_addr;
    int vs_idx;             /* VPVSEntry slot this PSO's VS came from */
    u32 vs_hash;            /* validates the slot hasn't been evicted */
    u32 gen;
    u32 blend;              /* packed guest blend key (enable+factors+eq, PSO key) */
    int nrt;                /* bound colour target count (PSO key)       */
    u32 rtfmt;              /* DXGI format of the colour targets (PSO key) */
    u32 ctrl;               /* SHADER_CONTROL export bits (PSO key)       */
    u32 ucode_hash;         /* FNV-1a of the FP ucode: apps re-patch inline
                             * constants per frame (wave's stamp position/
                             * amplitude) -- address-only keying served the
                             * stale compile forever. */
    u32 cmask;              /* colour write mask (PSO key) */
    u32 cull;               /* packed face culling (PSO key) */
    u32 cube_mask;          /* which units are cube textures (PSO key): the HLSL
                             * declares those samplers as TextureCube, so a cube
                             * and a 2D variant of the same program are different
                             * pipelines and must not share a cache entry. */
    u32 unnorm_mask;        /* unnormalized textures mask (PSO key) */
    u32 unnorm_dim[16][3];  /* unnormalized dimensions for scaling */
    u8 gamma[16], expand[16]; /* post-filter texture color semantics (PSO key) */
    u64 zs;                 /* depth/stencil state, rsx_zs_key (PSO key) */
    ID3D12PipelineState* pso;
} VPFPEntry;
/* Guest-FP PSO cache. 16 entries thrashed badly: this title needs far more
 * distinct (fp, vs, blend, rt, cmask, ucode-hash) combinations than that in a
 * single frame, so the FIFO evicted entries that were needed again immediately
 * and ~17 shaders were recompiled EVERY frame -- about half the frame's CPU
 * time. Entries are small (a PSO pointer plus key fields). */
#define VP_FP_CACHE 65536 /* NCAA 14 in-game: the (VS x FP x blend/cull/zs/RT) working set is far beyond 4096; hashed (s_fp_idx) */

/* ---------------------------------------------------------------------------
 * Internal state
 * -----------------------------------------------------------------------*/

typedef struct {
    /* Window */
    HWND hwnd;
    u32  width;
    u32  height;
    u32  hw, hh;            /* the display target's host size: width x height unless RSX_SCALE enlarges it */
    int  window_closed;

    /* D3D12 core */
    ID3D12Device*              device;
    ID3D12CommandQueue*        cmd_queue;
    IDXGISwapChain3*           swap_chain;
    int                        tearing;     /* D3D12_VSYNC=0 and the swap chain allows tearing */
    ID3D12DescriptorHeap*      rtv_heap;
    u32                        rtv_descriptor_size;
    ID3D12Resource*            render_targets[FRAME_COUNT];
    ID3D12CommandAllocator*    cmd_allocators[FRAME_COUNT];
    ID3D12GraphicsCommandList* cmd_list;

    /* Synchronization */
    ID3D12Fence* fence;
    HANDLE       fence_event;
    u64          fence_values[FRAME_COUNT];
    u32          frame_index;
    u32          present_buffer_id;   /* buffer the current flip names (for
                                       * the CPU-blit scanout fallback) */

    /* Pipeline */
    ID3D12RootSignature*  root_signature;
    ID3D12PipelineState*  pipeline_state;         /* triangle class — default */
    ID3D12PipelineState*  pipeline_state_lines;   /* line class */
    ID3D12PipelineState*  pipeline_state_points;  /* point class */

    /* Depth/stencil */
    ID3D12DescriptorHeap* dsv_heap;
    ID3D12Resource*       depth_buffer;

    /* Dynamic vertex buffer (upload heap) */
    ID3D12Resource*       vertex_buffer;
    D3D12_VERTEX_BUFFER_VIEW vb_view;
    void*                 vb_mapped;      /* persistently mapped */
    u32                   vb_offset;      /* current write position */

    int                   pipeline_ready; /* 1 if root sig + PSO created */

    /* Debug: copy the presented backbuffer to disk as BMP for the first N
     * frames (enabled by env CELLMARK_DUMP). Lets us verify what actually
     * rendered without racing the window/process lifetime. */
    ID3D12Resource*       readback_buf;
    u32                   readback_pitch;
    int                   dump_frames_left;
    int                   dump_skip_left;   /* CELLMARK_DUMP_SKIP: presents to ignore first */

    /* Textured pipeline (dbgfont / 2D atlas quads). The font atlas is an 8-bit
     * coverage texture uploaded as R8_UNORM and sampled in the pixel shader. */
    ID3D12PipelineState*  pipeline_state_tex;   /* triangle + texture + blend */
    ID3D12DescriptorHeap* srv_heap;             /* shader-visible, 1 SRV slot  */
    ID3D12Resource*       tex_resource;         /* current atlas texture       */
    ID3D12Resource*       tex_upload;           /* staging buffer for uploads  */
    u32                   tex_w, tex_h;         /* dims of tex_resource         */
    int                   tex_ready;            /* 1 once an atlas is uploaded  */
    u32                   tex_src_offset;       /* guest RSX offset of atlas    */
    int                   tex_bound;            /* a texture is bound for draws */
    int                   tex_dirty;            /* re-upload needed this frame  */

    /* Real RSX vertex-program path: the captured VP is decompiled to HLSL and
     * used as the vertex shader, fed the raw float4 attrib0 + the vp_c[]
     * constant bank. This produces exact position + texcoord (vs. the frac
     * approximation). Used for the 2D/dbgfont quad draws. */
    ID3D12RootSignature*  vp_root_sig;          /* CBV(b0) + SRV table + sampler */
    ID3D12PipelineState*  pipeline_state_vp;    /* decompiled VS + atlas PS      */
    ID3D12PipelineState*  pipeline_state_vp_color; /* decompiled VS + colour PS (untextured 3D) */
    ID3D12Resource*       vp_vb;                /* raw float4 attrib0, per-frame */
    void*                 vp_vb_mapped;
    u32                   vp_vb_offset;
    ID3D12Resource*       vp_ib;                /* u32 indices of indexed VP draws, per-frame */
    void*                 vp_ib_mapped;
    u32                   vp_ib_offset;         /* in indices */
    ID3D12Resource*       vp_cb;                /* per-draw VP constant slots    */
    void*                 vp_cb_mapped;
    ID3D12Resource*       vp_fpcb;              /* per-draw FP texscale (b1)     */
    void*                 vp_fpcb_mapped;
    int                   vp_ready;             /* VS+PSO compiled ok            */
    u32                   vp_compiled_bytes;    /* ucode size when last compiled */
    ID3DBlob*             vp_vs_blob;           /* kept for guest-FP PSO builds  */
    u32                   vp_gen;               /* bumped per VP recompile       */
    int                   vp_uses_c03;          /* VS references vp_c[0..3]      */
    VPTexSlot             vp_tex[VP_TEX_SLOTS]; /* per-frame VP texture slots    */
    ID3D12Resource*       tex_ring;             /* texture upload ring, FRAME_COUNT parts */
    u8*                   tex_ring_ptr;         /* persistently mapped           */
    u64                   tex_ring_used[FRAME_COUNT];
    VPVSEntry             vp_vs[VP_VS_CACHE];   /* per-draw decompiled VS cache  */
    int                   vp_vs_n;
    VPFPEntry             vp_fp[VP_FP_CACHE];   /* guest-FP PSO cache            */
    int                   vp_fp_n;
    u32                   srv_inc;              /* CBV_SRV_UAV descriptor size   */
    /* VP path: latest texture bound per unit (t0-t15). */
    struct { u32 off, raw, w, h, fmt, ctrl1, mips, pitch; int cube; int set; u32 vol;
             u32 addr, filter, ctrl0, border; } cur_texs[16];
    /* Guest sampler states, one shader-visible descriptor each (samp_key[i]
     * describes descriptor i; 0 and 1 are the defaults for units with none). */
    ID3D12DescriptorHeap* samp_heap;
    u32                   samp_inc, samp_n;
    u32                   samp_key[2048][4];

    /* Render-to-texture: offscreen RT pool + their RTV heap. */
    OffRT                 off_rt[MAX_OFF_RTS];
    OffDS                 off_ds[MAX_OFF_DS];
    ID3D12DescriptorHeap* ds_heap;              /* one DSV per OffDS              */
    ID3D12RootSignature*  dsconv_rs;            /* depth -> guest colour bytes    */
    ID3D12PipelineState*  dsconv_pso;
    /* DRAW_ARRAYS batch merging (see d3d12_draw_arrays): the vertex index one
     * past the last batch, and whether the current BEGIN/END may still be
     * extended. */
    u32                   merge_first_end;
    int                   merge_prev_draw;
    ID3D12DescriptorHeap* rt_rtv_heap;          /* MAX_OFF_RTS RTVs (CPU only)   */

    /* Frame-parity double buffering for the per-draw upload streams (vp_vb
     * vertices, vp_cb constants, vp_fpcb texscales): records for frame N+1
     * are written while frame N's GPU work may still be reading -- writes go
     * to the other half. Toggled at the end of render_frame. */
    int                   vp_parity;

    /* Per-frame draw recording */
    int                   frame_recording; /* 1 if cmd list is open for recording */
    u32                   draw_count;      /* draws this frame */
    D3D12DrawRecord       draws[MAX_DRAWS];

    /* Pointer to current RSX state (set before draw calls) */
    const rsx_state*      current_rsx_state;

    /* Current frame state */
    float clear_color[4];  /* RGBA float */

    /* Stats */
    u64 frame_count;
    u64 last_fps_time;
    u32 fps;

    int initialized;
} D3D12State;

static D3D12State s_d3d;
/* Picture options (rsx_enhance.h; the passes are in rsx_d3d12_enhance.h). */
static rsx_enhance s_gfx = { .s4 = 4, .shadow4 = 4, .bloom = 1, .glare = 1, .dof = 1, .brightness = 1, .contrast = 1, .saturation = 1 };
/* RSX_ASPECT: a picture wider than the title's own. The title goes on drawing its 1280x720; the surfaces of that size are
 * made hw x hh on the host, hw being hh times the shape, so one of the title's pixels is hw / width host pixels across and
 * RSX_SCALE's s4 / 4 down. Such a surface carries GX_WIDE in its s4 (gx_len_x). The 3D camera is widened by the same
 * amount (ncaa_set_camera), which makes the picture a wider view and not a stretched one, and the title's 2D is pressed
 * back to its shape (wide_2d). With `on` 0 none of this runs.
 *   w, h  the shape asked for, 0 = the title's own (wide_shape)
 *   k     the title's shape divided by the picture's: 1 = off, 0.762 = 21:9
 * In a cache line of its own: read for every draw. */
#define GX_WIDE 0x100u
static _Alignas(64) struct { int on; u32 w, h; float k; u32 pad[12]; } s_wide = { 0, 0, 0, 1.0f, { 0 } };
static u32 gx_shown(void) { return s_wide.on ? s_gfx.s4 | GX_WIDE : s_gfx.s4; }      /* the display target's s4 */
static volatile LONG s_window_size;     /* the window's inside, width << 16 | height: set by its messages */
static void gx_window_size(u32* w, u32* h);
static int  gx_out_begin(DXGI_SWAP_CHAIN_DESC1* sc);
static int  gx_out_targets(void);
char g_rsx_title_base[128] = "ps3recomp";
static u32 s_dbg_last_draws = 0;
static u64 s_req_verts = 0, s_req_draws = 0, s_drop_draws = 0;
/* Raw bind offset of the duck's texture, identified by CONTENT (duck.tga is
 * overwhelmingly yellow, avg 243,191,23). VRAM offsets move between runs, so a
 * hard-coded offset in a filter silently matches nothing and the run looks like
 * "renders nothing" -- which cost real time. DRAW_KEEP_TEX=duck resolves here. */
/* Copy of the last completed frame, bound wherever a draw samples a
 * DISPLAY-SIZED texture. On RSX this title renders its reflection into a corner
 * of the render surface and then samples that surface as a texture; our backend
 * renders into a D3D backbuffer, so the guest memory behind that sampler is
 * never written and it reads empty -- which is why the water had no reflection.
 * Feeding it the previous frame costs one frame of latency, which for a water
 * reflection is not visible. */
static ID3D12Resource* s_screen_copy = NULL;
/* Sub-viewport render-to-texture. This title renders its reflection/refraction
 * pre-pass into a REGION of the same surface (vp 0,208 512x512 and 0,208
 * 1024x512, cmask=F) and then samples a texture of exactly that size. On
 * hardware the pass lands in the buffer that texture points at; our backend
 * renders into D3D resources, so that guest buffer is never written and every
 * fluid sampler reads zero. Capture each region into a matching resource and
 * bind it for samplers whose guest source is empty and whose size matches.
 *
 * SUBVP_RTT=1 to enable. OFF by default because it cannot be validated on this
 * title yet: the fluid draws that would consume these captures never rasterize
 * (see below), so binding them changes nothing observable. The capture and
 * binding themselves are confirmed working -- SUBVP_DBG shows the 512x512 and
 * 256x256 regions captured and handed to fp 0x5DB81/0x5EA81/0x5EF81/0x5E381. */
#define SUBVP_SLOTS 4
static struct { ID3D12Resource* res; u32 x, y, w, h; } s_subvp[SUBVP_SLOTS];
static int s_subvp_n = 0;

static void subvp_note(u32 x, u32 y, u32 w, u32 h)
{
    if (!w || !h || w > s_d3d.width || h > s_d3d.height) return;
    if (w == s_d3d.width && h == s_d3d.height) return;      /* full-screen pass */
    for (int i = 0; i < s_subvp_n; i++)
        if (s_subvp[i].w == w && s_subvp[i].h == h) { s_subvp[i].x = x; s_subvp[i].y = y; return; }
    if (s_subvp_n >= SUBVP_SLOTS) return;
    s_subvp[s_subvp_n].x = x; s_subvp[s_subvp_n].y = y;
    s_subvp[s_subvp_n].w = w; s_subvp[s_subvp_n].h = h;
    s_subvp[s_subvp_n].res = NULL;
    s_subvp_n++;
}

/* Copy each noted region out of the backbuffer. Called at the same moment as
 * screen_copy_capture -- after the reduced-viewport passes and before the
 * full-screen scene overwrites them. */
static void subvp_capture(u32 fi)
{
    static int en = -1;
    if (en < 0) { const char* e = getenv("SUBVP_RTT"); en = e ? atoi(e) : 0; }
    if (!en || !s_d3d.device || !s_subvp_n || gx_shown() != 4u) return;
    for (int i = 0; i < s_subvp_n; i++) {
        if (!s_subvp[i].res) {
            D3D12_HEAP_PROPERTIES hp = {0}; hp.Type = D3D12_HEAP_TYPE_DEFAULT;
            D3D12_RESOURCE_DESC td = {0};
            td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            td.Width = s_subvp[i].w; td.Height = s_subvp[i].h;
            td.DepthOrArraySize = 1; td.MipLevels = 1;
            td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.SampleDesc.Count = 1;
            td.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
            if (FAILED(s_d3d.device->lpVtbl->CreateCommittedResource(
                    s_d3d.device, &hp, D3D12_HEAP_FLAG_NONE, &td,
                    D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, NULL,
                    &IID_ID3D12Resource, (void**)&s_subvp[i].res)))
                { s_subvp[i].res = NULL; continue; }
        }
        D3D12_RESOURCE_BARRIER bb[2] = {0};
        bb[0].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        bb[0].Transition.pResource   = s_d3d.render_targets[fi];
        bb[0].Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
        bb[0].Transition.StateAfter  = D3D12_RESOURCE_STATE_COPY_SOURCE;
        bb[0].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        bb[1] = bb[0];
        bb[1].Transition.pResource   = s_subvp[i].res;
        bb[1].Transition.StateBefore = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        bb[1].Transition.StateAfter  = D3D12_RESOURCE_STATE_COPY_DEST;
        s_d3d.cmd_list->lpVtbl->ResourceBarrier(s_d3d.cmd_list, 2, bb);

        D3D12_TEXTURE_COPY_LOCATION dstl = {0}, srcl = {0};
        dstl.pResource = s_subvp[i].res;
        dstl.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; dstl.SubresourceIndex = 0;
        srcl.pResource = s_d3d.render_targets[fi];
        srcl.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; srcl.SubresourceIndex = 0;
        D3D12_BOX box; box.left = s_subvp[i].x; box.top = s_subvp[i].y;
        box.front = 0; box.right = s_subvp[i].x + s_subvp[i].w;
        box.bottom = s_subvp[i].y + s_subvp[i].h; box.back = 1;
        if (box.right > s_d3d.width)  box.right  = s_d3d.width;
        if (box.bottom > s_d3d.height) box.bottom = s_d3d.height;
        s_d3d.cmd_list->lpVtbl->CopyTextureRegion(s_d3d.cmd_list, &dstl, 0, 0, 0, &srcl, &box);

        bb[0].Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
        bb[0].Transition.StateAfter  = D3D12_RESOURCE_STATE_RENDER_TARGET;
        bb[1].Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
        bb[1].Transition.StateAfter  = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        s_d3d.cmd_list->lpVtbl->ResourceBarrier(s_d3d.cmd_list, 2, bb);
        { static int _n = 0; if (getenv("SUBVP_DBG") && PS3_LOG_FIRST(_n, 8))
            fprintf(stderr, "[SUBVP] captured %ux%u from (%u,%u)%c",
                    s_subvp[i].w, s_subvp[i].h, s_subvp[i].x, s_subvp[i].y, 10); }
    }
}
static void screen_copy_capture(u32 fi);   /* fwd */
static int  s_sc_dump_pending = 0;
static u32 s_duck_raw = 0;   /* as BOUND (what draw records carry) */
static u32 s_duck_off = 0;   /* as RESOLVED (what the uploader sees)   */
/* PERF=1: where a frame's CPU time actually goes. Guessing at this is how you
 * spend an afternoon optimising the wrong loop. */
static double s_perf_tex = 0.0, s_perf_frame = 0.0, s_perf_vtx = 0.0, s_perf_rf = 0.0;
static double s_perf_gpu = 0.0, s_perf_pre = 0.0, s_perf_srv = 0.0, s_perf_pso = 0.0;
static int s_perf_pso_calls = 0, s_perf_pso_miss = 0, s_perf_pso_hashbytes = 0;
static u64    s_perf_nverts = 0;
static u64    s_perf_texbytes = 0;
static int    s_perf_ntex = 0;
static double s_wt_start, s_wt_present, s_wt_mtnf, s_wt_total, s_wt_rf0; static unsigned s_wt_n, s_wt_mf;
static double perf_now(void)
{
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f); QueryPerformanceCounter(&c);
    return (double)c.QuadPart / (double)f.QuadPart;
}
/* Shader compile statistics (always on, printed every 64 compiles): which
 * stage's D3DCompile dominates a frame, and how often the PS blob cache hits. */
static unsigned s_sc_vs_n, s_sc_ps_n, s_sc_ps_hit; static double s_sc_vs_t, s_sc_ps_t;
static SRWLOCK s_sc_lock = SRWLOCK_INIT;   /* these, and used.txt: shaders are compiled on several threads */
/* Hash index over the guest-FP PSO cache (s_d3d.vp_fp): entry index + 1, 0 = empty.
 * The cache used to be searched linearly, which capped it at a few thousand
 * entries; NCAA 14's in-game working set is far larger, and at 4096 with FIFO
 * eviction 1.2M draws in a run missed and re-created their pipeline. */
#define FP_IDX_N 262144u
static int s_fp_idx[FP_IDX_N];
static u32 fp_hash_entry(const VPFPEntry* e)
{
    const u64 v[13] = { e->ucode_hash, (u64)(u32)e->vs_idx, e->vs_hash, e->gen, e->blend, (u64)(u32)e->nrt,
                        e->rtfmt, e->ctrl, e->cmask, e->cull, e->cube_mask, e->zs, e->unnorm_mask };
    u64 h = 1469598103934665603ull;
    for (int i = 0; i < 13; i++) { h ^= v[i]; h *= 1099511628211ull; h ^= h >> 29; }
    for (int i = 0; i < 16; i++) { h ^= e->gamma[i]; h *= 1099511628211ull; h ^= e->expand[i]; h *= 1099511628211ull; }
    return (u32)(h ^ (h >> 32));
}
static void fp_idx_add(int i)
{
    u32 sl = fp_hash_entry(&s_d3d.vp_fp[i]) & (FP_IDX_N - 1);
    while (s_fp_idx[sl]) sl = (sl + 1) & (FP_IDX_N - 1);
    s_fp_idx[sl] = i + 1;
}
static void fp_idx_rebuild(void)
{
    memset(s_fp_idx, 0, sizeof s_fp_idx);
    for (int i = 0; i < s_d3d.vp_fp_n; i++) fp_idx_add(i);
}

/* Rewrite a decompiled fragment program into a shape fxc compiles quickly.
 * The decompiler declares the RSX register file as two indexable arrays
 * (float4 r[48], h[48]); fxc treats those as indexable temps and its loop
 * analysis over them is pathological: NCAA 14's relief/parallax materials (13
 * sequential [loop]s of up to 255 iterations, each sampling a texture) took
 * 40-60 s EACH to compile, blocking the drain for minutes. When every index is
 * a literal, plain variables (r_0..r_47, h_0..h_47) plus [fastopt] on the loops
 * compile ~7x faster, with the same semantics. Returns 1 and fills `out` when
 * it rewrote; 0 (leave the source alone) when an index is not a literal or the
 * output would not fit. FP_NO_SIMPLIFY=1 disables it. */
static int fp_hlsl_simplify(const char* in, char* out, size_t cap)
{
    static int off = -1;
    if (off < 0) off = getenv("FP_NO_SIMPLIFY") ? 1 : 0;
    if (off) return 0;
    static const char decl[] = "float4 r[48]; float4 h[48];";
    static const char init[] = "[unroll] for (int _i = 0; _i < 48; _i++) { r[_i] = (float4)0; h[_i] = (float4)0; }";
    static const char loop[] = "[loop]";
    if (!strstr(in, decl)) return 0;
    size_t o = 0;
#define FPS_PUT(str, n) do { size_t _n = (n); if (o + _n + 1 >= cap) return 0; memcpy(out + o, (str), _n); o += _n; } while (0)
    for (const char* p = in; *p; ) {
        if (!strncmp(p, decl, sizeof decl - 1)) {
            char buf[64];
            for (int i = 0; i < 48; i++) {
                int n = snprintf(buf, sizeof buf, "float4 r_%d = (float4)0, h_%d = (float4)0; ", i, i);
                FPS_PUT(buf, (size_t)n);
            }
            p += sizeof decl - 1; continue;
        }
        if (!strncmp(p, init, sizeof init - 1)) { p += sizeof init - 1; continue; }
        if (!strncmp(p, loop, sizeof loop - 1)) { FPS_PUT("[fastopt] [loop]", 16); p += sizeof loop - 1; continue; }
        if ((*p == 'r' || *p == 'h') && p[1] == '[' &&
            (p == in || !(isalnum((unsigned char)p[-1]) || p[-1] == '_'))) {
            const char* q = p + 2; int v = 0, nd = 0;
            while (*q >= '0' && *q <= '9' && nd < 3) { v = v * 10 + (*q - '0'); q++; nd++; }
            if (!nd || *q != ']' || v >= 48) return 0;   /* dynamic index: leave it */
            char buf[16]; int n = snprintf(buf, sizeof buf, "%c_%d", *p, v);
            FPS_PUT(buf, (size_t)n);
            p = q + 1; continue;
        }
        FPS_PUT(p, 1); p++;
    }
#undef FPS_PUT
    out[o] = 0;
    /* FP_LOOP_CAP=<n> (default 64, 0 = off; 2 digits max): bound the RSX
     * LOOP/REP counts. NCAA 14's relief materials run 13 loops of up to 255
     * iterations, each fetching a texture, and normally break after ~11 when
     * their step constant is right. Whenever it reads 0, one full-screen draw
     * is ~3,300 fetches per pixel, outlives the 2 s GPU timeout and removes
     * the device -- every later pipeline then fails and frames crawl. */
    { static int cap = -1;
      if (cap < 0) { const char* e = getenv("FP_LOOP_CAP"); cap = e ? atoi(e) : 64; if (cap > 99) cap = 99; }
      if (cap > 0) {
          for (char* q = out; (q = strstr(q, " < 255;")) != NULL; q += 7) {
              const char* b = q;               /* must follow "_l<digits>" */
              while (b > out && b[-1] >= '0' && b[-1] <= '9') b--;
              if (b - out < 2 || b[-1] != 'l' || b[-2] != '_') continue;
              char num[4]; snprintf(num, sizeof num, "%3d", cap);
              memcpy(q + 3, num, 3);           /* " < 255;" -> " <  64;" */
          }
      } }
    return 1;
}

/* RSX_FP_CACHE_DIR=<dir>: compiled guest pixel shaders on disk, keyed by the
 * 64-bit FNV and length of the generated HLSL (and the rewrite version), so a
 * later run skips D3DCompile entirely. */
/* <dir>/used.txt names the shaders earlier runs needed. A thread reads those
 * files once at the start, so that Windows has them in memory: the first use of
 * one waited for the disk in the middle of a frame, 13 of them for 49 ms when
 * NCAA 14 cut to a new scene. The list is only a hint. It is bounded, and a
 * name in it whose file is gone is skipped. SHADER_READ_AHEAD=0 turns it off. */
enum { SHADER_USED_N = 16384 };   /* power of two; holds half that many names */
static u64 s_used[SHADER_USED_N]; static u32 s_used_n;
static int shader_used_add(u64 key)
{
    if (!key) key = 1;
    u32 i = (u32)(key ^ (key >> 32)) & (SHADER_USED_N - 1);
    for (; s_used[i]; i = (i + 1) & (SHADER_USED_N - 1)) if (s_used[i] == key) return 0;
    if (s_used_n >= SHADER_USED_N / 2) return 0;
    s_used[i] = key; s_used_n++;
    return 1;
}
static DWORD WINAPI shader_read_ahead(LPVOID arg)
{
    const char* dir = (const char*)arg;
    char pth[700], line[128]; static char buf[1 << 16];
    unsigned n = 0; double t = 0; LARGE_INTEGER f, a, b;
    QueryPerformanceFrequency(&f); QueryPerformanceCounter(&a);
    snprintf(pth, sizeof pth, "%s/used.txt", dir);
    FILE* l = fopen(pth, "r"); if (!l) return 0;
    while (fgets(line, sizeof line, l)) {
        line[strcspn(line, "\r\n")] = 0;
        if (!line[0] || strpbrk(line, "/\\:")) continue;
        snprintf(pth, sizeof pth, "%s/%s", dir, line);
        FILE* c = fopen(pth, "rb"); if (!c) continue;
        while (fread(buf, 1, sizeof buf, c) == sizeof buf) {}
        fclose(c); n++;
    }
    fclose(l); QueryPerformanceCounter(&b); t = (double)(b.QuadPart - a.QuadPart) / (double)f.QuadPart;
    fprintf(stderr, "[SHADERSTAT] read %u shaders ahead in %.1f s\n", n, t);
    return 0;
}
static FILE* shader_used_open(const char* dir)
{
    const char* e = getenv("SHADER_READ_AHEAD");
    if (e && e[0] == '0') return NULL;
    char pth[600], line[128]; snprintf(pth, sizeof pth, "%s/used.txt", dir);
    FILE* f = fopen(pth, "r");
    if (f) {
        while (fgets(line, sizeof line, f)) {
            unsigned long long h; if (sscanf(line, "%*3[a-z0-9]_%llX_", &h) == 1) shader_used_add(h); }
        fclose(f);
        HANDLE t = CreateThread(NULL, 0, shader_read_ahead, (LPVOID)dir, 0, NULL);
        if (t) { SetThreadPriority(t, THREAD_PRIORITY_BELOW_NORMAL); CloseHandle(t); }
    }
    return fopen(pth, "a");
}
/* This one was needed, from the disk or compiled. */
static void shader_used(const char* dir, const char* kind, u64 h, size_t len)
{
    static FILE* f; static int init = 0;
    AcquireSRWLockExclusive(&s_sc_lock);
    if (!init) { init = 1; f = shader_used_open(dir); }
    if (f && shader_used_add(h)) { fprintf(f, "%s_%016llX_%zu.cso\n", kind, (unsigned long long)h, len); fflush(f); }
    ReleaseSRWLockExclusive(&s_sc_lock);
}
static ID3DBlob* fp_disk_load_k(const char* kind, u64 h, size_t len)
{
    static const char* dir = (const char*)1;
    if (dir == (const char*)1) dir = getenv("RSX_FP_CACHE_DIR");
    if (!dir || !*dir) return NULL;
    shader_used(dir, kind, h, len);
    char pth[600]; snprintf(pth, sizeof pth, "%s/%s_%016llX_%zu.cso", dir, kind, (unsigned long long)h, len);
    FILE* f = fopen(pth, "rb"); if (!f) return NULL;
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    ID3DBlob* b = NULL;
    if (n > 0 && SUCCEEDED(D3DCreateBlob((SIZE_T)n, &b)) &&
        fread(b->lpVtbl->GetBufferPointer(b), 1, (size_t)n, f) != (size_t)n) { b->lpVtbl->Release(b); b = NULL; }
    fclose(f);
    return b;
}
static void fp_disk_store_k(const char* kind, u64 h, size_t len, ID3DBlob* b)
{
    static const char* dir = (const char*)1;
    if (dir == (const char*)1) { dir = getenv("RSX_FP_CACHE_DIR"); if (dir && *dir) CreateDirectoryA(dir, NULL); }
    if (!dir || !*dir || !b) return;
    char pth[600], tmp[620]; snprintf(pth, sizeof pth, "%s/%s_%016llX_%zu.cso", dir, kind, (unsigned long long)h, len);
    snprintf(tmp, sizeof tmp, "%s.tmp", pth);
    FILE* f = fopen(tmp, "wb"); if (!f) return;
    size_t n = b->lpVtbl->GetBufferSize(b);
    int ok = fwrite(b->lpVtbl->GetBufferPointer(b), 1, n, f) == n;
    fclose(f);
    if (ok) MoveFileExA(tmp, pth, MOVEFILE_REPLACE_EXISTING); else DeleteFileA(tmp);
}

static double s_sc_cpu;   /* thread CPU seconds spent in PS compiles */
static double sc_cpu(void) { FILETIME a, b, k, u; GetThreadTimes(GetCurrentThread(), &a, &b, &k, &u);
    return ((double)(((unsigned long long)k.dwHighDateTime << 32) | k.dwLowDateTime) +
            (double)(((unsigned long long)u.dwHighDateTime << 32) | u.dwLowDateTime)) * 1e-7; }
static double sc_now(void) { LARGE_INTEGER f, c; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&c); return (double)c.QuadPart / (double)f.QuadPart; }
static void sc_report(void)
{
    if (((s_sc_vs_n + s_sc_ps_n) & 63u) == 0)
        fprintf(stderr, "[SHADERSTAT] vs %u compiles %.1fs | ps %u compiles %.1fs (cpu %.1fs), %u blob hits | tid %lu prio %d%c",
                s_sc_vs_n, s_sc_vs_t, s_sc_ps_n, s_sc_ps_t, s_sc_cpu, s_sc_ps_hit,
                (unsigned long)GetCurrentThreadId(), GetThreadPriority(GetCurrentThread()), 10);
}
static int perf_on(void)
{
    static int v = -1;
    if (v < 0) { const char* e = getenv("PERF"); v = e ? atoi(e) : 0; }
    return v;
}
/* Debug switches read on every draw, quad or bind go through this: getenv
 * takes the CRT environment lock and scans every variable, and a dozen of
 * them per draw was a quarter of God of War HD's drain-thread time (ucrtbase
 * in PS3_SAMPLE_DRAIN). Read once, like the switches that already cache. */
static int env_on(const char* name, int* cache)
{
    if (*cache < 0) *cache = getenv(name) ? 1 : 0;
    return *cache;
}
static int s_env_noalphatest = -1, s_env_vp_nofixproj = -1, s_env_vp_fixproj = -1,
           s_env_vp_attrs = -1, s_env_vtx_dump = -1, s_env_movie_bind = -1, s_env_blenddbg = -1;
/* The switches whose VALUE is read, not just their presence, need the string
 * back rather than a flag. The cache starts at (char*)1, which getenv never
 * returns, so a switch that is genuinely unset is still only looked up once. */
static const char* env_str(const char* name, const char** cache)
{
    if (*cache == (const char*)1) *cache = getenv(name);
    return *cache;
}
static const char *s_env_rtt_dump = (const char*)1, *s_env_rtt_pass = (const char*)1,
                  *s_env_rtt_savert = (const char*)1, *s_env_mempeek = (const char*)1,
                  *s_env_rsx_cap = (const char*)1, *s_env_texfmtdbg = (const char*)1;
static void vp_sampler_defaults(void);
static u32 ui_guest_hash(u32 ea, u32 bytes);
/* RENDERDOC_DLL=<path to renderdoc.dll>: load RenderDoc's capture layer before
 * the device exists, and after each CELLMARK_DUMP capture the next frame that
 * carries at least CELLMARK_DUMP_MINDRAWS draws, up to RENDERDOC_MAX captures
 * (default 2), as RENDERDOC_DIR/gcm_*.rdc (default directory "rdoc"). The
 * in-application API is a table of function pointers (renderdoc_app.h,
 * RENDERDOC_API_1_6_0); only the slots used here are named. */
typedef int (__cdecl* rdoc_get_api_fn)(int version, void** out);
static void** s_rdoc;
static int    s_rdoc_pending, s_rdoc_active, s_rdoc_done, s_rdoc_max;
enum { RDOC_SET_CAPTURE_PATH = 11, RDOC_START_FRAME = 19, RDOC_END_FRAME = 21 };

static void rdoc_load(void)
{
    const char* dll = getenv("RENDERDOC_DLL");
    if (!dll || !*dll) return;
    HMODULE m = LoadLibraryA(dll);
    rdoc_get_api_fn get = m ? (rdoc_get_api_fn)(void*)GetProcAddress(m, "RENDERDOC_GetAPI") : NULL;
    void* api = NULL;
    if (!get || !get(10600, &api) || !api) {
        printf("[rdoc] cannot load RenderDoc from %s%c", dll, 10);
        return;
    }
    s_rdoc = (void**)api;
    const char* dir = getenv("RENDERDOC_DIR");
    char tmpl[512];
    snprintf(tmpl, sizeof tmpl, "%s/gcm", dir && *dir ? dir : "rdoc");
    ((void (__cdecl*)(const char*))s_rdoc[RDOC_SET_CAPTURE_PATH])(tmpl);
    const char* mx = getenv("RENDERDOC_MAX");
    s_rdoc_max = mx ? atoi(mx) : 2;
    printf("[rdoc] RenderDoc loaded; up to %d captures as %s_*.rdc%c", s_rdoc_max, tmpl, 10);
}

static int s_present_this_frame;   /* defined below; mid-frame flushes are not captured */
static int s_had_midflush;         /* a mid-frame flush ran since the last present */
static unsigned s_midflush_total;  /* mid-frame flushes so far (RD_MIN_FLUSHES) */
static void rdoc_frame_begin(u32 draws)
{
    if (!s_present_this_frame) return;
    /* RD_AFTER_FLUSH=1: only capture a presented batch that follows a mid-frame
     * flush (NCAA 14: only in-game frames are that large). */
    { static int af = -1; if (af < 0) af = getenv("RD_AFTER_FLUSH") ? 1 : 0;
      if (af && !s_had_midflush) return;
      /* RD_MIN_FLUSHES=N: and only once N mid-frame flushes have happened (skip
       * the first in-game frames, e.g. the loading overlay). */
      static int mf = -1; if (mf < 0) { const char* e = getenv("RD_MIN_FLUSHES"); mf = e ? atoi(e) : 0; }
      if ((int)s_midflush_total < mf) return;
      /* RD_MIN_SEC=N: and only N seconds after the first presented batch. */
      static int ms = -1; static ULONGLONG t0 = 0;
      if (ms < 0) { const char* e = getenv("RD_MIN_SEC"); ms = e ? atoi(e) : 0; }
      if (!t0) t0 = GetTickCount64();
      if (ms && GetTickCount64() - t0 < (ULONGLONG)ms * 1000ull) return; }
    static int mind = -1;
    if (mind < 0) { const char* e = getenv("CELLMARK_DUMP_MINDRAWS"); mind = e ? atoi(e) : 0; }
    if (!s_rdoc || !s_rdoc_pending || draws < (u32)mind) return;
    ((void (__cdecl*)(void*, void*))s_rdoc[RDOC_START_FRAME])(NULL, NULL);
    s_rdoc_pending = 0;
    s_rdoc_active = 1;
}

static void rdoc_frame_end(void)
{
    if (!s_rdoc_active) return;
    const u32 ok = ((u32 (__cdecl*)(void*, void*))s_rdoc[RDOC_END_FRAME])(NULL, NULL);
    s_rdoc_active = 0;
    s_rdoc_done++;
    printf("[rdoc] capture %d %s%c", s_rdoc_done, ok ? "written" : "FAILED", 10);
}

/* While RenderDoc is loaded, name a D3D12 object after the guest data it holds
 * (texture offset and format, render-target offset, fragment program), so a
 * capture reads in guest terms. */
static void rdoc_name(ID3D12Object* o, const char* fmt, ...)
{
    if (!s_rdoc || !o) return;
    char s[160];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(s, sizeof s, fmt, ap);
    va_end(ap);
    WCHAR w[160];
    MultiByteToWideChar(CP_ACP, 0, s, -1, w, 160);
    o->lpVtbl->SetName(o, w);
}

static void rdoc_request(void)
{
    if (s_rdoc && !s_rdoc_pending && !s_rdoc_active && s_rdoc_done < s_rdoc_max) s_rdoc_pending = 1;
}


/* DBG_LOCK: running clip-space centroid of the tracked mesh (RSX_DBG_VTX's
 * texture), so the debug camera can follow it. The ducks are driven by the
 * physics sim and drift every frame, so a fixed DBG_CENTER loses them as soon
 * as the magnification is high enough to make one recognisable. */
static float s_lock_x = 0.0f, s_lock_y = 0.0f;
static int   s_lock_valid = 0;
/* Accumulated over one frame, published at the frame boundary. Averaging as the
 * frame is recorded makes the aim wander while it is being used, which at high
 * magnification walks the target off-screen entirely. */
static double s_lock_sx = 0.0, s_lock_sy = 0.0;
static u32    s_lock_n  = 0;

/* ---------------------------------------------------------------------------
 * Win32 window
 * -----------------------------------------------------------------------*/

/* A borderless window over the whole of the display the window is on, and back: on = 1, 0, or -1 for the other one. The
 * window's messages tell the output pass its new size (s_window_size, gx_out_resize), which fits the picture into it.
 * Without an output pass (no picture option set) the swap chain keeps the title's size and Windows stretches it. */
static int s_full;
static void window_fullscreen(HWND hwnd, int on)
{
    static WINDOWPLACEMENT was; static LONG style;
    if (on < 0) on = !s_full;
    if (on == s_full) return;
    if (on) {
        MONITORINFO mi; memset(&mi, 0, sizeof mi); mi.cbSize = sizeof mi;
        was.length = sizeof was;
        if (!GetWindowPlacement(hwnd, &was) || !GetMonitorInfoA(MonitorFromWindow(hwnd, MONITOR_DEFAULTTOPRIMARY), &mi)) return;
        style = GetWindowLongA(hwnd, GWL_STYLE);
        s_full = 1;
        SetWindowLongA(hwnd, GWL_STYLE, (style & ~(LONG)WS_OVERLAPPEDWINDOW) | (LONG)WS_POPUP);
        SetWindowPos(hwnd, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left,
                     mi.rcMonitor.bottom - mi.rcMonitor.top, SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    } else {
        s_full = 0;
        SetWindowLongA(hwnd, GWL_STYLE, style);
        SetWindowPlacement(hwnd, &was);
        SetWindowPos(hwnd, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    }
}

#define WM_GX_FULLSCREEN (WM_APP + 1)       /* rsx_d3d12_backend_option, from another thread: wp = 1 or 0 */
static LRESULT CALLBACK d3d12_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_GX_FULLSCREEN: window_fullscreen(hwnd, wp != 0); return 0;
    case WM_SYSKEYDOWN:      /* Alt+Enter: between a window and the whole display */
        if (wp == VK_RETURN && (lp & (1 << 29)) && !(lp & (1 << 30))) { window_fullscreen(hwnd, -1); return 0; }
        break;
    case WM_SYSCHAR:         /* and no beep for it */
        if (wp == VK_RETURN) return 0;
        break;
    case WM_SETCURSOR:
        if (s_full && LOWORD(lp) == HTCLIENT) { SetCursor(NULL); return TRUE; }
        break;
    case WM_CLOSE:
        s_d3d.window_closed = 1;
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    case WM_SIZE:
        if (wp != SIZE_MINIMIZED) InterlockedExchange(&s_window_size, (LONG)((u32)LOWORD(lp) << 16 | HIWORD(lp)));
        break;
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE && !ps3_ui_open) {       /* a question of the system is on screen: Esc is its "back" */
            s_d3d.window_closed = 1;
            DestroyWindow(hwnd);
        }
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

static HWND create_window(u32 width, u32 height, const char* title)
{
    WNDCLASSEXA wc = {0};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = d3d12_wndproc;
    wc.hInstance = GetModuleHandle(NULL);
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.lpszClassName = "ps3recomp_d3d12";
    RegisterClassExA(&wc);

    gx_window_size(&width, &height);
    RECT wr = {0, 0, (LONG)width, (LONG)height};
    AdjustWindowRect(&wr, WS_OVERLAPPEDWINDOW, FALSE);

    /* Keep the display awake (see rsx_null_backend.c). */
    SetThreadExecutionState(ES_CONTINUOUS | ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED);
    HWND hw = CreateWindowExA(
        0, "ps3recomp_d3d12",
        title ? title : "ps3recomp (D3D12)",
        WS_OVERLAPPEDWINDOW | WS_VISIBLE,
        CW_USEDEFAULT, CW_USEDEFAULT,
        wr.right - wr.left, wr.bottom - wr.top,
        NULL, NULL, GetModuleHandle(NULL), NULL);
    if (hw && s_gfx.fullscreen) window_fullscreen(hw, 1);       /* RSX_FULLSCREEN */
    return hw;
}

/* ---------------------------------------------------------------------------
 * D3D12 initialization
 * -----------------------------------------------------------------------*/

/* D3D12_VSYNC=0: present without waiting for the vblank, for measuring a title
 * past the display's rate. Read once. */
static int d3d12_vsync_off(void)
{
    static int off = -1;
    if (off < 0) { const char* e = getenv("D3D12_VSYNC"); off = e && *e == '0'; }
    return off;
}

static void tm_start(void);       /* rsx_d3d12_texmem.h */
static void rec_start(void);      /* rsx_d3d12_recorder.h */
static int init_d3d12(u32 width, u32 height)
{
    HRESULT hr;

    /* Enable debug layer in debug builds */
    /* Debug layer: on in debug builds, or in any build when D3D12_DBG is set
     * (so a Release run can capture exact PSO/validation errors). */
    if (
#ifdef NDEBUG
        getenv("D3D12_DBG")
#else
        !getenv("D3D12_NO_DBG") /* D3D12_NO_DBG=1 disables the debug layer in debug builds */
#endif
    ) {
        ID3D12Debug* debug_controller = NULL;
        hr = D3D12GetDebugInterface(&IID_ID3D12Debug, (void**)&debug_controller);
        if (SUCCEEDED(hr) && debug_controller) {
            debug_controller->lpVtbl->EnableDebugLayer(debug_controller);
            debug_controller->lpVtbl->Release(debug_controller);
            printf("[D3D12] Debug layer enabled\n");
        } else {
            printf("[D3D12] Debug layer requested but unavailable (0x%08lX) -- "
                   "install 'Graphics Tools' optional feature\n", hr);
        }
    }

    rdoc_load();   /* before the factory and device: RenderDoc hooks their creation */

    /* Create DXGI factory */
    IDXGIFactory4* factory = NULL;
    hr = CreateDXGIFactory1(&IID_IDXGIFactory4, (void**)&factory);
    if (FAILED(hr)) {
        printf("[D3D12] ERROR: CreateDXGIFactory1 failed (0x%08lX)\n", hr);
        return -1;
    }

    /* Create D3D12 device: the high-performance (discrete) adapter first, as
     * a NULL adapter usually lands on the integrated GPU of a dual-GPU laptop;
     * then the default adapter; then WARP (rsx_d3d12_device.h). Set
     * CELLMARK_IGPU to order the low-power one first (for A/B testing a
     * suspected iGPU-driver stall). */
    if (rsx_d3d12_create_device(factory, &s_d3d.device, "d3d12 backend",
                                getenv("CELLMARK_IGPU")
                                    ? DXGI_GPU_PREFERENCE_MINIMUM_POWER
                                    : DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE) < 0) {
        factory->lpVtbl->Release(factory);
        return -1;
    }

    /* Create command queue */
    D3D12_COMMAND_QUEUE_DESC queue_desc = {0};
    queue_desc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    hr = s_d3d.device->lpVtbl->CreateCommandQueue(
        s_d3d.device, &queue_desc, &IID_ID3D12CommandQueue, (void**)&s_d3d.cmd_queue);
    if (FAILED(hr)) {
        printf("[D3D12] ERROR: CreateCommandQueue failed\n");
        factory->lpVtbl->Release(factory);
        return -1;
    }

    /* Create swap chain */
    DXGI_SWAP_CHAIN_DESC1 sc_desc = {0};
    sc_desc.Width = width;
    sc_desc.Height = height;
    sc_desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sc_desc.SampleDesc.Count = 1;
    sc_desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sc_desc.BufferCount = FRAME_COUNT;
    bt_begin();
    sc_desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    /* D3D12_VSYNC=0 presents with a sync interval of 0, but a windowed
     * flip-model swap chain still waits for the compositor, which runs at the
     * display's rate, unless it allows tearing. So allow it where DXGI can. */
    if (d3d12_vsync_off() || s_bt_on) {
        IDXGIFactory5* factory5 = NULL;
        BOOL tear = FALSE;
        if (SUCCEEDED(factory->lpVtbl->QueryInterface(
                factory, &IID_IDXGIFactory5, (void**)&factory5))) {
            if (FAILED(factory5->lpVtbl->CheckFeatureSupport(
                    factory5, DXGI_FEATURE_PRESENT_ALLOW_TEARING, &tear, sizeof tear)))
                tear = FALSE;
            factory5->lpVtbl->Release(factory5);
        }
        s_d3d.tearing = tear ? 1 : 0;
        if (tear) sc_desc.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING;
        if (d3d12_vsync_off()) printf("[D3D12] D3D12_VSYNC=0: tearing %s\n", tear ? "allowed" : "not supported");
    }

    if (s_bt_on) { sc_desc.BufferCount = BT_BUFFERS; sc_desc.Flags |= DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT; }
    const int own_target = gx_out_begin(&sc_desc);
    if (s_bt_on && !own_target) { s_bt_on = 0; sc_desc.BufferCount = FRAME_COUNT; sc_desc.Flags &= ~(UINT)DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT; }
    IDXGISwapChain1* swap_chain1 = NULL;
    hr = factory->lpVtbl->CreateSwapChainForHwnd(
        factory, (IUnknown*)s_d3d.cmd_queue,
        s_d3d.hwnd, &sc_desc, NULL, NULL, &swap_chain1);
    if (FAILED(hr)) {
        printf("[D3D12] ERROR: CreateSwapChainForHwnd failed (0x%08lX)\n", hr);
        factory->lpVtbl->Release(factory);
        return -1;
    }

    /* Disable Alt+Enter fullscreen toggle */
    factory->lpVtbl->MakeWindowAssociation(factory, s_d3d.hwnd, DXGI_MWA_NO_ALT_ENTER);
    factory->lpVtbl->Release(factory);

    /* Query SwapChain3 interface */
    hr = swap_chain1->lpVtbl->QueryInterface(
        swap_chain1, &IID_IDXGISwapChain3, (void**)&s_d3d.swap_chain);
    swap_chain1->lpVtbl->Release(swap_chain1);
    if (FAILED(hr)) {
        printf("[D3D12] ERROR: QueryInterface for SwapChain3 failed\n");
        return -1;
    }

    s_d3d.frame_index = s_bt_on ? 0 : s_d3d.swap_chain->lpVtbl->GetCurrentBackBufferIndex(s_d3d.swap_chain);

    /* Create RTV descriptor heap */
    D3D12_DESCRIPTOR_HEAP_DESC rtv_heap_desc = {0};
    rtv_heap_desc.NumDescriptors = FRAME_COUNT;
    rtv_heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    hr = s_d3d.device->lpVtbl->CreateDescriptorHeap(
        s_d3d.device, &rtv_heap_desc, &IID_ID3D12DescriptorHeap, (void**)&s_d3d.rtv_heap);
    if (FAILED(hr)) return -1;

    s_d3d.rtv_descriptor_size = s_d3d.device->lpVtbl->GetDescriptorHandleIncrementSize(
        s_d3d.device, D3D12_DESCRIPTOR_HEAP_TYPE_RTV);

    /* Create RTVs for each frame */
    D3D12_CPU_DESCRIPTOR_HANDLE rtv_handle;
    s_d3d.rtv_heap->lpVtbl->GetCPUDescriptorHandleForHeapStart(s_d3d.rtv_heap, &rtv_handle);

    if (own_target && !gx_out_targets()) return -1;
    for (u32 i = 0; i < FRAME_COUNT; i++) {
        if (!own_target) hr = s_d3d.swap_chain->lpVtbl->GetBuffer(
            s_d3d.swap_chain, i, &IID_ID3D12Resource, (void**)&s_d3d.render_targets[i]);
        if (FAILED(hr)) return -1;

        s_d3d.device->lpVtbl->CreateRenderTargetView(
            s_d3d.device, s_d3d.render_targets[i], NULL, rtv_handle);
        rtv_handle.ptr += s_d3d.rtv_descriptor_size;
    }

    /* ---------------------------------------------------------------
     * Depth/stencil buffer
     * 24-bit depth + 8-bit stencil (DXGI_FORMAT_D24_UNORM_S8_UINT).
     * One shared depth texture across both frames — RSX games on PS3
     * typically use a single zeta surface.
     * ---------------------------------------------------------------*/
    {
        D3D12_DESCRIPTOR_HEAP_DESC dsv_heap_desc = {0};
        dsv_heap_desc.NumDescriptors = 1;
        dsv_heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
        hr = s_d3d.device->lpVtbl->CreateDescriptorHeap(
            s_d3d.device, &dsv_heap_desc, &IID_ID3D12DescriptorHeap,
            (void**)&s_d3d.dsv_heap);
        if (FAILED(hr)) {
            printf("[D3D12] DSV heap creation failed\n");
            return -1;
        }

        D3D12_HEAP_PROPERTIES heap_props = {0};
        heap_props.Type = D3D12_HEAP_TYPE_DEFAULT;

        D3D12_RESOURCE_DESC depth_desc = {0};
        depth_desc.Dimension          = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        /* Sized to cover the LARGEST render target, not just the window:
         * D3D12 clips rasterization to the smallest bound attachment, and
         * this DSV is shared by every pass -- with a window-sized depth
         * buffer, draws into larger offscreen RTs (wave's 1920x1080 input
         * image) were silently cropped to the window rect. */
        depth_desc.Width              = s_d3d.hw > 2048 ? s_d3d.hw : 2048;
        depth_desc.Height             = s_d3d.hh > 2048 ? s_d3d.hh : 2048;
        depth_desc.DepthOrArraySize   = 1;
        depth_desc.MipLevels          = 1;
        depth_desc.Format             = DXGI_FORMAT_D24_UNORM_S8_UINT;
        depth_desc.SampleDesc.Count   = 1;
        depth_desc.Layout             = D3D12_TEXTURE_LAYOUT_UNKNOWN;
        depth_desc.Flags              = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;

        D3D12_CLEAR_VALUE depth_clear = {0};
        depth_clear.Format                       = DXGI_FORMAT_D24_UNORM_S8_UINT;
        depth_clear.DepthStencil.Depth           = 1.0f;
        depth_clear.DepthStencil.Stencil         = 0;

        hr = s_d3d.device->lpVtbl->CreateCommittedResource(
            s_d3d.device, &heap_props, D3D12_HEAP_FLAG_NONE,
            &depth_desc, D3D12_RESOURCE_STATE_DEPTH_WRITE, &depth_clear,
            &IID_ID3D12Resource, (void**)&s_d3d.depth_buffer);
        if (FAILED(hr)) {
            printf("[D3D12] Depth buffer creation failed (0x%08lX)\n", hr);
            return -1;
        }

        D3D12_DEPTH_STENCIL_VIEW_DESC dsv_desc = {0};
        dsv_desc.Format         = DXGI_FORMAT_D24_UNORM_S8_UINT;
        dsv_desc.ViewDimension  = D3D12_DSV_DIMENSION_TEXTURE2D;

        D3D12_CPU_DESCRIPTOR_HANDLE dsv_handle;
        s_d3d.dsv_heap->lpVtbl->GetCPUDescriptorHandleForHeapStart(s_d3d.dsv_heap, &dsv_handle);
        s_d3d.device->lpVtbl->CreateDepthStencilView(
            s_d3d.device, s_d3d.depth_buffer, &dsv_desc, dsv_handle);

        printf("[D3D12] Depth buffer created (%ux%u D24S8)\n", width, height);
    }

    /* Create command allocators and command list */
    for (u32 i = 0; i < FRAME_COUNT; i++) {
        hr = s_d3d.device->lpVtbl->CreateCommandAllocator(
            s_d3d.device, D3D12_COMMAND_LIST_TYPE_DIRECT,
            &IID_ID3D12CommandAllocator, (void**)&s_d3d.cmd_allocators[i]);
        if (FAILED(hr)) return -1;
    }

    hr = s_d3d.device->lpVtbl->CreateCommandList(
        s_d3d.device, 0, D3D12_COMMAND_LIST_TYPE_DIRECT,
        s_d3d.cmd_allocators[0], NULL,
        &IID_ID3D12GraphicsCommandList, (void**)&s_d3d.cmd_list);
    if (FAILED(hr)) return -1;

    /* Close the command list (it starts in recording state) */
    s_d3d.cmd_list->lpVtbl->Close(s_d3d.cmd_list);

    /* Create fence */
    hr = s_d3d.device->lpVtbl->CreateFence(
        s_d3d.device, 0, D3D12_FENCE_FLAG_NONE,
        &IID_ID3D12Fence, (void**)&s_d3d.fence);
    if (FAILED(hr)) return -1;

    s_d3d.fence_event = CreateEvent(NULL, FALSE, FALSE, NULL);
    memset(s_d3d.fence_values, 0, sizeof(s_d3d.fence_values));
    rec_start(); tm_start();
    if (s_bt_on && !bt_start()) return -1;

    /* ---------------------------------------------------------------
     * Create root signature with 16 root constants (one mat4 MVP at b0).
     * Visible only to the vertex shader — pixel shader doesn't need it.
     * ---------------------------------------------------------------*/
    {
        /* param 0: mat4 MVP as 16 root constants at b0 (vertex shader).
         * param 1: one SRV (t0) descriptor table for the atlas texture (pixel).
         * static sampler s0: linear clamp. The plain (untextured) PSO simply
         * never references t0/s0, so it ignores them. */
        D3D12_DESCRIPTOR_RANGE srv_range = {0};
        srv_range.RangeType          = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        srv_range.NumDescriptors     = 1;
        srv_range.BaseShaderRegister = 0;   /* t0 */
        srv_range.OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;

        D3D12_ROOT_PARAMETER root_params[2] = {0};
        root_params[0].ParameterType            = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        root_params[0].Constants.ShaderRegister = 0;   /* b0 */
        root_params[0].Constants.RegisterSpace  = 0;
        root_params[0].Constants.Num32BitValues = 16;  /* mat4 */
        root_params[0].ShaderVisibility         = D3D12_SHADER_VISIBILITY_VERTEX;
        root_params[1].ParameterType            = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        root_params[1].DescriptorTable.NumDescriptorRanges = 1;
        root_params[1].DescriptorTable.pDescriptorRanges   = &srv_range;
        root_params[1].ShaderVisibility         = D3D12_SHADER_VISIBILITY_PIXEL;

        D3D12_STATIC_SAMPLER_DESC samp = {0};
        samp.Filter           = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
        samp.AddressU         = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        samp.AddressV         = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        samp.AddressW         = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        samp.ShaderRegister   = 0;   /* s0 */
        samp.MaxLOD           = D3D12_FLOAT32_MAX;
        samp.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

        D3D12_ROOT_SIGNATURE_DESC rs_desc = {0};
        rs_desc.NumParameters     = 2;
        rs_desc.pParameters       = root_params;
        rs_desc.NumStaticSamplers = 1;
        rs_desc.pStaticSamplers   = &samp;
        rs_desc.Flags         = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT
                              | D3D12_ROOT_SIGNATURE_FLAG_DENY_HULL_SHADER_ROOT_ACCESS
                              | D3D12_ROOT_SIGNATURE_FLAG_DENY_DOMAIN_SHADER_ROOT_ACCESS
                              | D3D12_ROOT_SIGNATURE_FLAG_DENY_GEOMETRY_SHADER_ROOT_ACCESS;

        ID3DBlob* signature_blob = NULL;
        ID3DBlob* error_blob = NULL;
        hr = D3D12SerializeRootSignature(&rs_desc, D3D_ROOT_SIGNATURE_VERSION_1,
                                          &signature_blob, &error_blob);
        if (FAILED(hr)) {
            printf("[D3D12] Root signature serialization failed: %s\n",
                   error_blob ? (const char*)error_blob->lpVtbl->GetBufferPointer(error_blob) : "?");
            if (error_blob) error_blob->lpVtbl->Release(error_blob);
            return -1;
        }

        hr = s_d3d.device->lpVtbl->CreateRootSignature(
            s_d3d.device, 0,
            signature_blob->lpVtbl->GetBufferPointer(signature_blob),
            signature_blob->lpVtbl->GetBufferSize(signature_blob),
            &IID_ID3D12RootSignature, (void**)&s_d3d.root_signature);
        signature_blob->lpVtbl->Release(signature_blob);
        if (FAILED(hr)) {
            printf("[D3D12] Root signature creation failed\n");
            return -1;
        }
    }

    /* ---------------------------------------------------------------
     * Compile shaders and create PSO
     * ---------------------------------------------------------------*/
    {
        /* Basic vertex-colored shader.
         * The MVP matrix arrives via root constants as 4 vec4 columns
         * (PS3/OpenGL column-major convention). We multiply explicitly so
         * we don't depend on HLSL's matrix packing — matches PS3 semantics
         * `gl_Position = MVP * vec4(pos, 1.0)`. */
        static const char vs_hlsl[] =
            "cbuffer cb0 : register(b0) {\n"
            "    float4 mvp_col0;\n"
            "    float4 mvp_col1;\n"
            "    float4 mvp_col2;\n"
            "    float4 mvp_col3;\n"
            "};\n"
            "struct VSInput  { float3 pos : POSITION; float4 col : COLOR; };\n"
            "struct VSOutput { float4 pos : SV_POSITION; float4 col : COLOR; };\n"
            "VSOutput main(VSInput i) {\n"
            "    VSOutput o;\n"
            "    float4 p = float4(i.pos, 1.0);\n"
            "    o.pos = mvp_col0 * p.x + mvp_col1 * p.y + mvp_col2 * p.z + mvp_col3 * p.w;\n"
            "    o.col = i.col;\n"
            "    return o;\n"
            "}\n";
        static const char ps_hlsl[] =
            "struct PSInput { float4 pos : SV_POSITION; float4 col : COLOR; };\n"
            "float4 main(PSInput i) : SV_TARGET { return i.col; }\n";

        ID3DBlob* vs_blob = NULL;
        ID3DBlob* ps_blob = NULL;
        ID3DBlob* err = NULL;

        hr = D3DCompile(vs_hlsl, sizeof(vs_hlsl) - 1, "vs_basic", NULL, NULL,
                        "main", "vs_5_0", 0, 0, &vs_blob, &err);
        if (FAILED(hr)) {
            printf("[D3D12] VS compile failed: %s\n",
                   err ? (const char*)err->lpVtbl->GetBufferPointer(err) : "unknown");
            if (err) err->lpVtbl->Release(err);
        }

        hr = D3DCompile(ps_hlsl, sizeof(ps_hlsl) - 1, "ps_basic", NULL, NULL,
                        "main", "ps_5_0", 0, 0, &ps_blob, &err);
        if (FAILED(hr)) {
            printf("[D3D12] PS compile failed: %s\n",
                   err ? (const char*)err->lpVtbl->GetBufferPointer(err) : "unknown");
            if (err) err->lpVtbl->Release(err);
        }

        if (vs_blob && ps_blob) {
            D3D12_INPUT_ELEMENT_DESC input_layout[] = {
                {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0,
                 D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
                {"COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 12,
                 D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
                {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 28,
                 D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
            };

            D3D12_GRAPHICS_PIPELINE_STATE_DESC pso_desc = {0};
            pso_desc.pRootSignature = s_d3d.root_signature;
            pso_desc.VS.pShaderBytecode = vs_blob->lpVtbl->GetBufferPointer(vs_blob);
            pso_desc.VS.BytecodeLength = vs_blob->lpVtbl->GetBufferSize(vs_blob);
            pso_desc.PS.pShaderBytecode = ps_blob->lpVtbl->GetBufferPointer(ps_blob);
            pso_desc.PS.BytecodeLength = ps_blob->lpVtbl->GetBufferSize(ps_blob);
            pso_desc.InputLayout.pInputElementDescs = input_layout;
            pso_desc.InputLayout.NumElements = 3;
            pso_desc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
            pso_desc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
            pso_desc.BlendState.RenderTarget[0].RenderTargetWriteMask =
                D3D12_COLOR_WRITE_ENABLE_ALL;
            pso_desc.SampleMask = UINT_MAX;
            pso_desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
            pso_desc.NumRenderTargets = 1;
            pso_desc.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
            pso_desc.DSVFormat = DXGI_FORMAT_D24_UNORM_S8_UINT;
            /* Depth test enabled, write enabled, LESS func.
             * Games with depth_test_enable=0 in RSX state can still render —
             * LESS just means new-z must be less than existing — but future
             * work should mirror RSX depth state into a PSO cache. */
            pso_desc.DepthStencilState.DepthEnable    = TRUE;
            pso_desc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
            pso_desc.DepthStencilState.DepthFunc      = D3D12_COMPARISON_FUNC_LESS_EQUAL;
            pso_desc.DepthStencilState.StencilEnable  = FALSE;
            pso_desc.SampleDesc.Count = 1;

            hr = s_d3d.device->lpVtbl->CreateGraphicsPipelineState(
                s_d3d.device, &pso_desc,
                &IID_ID3D12PipelineState, (void**)&s_d3d.pipeline_state);
            if (SUCCEEDED(hr)) {
                s_d3d.pipeline_ready = 1;
                printf("[D3D12] Pipeline state created (triangle class)\n");
            } else {
                printf("[D3D12] PSO TRIANGLE creation failed (0x%08lX)\n", hr);
            }

            /* Line-class PSO — same shader, LINE topology type. */
            pso_desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_LINE;
            hr = s_d3d.device->lpVtbl->CreateGraphicsPipelineState(
                s_d3d.device, &pso_desc,
                &IID_ID3D12PipelineState, (void**)&s_d3d.pipeline_state_lines);
            if (SUCCEEDED(hr)) printf("[D3D12] Pipeline state created (line class)\n");
            else printf("[D3D12] PSO LINE creation failed (0x%08lX)\n", hr);

            /* Point-class PSO. */
            pso_desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_POINT;
            hr = s_d3d.device->lpVtbl->CreateGraphicsPipelineState(
                s_d3d.device, &pso_desc,
                &IID_ID3D12PipelineState, (void**)&s_d3d.pipeline_state_points);
            if (SUCCEEDED(hr)) printf("[D3D12] Pipeline state created (point class)\n");
            else printf("[D3D12] PSO POINT creation failed (0x%08lX)\n", hr);

            vs_blob->lpVtbl->Release(vs_blob);
            ps_blob->lpVtbl->Release(ps_blob);
        }

        /* -----------------------------------------------------------------
         * Textured triangle PSO (dbgfont / 2D atlas quads). Same MVP VS but
         * carrying UV; the PS samples the single-channel atlas as coverage
         * and modulates the vertex color, with straight alpha blending so
         * glyph edges composite over the framebuffer. Depth off (2D overlay).
         * ----------------------------------------------------------------*/
        {
            static const char vs_tex[] =
                "cbuffer cb0 : register(b0){float4 c0;float4 c1;float4 c2;float4 c3;};\n"
                "struct VSIn { float3 pos:POSITION; float4 col:COLOR; float2 uv:TEXCOORD; };\n"
                "struct VSOut{ float4 pos:SV_POSITION; float4 col:COLOR; float2 uv:TEXCOORD; };\n"
                "VSOut main(VSIn i){ VSOut o; float4 p=float4(i.pos,1.0);\n"
                "  o.pos=c0*p.x+c1*p.y+c2*p.z+c3*p.w; o.col=i.col; o.uv=i.uv; return o; }\n";
            static const char ps_tex[] =
                "Texture2D tex : register(t0);\n"
                "SamplerState smp : register(s0);\n"
                "struct PSIn{ float4 pos:SV_POSITION; float4 col:COLOR; float2 uv:TEXCOORD; };\n"
                "float4 main(PSIn i):SV_TARGET{\n"
                /* dbgfont texcoords are compressed ~10x (U) / ~8x (V) vs. the
                 * atlas; scale to recover glyph cells. Exact per-glyph offset
                 * still being calibrated. */
                "  float2 uv2 = float2(i.uv.x*10.0, i.uv.y*8.0 + 0.59);\n"
                "  float cov = tex.Sample(smp, uv2).r;\n"
                "  return float4(i.col.rgb, i.col.a * cov); }\n";

            ID3DBlob *vtb = NULL, *ptb = NULL, *e2 = NULL;
            hr = D3DCompile(vs_tex, sizeof(vs_tex) - 1, "vs_tex", NULL, NULL, "main", "vs_5_0", 0, 0, &vtb, &e2);
            if (FAILED(hr)) printf("[D3D12] VS(tex) compile failed: %s\n", e2 ? (const char*)e2->lpVtbl->GetBufferPointer(e2) : "?");
            hr = D3DCompile(ps_tex, sizeof(ps_tex) - 1, "ps_tex", NULL, NULL, "main", "ps_5_0", 0, 0, &ptb, &e2);
            if (FAILED(hr)) printf("[D3D12] PS(tex) compile failed: %s\n", e2 ? (const char*)e2->lpVtbl->GetBufferPointer(e2) : "?");

            if (vtb && ptb) {
                D3D12_INPUT_ELEMENT_DESC il[] = {
                    {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0,  D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
                    {"COLOR",    0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 12, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
                    {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 28, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
                };
                D3D12_GRAPHICS_PIPELINE_STATE_DESC pd = {0};
                pd.pRootSignature = s_d3d.root_signature;
                pd.VS.pShaderBytecode = vtb->lpVtbl->GetBufferPointer(vtb);
                pd.VS.BytecodeLength  = vtb->lpVtbl->GetBufferSize(vtb);
                pd.PS.pShaderBytecode = ptb->lpVtbl->GetBufferPointer(ptb);
                pd.PS.BytecodeLength  = ptb->lpVtbl->GetBufferSize(ptb);
                pd.InputLayout.pInputElementDescs = il;
                pd.InputLayout.NumElements = 3;
                pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
                pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
                pd.BlendState.RenderTarget[0].BlendEnable    = TRUE;
                pd.BlendState.RenderTarget[0].SrcBlend       = D3D12_BLEND_SRC_ALPHA;
                pd.BlendState.RenderTarget[0].DestBlend      = D3D12_BLEND_INV_SRC_ALPHA;
                pd.BlendState.RenderTarget[0].BlendOp        = D3D12_BLEND_OP_ADD;
                pd.BlendState.RenderTarget[0].SrcBlendAlpha  = D3D12_BLEND_ONE;
                pd.BlendState.RenderTarget[0].DestBlendAlpha = D3D12_BLEND_INV_SRC_ALPHA;
                pd.BlendState.RenderTarget[0].BlendOpAlpha   = D3D12_BLEND_OP_ADD;
                pd.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
                pd.SampleMask = UINT_MAX;
                pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
                pd.NumRenderTargets = 1;
                pd.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
                pd.DSVFormat = DXGI_FORMAT_D24_UNORM_S8_UINT;
                pd.DepthStencilState.DepthEnable = FALSE;
                pd.DepthStencilState.StencilEnable = FALSE;
                pd.SampleDesc.Count = 1;
                hr = s_d3d.device->lpVtbl->CreateGraphicsPipelineState(
                    s_d3d.device, &pd, &IID_ID3D12PipelineState, (void**)&s_d3d.pipeline_state_tex);
                if (SUCCEEDED(hr)) printf("[D3D12] Pipeline state created (textured class)\n");
                else printf("[D3D12] PSO TEX creation failed (0x%08lX)\n", hr);
            }
            if (vtb) vtb->lpVtbl->Release(vtb);
            if (ptb) ptb->lpVtbl->Release(ptb);
        }

        /* SRV descriptor heap (shader-visible). Layout: slot 0 = legacy atlas
         * (dbgfont / textured 2D path), slots 1-4 = per-draw VP textures,
         * 5-20 = offscreen render targets (render-to-texture), rest spare.
         * All slots start as null SRVs so any 4-wide table window (the
         * root signature binds t0-t3) is valid on tier-1 hardware. */
        {
            D3D12_DESCRIPTOR_HEAP_DESC hd = {0};
            {
                D3D12_DESCRIPTOR_HEAP_DESC sh = {0};
                sh.Type = D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER;
                sh.NumDescriptors = 2048;
                sh.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
                if (FAILED(s_d3d.device->lpVtbl->CreateDescriptorHeap(
                        s_d3d.device, &sh, &IID_ID3D12DescriptorHeap, (void**)&s_d3d.samp_heap)))
                    printf("[D3D12] sampler heap creation failed%c", 10);
                else {
                    s_d3d.samp_inc = s_d3d.device->lpVtbl->GetDescriptorHandleIncrementSize(
                        s_d3d.device, D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
                    vp_sampler_defaults();
                }
            }
            hd.Type  = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
            hd.NumDescriptors = SRV_HEAP_SIZE;
            hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
            hr = s_d3d.device->lpVtbl->CreateDescriptorHeap(
                s_d3d.device, &hd, &IID_ID3D12DescriptorHeap, (void**)&s_d3d.srv_heap);
            memset(s_srv_key, 0, sizeof s_srv_key);
            if (FAILED(hr)) printf("[D3D12] SRV heap creation failed (0x%08lX)\n", hr);
            else {
                s_d3d.srv_inc = s_d3d.device->lpVtbl->GetDescriptorHandleIncrementSize(
                    s_d3d.device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
                D3D12_SHADER_RESOURCE_VIEW_DESC nv = {0};
                nv.Format = DXGI_FORMAT_R8_UNORM;
                nv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
                nv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
                nv.Texture2D.MipLevels = 1;
                D3D12_CPU_DESCRIPTOR_HANDLE hh;
                s_d3d.srv_heap->lpVtbl->GetCPUDescriptorHandleForHeapStart(s_d3d.srv_heap, &hh);
                for (int _i = 0; _i < SRV_HEAP_SIZE; _i++) {
                    s_d3d.device->lpVtbl->CreateShaderResourceView(s_d3d.device, NULL, &nv, hh);
                    hh.ptr += s_d3d.srv_inc;
                }
            }
        }

        /* RTV heap for offscreen render targets (CPU-visible only). */
        {
            D3D12_DESCRIPTOR_HEAP_DESC hd = {0};
            hd.Type  = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
            hd.NumDescriptors = MAX_OFF_RTS;
            hr = s_d3d.device->lpVtbl->CreateDescriptorHeap(
                s_d3d.device, &hd, &IID_ID3D12DescriptorHeap, (void**)&s_d3d.rt_rtv_heap);
            if (FAILED(hr)) printf("[D3D12] offscreen RTV heap creation failed (0x%08lX)\n", hr);
        }
    }

    /* ---------------------------------------------------------------
     * Create dynamic vertex buffer (upload heap, 4MB)
     * ---------------------------------------------------------------*/
    {
        D3D12_HEAP_PROPERTIES heap_props = {0};
        heap_props.Type = D3D12_HEAP_TYPE_UPLOAD;

        D3D12_RESOURCE_DESC buf_desc = {0};
        buf_desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        buf_desc.Width = MAX_VERTICES * VERTEX_STRIDE;
        buf_desc.Height = 1;
        buf_desc.DepthOrArraySize = 1;
        buf_desc.MipLevels = 1;
        buf_desc.SampleDesc.Count = 1;
        buf_desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

        hr = s_d3d.device->lpVtbl->CreateCommittedResource(
            s_d3d.device, &heap_props, D3D12_HEAP_FLAG_NONE,
            &buf_desc, D3D12_RESOURCE_STATE_GENERIC_READ, NULL,
            &IID_ID3D12Resource, (void**)&s_d3d.vertex_buffer);
        if (SUCCEEDED(hr)) {
            D3D12_RANGE read_range = {0, 0};
            s_d3d.vertex_buffer->lpVtbl->Map(
                s_d3d.vertex_buffer, 0, &read_range, &s_d3d.vb_mapped);
            s_d3d.vb_view.BufferLocation =
                s_d3d.vertex_buffer->lpVtbl->GetGPUVirtualAddress(s_d3d.vertex_buffer);
            s_d3d.vb_view.StrideInBytes = VERTEX_STRIDE;
            s_d3d.vb_view.SizeInBytes = MAX_VERTICES * VERTEX_STRIDE;
            printf("[D3D12] Vertex buffer created (%u KB)\n",
                   (MAX_VERTICES * VERTEX_STRIDE) / 1024);
        }
    }

    /* ---------------------------------------------------------------
     * Real vertex-program path resources: root signature (CBV b0 for the
     * vp_c[] bank + SRV t0 + static sampler s0), a raw-float4 vertex buffer,
     * and the constant-bank buffer. The PSO itself is built lazily once the
     * game uploads its VP microcode (render_frame).
     * ---------------------------------------------------------------*/
    {
        /* 4-descriptor SRV table (t0-t3) so decompiled fragment programs can
         * sample up to 4 texture units; the hardcoded atlas/colour PSs use only
         * t0 and are unaffected. Matching 4 static samplers s0-s3. */
        D3D12_DESCRIPTOR_RANGE srv_range = {0};
        srv_range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        srv_range.NumDescriptors = 16;
        srv_range.BaseShaderRegister = 0;
        srv_range.OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;

        D3D12_ROOT_PARAMETER rp[21] = {0};
        rp[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;   /* b0 = vp_c bank */
        rp[0].Descriptor.ShaderRegister = 0;
        rp[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;
        rp[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        rp[1].DescriptorTable.NumDescriptorRanges = 1;
        rp[1].DescriptorTable.pDescriptorRanges = &srv_range;
        rp[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        rp[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;   /* b1 = FP texscale */
        rp[2].Descriptor.ShaderRegister = 1;
        rp[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

        /* s0-s15: one sampler table per unit, filled per draw from the guest's
         * TEXTURE_ADDRESS/FILTER/CONTROL0 (vp_sampler). */
        D3D12_DESCRIPTOR_RANGE samp_range[16] = {0};
        for (int _s = 0; _s < 16; _s++) {
            samp_range[_s].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER;
            samp_range[_s].NumDescriptors = 1;
            samp_range[_s].BaseShaderRegister = (UINT)_s;
            rp[3 + _s].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            rp[3 + _s].DescriptorTable.NumDescriptorRanges = 1;
            rp[3 + _s].DescriptorTable.pDescriptorRanges = &samp_range[_s];
            rp[3 + _s].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        }

        /* GPU_VTX: b2 = per-draw attribute fetch descriptors, t20 = raw guest
         * vertex bytes (root SRV, ByteAddressBuffer). Only the GPU-fetch VS
         * variant declares them; other draws leave them unbound. */
        rp[19].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
        rp[19].Descriptor.ShaderRegister = 2;
        rp[19].ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;
        rp[20].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
        rp[20].Descriptor.ShaderRegister = 20;
        rp[20].ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;

        D3D12_ROOT_SIGNATURE_DESC rd = {0};
        rd.NumParameters = 21; rd.pParameters = rp;
        rd.NumStaticSamplers = 0; rd.pStaticSamplers = NULL;
        rd.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

        ID3DBlob* sig = NULL; ID3DBlob* err = NULL;
        hr = D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1, &sig, &err);
        if (SUCCEEDED(hr)) {
            s_d3d.device->lpVtbl->CreateRootSignature(s_d3d.device, 0,
                sig->lpVtbl->GetBufferPointer(sig), sig->lpVtbl->GetBufferSize(sig),
                &IID_ID3D12RootSignature, (void**)&s_d3d.vp_root_sig);
            sig->lpVtbl->Release(sig);
            pipe_start();
        } else if (err) { printf("[D3D12] VP root sig: %s\n", (const char*)err->lpVtbl->GetBufferPointer(err)); err->lpVtbl->Release(err); }

        /* raw float4 vertex buffer + constant bank (both UPLOAD, persistently mapped) */
        D3D12_HEAP_PROPERTIES hp = {0}; hp.Type = D3D12_HEAP_TYPE_UPLOAD;
        D3D12_RESOURCE_DESC bd = {0};
        bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; bd.Height = 1;
        bd.DepthOrArraySize = 1; bd.MipLevels = 1; bd.SampleDesc.Count = 1;
        bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        D3D12_RANGE nr = {0,0};

        bd.Width = (u64)MAX_VERTICES * 256 * 2;  /* generic VP vertex: 16 float4 slots,
                                          * DOUBLE-buffered by frame parity so a
                                          * new frame's upload never overwrites
                                          * vertices the in-flight GPU frame is
                                          * still reading (was: torn/missing
                                          * triangles mixing stale+new verts) */
        /* Failure here leaves vp_vb_mapped NULL and every VP draw silently
         * declines to upload -- the scene just does not render, with no error
         * anywhere. Report the size too: this buffer is
         * MAX_VERTICES * 256 * 2 bytes and grows fast. */
        fprintf(stderr, "[VPVB] per-frame vertex buffer: %llu MB (%u verts, x2 parity)%c",
                (unsigned long long)(bd.Width >> 20), (unsigned)MAX_VERTICES, 10);
        if (SUCCEEDED(s_d3d.device->lpVtbl->CreateCommittedResource(s_d3d.device, &hp,
                D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_GENERIC_READ, NULL,
                &IID_ID3D12Resource, (void**)&s_d3d.vp_vb)))
            s_d3d.vp_vb->lpVtbl->Map(s_d3d.vp_vb, 0, &nr, &s_d3d.vp_vb_mapped);
        else
            fprintf(stderr, "[VPVB] ALLOCATION FAILED -- no VP geometry will render%c", 10);

        bd.Width = (u64)VP_MAX_INDICES * 4 * 2;   /* u32 indices, x2 parity */
        if (SUCCEEDED(s_d3d.device->lpVtbl->CreateCommittedResource(s_d3d.device, &hp,
                D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_GENERIC_READ, NULL,
                &IID_ID3D12Resource, (void**)&s_d3d.vp_ib)))
            s_d3d.vp_ib->lpVtbl->Map(s_d3d.vp_ib, 0, &nr, &s_d3d.vp_ib_mapped);
        else
            fprintf(stderr, "[VPIB] allocation failed -- indexed draws are expanded to lists%c", 10);

        bd.Width = (u64)VP_CB_STRIDE * MAX_DRAWS * 2;   /* per-draw constant slots, x2 parity */
        /* A failure here is silent and catastrophic: vp_record_cb returns early,
         * every draw loses its constants, and the whole scene transforms by
         * zeros -- indistinguishable from a broken vertex program. Say so. */
        fprintf(stderr, "[VPCB] per-draw constant buffer: %llu MB (%d draws)%c",
                (unsigned long long)(bd.Width >> 20), MAX_DRAWS, 10);
        if (SUCCEEDED(s_d3d.device->lpVtbl->CreateCommittedResource(s_d3d.device, &hp,
                D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_GENERIC_READ, NULL,
                &IID_ID3D12Resource, (void**)&s_d3d.vp_cb)))
            s_d3d.vp_cb->lpVtbl->Map(s_d3d.vp_cb, 0, &nr, &s_d3d.vp_cb_mapped);

        bd.Width = (u64)VP_FPCB_STRIDE * MAX_DRAWS * 2;  /* per-draw FP slots (b1), x2 parity */
        if (SUCCEEDED(s_d3d.device->lpVtbl->CreateCommittedResource(s_d3d.device, &hp,
                D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_GENERIC_READ, NULL,
                &IID_ID3D12Resource, (void**)&s_d3d.vp_fpcb)))
            s_d3d.vp_fpcb->lpVtbl->Map(s_d3d.vp_fpcb, 0, &nr, &s_d3d.vp_fpcb_mapped);

        printf("[D3D12] VP path resources: rootsig=%p vb=%p cb=%p\n",
               (void*)s_d3d.vp_root_sig, (void*)s_d3d.vp_vb, (void*)s_d3d.vp_cb);
    }

    printf("[D3D12] Initialization complete (%ux%u, %u buffers, pipeline=%s)\n",
           width, height, FRAME_COUNT,
           s_d3d.pipeline_ready ? "ready" : "NOT ready");
    return 0;
}

/* ---------------------------------------------------------------------------
 * Frame sync helpers
 * -----------------------------------------------------------------------*/

/* FRAME_LOG: GPU time of each batch from two timestamps around its command
 * list, and time-stamp-counter totals of the draw callbacks and their indexed
 * vertex uploads. The frame log converts them to ms. */
static int s_fl_on = -1;
static int fl_on(void) { if (s_fl_on < 0) { const char* e = getenv("FRAME_LOG"); s_fl_on = e && *e; } return s_fl_on; }
static u64 fl_tsc(void) { return fl_on() ? __rdtsc() : 0; }
void (*g_rsx_frame_hook)(const rsx_frame_stats* f);
static u64 s_fl_draw, s_fl_vtx;
static double s_fl_gpu;             /* ms of finished batches since the last log line */
static struct { ID3D12QueryHeap* heap; ID3D12Resource* buf; u64 freq; int state, open, pending[2]; } s_gt;

/* GPU_OVERLAP (on; 0 turns it off): the GPU may still draw one batch while the
 * processor builds and records the next. What the processor writes for a batch
 * is in two halves (vertices, indices, constants, per-draw views, texture
 * staging, command allocator, timestamps), used in turn: vp_parity while the
 * batch is built, s_batch_part from the start of render_frame. render_frame
 * ends by waiting for the batch before the one it submitted, whose half comes
 * next. Off, it starts by waiting for everything submitted, and a slow GPU
 * adds its time to the processor's instead of running beside it. */
static u32 s_batch_part;
static u64 s_part_fence[2], s_batch_no = 1;
static int gpu_overlap(void) { static int v = -1; if (v < 0) { const char* e = getenv("GPU_OVERLAP"); v = !(e && *e == '0'); } return v; }
#define DRAW_SRV_WINDOW(d) (DRAW_SRV_BASE + (s_batch_part * MAX_DRAWS + (u32)(d)) * DRAW_SRV_STRIDE)
static void gpu_time_begin(void)
{
    s_gt.open = 0;
    if (s_gt.state < 0) return;
    if (!fl_on() && !s_bt_on && (!g_rsx_frame_hook || (s_d3d.frame_count & 15))) return;     /* a host's log gets one batch in 16 */
    if (!s_gt.state) {
        s_gt.state = -1;
        D3D12_QUERY_HEAP_DESC qd = {0};
        qd.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP; qd.Count = 4;
        D3D12_HEAP_PROPERTIES hp = {0}; hp.Type = D3D12_HEAP_TYPE_READBACK;
        D3D12_RESOURCE_DESC rd = {0};
        rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; rd.Width = 4 * sizeof(u64);
        rd.Height = 1; rd.DepthOrArraySize = 1; rd.MipLevels = 1; rd.SampleDesc.Count = 1;
        rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if (FAILED(s_d3d.cmd_queue->lpVtbl->GetTimestampFrequency(s_d3d.cmd_queue, &s_gt.freq)) || !s_gt.freq ||
            FAILED(s_d3d.device->lpVtbl->CreateQueryHeap(s_d3d.device, &qd, &IID_ID3D12QueryHeap, (void**)&s_gt.heap)) ||
            FAILED(s_d3d.device->lpVtbl->CreateCommittedResource(s_d3d.device, &hp, D3D12_HEAP_FLAG_NONE, &rd,
                D3D12_RESOURCE_STATE_COPY_DEST, NULL, &IID_ID3D12Resource, (void**)&s_gt.buf))) {
            fprintf(stderr, "[frame-log] no GPU timestamps\n");
            return;
        }
        s_gt.state = 1;
    }
    s_d3d.cmd_list->lpVtbl->EndQuery(s_d3d.cmd_list, s_gt.heap, D3D12_QUERY_TYPE_TIMESTAMP, s_batch_part * 2u);
    s_gt.open = 1;
}
static void gpu_time_end(void)
{
    if (!s_gt.open) return;
    s_d3d.cmd_list->lpVtbl->EndQuery(s_d3d.cmd_list, s_gt.heap, D3D12_QUERY_TYPE_TIMESTAMP, s_batch_part * 2u + 1u);
    s_d3d.cmd_list->lpVtbl->ResolveQueryData(s_d3d.cmd_list, s_gt.heap, D3D12_QUERY_TYPE_TIMESTAMP, s_batch_part * 2u, 2, s_gt.buf, s_batch_part * 2u * sizeof(u64));
    s_gt.pending[s_batch_part] = 1;
}
static void gpu_time_read(void)     /* once the last batch of this half is done */
{
    u64* q = NULL; const u32 at = s_batch_part * 2u;
    const D3D12_RANGE rr = { at * sizeof(u64), (at + 2u) * sizeof(u64) }, none = { 0, 0 };
    if (!s_gt.pending[s_batch_part]) return;
    s_gt.pending[s_batch_part] = 0;
    if (FAILED(s_gt.buf->lpVtbl->Map(s_gt.buf, 0, &rr, (void**)&q)) || !q) return;
    q += at;
    if (q[1] > q[0]) s_fl_gpu += s_bt_gpu_ms = (double)(q[1] - q[0]) * 1e3 / (double)s_gt.freq;
    s_gt.buf->lpVtbl->Unmap(s_gt.buf, 0, &none);
}

/* GPU_PASSES=1: GPU time of each pass, the work between two changes of render
 * target, summed by target and written every GPU_PASSES_EVERY batches (120).
 * One timestamp per change. Read back like the batch time above. */
#define GP_MAX 512
typedef struct { u32 off, w, h, draws; int nc; } gp_pass;
static struct { ID3D12QueryHeap* heap; ID3D12Resource* buf; int state, n, pending[2]; gp_pass p[2][GP_MAX]; } s_gp;
static struct { gp_pass k; double ms; u32 n; u64 draws; } s_gp_sum[96];
static int s_gp_sums; static u32 s_gp_batches;
static int gp_on(void) { static int v = -1; if (v < 0) { const char* e = getenv("GPU_PASSES"); v = e && *e == '1'; } return v; }
static void gp_stamp(void) { s_d3d.cmd_list->lpVtbl->EndQuery(s_d3d.cmd_list, s_gp.heap, D3D12_QUERY_TYPE_TIMESTAMP, s_batch_part * (GP_MAX + 1u) + (UINT)s_gp.n); }
static void gp_begin(void)
{
    s_gp.n = 0;
    if (!gp_on() || s_gp.state < 0) return;
    if (!s_gp.state) {
        s_gp.state = -1;
        D3D12_QUERY_HEAP_DESC qd = {0};
        qd.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP; qd.Count = 2 * (GP_MAX + 1);
        D3D12_HEAP_PROPERTIES hp = {0}; hp.Type = D3D12_HEAP_TYPE_READBACK;
        D3D12_RESOURCE_DESC rd = {0};
        rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; rd.Width = 2 * (GP_MAX + 1) * sizeof(u64);
        rd.Height = 1; rd.DepthOrArraySize = 1; rd.MipLevels = 1; rd.SampleDesc.Count = 1;
        rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if ((!s_gt.freq && FAILED(s_d3d.cmd_queue->lpVtbl->GetTimestampFrequency(s_d3d.cmd_queue, &s_gt.freq))) ||
            FAILED(s_d3d.device->lpVtbl->CreateQueryHeap(s_d3d.device, &qd, &IID_ID3D12QueryHeap, (void**)&s_gp.heap)) ||
            FAILED(s_d3d.device->lpVtbl->CreateCommittedResource(s_d3d.device, &hp, D3D12_HEAP_FLAG_NONE, &rd,
                D3D12_RESOURCE_STATE_COPY_DEST, NULL, &IID_ID3D12Resource, (void**)&s_gp.buf))) return;
        s_gp.state = 1;
    }
}
static void gp_pass_begin(u32 off, u32 w, u32 h, int nc)     /* the pass before it ends here too */
{
    if (s_gp.state != 1 || s_gp.n >= GP_MAX) return;
    gp_stamp();
    s_gp.p[s_batch_part][s_gp.n++] = (gp_pass){ off, w, h, 0, nc };
}
static void gp_draw(void) { if (s_gp.n) s_gp.p[s_batch_part][s_gp.n - 1].draws++; }
static void gp_end(void)
{
    if (!s_gp.n) return;
    gp_stamp();
    s_d3d.cmd_list->lpVtbl->ResolveQueryData(s_d3d.cmd_list, s_gp.heap, D3D12_QUERY_TYPE_TIMESTAMP, s_batch_part * (GP_MAX + 1u), (UINT)s_gp.n + 1,
                                             s_gp.buf, s_batch_part * (GP_MAX + 1u) * sizeof(u64));
    s_gp.pending[s_batch_part] = s_gp.n;
}
static void gp_read(void)
{
    u64* q = NULL; const int n = s_gp.pending[s_batch_part]; const size_t at = s_batch_part * (GP_MAX + 1u);
    const D3D12_RANGE rr = { at * sizeof(u64), (at + (size_t)n + 1) * sizeof(u64) }, none = { 0, 0 };
    if (!n) return;
    s_gp.pending[s_batch_part] = 0;
    if (FAILED(s_gp.buf->lpVtbl->Map(s_gp.buf, 0, &rr, (void**)&q)) || !q) return;
    q += at;
    for (int i = 0; i < n; i++) {
        const gp_pass* p = &s_gp.p[s_batch_part][i]; int j = 0;
        while (j < s_gp_sums && !(s_gp_sum[j].k.off == p->off && s_gp_sum[j].k.w == p->w && s_gp_sum[j].k.h == p->h && s_gp_sum[j].k.nc == p->nc)) j++;
        if (j == 96) continue;
        if (j == s_gp_sums) { memset(&s_gp_sum[j], 0, sizeof s_gp_sum[j]); s_gp_sum[j].k = *p; s_gp_sums++; }
        if (q[i + 1] > q[i]) s_gp_sum[j].ms += (double)(q[i + 1] - q[i]) * 1e3 / (double)s_gt.freq;
        s_gp_sum[j].n++; s_gp_sum[j].draws += p->draws;
    }
    s_gp.buf->lpVtbl->Unmap(s_gp.buf, 0, &none);
    static u32 every; if (!every) { const char* e = getenv("GPU_PASSES_EVERY"); every = e && atoi(e) > 0 ? (u32)atoi(e) : 120; }
    if (++s_gp_batches < every) return;
    double all = 0; for (int j = 0; j < s_gp_sums; j++) all += s_gp_sum[j].ms;
    fprintf(stderr, "[GPUPASS] %.3f ms per batch over %u batches%c", all / s_gp_batches, s_gp_batches, 10);
    for (int k = 0; k < s_gp_sums; k++) {
        int m = -1; for (int j = 0; j < s_gp_sums; j++) if (s_gp_sum[j].ms >= 0 && (m < 0 || s_gp_sum[j].ms > s_gp_sum[m].ms)) m = j;
        if (m < 0) break;
        fprintf(stderr, "[GPUPASS]   %.3f ms  %s 0x%08X %ux%u  %.1f passes  %.1f draws%c", s_gp_sum[m].ms / s_gp_batches,
                s_gp_sum[m].k.nc ? "depth" : "color", s_gp_sum[m].k.off, s_gp_sum[m].k.w, s_gp_sum[m].k.h,
                (double)s_gp_sum[m].n / s_gp_batches, (double)s_gp_sum[m].draws / s_gp_batches, 10);
        s_gp_sum[m].ms = -1;
    }
    s_gp_sums = 0; s_gp_batches = 0;
}

/* A host can set this to be told once when the graphics device is lost: every
 * D3D12 call fails from then on and the picture stops, while the game runs on. */
void (*g_rsx_device_lost_hook)(const char* where, long reason);

static void device_lost_check(const char* where)
{
    static int told;
    if (told) return;
    const HRESULT rr = s_d3d.device->lpVtbl->GetDeviceRemovedReason(s_d3d.device);
    if (rr == S_OK) return;
    told = 1;
    fprintf(stderr, "[D3D12] graphics device lost in %s, reason 0x%08lX\n", where, (unsigned long)rr);
    if (g_rsx_device_lost_hook) g_rsx_device_lost_hook(where, (long)rr);
}

#include "rsx_d3d12_recorder.h"
#include "rsx_d3d12_jobs.h"

/* A fence value the GPU reaches once it has done everything submitted so far. */
static void frame_settle(void);
static u64 gpu_signal(void)
{
    frame_settle();
    const u64 v = ++s_d3d.fence_values[s_d3d.frame_index];
    rec_signal(v);
    return v;
}

static void wait_for_fence(u64 want)
{
    if (s_d3d.fence->lpVtbl->GetCompletedValue(s_d3d.fence) < want) {
        s_d3d.fence->lpVtbl->SetEventOnCompletion(s_d3d.fence, want, s_d3d.fence_event);
        /* NEVER wait unbounded here: this runs on the vblank ticker, which also
         * drives the guest's vblank handlers, the FIFO drain, and the fence
         * publication. A device removal (TDR) leaves the D3D12 fence unsignaled
         * forever and an INFINITE wait silently froze the ENTIRE emulation --
         * observed on LBP as a boot that died the moment the 2048x2048
         * offscreen RT was created (last log line), every guest thread parked.
         * Degrade loudly instead: bounded waits + the removal reason, then
         * carry on (subsequent D3D calls fail visibly but the game keeps
         * running headless). */
        for (int tries = 0; tries < 3; tries++) {
            if (WaitForSingleObject(s_d3d.fence_event, 2000) != WAIT_TIMEOUT)
                return;
            HRESULT rr = s_d3d.device->lpVtbl->GetDeviceRemovedReason(s_d3d.device);
            printf("[D3D12] wait_for_gpu STUCK %ds: want %llu got %llu removed=0x%08lX\n",
                   2 * (tries + 1),
                   (unsigned long long)want,
                   (unsigned long long)s_d3d.fence->lpVtbl->GetCompletedValue(s_d3d.fence),
                   (long)rr);
            fflush(stdout);
            if (rr != 0 /* S_OK: device still alive, keep waiting a bit */) {
                device_lost_check("wait_for_gpu");
                break;
            }
        }
    }
}
static void wait_for_gpu(void) { if (s_bt_on) bt_cancel(); wait_for_fence(gpu_signal()); }

/* Pipelines evicted from the FP cache while command lists that bind them may
 * still be recorded or in flight. Releasing them at eviction freed shader
 * memory the GPU then executed: "Shader Program Header Error" TDRs (nvlddmkm
 * 13/153) a few minutes into NCAA 14. Each waits until the batch that evicted
 * it is done, by the batch's number: a fence value would not do, as a wait in
 * the middle of recording passes it before the batch is submitted. */
#define PSO_GRAVE_MAX 32768
static struct { ID3D12PipelineState* pso; u64 tag; } s_pso_grave[PSO_GRAVE_MAX];
static u32 s_pso_grave_n;
static u32 s_pso_gen;      /* counts the times pipelines were freed in the middle of a batch */
static void pso_retire(ID3D12PipelineState* p)
{
    if (!p) return;
    if (s_pso_grave_n >= PSO_GRAVE_MAX) {   /* overflow: drain the GPU, then free all */
        wait_for_gpu();
        for (u32 i = 0; i < s_pso_grave_n; i++) s_pso_grave[i].pso->lpVtbl->Release(s_pso_grave[i].pso);
        s_pso_grave_n = 0; s_pso_gen++;
    }
    s_pso_grave[s_pso_grave_n].pso = p; s_pso_grave[s_pso_grave_n].tag = s_batch_no; s_pso_grave_n++;
}
#include "rsx_d3d12_texmem.h"
/* The same for textures and their upload buffers, which the batch before may still read. */
static struct { ID3D12Resource* res; u64 tag; TexMem mem; } *s_res_grave; static u32 s_res_grave_n, s_res_grave_cap;
static void res_retire_mem(ID3D12Resource* r, TexMem mem)       /* mem: its place in a block, free again when r is */
{
    if (!r) return;
    if (s_res_grave_n == s_res_grave_cap) {
        const u32 cap = s_res_grave_cap ? s_res_grave_cap * 2u : 256u;
        void* m = realloc(s_res_grave, cap * sizeof *s_res_grave);
        if (!m) { wait_for_gpu(); r->lpVtbl->Release(r); tm_free(mem); return; }
        s_res_grave = m; s_res_grave_cap = cap;
    }
    s_res_grave[s_res_grave_n].res = r; s_res_grave[s_res_grave_n].mem = mem; s_res_grave[s_res_grave_n++].tag = s_batch_no;
}
static void res_retire(ID3D12Resource* r) { const TexMem none = { 0, 0 }; res_retire_mem(r, none); }
static void grave_collect(u64 done)      /* done: the last batch the GPU has finished */
{
    u32 w = 0;
    for (u32 i = 0; i < s_res_grave_n; i++) {
        if (s_res_grave[i].tag <= done) { s_res_grave[i].res->lpVtbl->Release(s_res_grave[i].res); tm_free(s_res_grave[i].mem); }
        else s_res_grave[w++] = s_res_grave[i];
    }
    s_res_grave_n = w; w = 0;
    for (u32 i = 0; i < s_pso_grave_n; i++) {
        if (s_pso_grave[i].tag <= done) s_pso_grave[i].pso->lpVtbl->Release(s_pso_grave[i].pso);
        else s_pso_grave[w++] = s_pso_grave[i];
    }
    s_pso_grave_n = w;
}

/* The picture was handed to the recorder: what follows from showing it is still to be done. */
static int s_unsettled;
static void gx_out_resize(void);
static void gx_options_take(void);
/* The extra pictures (rsx_d3d12_between.h) of the batch before the last may still read the half that is written next. On a busy card that
 * is several ms, and right after a picture the title mostly has nothing to draw yet. So the wait is made by whatever needs the half first. */
static int s_half_owed; static double s_half_waited;
static void half_wait(void);
static inline void half_ready(void) { if (s_half_owed) half_wait(); }
static void next_buffer(void)
{
    const u64 current_fence = s_d3d.fence_values[s_d3d.frame_index];
    const u32 was = s_d3d.frame_index;
    if (!s_bt_on) s_d3d.frame_index = s_d3d.swap_chain->lpVtbl->GetCurrentBackBufferIndex(s_d3d.swap_chain);
    else if (s_present_this_frame) s_d3d.frame_index ^= 1u;

    /* Nothing was presented: the value is this batch's own, and nothing needs it done yet. */
    if (!(gpu_overlap() && s_d3d.frame_index == was) &&
        s_d3d.fence->lpVtbl->GetCompletedValue(s_d3d.fence) < s_d3d.fence_values[s_d3d.frame_index]) {
        s_d3d.fence->lpVtbl->SetEventOnCompletion(
            s_d3d.fence, s_d3d.fence_values[s_d3d.frame_index], s_d3d.fence_event);
        if (WaitForSingleObject(s_d3d.fence_event, 2000) == WAIT_TIMEOUT) {
            HRESULT rr = s_d3d.device->lpVtbl->GetDeviceRemovedReason(s_d3d.device);
            printf("[D3D12] FENCE STUCK 2s: want %llu got %llu removed=0x%08lX\n",
                   (unsigned long long)s_d3d.fence_values[s_d3d.frame_index],
                   (unsigned long long)s_d3d.fence->lpVtbl->GetCompletedValue(s_d3d.fence),
                   (long)rr);
            device_lost_check("move_to_next_frame");
        }
    }

    s_d3d.fence_values[s_d3d.frame_index] = current_fence + 1;
    if (!s_half_owed) grave_collect(s_batch_no - 2u);
}
/* Before anything that needs the buffer that is drawn next, or a new fence value. */
static void frame_settle(void)
{
    if (!s_unsettled) return;
    s_unsettled = 0; rec_sync();
    if (FAILED(s_rec.shown)) device_lost_check("Present");
    gx_out_resize(); gx_options_take();
    next_buffer();
}
static void move_to_next_frame(void)
{
    rec_signal(s_d3d.fence_values[s_d3d.frame_index]);
    s_batch_no++;                                       /* what is let go from here on belongs to the next batch */
    if (!s_unsettled) next_buffer();
}

static int off_rt_find(u32 off);
static D3D12_CPU_DESCRIPTOR_HANDLE off_rt_rtv(int slot);
static void off_rt_transition(int slot, D3D12_RESOURCE_STATES to);
static u64 s_rt_wseq[MAX_OFF_RTS];   /* write sequence of the last draw, clear or copy into each target */
static void rt_note_write(int rt);
static int mip_chain_base(int c);
#include "rsx_d3d12_enhance.h"

/* ---------------------------------------------------------------------------
 * Render a frame (clear + present)
 * -----------------------------------------------------------------------*/

/* Write the mapped readback buffer (R8G8B8A8, row pitch = readback_pitch) out
 * as a 24-bit bottom-up BMP. Debug-only. */
/* Name prefix for the next readback dump: lets the same writer emit the
 * backbuffer and the screen-copy texture under different filenames. */
static const char* s_dump_name = NULL;
static u32 s_dump_w, s_dump_h;      /* the picture readback_buf holds */

static void dump_backbuffer_bmp(void)
{
    if (!s_d3d.readback_buf) return;
    void* mapped = NULL;
    D3D12_RANGE rr = {0, (SIZE_T)s_d3d.readback_pitch * s_dump_h};
    if (FAILED(s_d3d.readback_buf->lpVtbl->Map(s_d3d.readback_buf, 0, &rr, &mapped)) || !mapped)
        return;

    static int idx = 0;
    char path[512];
    const char* dir = getenv("CELLMARK_DUMP_DIR");   /* default: current dir */
    snprintf(path, sizeof(path), "%s%s%s_%03d.bmp",
             dir ? dir : "", dir ? "/" : "", s_dump_name ? s_dump_name : "frame", idx++);
    FILE* f = fopen(path, "wb");
    if (f) {
        u32 w = s_dump_w, h = s_dump_h;
        u32 padded = (w * 3 + 3) & ~3u;
        u32 imgsz  = padded * h;
        u32 filesz = 54 + imgsz;
        unsigned char hdr[54] = {0};
        hdr[0] = 'B'; hdr[1] = 'M';
        hdr[2]=filesz&0xFF; hdr[3]=(filesz>>8)&0xFF; hdr[4]=(filesz>>16)&0xFF; hdr[5]=(filesz>>24)&0xFF;
        hdr[10]=54; hdr[14]=40;
        hdr[18]=w&0xFF; hdr[19]=(w>>8)&0xFF; hdr[20]=(w>>16)&0xFF; hdr[21]=(w>>24)&0xFF;
        hdr[22]=h&0xFF; hdr[23]=(h>>8)&0xFF; hdr[24]=(h>>16)&0xFF; hdr[25]=(h>>24)&0xFF;
        hdr[26]=1; hdr[28]=24;
        hdr[34]=imgsz&0xFF; hdr[35]=(imgsz>>8)&0xFF; hdr[36]=(imgsz>>16)&0xFF; hdr[37]=(imgsz>>24)&0xFF;
        fwrite(hdr, 1, 54, f);
        unsigned char* row = (unsigned char*)malloc(padded);
        if (row) {
            memset(row, 0, padded);
            for (int y = (int)h - 1; y >= 0; y--) {   /* BMP is bottom-up */
                unsigned char* src = (unsigned char*)mapped + (u32)y * s_d3d.readback_pitch;
                for (u32 x = 0; x < w; x++) {
                    row[x*3+0] = src[x*4+2]; /* B */
                    row[x*3+1] = src[x*4+1]; /* G */
                    row[x*3+2] = src[x*4+0]; /* R */
                }
                fwrite(row, 1, padded, f);
            }
            free(row);
        }
        fclose(f);
        printf("[D3D12] dumped %s (%ux%u)\n", path, s_dump_w, s_dump_h);
    }
    D3D12_RANGE wr = {0, 0};
    s_d3d.readback_buf->lpVtbl->Unmap(s_d3d.readback_buf, 0, &wr);
}

/* ---------------------------------------------------------------------------
 * RSX frame capture ("rsxcap") -- a purpose-built GPU debugger. RSX_CAP=start
 * [:count[:stride]] snapshots whole frames to <RSX_CAP_DIR>/frame_NN/: a text
 * manifest of every op (in submission order, with full surface/shader/texture
 * state) plus a BMP of the backbuffer and every offscreen colour RT used that
 * frame. One frame, captured atomically -- no cross-frame guessing.
 * -----------------------------------------------------------------------*/

/* Shared 24-bit BMP writer for readbacks. R8G8B8A8_UNORM straight; the half/
 * float RT formats are |v|-tonemapped so signed/HDR data is visible. */
static void cap_write_bmp(const char* path, const void* mapped, u32 w, u32 h,
                          u32 pitch, u32 dxgi)
{
    FILE* f = fopen(path, "wb");
    if (!f) return;
    u32 rowb = (w * 3 + 3) & ~3u, datasz = rowb * h;
    u8 hdr[54] = {0};
    hdr[0] = 'B'; hdr[1] = 'M';
    *(u32*)(hdr+2) = 54 + datasz; *(u32*)(hdr+10) = 54; *(u32*)(hdr+14) = 40;
    *(int*)(hdr+18) = (int)w; *(int*)(hdr+22) = (int)h;
    *(u16*)(hdr+26) = 1; *(u16*)(hdr+28) = 24; *(u32*)(hdr+34) = datasz;
    fwrite(hdr, 1, 54, f);
    double st_sum[4] = {0, 0, 0, 0}; float st_max[4] = {-1e30f, -1e30f, -1e30f, -1e30f}; u64 st_n = 0;
    u8* line = (u8*)malloc(rowb);
    if (line) for (int y = (int)h - 1; y >= 0; y--) {   /* BMP is bottom-up */
        const u8* srow = (const u8*)mapped + (u64)y * pitch;
        memset(line, 0, rowb);
        for (u32 x = 0; x < w; x++) {
            float rv, gv, bv;
            if (dxgi == DXGI_FORMAT_R16G16B16A16_FLOAT) {
                const u16* hp = (const u16*)(srow + (u64)x * 8);
                float v[3];
                for (int c = 0; c < 3; c++) {
                    u16 hv = hp[c]; u32 s = (hv>>15)&1, e = (hv>>10)&0x1F, m = hv&0x3FF; float fv;
                    if (e == 0) fv = (float)m / 16777216.0f;
                    else { u32 fb = (s<<31)|((e-15+127)<<23)|(m<<13); memcpy(&fv,&fb,4); }
                    v[c] = fv;
                }
                rv = v[0]; gv = v[1]; bv = v[2];
            } else if (dxgi == DXGI_FORMAT_R32G32B32A32_FLOAT) {
                const float* fp = (const float*)(srow + (u64)x * 16);
                rv = fp[0]; gv = fp[1]; bv = fp[2];
            } else {
                const u8* p = srow + (u64)x * 4;
                rv = p[0]/255.0f; gv = p[1]/255.0f; bv = p[2]/255.0f;
            }
            { float av;
              if (dxgi == DXGI_FORMAT_R16G16B16A16_FLOAT) {
                  u16 hv = ((const u16*)(srow + (u64)x * 8))[3]; u32 sg = (hv>>15)&1, e = (hv>>10)&0x1F, m = hv&0x3FF;
                  if (e == 0) av = (float)m / 16777216.0f; else { u32 fb = (sg<<31)|((e-15+127)<<23)|(m<<13); memcpy(&av,&fb,4); }
              } else if (dxgi == DXGI_FORMAT_R32G32B32A32_FLOAT) av = ((const float*)(srow + (u64)x * 16))[3];
              else av = (srow + (u64)x * 4)[3] / 255.0f;
              st_sum[3] += av; if (av > st_max[3]) st_max[3] = av; }
            st_sum[0] += rv; st_sum[1] += gv; st_sum[2] += bv; st_n++;
            if (rv > st_max[0]) st_max[0] = rv; if (gv > st_max[1]) st_max[1] = gv; if (bv > st_max[2]) st_max[2] = bv;
            float ar = rv<0?-rv:rv, ag = gv<0?-gv:gv, ab = bv<0?-bv:bv;
            if (ar>1) ar=1; if (ag>1) ag=1; if (ab>1) ab=1;
            line[x*3+0] = (u8)(ab*255.0f);
            line[x*3+1] = (u8)(ag*255.0f);
            line[x*3+2] = (u8)(ar*255.0f);
        }
        fwrite(line, 1, rowb, f);
    }
    free(line);
    fclose(f);
    /* The raw values: an HDR target clips at 1.0 in the BMP, which hides
     * whether a dark image is dark or merely mis-exposed. */
    if (st_n) fprintf(stderr, "[RSXCAP] %s %ux%u dxgi=%u mean=(%.4g, %.4g, %.4g, a %.4g) max=(%.4g, %.4g, %.4g, a %.4g)%c",
                      path, w, h, dxgi, st_sum[0] / st_n, st_sum[1] / st_n, st_sum[2] / st_n, st_sum[3] / st_n,
                      st_max[0], st_max[1], st_max[2], st_max[3], 10);
}

/* Copy one GPU resource into a fresh readback buffer and write it as a BMP.
 * Self-contained: waits, resets the frame command list, copies, executes,
 * waits, maps. `prior` is the resource's current tracked state (restored after
 * the copy so the caller's state tracking stays valid). */
static void cap_readback_write(ID3D12Resource* res, u32 w, u32 h, u32 dxgi,
                               D3D12_RESOURCE_STATES prior, u32 fi, const char* path)
{
    if (!res || !w || !h) return;
    u32 bpp = (dxgi == DXGI_FORMAT_R16G16B16A16_FLOAT) ? 8 :
              (dxgi == DXGI_FORMAT_R32G32B32A32_FLOAT) ? 16 : 4;
    u32 pitch = (w * bpp + 255) & ~255u;

    ID3D12Resource* rb = NULL;
    D3D12_HEAP_PROPERTIES hp = {0}; hp.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC rd = {0};
    rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    rd.Width = (u64)pitch * h; rd.Height = 1; rd.DepthOrArraySize = 1;
    rd.MipLevels = 1; rd.SampleDesc.Count = 1;
    rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    { HRESULT chr = s_d3d.device->lpVtbl->CreateCommittedResource(
            s_d3d.device, &hp, D3D12_HEAP_FLAG_NONE, &rd,
            D3D12_RESOURCE_STATE_COPY_DEST, NULL,
            &IID_ID3D12Resource, (void**)&rb);
      if (FAILED(chr) || !rb) {
          fprintf(stderr, "[RSXCAP] readback buffer %ux%u failed hr=0x%08lX removed=0x%08lX -> %s%c",
                  w, h, (long)chr, (long)s_d3d.device->lpVtbl->GetDeviceRemovedReason(s_d3d.device), path, 10);
          return; } }

    wait_for_gpu();
    s_d3d.cmd_allocators[fi]->lpVtbl->Reset(s_d3d.cmd_allocators[fi]);
    s_d3d.cmd_list->lpVtbl->Reset(s_d3d.cmd_list, s_d3d.cmd_allocators[fi], NULL);

    D3D12_RESOURCE_BARRIER b = {0};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = res;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    if (prior != D3D12_RESOURCE_STATE_COPY_SOURCE) {
        b.Transition.StateBefore = prior;
        b.Transition.StateAfter  = D3D12_RESOURCE_STATE_COPY_SOURCE;
        s_d3d.cmd_list->lpVtbl->ResourceBarrier(s_d3d.cmd_list, 1, &b);
    }

    D3D12_TEXTURE_COPY_LOCATION dst = {0}, src = {0};
    dst.pResource = rb; dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    dst.PlacedFootprint.Footprint.Format = (DXGI_FORMAT)dxgi;
    dst.PlacedFootprint.Footprint.Width = w; dst.PlacedFootprint.Footprint.Height = h;
    dst.PlacedFootprint.Footprint.Depth = 1; dst.PlacedFootprint.Footprint.RowPitch = pitch;
    src.pResource = res; src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    src.SubresourceIndex = 0;
    s_d3d.cmd_list->lpVtbl->CopyTextureRegion(s_d3d.cmd_list, &dst, 0, 0, 0, &src, NULL);
        /* TEXUP_DBG=1: texture uploads per second. A cache that misses every
         * draw re-uploads megabytes per frame, which is the kind of GPU work
         * that trips a 2-second TDR while looking like nothing in a draw count. */
        { static int td = -1; if (td < 0) td = getenv("TEXUP_DBG") ? 1 : 0;
          if (td) { static long long n = 0, bytes = 0; static clock_t t0 = 0;
              n++; bytes += (long long)pitch * h;
              const clock_t now = clock();
              if (!t0) t0 = now;
              if (now - t0 >= CLOCKS_PER_SEC) {
                  fprintf(stderr, "[TEXUP] %lld uploads/s, %.1f MB/s\n",
                          n, bytes / 1048576.0);
                  n = 0; bytes = 0; t0 = now; } } }

    if (prior != D3D12_RESOURCE_STATE_COPY_SOURCE) {
        b.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
        b.Transition.StateAfter  = prior;
        s_d3d.cmd_list->lpVtbl->ResourceBarrier(s_d3d.cmd_list, 1, &b);
    }

    s_d3d.cmd_list->lpVtbl->Close(s_d3d.cmd_list);
    rec_execute();
    wait_for_gpu();

    void* mp = NULL; D3D12_RANGE rr = {0, (SIZE_T)pitch * h};
    { HRESULT mhr = rb->lpVtbl->Map(rb, 0, &rr, &mp);
      if (SUCCEEDED(mhr) && mp) {
        cap_write_bmp(path, mp, w, h, pitch, dxgi);
        D3D12_RANGE wr = {0, 0};
        rb->lpVtbl->Unmap(rb, 0, &wr);
      } else fprintf(stderr, "[RSXCAP] map failed hr=0x%08lX -> %s%c", (long)mhr, path, 10); }
    rb->lpVtbl->Release(rb);
}

static int mesh_on(void);
static void rsx_capture_frame(u32 fi, u32 ndraws, u32 capidx)
{
    char dir[300]; const char* base = getenv("RSX_CAP_DIR");
    if (!base || !*base) base = "rsxcap";
    CreateDirectoryA(base, NULL);
    snprintf(dir, sizeof dir, "%s/frame_%02u", base, capidx);
    CreateDirectoryA(dir, NULL);
    char path[512];

    /* Manifest: every op in submission order with full state. */
    snprintf(path, sizeof path, "%s/manifest.txt", dir);
    FILE* mf = fopen(path, "w");
    if (mf) {
        fprintf(mf, "frame_count=%llu draws=%u backbuffer=%ux%u\n",
                (unsigned long long)s_d3d.frame_count, ndraws, s_d3d.width, s_d3d.height);
        for (int i = 0; i < MAX_OFF_RTS; i++)
            if (s_d3d.off_rt[i].res)
                fprintf(mf, "offrt[%d] off=0x%08X %ux%u dxgi=%u\n", i, s_d3d.off_rt[i].off,
                        s_d3d.off_rt[i].w, s_d3d.off_rt[i].h, s_d3d.off_rt[i].dxgi);
        fprintf(mf, "--- ops ---\n");
        for (u32 d = 0; d < ndraws && d < MAX_DRAWS; d++) {
            const D3D12DrawRecord* r = &s_d3d.draws[d];
            if (r->is_clear)
                fprintf(mf, "op%03u CLEAR rt=0x%08X mrt=0x%X/0x%X/0x%X cc=(%.3f,%.3f,%.3f,%.3f)\n",
                        d, r->rt_off, r->rt_mrt[0], r->rt_mrt[1], r->rt_mrt[2],
                        r->cc[0], r->cc[1], r->cc[2], r->cc[3]);
            else {
                fprintf(mf, "op%03u DRAW  rt=0x%08X mrt=0x%X/0x%X/0x%X vp=%u,%u,%ux%u z=0x%08X fp=0x%08X vs=%d "
                            "n=%u cmask=%X blend=%d bk=0x%X t0=0x%08X t1=0x%08X t2=0x%08X t3=0x%08X\n",
                        d, r->rt_off, r->rt_mrt[0], r->rt_mrt[1], r->rt_mrt[2],
                        r->vp_x, r->vp_y, r->vp_w, r->vp_h, r->zeta_off,
                        r->fp_addr, r->vs_idx, r->vertex_count, r->cmask, r->blend, r->blend_key,
                        r->tex[0].raw, r->tex[1].raw, r->tex[2].raw, r->tex[3].raw);
                /* The draw's vertex program, by the hash VP_DUMP_DIR names its file with
                 * (vp_<hash>.hlsl), so a manifest entry can be tied to its program. */
                if (r->vs_idx >= 0 && r->vs_idx < s_d3d.vp_vs_n)
                    fprintf(mf, "      vshash=%08X\n", s_d3d.vp_vs[r->vs_idx].hash);
                /* Position bounds of the CPU-expanded vertices (attribute 0, first float4 of each record):
                 * zero or NaN positions rasterize nothing, whatever the pipeline state. Only with MESH_CACHE=0:
                 * a kept mesh is in another buffer, and the record's mark is gone by now. */
                if (s_d3d.vp_vb_mapped && r->is_vp && !r->gpufetch && !mesh_on() && r->vertex_count && r->vertex_count <= 65536) {
                    const u8* vb = (const u8*)s_d3d.vp_vb_mapped +
                        (u64)(s_d3d.vp_parity ^ 1) * MAX_VERTICES * VP_VERT_STRIDE + r->vb_byte_offset;
                    float mn[4] = {1e30f, 1e30f, 1e30f, 1e30f}, mx[4] = {-1e30f, -1e30f, -1e30f, -1e30f};
                    u32 zero = 0, nan = 0;
                    for (u32 k = 0; k < r->vertex_count; k++) {
                        const float* f = (const float*)(vb + (u64)k * VP_VERT_STRIDE);
                        if (f[0] == 0.0f && f[1] == 0.0f && f[2] == 0.0f) zero++;
                        for (int c = 0; c < 4; c++) {
                            if (f[c] != f[c]) { nan++; continue; }
                            if (f[c] < mn[c]) mn[c] = f[c];
                            if (f[c] > mx[c]) mx[c] = f[c]; } }
                    fprintf(mf, "      a0bbox=(%g %g %g %g)..(%g %g %g %g) zero=%u nan=%u of %u\n",
                            mn[0], mn[1], mn[2], mn[3], mx[0], mx[1], mx[2], mx[3], zero, nan, r->vertex_count);
                }
                /* RSX_CAP_HLSL=1: the draw's fragment program, decompiled from
                 * its record-time snapshot, one file per distinct program. */
                { static int on = -1; if (on < 0) on = getenv("RSX_CAP_HLSL") ? 1 : 0;
                  if (on && d < 4096 && s_cap_fpsnap[d] && s_fps_arena) {
                      extern int rsx_fp_decompile(const u8*, u32, u32, char*, u32);
                      extern u32 rsx_fp_program_size(const u8*, u32);
                      const u8* src = s_fps_arena + s_cap_fpsnap[d] - 1u;
                      u32 psz = rsx_fp_program_size(src, FP_MAX_BYTES); if (!psz || psz > FP_MAX_BYTES) psz = 256;
                      u32 fh = 2166136261u; for (u32 q = 0; q < psz; q++) { fh ^= src[q]; fh *= 16777619u; }
                      char pth[700]; snprintf(pth, sizeof pth, "%s/fp_%08X.hlsl", dir, fh);
                      FILE* hf = fopen(pth, "r");
                      if (hf) fclose(hf);
                      else { static char hb[262144];
                             if (rsx_fp_decompile(src, FP_MAX_BYTES, r->fp_ctrl & ~FP_CTRL_SRGB_OUT, hb, sizeof hb) > 0) {
                                 hf = fopen(pth, "w"); if (hf) { fputs(hb, hf); fclose(hf); } } }
                      extern u32 rsx_fp_code_hash(const u8*, u32);
                      fprintf(mf, "      hlsl=fp_%08X.hlsl (%u bytes) code=%08X\n", fh, psz,
                              rsx_fp_code_hash(src, FP_MAX_BYTES));
                  } }
                for (int u = 0; u < 16; u++)
                    if (TEX_ON(r, u))
                        fprintf(mf, "      t%d off=0x%08X fmt=0x%02X (%s%s) %ux%u remap=0x%04X mips=%u lod=%.2f..%.2f addr=%08X filter=%08X vol=%u gamma=%X expand=%X pitch=%u gpu_rt=%d mipchain=%u\n", u,
                                r->tex[u].off, r->tex[u].fmt,
                                (r->tex[u].fmt & 0x20) ? "LN" : "SZ",
                                (r->tex[u].fmt & 0x40) ? ",NR" : "",
                                r->tex[u].w, r->tex[u].h, r->tex[u].ctrl1 & 0xFFFF, r->tex[u].mips,
                                ((r->tex[u].ctrl0 >> 19) & 0xFFFu) / 256.0, ((r->tex[u].ctrl0 >> 7) & 0xFFFu) / 256.0,
                                r->tex[u].addr, r->tex[u].filter, r->tex[u].vol,
                                rsx_texture_gamma_mask(r->tex[u].fmt,r->tex[u].ctrl1,r->tex[u].filter,r->tex[u].addr),
                                rsx_texture_expand_mask(r->tex[u].fmt,r->tex[u].ctrl1,r->tex[u].filter,r->tex[u].addr), r->tex[u].pitch, r->tex_rt[u],
                                mip_chain_levels_of(r->tex_chain[u]));
                /* Retain CPU-converted UI vertices for glyph UV diagnosis. */
                if (getenv("RSX_CAP_UI") && r->is_vp && !r->gpufetch && !r->indexed &&
                    s_d3d.vp_vb_mapped && r->tex[0].w == 256 && r->tex[0].h == 256 &&
                    (r->tex[0].fmt & 0x9Fu) == 0x85u && r->vertex_count <= 4096) {
                    char upath[700]; snprintf(upath, sizeof upath, "%s/ui_op%04u.vtx", dir, d);
                    FILE* uf = fopen(upath, "wb");
                    if (uf) {
                        const u8* v = (const u8*)s_d3d.vp_vb_mapped +
                            (u64)(s_d3d.vp_parity ^ 1) * MAX_VERTICES * VP_VERT_STRIDE + r->vb_byte_offset;
                        fwrite(v, VP_VERT_STRIDE, r->vertex_count, uf); fclose(uf);
                    }
                }
                /* RSX_CAP_TEX=1: the raw guest bytes of each bound texture's top
                 * level (DXT1/23/45 and the 8-bit-per-channel formats), one file
                 * per address, for offline decoding: is the data wrong or the
                 * sampling? Read at capture time, so a texture the game rewrote
                 * since the draw shows its newer contents. */
                { static int on = -1; if (on < 0) on = getenv("RSX_CAP_TEX") ? 1 : 0;
                  if (on) for (int u = 0; u < 16; u++) {
                      if (!TEX_ON(r, u) || !r->tex[u].off) continue;
                      const u32 bf = r->tex[u].fmt & 0x9Fu, tw = r->tex[u].w, th = r->tex[u].h;
                      u32 nb = 0;   /* the whole mip chain */
                      for (u32 lw = tw, lh = th, l = 0; l < (r->tex[u].mips ? r->tex[u].mips : 1u); l++) {
                          if (bf == 0x86u) nb += ((lw + 3) / 4) * ((lh + 3) / 4) * 8u;
                          else if (bf == 0x87u || bf == 0x88u) nb += ((lw + 3) / 4) * ((lh + 3) / 4) * 16u;
                          else if (bf == 0x85u) nb += lw * lh * 4u;
                          else if (bf == 0x81u) nb += lw * lh;
                          if (lw > 1) lw >>= 1; if (lh > 1) lh >>= 1;
                      }
                      if (!nb || nb > (16u << 20)) continue;
                      char pth[700]; snprintf(pth, sizeof pth, "%s/tex_%08X_%02X_%ux%u.raw", dir,
                                               r->tex[u].off, r->tex[u].fmt, tw, th);
                      FILE* tf = fopen(pth, "rb");
                      if (tf) { fclose(tf); continue; }
                      tf = fopen(pth, "wb");
                      if (tf) { fwrite(vm_base + r->tex[u].off, 1, nb, tf); fclose(tf); }
                  } }
            }
        }
        /* Per-draw VP constant banks for the first few offscreen-RT geometry
         * draws: c[0..3] is the projection row-major for most CG VPs; also scan
         * for the largest non-zero slot so a mis-placed MVP is obvious. Records
         * live at slot==draw-index; parity is post-^1 here (capture is after the
         * frame's vp_parity flip), so read the other half. */
        if (s_d3d.vp_cb_mapped) {
            u32 par = (u32)(s_d3d.vp_parity ^ 1);      /* rows the draw's program does not read hold an older draw's */
            fprintf(mf, "--- vp constants (first offscreen geometry draws) ---\n");
            int shown = 0;
            for (u32 d = 0; d < ndraws && d < MAX_DRAWS && shown < 4; d++) {
                const D3D12DrawRecord* r = &s_d3d.draws[d];
                if (r->is_clear || !r->rt_off) continue;
                const float* c = (const float*)((const char*)s_d3d.vp_cb_mapped
                    + ((u64)par * MAX_DRAWS + (r->vc_from ? r->vc_from - 1u : d)) * VP_CB_STRIDE);
                int last_nz = -1; float maxabs = 0.0f;
                for (int i = 0; i < RSX_MAX_VERTEX_CONSTANTS * 4; i++) {
                    float a = c[i] < 0 ? -c[i] : c[i];
                    if (a > 1e-9f) last_nz = i;
                    if (a > maxabs) maxabs = a;
                }
                fprintf(mf, "op%03u vs=%d lastNZslot=%d maxabs=%.3f\n",
                        d, r->vs_idx, last_nz / 4, maxabs);
                if (shown == 0) {   /* full non-zero slot dump for the 1st draw */
                    for (int s = 0; s <= last_nz / 4; s++) {
                        const float* v = c + s * 4;
                        if ((v[0]||v[1]||v[2]||v[3]))
                            fprintf(mf, "   c[%3d] = %9.4f %9.4f %9.4f %9.4f\n",
                                    s, v[0], v[1], v[2], v[3]);
                    }
                }
                shown++;
            }
            /* Constants of the first two MRT tile draws (viewport 128x256): the skinning bone palette
             * and projection that place a mesh in its tile. */
            { int ts = 0;
              for (u32 d = 0; d < ndraws && d < MAX_DRAWS && ts < 2; d++) {
                const D3D12DrawRecord* r = &s_d3d.draws[d];
                if (r->is_clear || !r->rt_mrt[0] || r->vp_w != 128 || r->vp_h != 256) continue;
                const float* c = (const float*)((const char*)s_d3d.vp_cb_mapped
                    + ((u64)par * MAX_DRAWS + (r->vc_from ? r->vc_from - 1u : d)) * VP_CB_STRIDE);
                fprintf(mf, "--- vp constants of tile draw op%03u (vs=%d) ---\n", d, r->vs_idx);
                for (int s = 0; s < RSX_MAX_VERTEX_CONSTANTS; s++) {
                    const float* v = c + s * 4;
                    if (v[0] || v[1] || v[2] || v[3])
                        fprintf(mf, "   c[%3d] = %9.4f %9.4f %9.4f %9.4f\n", s, v[0], v[1], v[2], v[3]);
                }
                ts++;
              } }
        }
        fclose(mf);
    }

    /* Backbuffer (in PRESENT state at capture time) + every used offscreen RT. */
    snprintf(path, sizeof path, "%s/backbuffer.bmp", dir);
    cap_readback_write(s_d3d.render_targets[fi], s_d3d.hw, s_d3d.hh,
                       DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_STATE_PRESENT, fi, path);
    for (int i = 0; i < MAX_OFF_RTS; i++) {
        OffRT* r = &s_d3d.off_rt[i];
        if (!r->res) continue;
        snprintf(path, sizeof path, "%s/rt_%08X.bmp", dir, r->off);
        cap_readback_write(r->res, rt_hw(r), rt_hh(r), r->dxgi, r->st, fi, path);
    }
    printf("[RSXCAP] frame %llu -> %s (%u ops)\n",
           (unsigned long long)s_d3d.frame_count, dir, ndraws);
}

/* Decompile the captured RSX vertex program to HLSL and build the VP PSO
 * (decompiled VS + atlas alpha-test PS). One-shot per program. */
/* The translator works in static buffers. */
static int vp_decompile(const u8* code, u32 len, char* out, u32 cap)
{
    extern int rsx_vp_decompile(const uint8_t*, u32, char*, u32);
    static SRWLOCK lock = SRWLOCK_INIT;
    AcquireSRWLockExclusive(&lock);
    const int n = rsx_vp_decompile(code, len, out, cap);
    ReleaseSRWLockExclusive(&lock);
    return n;
}

static void compile_vp(void)
{
    const rsx_state* st = s_d3d.current_rsx_state;
    if (!st || st->vp_ucode_bytes < 16 || !s_d3d.vp_root_sig) return;

    static char hlsl[64 * 1024];
    int ni = vp_decompile(st->vp_ucode, st->vp_ucode_bytes, hlsl, sizeof hlsl);
    /* Does this VP read vp_c[0..3]? Gates the garbage-projection fallback:
     * programs keeping their MVP elsewhere (gcm/cube: c[256..259]) must not
     * have c[0..3] stomped nor the viewport z-lane overridden. */
    s_d3d.vp_uses_c03 = (strstr(hlsl, "vp_c[0]") || strstr(hlsl, "vp_c[1]") ||
                         strstr(hlsl, "vp_c[2]") || strstr(hlsl, "vp_c[3]")) ? 1 : 0;
    if (ni <= 0) { printf("[VP] decompile failed (%d)\n", ni); s_d3d.vp_compiled_bytes = st->vp_ucode_bytes; return; }
    if (getenv("VP_DUMP")) {
        FILE* vf = fopen("vp_dump.hlsl", "w");
        if (vf) { fwrite(hlsl, 1, strlen(hlsl), vf); fclose(vf);
                  printf("[VP] dumped vp_dump.hlsl (%d instrs)\n", ni); }
        printf("[VPRAW] first 3 instrs (%u ucode bytes):\n", st->vp_ucode_bytes);
        for (u32 _q = 0; _q < 48 && _q < st->vp_ucode_bytes; _q += 16)
            printf("[VPRAW]  d0=%02X%02X%02X%02X d1=%02X%02X%02X%02X d2=%02X%02X%02X%02X d3=%02X%02X%02X%02X\n",
                st->vp_ucode[_q+0],st->vp_ucode[_q+1],st->vp_ucode[_q+2],st->vp_ucode[_q+3],
                st->vp_ucode[_q+4],st->vp_ucode[_q+5],st->vp_ucode[_q+6],st->vp_ucode[_q+7],
                st->vp_ucode[_q+8],st->vp_ucode[_q+9],st->vp_ucode[_q+10],st->vp_ucode[_q+11],
                st->vp_ucode[_q+12],st->vp_ucode[_q+13],st->vp_ucode[_q+14],st->vp_ucode[_q+15]);
    }

    /* Pixel shader mirrors dbgfont's FP: sample the atlas coverage at TEXCOORD0
     * (VP output o[7]), alpha-test at 0.5, output the vertex color (o[1]). */
    static const char ps[] =
        "Texture2D tex : register(t0); SamplerState smp : register(s0);\n"
        "struct PSIn{ float4 pos:SV_Position; float4 col0:COLOR0; float4 col1:COLOR1; float4 fog:FOG;\n"
        "  float4 t0:TEXCOORD0; float4 t1:TEXCOORD1; float4 t2:TEXCOORD2; float4 t3:TEXCOORD3;\n"
        "  float4 t4:TEXCOORD4; float4 t5:TEXCOORD5; float4 t6:TEXCOORD6; float4 t7:TEXCOORD7; };\n"
        "float4 main(PSIn i):SV_TARGET{ float cov = tex.Sample(smp, i.t0.xy).r;\n"
        "  if (cov <= 0.5) discard; return float4(i.col0.rgb, 1); }\n";

    ID3DBlob *vb=NULL,*pb=NULL,*e=NULL;
    HRESULT hr = D3DCompile(hlsl, strlen(hlsl), "vp", NULL, NULL, "main", "vs_5_0", 0, 0, &vb, &e);
    if (FAILED(hr)) { printf("[VP] VS compile FAIL: %s\n", e?(const char*)e->lpVtbl->GetBufferPointer(e):"?"); if(e)e->lpVtbl->Release(e); s_d3d.vp_compiled_bytes=st->vp_ucode_bytes; return; }
    hr = D3DCompile(ps, sizeof(ps)-1, "vpps", NULL, NULL, "main", "ps_5_0", 0, 0, &pb, &e);
    if (FAILED(hr)) { printf("[VP] PS compile FAIL: %s\n", e?(const char*)e->lpVtbl->GetBufferPointer(e):"?"); if(e)e->lpVtbl->Release(e); if(vb)vb->lpVtbl->Release(vb); s_d3d.vp_compiled_bytes=st->vp_ucode_bytes; return; }

    /* The decompiled VS declares inputs a0:ATTR0 .. a15:ATTR15 and the HLSL
     * compiler keeps whichever the program body reads. D3D12 requires EVERY VS
     * input to have a matching input-layout element (by semantic name+index),
     * so declare all 16 ATTR slots. (The old single "POSITION" element matched
     * NO VS input once the decompiler switched to ATTR semantics -> PSO failed
     * with E_INVALIDARG for every VP, blanking cellmark's text and vkcube.)
     * The VP path uploads only attrib0 to vp_vb (one float4/vertex), so every
     * slot reads that same float4 at offset 0; attributes other than position
     * therefore alias attrib0 for now (colours/uv wrong until the VP path
     * uploads multiple attributes), but geometry is correct and the PSO is
     * valid. */
    D3D12_INPUT_ELEMENT_DESC il[16];
    for (int _e = 0; _e < 16; _e++) {
        il[_e].SemanticName = "ATTR";
        il[_e].SemanticIndex = _e;
        il[_e].Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
        il[_e].InputSlot = 0;
        /* 256-byte generic VP vertex: every ATTRi is a float4 slot at i*16
         * (read_vp_vertex converts each enabled RSX attrib by type; disabled
         * slots hold (0,0,0,1)). Covers tiny3d (a0/a3/a8), SDK gcm samples
         * (a0/a1/a2), dbgfont -- no aliasing. */
        il[_e].AlignedByteOffset = (UINT)(_e * 16);
        il[_e].InputSlotClass = D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA;
        il[_e].InstanceDataStepRate = 0;
    }
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pd = {0};
    pd.pRootSignature = s_d3d.vp_root_sig;
    pd.VS.pShaderBytecode = vb->lpVtbl->GetBufferPointer(vb); pd.VS.BytecodeLength = vb->lpVtbl->GetBufferSize(vb);
    pd.PS.pShaderBytecode = pb->lpVtbl->GetBufferPointer(pb); pd.PS.BytecodeLength = pb->lpVtbl->GetBufferSize(pb);
    pd.InputLayout.pInputElementDescs = il; pd.InputLayout.NumElements = 16;
    pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    pd.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    pd.SampleMask = UINT_MAX;
    pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pd.NumRenderTargets = 1; pd.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
    pd.DSVFormat = DXGI_FORMAT_D24_UNORM_S8_UINT;
    /* Depth test ON (LESS_EQUAL, matching the guest's rsxtiny_DepthTestFunc 515 /
     * CELL_GCM_LEQUAL). Without it the cube's faces drew in submission order and
     * back faces overwrote the front -> you saw through the near face to the
     * darker interior. The depth buffer is bound + cleared to 1.0 each frame. */
    pd.DepthStencilState.DepthEnable = TRUE;
    pd.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
    pd.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL;
    pd.DepthStencilState.StencilEnable = FALSE;
    pd.SampleDesc.Count = 1;
    hr = s_d3d.device->lpVtbl->CreateGraphicsPipelineState(s_d3d.device, &pd, &IID_ID3D12PipelineState, (void**)&s_d3d.pipeline_state_vp);

    /* Second PSO: same VS but a COLOUR-only PS (no texture sample, no alpha
     * discard) for untextured 3D geometry (vkcube's cube). The atlas PS above
     * samples a texture and discards where coverage<=0.5, which blanks any draw
     * with no atlas bound. */
    {
        static const char ps_col[] =
            "struct PSIn{ float4 pos:SV_Position; float4 col0:COLOR0; float4 col1:COLOR1; float4 fog:FOG;\n"
            "  float4 t0:TEXCOORD0; float4 t1:TEXCOORD1; float4 t2:TEXCOORD2; float4 t3:TEXCOORD3;\n"
            "  float4 t4:TEXCOORD4; float4 t5:TEXCOORD5; float4 t6:TEXCOORD6; float4 t7:TEXCOORD7; };\n"
            "float4 main(PSIn i):SV_TARGET{ return float4(i.col0.rgb, 1); }\n";
        ID3DBlob *pcb=NULL,*ec=NULL;
        if (SUCCEEDED(D3DCompile(ps_col, sizeof(ps_col)-1, "vppsc", NULL, NULL,
                                 "main", "ps_5_0", 0, 0, &pcb, &ec)) && pcb) {
            pd.PS.pShaderBytecode = pcb->lpVtbl->GetBufferPointer(pcb);
            pd.PS.BytecodeLength  = pcb->lpVtbl->GetBufferSize(pcb);
            HRESULT hr2 = s_d3d.device->lpVtbl->CreateGraphicsPipelineState(
                s_d3d.device, &pd, &IID_ID3D12PipelineState,
                (void**)&s_d3d.pipeline_state_vp_color);
            printf(SUCCEEDED(hr2) ? "[VP] colour pipeline ready\n"
                                  : "[VP] colour PSO FAIL (0x%08lX)\n", hr2);
            pcb->lpVtbl->Release(pcb);
        }
        if (ec) ec->lpVtbl->Release(ec);
    }
    /* Keep the VS bytecode for guest-FP PSO builds (vp_get_fp_pso); bump the
     * generation so cached FP PSOs built against the old VS are rebuilt. */
    if (s_d3d.vp_vs_blob) s_d3d.vp_vs_blob->lpVtbl->Release(s_d3d.vp_vs_blob);
    s_d3d.vp_vs_blob = vb;
    s_d3d.vp_gen++;
    pb->lpVtbl->Release(pb);
    s_d3d.vp_compiled_bytes = st->vp_ucode_bytes;
    if (SUCCEEDED(hr)) { s_d3d.vp_ready = 1; printf("[VP] pipeline ready (%d instrs)\n", ni); }
    else {
        printf("[VP] PSO creation FAIL (0x%08lX)\n", hr);
        /* Drain the debug layer's message queue to get the EXACT validation
         * reason (E_INVALIDARG is otherwise opaque). One-shot. */
        ID3D12InfoQueue* iq = NULL;
        if (SUCCEEDED(s_d3d.device->lpVtbl->QueryInterface(
                s_d3d.device, &IID_ID3D12InfoQueue, (void**)&iq)) && iq) {
            UINT64 n = iq->lpVtbl->GetNumStoredMessages(iq);
            for (UINT64 mi = 0; mi < n; mi++) {
                SIZE_T len = 0;
                iq->lpVtbl->GetMessage(iq, mi, NULL, &len);
                D3D12_MESSAGE* m = (D3D12_MESSAGE*)malloc(len);
                if (m && SUCCEEDED(iq->lpVtbl->GetMessage(iq, mi, m, &len)))
                    printf("[VP][DBG] %s\n", m->pDescription);
                free(m);
            }
            iq->lpVtbl->Release(iq);
        }
    }
}

/* Build (or fetch) a PSO pairing the current decompiled VS with the guest's
 * FRAGMENT program at fp_addr: read the FP ucode from guest memory, decompile
 * to HLSL (rsx_fp_decompiler), compile, and cache. This replaces the two
 * hardcoded pixel shaders for draws whose FP we can translate -- e.g.
 * gcm/cube's plasma FP `c = tex2D(t0, uv).x; out = (c, 0, c, 1)`. */
#include "rsx_fp_decompiler.h"

/* Hash + compile the CURRENT rsx_state vertex program into the VS cache;
 * returns the cache slot (or -1). Called at draw-record time so each draw
 * carries the VP that was loaded when it was submitted. */
static u32 vp_hash_ucode(const u8* p, u32 n)
{
    u32 h = 2166136261u;
    for (u32 i = 0; i < n; i++) { h ^= p[i]; h *= 16777619u; }
    return h ? h : 1u;
}

/* GPU_VTX: the vertex shader reads the guest's own vertex bytes and decodes them (gvf_record), instead of the CPU expanding
 * every vertex into 16 float4 (256 bytes) per draw; NCAA 14 in-game uploaded >1M expanded vertices a frame that way.
 * On unless GPU_VTX=0. GPU_VTX=check also decodes three vertices of each draw here and compares (slow).
 * It asks nothing of the card beyond feature level 11_0: vs_5_0, a raw buffer read through a root SRV (t20) and one more
 * root constant buffer (b2). When its buffers cannot be made it goes off for the rest of the run (s_gvf_broken). */
static int s_gvf_broken;
static int gpu_vtx_on(void)
{
    static int on = -1;
    if (on < 0) { const char* e = getenv("GPU_VTX"); on = !e || !*e ? 1 : !strcmp(e, "check") ? 2 : atoi(e); }
    return s_gvf_broken ? 0 : on;
}
static int s_vs_gpu;   /* vp_get_vs: build the GPU-fetch variant (rsx_gvf_rewrite) */

/* Vertex programs seen, by a 64-bit hash taken eight bytes at a time: finds a program's slot in vp_vs without
 * the byte-by-byte hash and the walk over every slot. Emptied when a slot is evicted, because that moves them. */
#define VP_FIND_N 4096u
static struct { u64 h; u32 len; int slot; } s_vp_find[VP_FIND_N];     /* slot + 1; 0 = empty */
static u64 vp_hash_fast(const u8* p, u32 n)
{
    u64 h = 0x9E3779B97F4A7C15ull ^ n, w;
    for (u32 i = 0; i + 8 <= n; i += 8) { memcpy(&w, p + i, 8); h = (h ^ w) * 0xD6E8FEB86659FD93ull; h ^= h >> 32; }
    return h;
}

/* RSX_ASPECT. NCAA Football 14's vertex programs for flat pictures, by the hash of their microcode (vp_hash_ucode); the
 * second form is the same program with GPU_VTX. */
#define WIDE_VS_MAIN  0xA37A83F1u   /* menus, HUD, text: the one that gets the two lines below */
#define WIDE_VS_OTHER 0x3DD59DF9u   /* a second one for flat pictures */
#define WIDE_VS_WALL  0x592CCBBAu   /* the dark wall behind the menus, a model */
#define WIDE_VS_PASTE 0x47677DCDu   /* a 3D picture laid over a menu: the player in Edit Player */
static int wide_vs_is(u32 hash, u32 which) { return hash == which || hash == (which ^ GF_VS_XOR); }
/* Two more lines for the main 2D program, steered by vp_posoffset.w, which nothing else uses (wide_2d sets it for a draw).
 * Above 0: a corner at the left or right edge of the title's screen goes to the edge of the picture. Below 0: nothing is
 * drawn beyond the title's screen. Only in a wide picture, so that a program's text is otherwise what it always was. */
static void wide_vs_lines(char* hlsl, size_t cap, u32 hash)
{
    static const char anchor[] = "Out.pos = float4(_p.xyz * vp_posscale.xyz + _p.w * vp_posoffset.xyz, _p.w);";
    static const char add[] = " if (vp_posoffset.w > 0.0 && abs(_p.x) >= vp_posoffset.w * _p.w)"
                              " Out.pos.x = sign(_p.x) * (_p.w + max(abs(_p.x) - _p.w, 0.0) * vp_posscale.x);"
                              " if (vp_posoffset.w < 0.0) Out.pos.x = clamp(Out.pos.x, vp_posoffset.w * _p.w, -vp_posoffset.w * _p.w);";
    if (!s_wide.on || !wide_vs_is(hash, WIDE_VS_MAIN)) return;
    char* const at = strstr(hlsl, anchor);
    const size_t n = sizeof anchor - 1, m = sizeof add - 1;
    if (!at || strlen(hlsl) + m + 1 > cap) {
        static int told; if (!told++) fprintf(stderr, "[WIDE] the 2D program %08X has another shape than expected: strips and the score bar are not handled%c", hash, 10);
        return;
    }
    memmove(at + n + m, at + n, strlen(at + n) + 1);
    memcpy(at + n, add, m);
}

static int vp_get_vs(const rsx_state* st)
{
    if (!st || st->vp_ucode_bytes < 16) return -1;
    /* The last draw's program, unless a word of the store or the start has changed since (vp_dirty). The form that fetches
     * its own vertices (GPU_VTX) is another shader in another slot: each form keeps its own last answer. */
    static struct { const rsx_state* st; int slot; } s_lastv[2] = { { NULL, -1 }, { NULL, -1 } };
    const int form = s_vs_gpu ? 1 : 0;
    if (st->vp_dirty) s_lastv[0].st = s_lastv[1].st = NULL;
    if (st == s_lastv[form].st && s_lastv[form].slot >= 0) return s_lastv[form].slot;
    s_lastv[form].st = st; s_lastv[form].slot = -1; ((rsx_state*)st)->vp_dirty = 0;
    /* Start at the instruction SET_TRANSFORM_PROGRAM_START selects, not at 0.
     * The microcode store holds every resident program -- this title keeps its
     * scene, fluid, caustics and droplet programs in it at once -- so
     * decompiling from 0 ran the scene's transform for every draw. That is why
     * the fluid's 114300 vertices rasterized nothing: they were being pushed
     * through the wrong program.
     * VP_START_OFF=1 restores the old always-from-zero behaviour. */
    u32 vstart = 0;
    { static int off = -1; if (off < 0) off = getenv("VP_START_OFF") ? 1 : 0;
      if (!off) vstart = st->transform_program_start * 16u; }
    if (vstart >= st->vp_ucode_bytes) vstart = 0;
    const u8* vuc = st->vp_ucode + vstart;
    u32 vlen = st->vp_ucode_bytes - vstart;
    /* Hash the program's own bytes, up to its end bit, not everything behind it in the store (as the Metal
     * backend does). A title that keeps several programs resident and uploads another one behind the program it
     * draws with changed that hash on every upload, so nearly every draw missed the cache and ran D3DCompile. */
    { extern u32 rsx_vp_program_size_instrs(const u8*, u32);
      const u32 instrs = rsx_vp_program_size_instrs(vuc, vlen);
      if (instrs) vlen = instrs * 16u; }
    const u64 fast = vp_hash_fast(vuc, vlen) ^ (s_vs_gpu ? 0x5851F42D4C957F2Dull : 0ull);
    const u32 fi = (u32)(fast >> 40) & (VP_FIND_N - 1);
    if (s_vp_find[fi].slot && s_vp_find[fi].h == fast && s_vp_find[fi].len == vlen)
        return s_lastv[form].slot = s_vp_find[fi].slot - 1;
    u32 hash = vp_hash_ucode(vuc, vlen);
    if (s_vs_gpu) hash ^= GF_VS_XOR;     /* GPU-fetch variant of the same program */
    for (int i = 0; i < s_d3d.vp_vs_n; i++)
        if (s_d3d.vp_vs[i].hash == hash) {
            s_vp_find[fi].h = fast; s_vp_find[fi].len = vlen; s_vp_find[fi].slot = i + 1;
            return s_lastv[form].slot = i;
        }
    static char hlsl[262144];
    int ni = vp_decompile(vuc, vlen, hlsl, sizeof hlsl);
    if (ni <= 0) return -1;
    u32 gf_inmask = 0;
    if (s_vs_gpu && !rsx_gvf_rewrite(hlsl, sizeof hlsl, &gf_inmask)) {
        static int _n = 0; if (PS3_LOG_FIRST(_n, 4)) fprintf(stderr, "[GPU_VTX] VS rewrite failed; CPU path for this program%c", 10);
        return -1;
    }
    if (getenv("VP_DUMP")) { static int _d=0; if (PS3_LOG_FIRST(_d, 4)) {
        FILE* f = fopen("vp2_dump.hlsl", _d==1 ? "w" : "a");
        if (f) { fprintf(f, "/* per-draw VS hash pending, %d instrs */%s%s", ni, hlsl, "\n"); fclose(f); } } }
    /* RSX_DBG_VP=<hex tex0 offset>: write the vertex program belonging to the draws
     * that bind that texture. vp2_dump.hlsl holds whichever four programs were
     * compiled first, which need not include the one under investigation -- and
     * reading the wrong program sends you chasing the wrong constants. */
    { static const char* dp = (const char*)1; static u32 wantp = 0; static int done = 0;
      if (dp == (const char*)1) { dp = getenv("RSX_DBG_VP");
                                  wantp = dp ? (u32)strtoul(dp, NULL, 16) : 0; }
      /* RSX_DBG_VP_SIZE=<w>x<h>: match the draw's texture 0 by size instead of by
       * offset (a heap-allocated buffer's offset changes from run to run). */
      static u32 s_wantw = 0, s_wanth = 0, s_wsz = 0, s_dbg_vp_n = 0;
      if (!s_wsz) { s_wsz = 1; const char* z = getenv("RSX_DBG_VP_SIZE");
                    if (z) sscanf(z, "%ux%u", &s_wantw, &s_wanth); }
      if (!wantp && s_wantw) wantp = 1;
      if (wantp && !done && (s_wantw ? (s_d3d.cur_texs[0].set && s_d3d.cur_texs[0].w == s_wantw &&
                                       s_d3d.cur_texs[0].h == s_wanth)
                                     : s_d3d.cur_texs[0].raw == wantp)) {
          /* A size match can hit several programs: write each as duck_vp_<hash>.hlsl. */
          char dn[64]; snprintf(dn, sizeof dn, s_wantw ? "duck_vp_%08X.hlsl" : "duck_vp.hlsl", hash);
          if (!s_wantw || ++s_dbg_vp_n >= 24) done = 1;
          FILE* f = fopen(dn, "w");
          if (f) { fprintf(f, "/* duck VP, %d instrs, tex0=0x%X */%s", ni, wantp, hlsl);
                   fclose(f); }
          fprintf(stderr, "[DUCKVP] wrote %s (%d instrs)%c", dn, ni, 10);
      } }
    /* VP_BYPASS=1: replace the guest transform with a direct map of attribute 0
     * into clip space. If geometry appears with this on, everything from the
     * input layout through raster/depth/present is sound and the fault is the
     * transform (constants or the decompiled program); if it stays blank, the
     * fault is upstream of the shader -- the attribute binding itself. Patched
     * in place, space-padded to the original length so offsets stay valid. */
    /* VP_W_ONE=1: keep the guest transform but force the clip-space w to 1.
     * Different from VP_BYPASS, which replaces the whole position: this tests
     * only the hypothesis that w is wrong. This title's VP ends
     *   { float4 _v = (float4)((vp_c[467]).xxxx); o[0].w = _v.w; }
     * with c467 = (-1, 1, 0, 0), so w = -1 and the clipper discards every
     * vertex. Patched in place, space-padded so offsets stay valid. */
    if (getenv("VP_W_ONE")) {
        static const char anchor[] = "o[0].w = _v.w;";
        static const char repl[]   = "o[0].w = 1.0;";
        char* at = hlsl;
        while ((at = strstr(at, anchor)) != NULL) {
            size_t n = sizeof(anchor) - 1, m = sizeof(repl) - 1;
            memcpy(at, repl, m);
            memset(at + m, ' ', n - m);
            at += n;
        }
    }
    if (getenv("VP_BYPASS")) {
        static const char anchor[] =
            "Out.pos = float4(_p.xyz * vp_posscale.xyz + _p.w * vp_posoffset.xyz, _p.w);";
        static const char repl[] = "Out.pos = float4(v[0].xy * 0.5, 0.5, 1.0);";
        char* at = hlsl;
        while ((at = strstr(at, anchor)) != NULL) {
            size_t n = sizeof(anchor) - 1, m = sizeof(repl) - 1;
            memcpy(at, repl, m);
            memset(at + m, ' ', n - m);
            at += n;
        }
    }
    wide_vs_lines(hlsl, sizeof hlsl, hash);      /* RSX_ASPECT; pipe_vs_text does the same */
    /* VP_CBTEST=1: vp_posscale.x is always 1 in a correctly bound per-draw
     * constant buffer. Where the GPU reads 0 there instead, emit the bypass
     * position -- geometry appearing means the shader saw an empty cbuffer. */
    if (getenv("VP_CBTEST")) {
        static const char anchor[] =
            "Out.pos = float4(_p.xyz * vp_posscale.xyz + _p.w * vp_posoffset.xyz, _p.w);";
        char* at = strstr(hlsl, anchor);
        if (at && strlen(hlsl) + 128 < sizeof hlsl) {
            static const char add[] = " if (vp_posscale.x == 0.0) Out.pos = float4(v[0].xy * 0.5, 0.5, 1.0);";
            const size_t n = sizeof(anchor) - 1, m = sizeof(add) - 1;
            memmove(at + n + m, at + n, strlen(at + n) + 1);
            memcpy(at + n, add, m);
        }
    }
    /* VP_EPI=<1|2|3>: split the position epilogue (diagnostic).
     * 1: shader x/y, z=0.5, w=1.  2: shader x/y/z mapping, w=1.
     * 3: shader x/y/w, z=0.5*w. */
    { const char* ep = getenv("VP_EPI");
      if (ep) {
        static const char anchor[] =
            "Out.pos = float4(_p.xyz * vp_posscale.xyz + _p.w * vp_posoffset.xyz, _p.w);";
        const char* repl = atoi(ep) == 9  ? "Out.pos=float4(_p.xy*.25+float2(vp_c[466].x*.1,0),.5,1);"
                         : atoi(ep) == 10 ? "Out.pos=float4(_p.xy*.25+float2(vp_posscale.x*.1,0),.5,1);"
                         : atoi(ep) == 11 ? "Out.pos=float4(_p.xy*.25+float2(_p.w*.1,0),.5,1);"
                         : atoi(ep) == 12 ? "Out.pos=float4(_p.xy*.25*_p.w,.5,1);"
                         : atoi(ep) == 13 ? "Out.pos=float4(_p.xy*.25,.5*_p.w,_p.w);"
                         : atoi(ep) == 14 ? "Out.pos=float4(_p.xy*.25,.5,_p.w);"
                         : atoi(ep) == 18 ? "Out.pos=float4(_p.xy*.25,.5,1);o[5]=_p.wwww;"
                         : atoi(ep) == 19 ? "Out.pos=float4(_p.xy*.25,.5,_p.w*_p.w);"
                         : atoi(ep) == 20 ? "Out.pos=float4(_p.xy*.25*_p.w,.5*_p.w,_p.w);"
                         : atoi(ep) == 15 ? "Out.pos=float4(_p.xy*.25,.5,_p.w*0+1);"
                         : atoi(ep) == 16 ? "Out.pos=float4(_p.xy*.25,.5,max(_p.w,1));"
                         : atoi(ep) == 17 ? "Out.pos=float4(_p.xy*.25,.5,abs(_p.w));"
                         : atoi(ep) == 6 ?"Out.pos = float4(_p.xy, 0.5, 1.0); if (vp_c[466].x != 1.0) Out.pos.x = 9.0;"
                         : atoi(ep) == 4 ?"Out.pos = float4(_p.xy, 0.5, 1.0); if (_p.w != 1.0) Out.pos.x = 9.0;"
                         : atoi(ep) == 5 ? "Out.pos = float4(_p.xy, 0.5, 1.0); if (!(_p.w > 0.0)) Out.pos.x = 9.0;"
                         : atoi(ep) == 1 ? "Out.pos = float4(_p.xy, 0.5, 1.0);"
                         : atoi(ep) == 2 ? "Out.pos = float4(_p.xy, _p.z * vp_posscale.z + _p.w * vp_posoffset.z, 1.0);"
                         :                 "Out.pos = float4(_p.xy, 0.5 * _p.w, _p.w);";
        char* at = strstr(hlsl, anchor);
        if (at) { const size_t n = sizeof(anchor) - 1, m = strlen(repl);
                  if (m <= n) { memcpy(at, repl, m); memset(at + m, ' ', n - m); } } } }
    /* VP_DUMP_DIR=<dir>: write every per-draw VS as <dir>/vp_<hash>.hlsl. */
    { const char* dd = getenv("VP_DUMP_DIR");
      if (dd) { char pth[600]; snprintf(pth, sizeof pth, "%s/vp_%08X.hlsl", dd, hash);
                FILE* f = fopen(pth, "w"); if (f) { fprintf(f, "/* %d instrs\n", ni);
                    for (u32 q = 0; q + 16 <= vlen; q += 16) {   /* raw ucode, 4 BE words per instruction */
                        fprintf(f, " * [%2u]", q / 16);
                        for (int k = 0; k < 4; k++) { const u8* b = vuc + q + k * 4;
                            fprintf(f, " %02X%02X%02X%02X", b[3], b[2], b[1], b[0]); }
                        fprintf(f, "\n"); }
                    fprintf(f, " */\n%s", hlsl); fclose(f); } } }
    /* A worker compiles it while the rest of the batch is recorded (rsx_d3d12_pipelines.c). */
    rsx_pipe_vs(hash, vuc, vlen, hlsl, 1, s_vs_gpu);
    int slot;
    if (s_d3d.vp_vs_n < VP_VS_CACHE) slot = s_d3d.vp_vs_n++;
    else {  /* evict slot 0 */
        memmove(&s_d3d.vp_vs[0], &s_d3d.vp_vs[1], sizeof(VPVSEntry)*(VP_VS_CACHE-1));
        memset(s_vp_find, 0, sizeof s_vp_find);
        s_lastv[!form].st = NULL;        /* its slot has moved */
        slot = VP_VS_CACHE - 1;
    }
    s_d3d.vp_vs[slot].hash = hash; s_d3d.vp_vs[slot].gf_state = 0; s_d3d.vp_vs[slot].gf_asked = 0;
    { u32 m = 0; const char* q = hlsl;
      while ((q = strstr(q, "input.a")) != NULL) {
          q += 7; int k = 0, nd = 0;
          while (*q >= '0' && *q <= '9' && nd < 3) { k = k * 10 + (*q - '0'); q++; nd++; }
          if (nd && k < 16) m |= 1u << k;
      }
      if (s_vs_gpu) m = gf_inmask;     /* that form names no inputs: what its body reads */
      s_d3d.vp_vs[slot].in_mask = m ? m : 0xFFFFu; }
    { VPVSEntry* const e = &s_d3d.vp_vs[slot];
      memset(e->c_used, 0, sizeof e->c_used); e->c_indexed = 0;
      for (const char* q = hlsl; (q = strstr(q, "vp_c[")) != NULL;) {
          q += 5;
          if (*q == '(') { const int b = (int)strtoul(q + 1, NULL, 10) + 1; if (!e->c_indexed || b < e->c_indexed) e->c_indexed = b; continue; }
          const u32 k = (u32)strtoul(q, NULL, 10);
          if (k < 512u) e->c_used[k >> 5] |= 1u << (k & 31);
      } }
    s_d3d.vp_vs[slot].uses_c03 =
        (strstr(hlsl, "vp_c[0]") || strstr(hlsl, "vp_c[1]") ||
         strstr(hlsl, "vp_c[2]") || strstr(hlsl, "vp_c[3]")) ? 1 : 0;
    { static int _n=0; if (PS3_LOG_FIRST(_n, 6)) printf("[VP] per-draw VS cached (hash=0x%08X, %d instrs, slot %d)\n", hash, ni, slot); }
    /* Build the base VP pipeline here if it does not exist yet. render_frame's
     * trigger reads s_d3d.current_rsx_state, which by frame end no longer has
     * the microcode -- so for a title that only ever compiles per-draw VS the
     * base pipeline was never built, s_d3d.vp_ready stayed 0, and the VP draw
     * pass it gates dropped every recorded is_vp draw. Here we are at RECORD
     * time with a live state that definitely has microcode. */
    if (!s_d3d.vp_ready && st && st->vp_ucode_bytes >= 16) {
        const rsx_state* prev = s_d3d.current_rsx_state;
        s_d3d.current_rsx_state = st;
        compile_vp();
        s_d3d.current_rsx_state = prev;
    }
    return slot;
}

/* --- Guest blend state -> packed PSO key ----------------------------------
 * RSX blend factors/equation carry GL enums; each SFACTOR/DFACTOR/EQUATION
 * word packs (alpha<<16)|colour. The key packs D3D12 enums so the PSO cache
 * distinguishes real blend modes: bit0 enable, [5:1] srcC, [10:6] dstC,
 * [15:11] srcA, [20:16] dstA, [23:21] opC, [26:24] opA. DeferredShading's
 * light accumulation is additive (ONE,ONE) -- the old hardcoded straight-
 * alpha PSO turned each light pass into a screen-blanking flash. */
static u8 gl_blend_factor_d3d(u32 f, int is_alpha)
{
    switch (f & 0xFFFF) {
    case 0x0000: return D3D12_BLEND_ZERO;
    case 0x0001: return D3D12_BLEND_ONE;
    case 0x0300: return is_alpha ? D3D12_BLEND_SRC_ALPHA     : D3D12_BLEND_SRC_COLOR;
    case 0x0301: return is_alpha ? D3D12_BLEND_INV_SRC_ALPHA : D3D12_BLEND_INV_SRC_COLOR;
    case 0x0302: return D3D12_BLEND_SRC_ALPHA;
    case 0x0303: return D3D12_BLEND_INV_SRC_ALPHA;
    case 0x0304: return D3D12_BLEND_DEST_ALPHA;
    case 0x0305: return D3D12_BLEND_INV_DEST_ALPHA;
    case 0x0306: return is_alpha ? D3D12_BLEND_DEST_ALPHA     : D3D12_BLEND_DEST_COLOR;
    case 0x0307: return is_alpha ? D3D12_BLEND_INV_DEST_ALPHA : D3D12_BLEND_INV_DEST_COLOR;
    case 0x0308: return D3D12_BLEND_SRC_ALPHA_SAT;
    case 0x8001: return D3D12_BLEND_BLEND_FACTOR;       /* CONSTANT_COLOR   */
    case 0x8002: return D3D12_BLEND_INV_BLEND_FACTOR;
    case 0x8003: return D3D12_BLEND_BLEND_FACTOR;       /* CONSTANT_ALPHA ~ */
    case 0x8004: return D3D12_BLEND_INV_BLEND_FACTOR;
    default:     return D3D12_BLEND_ONE;
    }
}
static u8 gl_blend_op_d3d(u32 e)
{
    switch (e & 0xFFFF) {
    case 0x8007: return D3D12_BLEND_OP_MIN;
    case 0x8008: return D3D12_BLEND_OP_MAX;
    case 0x800A: return D3D12_BLEND_OP_SUBTRACT;
    case 0x800B: return D3D12_BLEND_OP_REV_SUBTRACT;
    default:     return D3D12_BLEND_OP_ADD;   /* 0x8006 FUNC_ADD / unset */
    }
}
/* Pack the guest's face-culling state for the PSO key.
 * bit0 = cull enabled, bit1 = cull FRONT (else BACK), bit2 = front face is CCW.
 * RSX/GL enums: CULL_FACE FRONT=0x0404 BACK=0x0405 FRONT_AND_BACK=0x0408;
 * FRONT_FACE CW=0x0900 CCW=0x0901. rsx_commands seeds them with the RSX reset
 * values, BACK and CCW. */
/* Polygon offset for the draw (after the NHL Legacy port's local patch #323, MIT;
 * RPCS3's vkCmdSetDepthBias(bias, 0, scale) semantics). Applied to depth-only
 * pipelines only (shadow maps). RSX_ZBIAS=0 turns it off. */
static void dr_set_zbias(u32* zb_scale, u32* zb_bias, const rsx_state* st)
{
    static int on = -1;
    if (on < 0) { const char* e = getenv("RSX_ZBIAS"); on = (e && *e == '0') ? 0 : 1; }
    *zb_scale = *zb_bias = 0;
    if (on && st && (st->poly_offset_fill & 1u)) { *zb_scale = st->poly_offset_scale; *zb_bias = st->poly_offset_bias; }
}

static u32 rsx_cull_key(const rsx_state* st)
{
    if (!st) return 0;
    /* The front face counts with culling off too: two-sided stencil picks its
     * front and back state by it (shadow volumes are drawn unculled). */
    u32 k = st->front_face == 0x0901u ? 4u : 0u;                        /* CCW */
    if (!st->cull_face_enable) return k;
    k |= 1u;
    if (st->cull_face == 0x0404u || st->cull_face == 0x0408u) k |= 2u;  /* FRONT */
    return k;
}

/* NV4097 texture wrap mode -> D3D12. */
static D3D12_TEXTURE_ADDRESS_MODE rsx_wrap(u32 w)
{
    switch (w & 0xFu) {
    case 2: return D3D12_TEXTURE_ADDRESS_MODE_MIRROR;
    case 3: case 5: return D3D12_TEXTURE_ADDRESS_MODE_CLAMP;    /* CLAMP_TO_EDGE, CLAMP */
    case 4: return D3D12_TEXTURE_ADDRESS_MODE_BORDER;
    case 6: case 7: case 8: return D3D12_TEXTURE_ADDRESS_MODE_MIRROR_ONCE;
    default: return D3D12_TEXTURE_ADDRESS_MODE_WRAP;            /* 1 = WRAP */
    }
}

/* Sampler from the guest's TEXTURE_ADDRESS (wrap S [3:0], T [11:8], R [19:16]),
 * TEXTURE_FILTER (LOD bias [12:0] signed x/256, min [18:16], mag [26:24]),
 * TEXTURE_CONTROL0 (min LOD [30:19], max LOD [18:7], both 4.8 fixed point;
 * max anisotropy [6:4]) and BORDER_COLOR (ARGB). */
static void rsx_sampler_desc(const u32 k[4], D3D12_SAMPLER_DESC* s)
{
    const u32 addr = k[0], filter = k[1], ctrl0 = k[2], border = k[3];
    const u32 minf = (filter >> 16) & 7u, magf = (filter >> 24) & 7u;
    const int min_lin = minf == 2 || minf == 4 || minf == 6 || minf == 7;
    const int mip_lin = minf == 5 || minf == 6;
    const int mag_lin = magf == 2 || magf == 4;
    static const u8 aniso[8] = { 1, 2, 4, 6, 8, 10, 12, 16 };
    u32 taps = aniso[(ctrl0 >> 4) & 7u];
    /* RSX_ANISO: only where the title filters smoothly between mip levels it lets be used. Text, lookup tables
     * and the reads of full-screen passes have none, and keep the filter the title chose. */
    if (s_gfx.aniso > taps && (minf == 4 || minf == 6) && mag_lin && ((ctrl0 >> 7) & 0xFFFu) > ((ctrl0 >> 19) & 0xFFFu))
        taps = s_gfx.aniso;
    memset(s, 0, sizeof *s);
    if (taps > 1 && min_lin && mag_lin) {
        s->Filter = D3D12_FILTER_ANISOTROPIC;
        s->MaxAnisotropy = taps;
    } else {
        s->Filter = (D3D12_FILTER)((min_lin << 4) | (mag_lin << 2) | mip_lin);
        s->MaxAnisotropy = 1;
    }
    s->AddressU = rsx_wrap(addr);
    s->AddressV = rsx_wrap(addr >> 8);
    s->AddressW = rsx_wrap(addr >> 16);
    int bias = (int)(filter & 0x1FFFu);
    if (bias & 0x1000) bias -= 0x2000;
    s->MipLODBias = (float)bias / 256.0f;
    s->ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
    s->BorderColor[0] = (float)((border >> 16) & 0xFFu) / 255.0f;
    s->BorderColor[1] = (float)((border >> 8) & 0xFFu) / 255.0f;
    s->BorderColor[2] = (float)(border & 0xFFu) / 255.0f;
    s->BorderColor[3] = (float)(border >> 24) / 255.0f;
    s->MinLOD = (float)((ctrl0 >> 19) & 0xFFFu) / 256.0f;
    s->MaxLOD = (float)((ctrl0 >> 7) & 0xFFFu) / 256.0f;
    if (s->MaxLOD < s->MinLOD) s->MaxLOD = s->MinLOD;
    /* NEAREST/LINEAR and CONVOLUTION_MIN do not select mipmaps. */
    if (minf < 3 || minf == 7) s->MinLOD = s->MaxLOD = s->MipLODBias = 0.0f;
}

static void vp_sampler_write(u32 i, const D3D12_SAMPLER_DESC* s)
{
    D3D12_CPU_DESCRIPTOR_HANDLE h;
    s_d3d.samp_heap->lpVtbl->GetCPUDescriptorHandleForHeapStart(s_d3d.samp_heap, &h);
    h.ptr += (SIZE_T)i * s_d3d.samp_inc;
    s_d3d.device->lpVtbl->CreateSampler(s_d3d.device, s, h);
}

/* Descriptors 0 and 1: what the four static samplers were, for units the
 * guest gave no state (s0 point/clamp for the dbgfont atlas, else linear/wrap). */
static void vp_sampler_defaults(void)
{
    D3D12_SAMPLER_DESC s = {0};
    s.Filter = D3D12_FILTER_MIN_MAG_MIP_POINT;
    s.AddressU = s.AddressV = s.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    s.MaxAnisotropy = 1; s.MaxLOD = D3D12_FLOAT32_MAX;
    vp_sampler_write(0, &s);
    s.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
    s.AddressU = s.AddressV = s.AddressW = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
    vp_sampler_write(1, &s);
    s_d3d.samp_n = 2;
}

/* The descriptor index for a draw's unit: one per distinct guest state, made
 * on first use. A full heap falls back to the defaults. */
static int vp_sampler(const D3D12DrawRecord* dr, int u)
{
    if (!TEX_ON(dr, u)) return u == 0 ? 0 : 1;
    /* CONTROL0 keeps min LOD [30:19], max LOD [18:7] and anisotropy [6:4]:
     * masked to the anisotropy alone, rsx_sampler_desc saw a 0..0 LOD range
     * and every mipmapped sampler was clamped to mip 0 (distant turf and line
     * markings sparkled). */
    const u32 k[4] = { dr->tex[u].addr & 0x000F0F0Fu, dr->tex[u].filter & 0x07071FFFu,
                       dr->tex[u].ctrl0 & 0x7FFFFFF0u, dr->tex[u].border };
    static u16 last[1024];                                          /* where the search for this hash ended */
    u16* const at = &last[((((k[0] * 2654435761u) ^ k[1]) * 2246822519u ^ k[2]) * 3266489917u ^ k[3]) * 2654435761u >> 22];
    if (*at >= 2 && *at < s_d3d.samp_n && !memcmp(s_d3d.samp_key[*at], k, sizeof k)) return *at;
    for (u32 i = 2; i < s_d3d.samp_n; i++)
        if (!memcmp(s_d3d.samp_key[i], k, sizeof k)) { *at = (u16)i; return (int)i; }
    if (s_d3d.samp_n >= 2048) return u == 0 ? 0 : 1;
    const u32 i = s_d3d.samp_n++;
    memcpy(s_d3d.samp_key[i], k, sizeof k);
    D3D12_SAMPLER_DESC s;
    rsx_sampler_desc(k, &s);
    vp_sampler_write(i, &s);
    return (int)i;
}

/* NV4097 stencil op (GL enum) -> D3D12_STENCIL_OP - 1. */
static u32 rsx_stencil_op(u32 op)
{
    switch (op) {
    case 0x0000: return 1;   /* ZERO      */
    case 0x1E01: return 2;   /* REPLACE   */
    case 0x1E02: return 3;   /* INCR (saturating) */
    case 0x1E03: return 4;   /* DECR (saturating) */
    case 0x150A: return 5;   /* INVERT    */
    case 0x8507: return 6;   /* INCR_WRAP */
    case 0x8508: return 7;   /* DECR_WRAP */
    default:     return 0;   /* KEEP      */
    }
}

/* Guest depth/stencil state, packed as a PSO key. Comparison functions are
 * GL enums 0x200 NEVER .. 0x207 ALWAYS, so the low three bits are D3D12's
 * D3D12_COMPARISON_FUNC - 1. Fields that cannot matter are left zero (no
 * depth state with the test off, no stencil state with the test off), so the
 * same pipeline is not built twice.
 *   bit 0 depth test, 1 depth write, 2-4 depth func,
 *   5 stencil test, 6-8 front func, 9-17 front fail/zfail/zpass,
 *   18-20 back func, 21-29 back fail/zfail/zpass, 32-39 read mask, 40-47 write mask */
static u64 rsx_zs_key(const rsx_state* st)
{
    if (!st) return 0;
    u64 k = 0;
    /* Bit 30 travels with each draw and selects a distinct PSO.
     * Match the draw engine's SET_ZMIN_MAX_CONTROL decoding. */
    const u32 z = st->zmin_max_control;
    if ((z & 0x0Fu) && !(z & 0xF0u)) k |= 1ull << 30;
    if (st->depth_test_enable) {
        k |= 1u;
        if (st->depth_mask) k |= 2u;
        k |= (u64)(st->depth_func & 7u) << 2;
    }
    if (st->stencil_test_enable) {
        const int two = st->two_sided_stencil;
        k |= 1u << 5;
        k |= (u64)(st->stencil_func & 7u) << 6;
        k |= (u64)rsx_stencil_op(st->stencil_op_fail) << 9;
        k |= (u64)rsx_stencil_op(st->stencil_op_zfail) << 12;
        k |= (u64)rsx_stencil_op(st->stencil_op_zpass) << 15;
        k |= (u64)((two ? st->back_stencil_func : st->stencil_func) & 7u) << 18;
        k |= (u64)rsx_stencil_op(two ? st->back_stencil_op_fail : st->stencil_op_fail) << 21;
        k |= (u64)rsx_stencil_op(two ? st->back_stencil_op_zfail : st->stencil_op_zfail) << 24;
        k |= (u64)rsx_stencil_op(two ? st->back_stencil_op_zpass : st->stencil_op_zpass) << 27;
        k |= (u64)(st->stencil_mask & 0xFFu) << 32;
        k |= (u64)(st->stencil_write_mask & 0xFFu) << 40;
    }
    return k;
}

static u32 rsx_blend_key(const rsx_state* st, int enable)
{
    { static int _bd = -1; if (_bd < 0) _bd = getenv("BLENDDBG") ? 1 : 0;
      if (_bd) { static u32 seen[32]; static int ns=0;
        u32 sk = (enable?0x80000000u:0u) | (st ? (st->blend_sfactor & 0xFFFFu) : 0u);
        int f=0; for (int k2=0;k2<ns;k2++) if (seen[k2]==sk) f=1;
        if (!f && ns<32) { seen[ns++]=sk;
            fprintf(stderr, "[BLEND] enable=%d sfactor=0x%X dfactor=0x%X%c", enable,
                    st?st->blend_sfactor:0, st?st->blend_dfactor:0, 10); } } }
    if (!enable) return 0;
    /* Factors never programmed: keep the legacy straight-alpha behaviour
     * (dbgfont-style text enables blending without setting factors). */
    if (!st || (st->blend_sfactor == 0 && st->blend_dfactor == 0))
        return 1u
             | ((u32)D3D12_BLEND_SRC_ALPHA     << 1)
             | ((u32)D3D12_BLEND_INV_SRC_ALPHA << 6)
             | ((u32)D3D12_BLEND_ONE           << 11)
             | ((u32)D3D12_BLEND_INV_SRC_ALPHA << 16)
             | ((u32)D3D12_BLEND_OP_ADD << 21) | ((u32)D3D12_BLEND_OP_ADD << 24);
    return 1u
         | ((u32)gl_blend_factor_d3d(st->blend_sfactor,       0) << 1)
         | ((u32)gl_blend_factor_d3d(st->blend_dfactor,       0) << 6)
         | ((u32)gl_blend_factor_d3d(st->blend_sfactor >> 16, 1) << 11)
         | ((u32)gl_blend_factor_d3d(st->blend_dfactor >> 16, 1) << 16)
         | ((u32)gl_blend_op_d3d(st->blend_equation)       << 21)
         | ((u32)gl_blend_op_d3d(st->blend_equation >> 16) << 24);
}

/* Bound colour target count for a draw record: 1 (target A) + the contiguous
 * prefix of MRT B/C/D offsets. */
static int dr_num_rts(const D3D12DrawRecord* dr)
{
    if (dr->no_color) return 0;
    int n = 1;
    while (n < 4 && dr->rt_mrt[n - 1]) n++;
    return n;
}

/* Replace every occurrence of `find` with `repl` inside a NUL-terminated buffer,
 * shifting the tail. Used to retarget generated HLSL (2D sampler -> cube). */
static void hlsl_replace_all(char* buf, size_t cap, const char* find, const char* repl)
{
    size_t fl = strlen(find), rl = strlen(repl);
    if (!fl) return;
    char* at = buf;
    while ((at = strstr(at, find)) != NULL) {
        size_t used = strlen(buf) + 1;
        if (used + rl - fl > cap) return;
        memmove(at + rl, at + fl, used - (size_t)(at - buf) - fl);
        memcpy(at, repl, rl);
        at += rl;
    }
}

/* Which of a draw's texture units are cube textures, as a 4-bit mask. */
static u32 dr_cube_mask(const D3D12DrawRecord* dr)
{
    /* ON by default (RSX_CUBE_TEX=0 to disable). This was off while the cube path
     * cost 2262 PSO misses per 20 frames and 0.38 fps -- both caused by inline
     * fragment-program constants baking into the shader source. With those
     * constants hoisted into b1 the cube path costs 0 PSO misses, and with the
     * per-face stride fixed (each face is a whole mip pyramid, not one mip-0
     * image) all six faces decode as clean environment art. */
    static int en = -1;
    if (en < 0) { const char* e = getenv("RSX_CUBE_TEX"); en = e ? atoi(e) : 1; }
    if (!en) return 0;
    u32 m = 0;
    for (int u = 0; u < 4; u++) if (TEX_ON(dr, u) && dr->tex[u].cube) m |= 1u << u;
    return m;
}

/* Units 0-3 bound to a 3D (volume) texture. NCAA 14 grades its final image
 * through a 32x32x32 colour lookup table; sampled as a 2D texture it read only
 * the blue=0 slice and the whole frame came out yellow and black.
 * RSX_VOL_TEX=0 disables. */
static u32 dr_vol_mask(const D3D12DrawRecord* dr)
{
    static int en = -1;
    if (en < 0) { const char* e = getenv("RSX_VOL_TEX"); en = e ? atoi(e) : 1; }
    if (!en) return 0;
    u32 m = 0;
    for (int u = 0; u < 4; u++)
        if (TEX_ON(dr, u) && !dr->tex[u].cube && dr->tex[u].vol >= 2u && dr->tex[u].vol <= 512u) m |= 1u << u;
    return m;
}

/* Which of a draw's texture units use unnormalized coordinates, with dimensions. */
static u32 dr_unnorm_units(const D3D12DrawRecord* dr, u32 dim[16][3])
{
    u32 mask = 0;
    for (int u = 0; u < (int)(sizeof(dr->tex) / sizeof(dr->tex[0])); u++) {
        dim[u][0] = dim[u][1] = dim[u][2] = 0;
        if (!TEX_ON(dr, u) || !(dr->tex[u].fmt & 0x40) || !dr->tex[u].w || !dr->tex[u].h)
            continue;
        mask |= 1u << u;
        dim[u][0] = dr->tex[u].w;
        dim[u][1] = dr->tex[u].h;
        dim[u][2] = 1;
    }
    return mask;
}

/* Per-draw alpha test (after ps3recomp PR #928, MIT). The backend writes the
 * guest's alpha test into b1 slot 4 for every draw (x enable, y ref/255,
 * z func & 7), but no shader read it, so ALPHA_TEST_ENABLE did nothing: cutout
 * geometry drew its transparent texels. The test reads colour target 0's alpha
 * (one input however many targets the program feeds) and is not part of the
 * pipeline key. Only for the buffered path, which declares _rsx_b1_head.
 * RSX_ALPHATEST=0 turns it off. */
static int fp_apply_dynamic_alpha_test(char* hlsl, u32 out_size)
{
    static int on = -1;
    if (on < 0) { const char* e = getenv("RSX_ALPHATEST"); on = (e && *e == '0') ? 0 : 1; }
    if (!on || !strstr(hlsl, "_rsx_b1_head[5]")) return 0;
    char* marker = NULL;
    for (char* p = strstr(hlsl, "    return "); p; p = strstr(p + 1, "    return ")) marker = p;
    if (!marker) return -1;
    char* expr = marker + strlen("    return ");
    char* term = strstr(expr, ";\n}\n");
    if (!term || term == expr || (size_t)(term - expr) >= 160) return -1;
    char output[160];
    memcpy(output, expr, (size_t)(term - expr)); output[term - expr] = '\0';
    const int mrt = strstr(hlsl, "struct PSOutput") != NULL;
    char suffix[768];
    const int n = snprintf(suffix, sizeof suffix,
        "    %s _rsx_out = %s;\n"
        "    if (_rsx_b1_head[4].x != 0) {\n"
        "        float _a = %s.a, _r = _rsx_b1_head[4].y; uint _f = (uint)_rsx_b1_head[4].z;\n"
        "        bool _p = _f == 7 || (_f == 1 && _a < _r) || (_f == 2 && _a == _r) || (_f == 3 && _a <= _r) ||\n"
        "                  (_f == 4 && _a > _r) || (_f == 5 && _a != _r) || (_f == 6 && _a >= _r);\n"
        "        if (!_p) discard;\n"
        "    }\n"
        "    return _rsx_out;\n}\n",
        mrt ? "PSOutput" : "float4", output, mrt ? "_rsx_out.t0" : "_rsx_out");
    if (n < 0 || (u32)n >= sizeof suffix) return -1;
    const size_t prefix = (size_t)(marker - hlsl);
    if (prefix + (size_t)n + 1 > out_size) return -1;
    memcpy(marker, suffix, (size_t)n + 1);
    return 1;
}

/* What a scan of a fragment program finds, kept by its first instructions and checked against all of them: NCAA 14
 * writes its programs into a ring, so an address holds one program after another. A draw needed seven
 * scans of its program (size twice, inline constants, hash, sampled units, gamma units, expanded units); one comparison
 * replaces them while the instructions stay as they are. The inline constants, which NCAA 14 writes anew for most
 * draws, are left out of it: nothing here depends on them. Except in a branch with a constant operand, which the unit
 * scans do not step over: such a program is compared whole. */
#define FP_SCAN_SETS 512u
#define FP_SCAN_WAYS 4u
typedef struct { u8* code; u8* isk; u8* msk; u16* k; u32 cap, key, size, hash, tex, gamma, expand, nk, id; int whole; } FPScan;
static FPScan s_fp_scan[FP_SCAN_SETS * FP_SCAN_WAYS];
/* FP_SCAN_SIMD=0: the comparison and the constants as before. On: the comparison takes the bytes of the constants out with
 * a mask (msk: 0 over a constant, 0xFF elsewhere) instead of stepping over them, 32 bytes a turn with SSE2, and the
 * constants are turned to host order and checked four at a time. From another contributor's patch 0131 (their step 0015),
 * which does the first with AVX2. */
static int fp_scan_simd(void) { static int v = -1; if (v < 0) { const char* e = getenv("FP_SCAN_SIMD"); v = !(e && *e == '0'); } return v; }
static int fp_same_program(const FPScan* e, const u8* p)
{
    if (e->whole) return !memcmp(e->code, p, e->size);
    if (fp_scan_simd()) {
        const __m128i zero = _mm_setzero_si128(); __m128i x = zero, y = zero;
        const u32 n = e->size & ~31u; u32 i = 0;
        for (; i < n; i += 32u) {
            x = _mm_or_si128(x, _mm_and_si128(_mm_xor_si128(_mm_loadu_si128((const __m128i*)(e->code + i)), _mm_loadu_si128((const __m128i*)(p + i))),
                                              _mm_loadu_si128((const __m128i*)(e->msk + i))));
            y = _mm_or_si128(y, _mm_and_si128(_mm_xor_si128(_mm_loadu_si128((const __m128i*)(e->code + i + 16u)), _mm_loadu_si128((const __m128i*)(p + i + 16u))),
                                              _mm_loadu_si128((const __m128i*)(e->msk + i + 16u))));
            if ((i & 224u) == 224u && _mm_movemask_epi8(_mm_cmpeq_epi8(_mm_or_si128(x, y), zero)) != 0xFFFF) return 0;
        }
        if (e->size & 16u)
            x = _mm_or_si128(x, _mm_and_si128(_mm_xor_si128(_mm_loadu_si128((const __m128i*)(e->code + i)), _mm_loadu_si128((const __m128i*)(p + i))),
                                              _mm_loadu_si128((const __m128i*)(e->msk + i))));
        return _mm_movemask_epi8(_mm_cmpeq_epi8(_mm_or_si128(x, y), zero)) == 0xFFFF;
    }
    __m128i d = _mm_setzero_si128();
    for (u32 i = 0; i < e->size / 16u; i++)
        if (i && !(i & 15u) && _mm_movemask_epi8(_mm_cmpeq_epi8(d, _mm_setzero_si128())) != 0xFFFF) return 0;
        else if (!e->isk[i]) d = _mm_or_si128(d, _mm_xor_si128(_mm_loadu_si128((const __m128i*)(e->code + i * 16u)),
                                                         _mm_loadu_si128((const __m128i*)(p + i * 16u))));
    return _mm_movemask_epi8(_mm_cmpeq_epi8(d, _mm_setzero_si128())) == 0xFFFF;
}
/* The program's inline constants in fp_k[] order: rsx_fp_extract_consts without the walk. */
static void fp_scan_consts(const FPScan* e, const u8* p, float* out)
{
    extern u32 rsx_fp_sanitize_constant_word(u32 w);
    const u32 n = e->nk < FP_K_MAX ? e->nk : FP_K_MAX;
#ifdef __SSSE3__
    const int simd = fp_scan_simd();
#endif
    for (u32 j = 0; j < n; j++) {
#ifdef __SSSE3__
        if (simd) {     /* rsx_fp_read_word: the two bytes of each half word change places. Any value the check would change goes the old way */
            const __m128 f = _mm_castsi128_ps(_mm_shuffle_epi8(_mm_loadu_si128((const __m128i*)(p + e->k[j] * 16u)),
                                                               _mm_setr_epi8(1, 0, 3, 2, 5, 4, 7, 6, 9, 8, 11, 10, 13, 12, 15, 14)));
            const __m128 ok = _mm_cmple_ps(_mm_andnot_ps(_mm_set1_ps(-0.0f), f), _mm_set1_ps(3.0e38f));      /* false for "not a number" too */
            if (_mm_movemask_ps(ok) == 15) { _mm_storeu_ps(&out[j * 4u], f); continue; }
        }
#endif
        u32 v[4];
        for (u32 i = 0; i < 4; i++) v[i] = rsx_fp_sanitize_constant_word(rsx_fp_read_word(p + e->k[j] * 16u + i * 4u));
        memcpy(&out[j * 4u], v, 16);
    }
}
static u32 fp_scan_key(const u8* p)       /* of the first eight instructions, without their constants */
{
    u64 h = 0x2D358DCCAA6C78A5ull;
    for (u32 o = 0, n = 0; n < 8; n++) {
        u64 v[2]; memcpy(v, p + o, 16);
        h = (h ^ v[0]) * 0x9E3779B97F4A7C15ull; h = (h ^ h >> 32 ^ v[1]) * 0xBF58476D1CE4E5B9ull; h ^= h >> 32;
        const u32 w1 = rsx_fp_read_word(p + o + 4), w2 = rsx_fp_read_word(p + o + 8), w3 = rsx_fp_read_word(p + o + 12);
        if (rsx_fp_read_word(p + o) & 1u) break;                                /* the end */
        o += (w1 & 3u) == 2 || (w2 & 3u) == 2 || (w3 & 3u) == 2 ? 32u : 16u;
    }
    return (u32)h;
}
static u16 s_fp_scan_at[2048];                                /* the entry last found at an address */
/* FP_KNOWN=0: off. The program at p copied to `to`, if it is one that fp_scan knows: its size comes with the entry, so the
 * walk to its end is not made, and the copy is what is compared (the guest may be writing p), so that the entry need not
 * be looked for again. NULL: not known, and `to` holds nothing of use. From the other contributor's patch 0131 (step 0021). */
static const FPScan* fp_scan_copy(u32 off, const u8* p, u8* to)
{
    static int on = -1; if (on < 0) { const char* e = getenv("FP_KNOWN"); on = !(e && *e == '0'); }
    if (!on) return NULL;
    u16* const hint = &s_fp_scan_at[((off >> 4) * 2654435761u) >> 21];
    FPScan* const h = &s_fp_scan[*hint];
    if (h->size && !memcmp(h->code, p, 16)) { memcpy(to, p, h->size); if (fp_same_program(h, to)) return h; }
    const u32 key = fp_scan_key(p), set = key % FP_SCAN_SETS;
    for (u32 w = 0; w < FP_SCAN_WAYS; w++) {
        FPScan* const e = &s_fp_scan[set * FP_SCAN_WAYS + w];
        if (e == h || !e->size || e->key != key) continue;
        memcpy(to, p, e->size);
        if (fp_same_program(e, to)) { *hint = (u16)(e - s_fp_scan); return e; }
    }
    return NULL;
}
static const FPScan* fp_scan(u32 off, const u8* p)
{
    u16* const at = s_fp_scan_at;
    static u8 turn[FP_SCAN_SETS];
    static u32 ids;
    u16* const hint = &at[((off >> 4) * 2654435761u) >> 21];
    FPScan* e = &s_fp_scan[*hint];
    if (e->size && fp_same_program(e, p)) return e;
    const u32 key = fp_scan_key(p), set = key % FP_SCAN_SETS;
    for (u32 w = 0; w < FP_SCAN_WAYS; w++) {
        e = &s_fp_scan[set * FP_SCAN_WAYS + w];
        if (e->size && e->key == key && fp_same_program(e, p)) { *hint = (u16)(e - s_fp_scan); return e; }
    }
    e = &s_fp_scan[set * FP_SCAN_WAYS + turn[set]++ % FP_SCAN_WAYS];
    const u32 size = rsx_fp_program_size(p, FP_MAX_BYTES);
    e->size = e->id = 0;
    if (!size) return NULL;                                   /* no end: the caller scans as before */
    if (size > e->cap) {
        u8* n = (u8*)realloc(e->code, size * 2u + size / 16u * 3u);      /* and per 16 bytes: a constant? then, which are; and the mask */
        if (!n) return NULL;
        e->code = n; e->cap = size; e->k = (u16*)(n + size); e->isk = n + size + size / 16u * 2u; e->msk = e->isk + size / 16u;
    }
    memcpy(e->code, p, size);                                 /* scan the copy: the guest may be writing p */
    if (rsx_fp_program_size(e->code, size) != size) return NULL;
    static const u8 every[16] = { 255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255 };
    e->hash = rsx_fp_code_hash(e->code, size);
    e->tex = rsx_fp_texture_units(e->code, size);
    e->gamma = rsx_fp_texture_gamma_units(e->code, size, every);
    e->expand = rsx_fp_texture_expand_units(e->code, size, every);
    e->nk = 0; e->whole = 0;
    memset(e->isk, 0, size / 16u); memset(e->msk, 0xFF, size);
    for (u32 i = 0; i < size / 16u; i++) {
        const u32 w1 = rsx_fp_read_word(e->code + i * 16u + 4), w2 = rsx_fp_read_word(e->code + i * 16u + 8),
                  w3 = rsx_fp_read_word(e->code + i * 16u + 12);
        if ((w1 & 3u) != 2 && (w2 & 3u) != 2 && (w3 & 3u) != 2) continue;      /* no constant operand */
        if (w2 & 0x80000000u) e->whole = 1;                                     /* a branch */
        if (i + 1u < size / 16u) { e->isk[++i] = 1; e->k[e->nk++] = (u16)i; memset(e->msk + i * 16u, 0, 16); }
    }
    e->key = key; e->size = size; e->id = ++ids;
    *hint = (u16)(e - s_fp_scan);
    return e;
}

/* The texture units a draw's pixel program samples; all of them when that is not known. A title leaves units of earlier
 * passes switched on: NCAA 14 draws 20 frames of a play with the scene's own target still set, unread, on 490 draws. */
static u32 dr_sampled_units(const D3D12DrawRecord* dr)
{
    const FPScan* const e = &s_fp_scan[dr->fp_scan_at];
    return dr->fp_snap && dr->fp_scan_id && e->size && e->id == dr->fp_scan_id ? e->tex : ~0u;
}

/* ---- A pipeline from its key, in three steps that run on any thread (rsx_d3d12_pipelines.c) ---- */
#define FP_TEXT_MAX RSX_FP_HLSL_BUFFER_SIZE
static u32 vp_hash_ucode(const u8* p, u32 n);
/* RSX_SCALE: a program that reads the pixel's position gets it in the title's pixels. Others are not touched. With
 * RSX_ASPECT a pixel of the title's is not as wide as it is high on the host, and x has a factor of its own
 * (vp_record_cb fills both in). */
static int fp_wpos_to_guest(char* hlsl, u32 cap)
{
    static const char* const entries[] = { "main(PSInput input) : SV_TARGET {\n", "main(PSInput input) {\n" };
    static const char same[] = "    input.position.xy *= _rsx_b1_head[4].w;\n";
    static const char each[] = "    input.position.xy *= float2(_rsx_b1_head[0].z, _rsx_b1_head[4].w);\n";
    if (!gx_scaled() || !strstr(hlsl, "_rsx_wpos(input.position)")) return 0;
    const char* const line = s_wide.on ? each : same;
    char* body = NULL;
    for (int i = 0; i < 2 && !body; i++) { char* at = strstr(hlsl, entries[i]); if (at) body = at + strlen(entries[i]); }
    const size_t len = strlen(hlsl), n = strlen(line);
    if (!body || !strstr(hlsl, "_rsx_b1_head[5]") || len + n + 1 > cap) return -1;
    memmove(body + n, body, len - (size_t)(body - hlsl) + 1);
    memcpy(body, line, n);
    return 1;
}
static u32 pipe_program_hash(int fragment, const u8* code, u32 len)
{
    return fragment ? rsx_fp_code_hash(code, len) : vp_hash_ucode(code, len);
}
static int pipe_vs_text(const u8* code, u32 len, char* text)
{
    const int n = vp_decompile(code, len, text, FP_TEXT_MAX);
    if (n > 0 && s_wide.on) wide_vs_lines(text, FP_TEXT_MAX, vp_hash_ucode(code, len));     /* as vp_get_vs gives it */
    return n;
}
/* The same program in the form that fetches its own vertices (GPU_VTX), as vp_get_vs gives it with s_vs_gpu. */
static int pipe_vs2_text(const u8* code, u32 len, char* text)
{
    const int n = vp_decompile(code, len, text, FP_TEXT_MAX);
    if (n <= 0 || !rsx_gvf_rewrite(text, FP_TEXT_MAX, NULL)) return 0;
    if (s_wide.on) wide_vs_lines(text, FP_TEXT_MAX, vp_hash_ucode(code, len) ^ GF_VS_XOR);
    return n;
}
/* 1. The fragment program's HLSL. fp_addr is 0 when no draw asked yet; only messages and debug switches use it. */
static int pipe_ps_text(const RsxPipeKey* k, const u8* fpu, u32 fp_addr, char* hlsl, char* tmp)
{
    const u32 ctrl = k->ctrl, cube_mask = k->cube_mask, unnorm_mask = k->unnorm_mask, uhash = k->fs;
    (void)tmp;
    /* The third parameter is the SET_SHADER_CONTROL word; its 0x40 bit picks
     * the export registers (r0/r2/r3/r4 for 32-bit, h0/h4/h6/h8 for 16-bit).
     * Each draw records that bit (fp_ctrl, also part of the pipeline key), so
     * pass it rather than letting the decompiler guess from "was r0 written".
     * The guess fails on a program that uses r0 as a temp and exports through
     * h0: God of War HD's 2x-AA resolve computes (B-A)/2 in r0 and the average
     * in h0, and with r0 exported every 3D frame came out black. The depth
     * export bits come with it: the same resolve writes the scene depth it
     * reads from the AA depth surface into the resolved one, and without them
     * it wrote the quad's own depth there, so every depth-tested pass after it
     * (shadows, fog, rain, glows) was rejected.
     * RSX_FP_CTRL_AUTO=1 restores the guess. */
    static int ctrl_auto = -1;
    if (ctrl_auto < 0) ctrl_auto = getenv("RSX_FP_CTRL_AUTO") ? 1 : 0;
    /* The sRGB bit is part of the cache key (ctrl is stored below as is) but
     * not a SHADER_CONTROL bit: strip it only from what the decompiler sees. */
    const int srgb_out = (ctrl & FP_CTRL_SRGB_OUT) != 0;
    u32 fp_ctrl = ctrl_auto ? RSX_FP_CTRL_AUTO : (ctrl & ~FP_CTRL_SRGB_OUT);
    /* Inline constants come from b1 (fp_k[], refilled from the ucode every draw,
     * see the b1 upload), not literals: the pipeline cache is keyed on a hash
     * that skips them, so a literal compile kept the FIRST draw's constants for
     * every later draw of the program, and every PSO miss produced new HLSL
     * text (NCAA 14 in-game: 10,000+ distinct pixel-shader compiles a run, no
     * cache hit across runs). The buffered decompile's own cbuffer is rewritten
     * onto the backend's b1 layout: 4 texscale + 1 alpha-test float4, then
     * fp_k[64]. fp_alpha stays zero (WPOS = host position, as before).
     * FP_NO_KBUF=1 restores literal constants. */
    int n = -1, literal = 0;
    { static int nokb = -1; if (nokb < 0) nokb = getenv("FP_NO_KBUF") ? 1 : 0;
      u32 nk = 0;
      if (!nokb) {
          n = rsx_fp_decompile_buffered_shadow_color_expand_vol_ex(fpu, FP_MAX_BYTES, fp_ctrl, 0u,
                  cube_mask >> 16, k->shadow, k->gamma, k->expand, hlsl, FP_TEXT_MAX, &nk);
          if (n > 0) {
              char from[160], to[256];
              snprintf(from, sizeof from, "cbuffer PSConstants : register(b1) {\n"
                       "    float4 fp_constants[%u];\n    float4 fp_alpha;\n};\n", nk ? nk : 1u);
              snprintf(to, sizeof to, "cbuffer PSConstants : register(b1) {\n"
                       "    float4 _rsx_b1_head[5];\n    float4 fp_constants[%u];\n};\n"
                       "static const float4 fp_alpha = float4(0,0,0,0);\n", nk ? nk : 1u);
              if (nk > FP_K_MAX || !strstr(hlsl, from)) n = -1;
              else hlsl_replace_all(hlsl, FP_TEXT_MAX, from, to);
          }
      }
      if (n <= 0 && !nokb) { static int _w = 0; if (PS3_LOG_FIRST(_w, 8))
          fprintf(stderr, "[FP] fp=0x%08X: %u inline constants, compiled with literals "
                          "(draws sharing its code reuse these constants)%c", fp_addr, nk, 10); }
      if (n <= 0) literal = 1, n = rsx_fp_decompile(fpu, FP_MAX_BYTES, fp_ctrl, hlsl, FP_TEXT_MAX); }
    if (n <= 0) { static int _e=0; if(PS3_LOG_FIRST(_e, 16)) printf("[FP] decompile fail (fp=0x%08X)\n", fp_addr); return 0; }
    if (unnorm_mask) {
        rsx_fp_apply_unnorm_scale(hlsl, FP_TEXT_MAX, unnorm_mask, (const u32 (*)[3])k->unnorm_dim, cube_mask & 0xFFFFu, 0);
    }
    if (k->nrt > 0 && fp_apply_dynamic_alpha_test(hlsl, FP_TEXT_MAX) < 0) {
        static int _w = 0; if (PS3_LOG_FIRST(_w, 8))
            fprintf(stderr, "[FP] fp=0x%08X: alpha test not applied (output not found)%c", fp_addr, 10); }
    if (fp_wpos_to_guest(hlsl, FP_TEXT_MAX) < 0) {
        static int _w = 0; if (PS3_LOG_FIRST(_w, 8))
            fprintf(stderr, "[FP] fp=0x%08X: pixel position not scaled%c", fp_addr, 10); }
    if (s_gfx.grass && !literal) {                                      /* RSX_GRASS */
        const int g = rsx_grass_apply(hlsl, FP_TEXT_MAX, s_gfx.grass);
        static int _w = 0; if (g && PS3_LOG_FIRST(_w, 16))
            fprintf(stderr, "[GRASS] fp=0x%08X: %s%c", fp_addr, g < 0 ? "not replaced" : g == RSX_GRASS_TURF ? "the turf" : "the blades", 10); }
    if (srgb_out && rsx_fp_apply_srgb_output(hlsl, FP_TEXT_MAX) < 0) {
        static int _w = 0; if (PS3_LOG_FIRST(_w, 8))
            fprintf(stderr, "[FP] fp=0x%08X: sRGB output requested but not applied%c", fp_addr, 10); }
    /* FP_LIST=1: every program the title actually compiles, with its size. A
     * fragment program that hangs the GPU shows up here as an implausible
     * instruction count long before it shows up as a TDR. */
    { static int fl = -1; if (fl < 0) fl = getenv("FP_LIST") ? 1 : 0;
      if (fl) fprintf(stderr, "[FPLIST] fp=0x%08X instrs=%d hlsl=%u bytes%c",
                      fp_addr, n, (unsigned)strlen(hlsl), 10); }
    /* FP_DUMP=<n>: the first n compiled programs (1 = the old default of 4). */
    if (getenv("FP_DUMP")) { static int _d=0, _cap=-1;
      if (_cap < 0) { _cap = atoi(getenv("FP_DUMP")); if (_cap <= 1) _cap = 4; }
      if (PS3_LOG_FIRST(_d, _cap)) {
        FILE* f = fopen("fp_dump.hlsl", _d==1 ? "w" : "a");
        if (f) {
            const u8* uc = fpu;
            fprintf(f, "/* fp_addr=0x%08X raw:", fp_addr);
            for (int _b = 0; _b < 32; _b++) fprintf(f, " %02X", uc[_b]);
            fprintf(f, " */\n%s\n", hlsl); fclose(f);
        } } }

    /* FP_PICK=<hex fp_addr>: write just that program, whatever order it compiles
     * in. fp_dump.hlsl keeps only the first four, same trap as vp2_dump.hlsl. */
    { static const char* fpk = (const char*)1; static u32 wantf = 0; static int done = 0;
      if (fpk == (const char*)1) { fpk = getenv("FP_PICK");
                                   wantf = fpk ? (u32)strtoul(fpk, NULL, 16) : 0; }
      if (wantf && !done && fp_addr == wantf) { done = 1;
          FILE* f = fopen("duck_fp.hlsl", "w");
          if (f) { fprintf(f, "/* fp_addr=0x%08X, %d instrs */%s", fp_addr, n, hlsl);
                   fclose(f); }
          fprintf(stderr, "[DUCKFP] wrote duck_fp.hlsl (fp=0x%08X, %d instrs)%c",
                  fp_addr, n, 10);
      } }

    /* Debug FP_ONE=<hex fp_addr>: force that program's colour output to
     * all-ones (e.g. wave's colour-detect -> full mask -> island borders
     * everywhere -> the water sim must visibly radiate if it works). */
    { const char* f1 = getenv("FP_ONE");
      if (f1 && (u32)strtoul(f1, NULL, 16) == fp_addr) {
          /* Match the assignment, not one exact spelling of it: the final
           * register is r[N] for some programs and h[N] for others, and the old
           * fixed "= r[0];" anchor silently did nothing for every h[] shader --
           * so this switch appeared to have no effect and was useless for
           * identifying which program draws what. Rewrite the expression with a
           * proper length-changing splice. */
          char* rp = strstr(hlsl, "_po.c0 = ");
          if (rp) {
              char* semi = strchr(rp, ';');
              if (semi) {
                  static const char rep[] = "_po.c0 = (1.0).xxxx";
                  size_t oldlen = (size_t)(semi - rp), newlen = sizeof(rep) - 1;
                  size_t tail = strlen(semi) + 1;
                  if ((rp - hlsl) + newlen + tail < FP_TEXT_MAX) {
                      memmove(rp + newlen, semi, tail);
                      memcpy(rp, rep, newlen);
                  }
                  (void)oldlen;
              }
          }
      } }
    /* FP_TEX=1: make every program output its unit-0 texture sample verbatim.
     * Separates "the texture is wrong" from "the shading tints it" in one run,
     * without having to identify which program draws which surface first. */
    /* FP_SHOW=<hlsl expr>: replace a program's colour output with an arbitrary
     * expression (e.g. FP_SHOW=h[1]) so an intermediate register can be looked
     * at directly. Restrict with FP_TEX_FP=<hex>. Reading a 69-instruction
     * shader to guess which term carries a bad value is slower and less certain
     * than displaying the terms. */
    /* FP_KILL=<hex fp_addr>: make that program discard every fragment, so what
     * it covers becomes visible. Distinguishes "this surface shades black" from
     * "this surface is correct and something else is missing behind it". */
    { const char* kf = getenv("FP_KILL");
      if (kf && (u32)strtoul(kf, NULL, 16) == fp_addr) {
          char* rp = strstr(hlsl, "PSOut _po;");
          if (rp) {
              const char* ins = "discard; ";
              size_t nl = strlen(ins), tail = strlen(rp) + 1;
              if ((size_t)(rp - hlsl) + nl + tail < FP_TEXT_MAX) {
                  memmove(rp + nl, rp, tail);
                  memcpy(rp, ins, nl);
                  fprintf(stderr, "[FPKILL] fp=0x%X discards%c", fp_addr, 10);
              }
          }
      } }
    { const char* sh = getenv("FP_SHOW");
      const char* only = getenv("FP_TEX_FP");
      if (sh && (!only || (u32)strtoul(only, NULL, 16) == fp_addr)) {
          char* rp = strstr(hlsl, "_po.c0 = ");
          if (rp) { char* semi = strchr(rp, ';');
            if (semi) {
                char rep[256];
                snprintf(rep, sizeof rep, "_po.c0 = float4((%s).xyz, 1.0)", sh);
                size_t newlen = strlen(rep), tail = strlen(semi) + 1;
                if ((size_t)(rp - hlsl) + newlen + tail < FP_TEXT_MAX) {
                    memmove(rp + newlen, semi, tail);
                    memcpy(rp, rep, newlen);
                    fprintf(stderr, "[FPSHOW] fp=0x%X output replaced with %s%c",
                            fp_addr, sh, 10);
                }
            } }
      } }
    /* Retarget the samplers the guest bound as CUBE textures. The decompiler
     * always emits 2D samplers; a cube is sampled with a 3-component direction
     * and no texel-scale, and the emitted coordinate always ends in the fixed
     * tail ".xy * rsx_texscale[N].xy", so both edits are exact replacements. */
    /* Volume units: Texture3D, sampled with three coordinates. */
    if (cube_mask >> 16) {
        const u32 vol_mask = cube_mask >> 16;
        { static int _n = 0; if (PS3_LOG_FIRST(_n, 4)) {
            fprintf(stderr, "[VOLTEX] fp=0x%X compiled with volume units mask 0x%X%c",
                    fp_addr, vol_mask, 10);
            const char* dd = getenv("FP_DUMP_VOL");
            if (dd) { char pth[600]; snprintf(pth, sizeof pth, "%s/vol_%d_fp%08X.hlsl", dd, _n, fp_addr);
                      FILE* f = fopen(pth, "w"); if (f) { fputs(hlsl, f); fclose(f); } } } }
    }
    if (cube_mask & 0xFFFFu) {
        for (int _u = 0; _u < 4; _u++) {
            if (!(cube_mask & (1u << _u))) continue;
            char f1[64], r1[64], f2[64], r2[64];
            snprintf(f1, sizeof f1, "Texture2D    rsx_tex%d", _u);
            snprintf(r1, sizeof r1, "TextureCube  rsx_tex%d", _u);
            hlsl_replace_all(hlsl, FP_TEXT_MAX, f1, r1);
            snprintf(f1, sizeof f1, "Texture2D rsx_tex%d", _u);
            snprintf(r1, sizeof r1, "TextureCube rsx_tex%d", _u);
            hlsl_replace_all(hlsl, FP_TEXT_MAX, f1, r1);
            snprintf(f2, sizeof f2, ".xy * rsx_texscale[%d].xy", _u);
            snprintf(r2, sizeof r2, ".xyz");
            hlsl_replace_all(hlsl, FP_TEXT_MAX, f2, r2);
        }
        { static int _n = 0; if (PS3_LOG_FIRST(_n, 4))
            fprintf(stderr, "[CUBE] fp=0x%X compiled with cube units mask 0x%X%c",
                    fp_addr, cube_mask, 10); }
    }
    /* FP_IDCOLOR=1: give every fragment program a distinct flat colour derived
     * from its address. One frame then shows which program paints which surface,
     * instead of one run per candidate to test them by elimination. */
    if (getenv("FP_IDCOLOR")) {
        char* rp = strstr(hlsl, "_po.c0 = ");
        if (rp) {
            char* semi = strchr(rp, ';');
            if (semi) {
                /* Mix properly: every fp address in a title tends to share low
                 * bits (they all end 0x01/0x81 here), so a single multiply left
                 * one channel constant across all programs and made distinct
                 * shaders look like the same colour. */
                u32 hsh = fp_addr * 2654435761u;
                hsh ^= hsh >> 13; hsh *= 0x5BD1E995u; hsh ^= hsh >> 15;
                /* Force the top bit on in each channel: a hash that happens to
                 * land near black is indistinguishable from "this surface was
                 * never painted", which is the exact question the mode exists
                 * to answer. */
                float cr = (float)(((hsh >> 16) & 0x7F) | 0x80) / 255.0f;
                float cg = (float)(((hsh >>  8) & 0x7F) | 0x80) / 255.0f;
                float cb = (float)(((hsh      ) & 0x7F) | 0x80) / 255.0f;
                char rep[128];
                snprintf(rep, sizeof rep, "_po.c0 = float4(%.3f,%.3f,%.3f,1.0)", cr, cg, cb);
                size_t newlen = strlen(rep), tail = strlen(semi) + 1;
                if ((size_t)(rp - hlsl) + newlen + tail < FP_TEXT_MAX) {
                    memmove(rp + newlen, semi, tail);
                    memcpy(rp, rep, newlen);
                    fprintf(stderr, "[FPID] fp=0x%X -> rgb(%.0f,%.0f,%.0f)%c",
                            fp_addr, cr*255, cg*255, cb*255, 10);
                }
            }
        }
    }
    /* FP_TEX=<unit>: output that unit's sample verbatim. FP_TEX_FP=<hex> limits
     * it to one program, so one surface can be inspected without repainting the
     * whole scene. FP_TEX_UV=1 samples with the same texcoord the program uses
     * for that unit rather than tc0. */
    if (getenv("FP_TEX") && (!getenv("FP_TEX_FP") ||
        (u32)strtoul(getenv("FP_TEX_FP"), NULL, 16) == fp_addr)) {
        int _un = atoi(getenv("FP_TEX"));
        if (_un < 0 || _un > 3) _un = 0;
        char* rp = strstr(hlsl, "_po.c0 = ");
        if (rp) {
            char* semi = strchr(rp, ';');
            if (semi) {
                char rep[160];
                /* FP_TEX_UV=1: sample at a fixed centre UV instead of the
                 * interpolated texcoord. If the texture is populated but the
                 * texcoords never arrive, the normal path samples texel (0,0)
                 * -- usually black -- and looks exactly like an empty texture.
                 * This tells the two apart. */
                if (getenv("FP_TEX_UV"))
                    snprintf(rep, sizeof rep,
                             "_po.c0 = rsx_tex%d.Sample(rsx_samp%d, float2(0.5, 0.5))",
                             _un, _un);
                else
                snprintf(rep, sizeof rep,
                         "_po.c0 = rsx_tex%d.Sample(rsx_samp%d, input.tc0.xy * rsx_texscale[%d].xy)",
                         _un, _un, _un);
                size_t newlen = strlen(rep), tail = strlen(semi) + 1;
                fprintf(stderr, "[FP_TEX] program 0x%X rewritten to sample unit %d%c",
                        fp_addr, _un, 10);
                if ((size_t)(rp - hlsl) + newlen + tail < FP_TEXT_MAX) {
                    memmove(rp + newlen, semi, tail);
                    memcpy(rp, rep, newlen);
                }
            }
        }
    }
    /* FP_FORCE=1: replace the translated body with solid magenta -- isolates
     * geometry/transform problems from texture/blend problems. */
    if (getenv("FP_FORCE")) {
        char* rp = strstr(hlsl, "return r[0];");
        if (rp) memcpy(rp, "return float4(1,0,1,1)", 23);
    }
    /* FP_FINAL_DIR=<dir>: the HLSL actually compiled, once per program, named
     * by the same ucode hash RSX_CAP_HLSL uses (final_<hash>.hlsl), so the
     * capture's plain decompile can be compared with what renders. The hash
     * is the code hash (the manifest's code=), not the hlsl= file name.
     * FP_OVERRIDE_DIR=<dir>: if <dir>/fp_<hash>.hlsl exists, compile that text
     * instead -- a hand-edited shader shows one term on screen. */
    { static const char* fd = (const char*)1; static const char* od = (const char*)1;
      if (fd == (const char*)1) fd = getenv("FP_FINAL_DIR");
      if (od == (const char*)1) od = getenv("FP_OVERRIDE_DIR");
      if (fd || od) {
          const u32 fh = uhash;   /* code hash: constants excluded, as the PSO key */
          char pth[600];
          if (fd) { snprintf(pth, sizeof pth, "%s/final_%08X.hlsl", fd, fh);
                    FILE* f = fopen(pth, "r");
                    if (f) fclose(f); else { f = fopen(pth, "w"); if (f) { fputs(hlsl, f); fclose(f); } } }
          if (od) { snprintf(pth, sizeof pth, "%s/fp_%08X.hlsl", od, fh);
                    FILE* f = fopen(pth, "rb");
                    if (f) { size_t n = fread(hlsl, 1, FP_TEXT_MAX - 1, f); hlsl[n] = 0; fclose(f);
                             static int nlog = 0; if (nlog++ < 20)
                                 fprintf(stderr, "[FP_OVERRIDE] %s%c", pth, 10); } }
      } }
    return literal ? 2 : 1;
}

/* 2. A compiled shader: from the disk (RSX_FP_CACHE_DIR), or compiled and stored there. */
static ID3DBlob* pipe_compile(int fragment, const char* hlsl, size_t hl, u64 hh, char* simp)
{
    const char* kind = fragment ? "ps2" : "vs1";
    ID3DBlob* b = fp_disk_load_k(kind, hh, hl); ID3DBlob* e = NULL;
    if (b) {
        AcquireSRWLockExclusive(&s_sc_lock); s_sc_ps_hit += fragment; ReleaseSRWLockExclusive(&s_sc_lock);
        return b;
    }
    const double t0 = sc_now(), c0 = sc_cpu();
    const char* src = fragment && fp_hlsl_simplify(hlsl, simp, FP_TEXT_MAX) ? simp : hlsl;
    const char* name = fragment ? "guest_fp" : "guest_vp2"; const char* model = fragment ? "ps_5_0" : "vs_5_0";
    HRESULT hr = D3DCompile(src, strlen(src), name, NULL, NULL, "main", model, 0, 0, &b, &e);
    if (FAILED(hr) && src != hlsl) {   /* the rewrite must never cost a shader */
        if (e) { e->lpVtbl->Release(e); e = NULL; }
        hr = D3DCompile(hlsl, hl, name, NULL, NULL, "main", model, 0, 0, &b, &e);
    }
    if (FAILED(hr)) b = NULL;
    if (b) fp_disk_store_k(kind, hh, hl, b);
    else { static int n = 0; if (PS3_LOG_FIRST(n, 16))
        printf("[%s] compile FAIL (%016llX): %s\n", fragment ? "FP" : "VP", (unsigned long long)hh, e ? (const char*)e->lpVtbl->GetBufferPointer(e) : "?"); }
    if (e) e->lpVtbl->Release(e);
    const double dt = sc_now() - t0;
    AcquireSRWLockExclusive(&s_sc_lock);
    if (fragment) { s_sc_ps_n++; s_sc_ps_t += dt; s_sc_cpu += sc_cpu() - c0; } else { s_sc_vs_n++; s_sc_vs_t += dt; }
    sc_report();
    ReleaseSRWLockExclusive(&s_sc_lock);
    /* A pathological compile: say so; FP_SLOW_DIR=<dir> keeps its text. */
    if (dt > 1.0) {
        fprintf(stderr, "[SHADERSLOW] %s %016llX %.1fs %u bytes hlsl%c", kind, (unsigned long long)hh, dt, (unsigned)hl, 10);
        const char* sd = getenv("FP_SLOW_DIR");
        if (sd) { char pth[600]; snprintf(pth, sizeof pth, "%s/slow_%s_%016llX.hlsl", sd, kind, (unsigned long long)hh);
                  FILE* f = fopen(pth, "w"); if (f) { fwrite(hlsl, 1, hl, f); fclose(f); } }
    }
    return b;
}

/* 3. The pipeline. */
static ID3D12PipelineState* pipe_create(const RsxPipeKey* k, ID3DBlob* vsb, ID3DBlob* pb, u32 fp_addr, int vs_form2)
{
    const u32 blend = k->blend, cull = k->cull; const int nrt = k->nrt; const u64 zs = k->zs;
    u32 cmask = k->cmask;
    float zb_s, zb_b; memcpy(&zb_s, &k->zb_scale, 4); memcpy(&zb_b, &k->zb_bias, 4);
    D3D12_INPUT_ELEMENT_DESC il[16];
    for (int _i = 0; _i < 16; _i++) {
        il[_i].SemanticName = "ATTR"; il[_i].SemanticIndex = _i;
        il[_i].Format = DXGI_FORMAT_R32G32B32A32_FLOAT; il[_i].InputSlot = 0;
        il[_i].AlignedByteOffset = (UINT)(_i * 16);
        il[_i].InputSlotClass = D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA;
        il[_i].InstanceDataStepRate = 0;
    }
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pd = {0};
    pd.pRootSignature = s_d3d.vp_root_sig;
    pd.VS.pShaderBytecode = vsb->lpVtbl->GetBufferPointer(vsb);
    pd.VS.BytecodeLength  = vsb->lpVtbl->GetBufferSize(vsb);
    pd.PS.pShaderBytecode = pb->lpVtbl->GetBufferPointer(pb);
    pd.PS.BytecodeLength  = pb->lpVtbl->GetBufferSize(pb);
    pd.InputLayout.pInputElementDescs = il; pd.InputLayout.NumElements = 16;
    if (vs_form2) { pd.InputLayout.pInputElementDescs = NULL; pd.InputLayout.NumElements = 0; }      /* GPU_VTX: its only input is SV_VertexID */
    pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    /* Guest face culling. CULL_OFF=1 forces double-sided, the old
     * unconditional behaviour -- geometry that vanishes under culling is a
     * winding/front-face problem, not a missing draw. */
    { static int _co = -1; if (_co < 0) _co = getenv("CULL_OFF") ? 1 : 0;
      pd.RasterizerState.CullMode = (!_co && (cull & 1u))
          ? ((cull & 2u) ? D3D12_CULL_MODE_FRONT : D3D12_CULL_MODE_BACK)
          : D3D12_CULL_MODE_NONE;
      /* CULL_FLIP=1: invert the front-face convention. Our VP path may hand
       * D3D the opposite winding from the guest's, in which case honouring
       * CULL_FACE culls exactly the faces it should keep. */
      static int _cfl = -1; if (_cfl < 0) _cfl = getenv("CULL_FLIP") ? 1 : 0;
      pd.RasterizerState.FrontCounterClockwise =
          (((cull & 4u) ? 1 : 0) ^ _cfl) ? TRUE : FALSE; }
    if (cull >> 8) {
        pd.RasterizerState.SlopeScaledDepthBias = zb_s;
        pd.RasterizerState.DepthBias = (INT)(zb_b < 0 ? zb_b - 0.5f : zb_b + 0.5f);
        static int nz = 0;
        if (nz < 6) { nz++; fprintf(stderr, "[ZBIAS] depth-only PSO fp=0x%08X slope=%g bias=%g\n", fp_addr, zb_s, zb_b); }
    }
    /* Blend per the guest's packed key (see rsx_blend_key): dbgfont text needs
     * straight alpha; demosaic's effect passes blend OFF; DeferredShading's
     * light accumulation is additive ONE,ONE. */
    pd.BlendState.RenderTarget[0].BlendEnable    = (blend & 1) ? TRUE : FALSE;
    pd.BlendState.RenderTarget[0].SrcBlend       = (blend & 1) ? (D3D12_BLEND)((blend >> 1)  & 0x1F) : D3D12_BLEND_ONE;
    pd.BlendState.RenderTarget[0].DestBlend      = (blend & 1) ? (D3D12_BLEND)((blend >> 6)  & 0x1F) : D3D12_BLEND_ZERO;
    pd.BlendState.RenderTarget[0].BlendOp        = (blend & 1) ? (D3D12_BLEND_OP)((blend >> 21) & 0x7) : D3D12_BLEND_OP_ADD;
    pd.BlendState.RenderTarget[0].SrcBlendAlpha  = (blend & 1) ? (D3D12_BLEND)((blend >> 11) & 0x1F) : D3D12_BLEND_ONE;
    pd.BlendState.RenderTarget[0].DestBlendAlpha = (blend & 1) ? (D3D12_BLEND)((blend >> 16) & 0x1F) : D3D12_BLEND_ZERO;
    pd.BlendState.RenderTarget[0].BlendOpAlpha   = (blend & 1) ? (D3D12_BLEND_OP)((blend >> 24) & 0x7) : D3D12_BLEND_OP_ADD;
    pd.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    pd.SampleMask = UINT_MAX;
    pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pd.NumRenderTargets = (UINT)nrt;
    for (int _r = 0; _r < nrt; _r++) {
        pd.RTVFormats[_r] = (DXGI_FORMAT)k->rtfmt;
        /* Zero-init leaves RenderTargetWriteMask 0 on secondary targets --
         * every MRT-B write would be masked off. Mirror RT0's blend state. */
        pd.BlendState.RenderTarget[_r] = pd.BlendState.RenderTarget[0];
    }
    /* Guest colour write mask (RGBA nibble, already D3D-ordered). cmask is 0xF
     * by default (unset colour_mask register decodes to all-on); a literal 0
     * therefore means the guest EXPLICITLY masked every channel -- a depth-only
     * pass (e.g. DeferredShading's shadow-map generation). Honour it: forcing 0
     * back to 0xF splatters the depth pass's fragment colour onto the target. */
    /* CMASK_FORCE=1: ignore the guest colour mask (write RGBA on every draw).
     * A mis-decoded mask makes geometry rasterize correctly and write nothing,
     * which is indistinguishable from "the draw never happened". */
    { static int _cf = -1; if (_cf < 0) _cf = getenv("CMASK_FORCE") ? 1 : 0;
      if (_cf) cmask = 0xF; }
    for (int _r = 0; _r < nrt; _r++)
        pd.BlendState.RenderTarget[_r].RenderTargetWriteMask = (UINT8)(cmask & 0xF);
    pd.DSVFormat = DXGI_FORMAT_D24_UNORM_S8_UINT;
    /* RSX_DEPTH_CLIP=0 retains the old unconditional clamp for comparisons. */
    {
        static int enabled = -1;
        if (enabled < 0) {
            const char* opt = getenv("RSX_DEPTH_CLIP");
            enabled = !(opt && opt[0] == '0');
        }
        pd.RasterizerState.DepthClipEnable = enabled && (zs & (1ull << 30)) ? TRUE : FALSE;
    }
    /* Guest depth/stencil state (rsx_zs_key). This was a fixed LESS_EQUAL
     * depth test with writes and no stencil, whatever the title set: God of
     * War HD's stencil shadow volumes then marked nothing and its shadow pass,
     * a full-screen reverse-subtract quad meant only for the marked pixels,
     * darkened the whole frame. */
    {
        D3D12_DEPTH_STENCIL_DESC* ds = &pd.DepthStencilState;
        ds->DepthEnable    = (zs & 1u) ? TRUE : FALSE;
        ds->DepthWriteMask = (zs & 2u) ? D3D12_DEPTH_WRITE_MASK_ALL : D3D12_DEPTH_WRITE_MASK_ZERO;
        ds->DepthFunc      = (D3D12_COMPARISON_FUNC)(((zs >> 2) & 7u) + 1u);
        ds->StencilEnable  = (zs & (1u << 5)) ? TRUE : FALSE;
        ds->StencilReadMask  = (UINT8)(zs >> 32);
        ds->StencilWriteMask = (UINT8)(zs >> 40);
        ds->FrontFace.StencilFunc        = (D3D12_COMPARISON_FUNC)(((zs >> 6) & 7u) + 1u);
        ds->FrontFace.StencilFailOp      = (D3D12_STENCIL_OP)(((zs >> 9) & 7u) + 1u);
        ds->FrontFace.StencilDepthFailOp = (D3D12_STENCIL_OP)(((zs >> 12) & 7u) + 1u);
        ds->FrontFace.StencilPassOp      = (D3D12_STENCIL_OP)(((zs >> 15) & 7u) + 1u);
        ds->BackFace.StencilFunc         = (D3D12_COMPARISON_FUNC)(((zs >> 18) & 7u) + 1u);
        ds->BackFace.StencilFailOp       = (D3D12_STENCIL_OP)(((zs >> 21) & 7u) + 1u);
        ds->BackFace.StencilDepthFailOp  = (D3D12_STENCIL_OP)(((zs >> 24) & 7u) + 1u);
        ds->BackFace.StencilPassOp       = (D3D12_STENCIL_OP)(((zs >> 27) & 7u) + 1u);
    }
    /* DEPTH_OFF=1: drop the depth test for guest-FP draws, so submission order
     * alone decides what is on top. Paired with DRAW_LAST_TEX this puts one
     * object in front of everything and answers "is it merely occluded?" --
     * which reordering alone cannot, because a relocated draw still fails the
     * depth test against whatever is already in the buffer. Diagnostic. */
    { static int doff = -1;
      if (doff < 0) { const char* e = getenv("DEPTH_OFF"); doff = e ? atoi(e) : 0; }
      if (doff) { pd.DepthStencilState.DepthEnable = FALSE;
                  pd.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO; }
      /* STENCIL_OFF=1: likewise for the stencil test (diagnostic). */
      static int soff = -1;
      if (soff < 0) { const char* e = getenv("STENCIL_OFF"); soff = e ? atoi(e) : 0; }
      if (soff) pd.DepthStencilState.StencilEnable = FALSE; }
    pd.SampleDesc.Count = 1;

    ID3D12PipelineState* pso = NULL;
    const HRESULT hr = s_d3d.device->lpVtbl->CreateGraphicsPipelineState(
        s_d3d.device, &pd, &IID_ID3D12PipelineState, (void**)&pso);
    if (FAILED(hr)) {
        static int _e3=0; if (PS3_LOG_FIRST(_e3, 16)) printf("[FP] PSO FAIL (fp=0x%08X, 0x%08lX)\n", fp_addr, hr);
        return NULL;
    }
    { static int _ok=0; if (PS3_LOG_FIRST(_ok, 32)) printf("[FP] guest FP pipeline ready (fp=0x%08X)\n", fp_addr); }
    rdoc_name((ID3D12Object*)pso, "pso fp 0x%08X ucode %08X vs %08X", fp_addr, k->fs, k->vs);
    return pso;
}

/* Switches that change the shaders of some draws: pipelines built from a list would not have the change. */
static int pipe_debug_on(void)
{
    static const char* const names[] = { "FP_KILL", "FP_ONE", "FP_SHOW", "FP_TEX", "FP_IDCOLOR", "FP_FORCE", "FP_OVERRIDE_DIR", "FP_FINAL_DIR",
        "FP_NO_KBUF", "FP_DUMP", "FP_LIST", "FP_PICK", "VP_W_ONE", "VP_BYPASS", "VP_CBTEST", "VP_EPI", "VP_START_OFF" };
    for (size_t i = 0; i < sizeof names / sizeof *names; i++) if (getenv(names[i])) return 1;
    const char* e = getenv("FP_CONSTBUF");
    return e && e[0] == '0';
}
static void pipe_start(void)
{
    static RsxPipeBuilder b = { FP_TEXT_MAX, pipe_program_hash, pipe_vs_text, pipe_ps_text, pipe_compile, pipe_create, GF_VS_XOR, 0, pipe_vs2_text };
    b.vs2_on = gpu_vtx_on() != 0;       /* the lists then stand for pipelines with shaders that fetch their vertices */
    if (s_d3d.vp_root_sig) rsx_pipe_start(&b, getenv("RSX_FP_CACHE_DIR"), !pipe_debug_on());
}
static int s_pso_nowait, s_pso_pending;   /* render_frame's first pass: ask for every missing pipeline before waiting for one */

static ID3D12PipelineState* vp_get_fp_pso(int vs_idx, u32 fp_addr, u32 blend, int nrt,
                                          DXGI_FORMAT rtfmt, u32 ctrl, u32 cmask, u32 cull,
                                          u32 cube_mask, u32 unnorm_mask, const u32 unnorm_dim[16][3], u64 zs, const D3D12DrawRecord* dr)
{
    if (nrt < 0) nrt = 0; if (nrt > 4) nrt = 4;   /* 0: a depth-only pass */
    /* A depth-only pass with polygon offset: the bias is part of the pipeline, so
     * fold it into the key (cull uses bits 0-2). */
    u32 zb_s = 0, zb_b = 0;
    if (nrt == 0 && dr && (dr->zb_scale | dr->zb_bias)) {
        zb_s = dr->zb_scale; zb_b = dr->zb_bias;
        cull |= (((dr->zb_scale * 2654435761u) ^ dr->zb_bias) | 1u) << 8;
    }
    if (rtfmt == 0) rtfmt = DXGI_FORMAT_R8G8B8A8_UNORM;
    extern uint8_t* vm_base;
    extern u32 cellGcmResolveOffset(u32);
    if (!fp_addr || !vm_base) return NULL;
    { static int _off=-1; if(_off<0)_off=getenv("FP_OFF")?1:0; if(_off) return NULL; }
    /* Resolve the VS: the draw's own program, else the primary one's shader. */
    u32 vs_hash = 0;
    if (vs_idx >= 0 && vs_idx < s_d3d.vp_vs_n) vs_hash = s_d3d.vp_vs[vs_idx].hash;
    else if (s_d3d.vp_vs_blob) vs_idx = -1;
    else return NULL;

    /* SET_SHADER_PROGRAM low bits = location+1 (same as textures): 1 = LOCAL
     * (VRAM), 2 = MAIN (gcm/cube emits 0x00B90001 for its VRAM-resident FP). */
    extern u32 cellGcmResolveLocated(int local, u32 offset);
    u32 off = cellGcmResolveLocated((fp_addr & 0x3u) == 1, fp_addr & ~0x3u);
    if (off == 0xFFFFFFFFu) return NULL;
    const u8* fpu = s_fp_ucode_override ? s_fp_ucode_override : vm_base + off;

    /* Content hash: inline constants are patched in place per frame (wave's
     * stamp), so identity is the BYTES, not the address. */
    /* Hash the CODE, not the constants: with fp_k[] hoisted into the per-draw
     * constant buffer the compiled shader is invariant under constant changes,
     * so hashing them made the pipeline key move every draw. */
    u32 uhash;
    static int consts_inline = -1;
    if (consts_inline < 0) { const char* e = getenv("FP_CONSTBUF");
                             consts_inline = (e && e[0] == '0') ? 1 : 0; }
    const FPScan* scan = NULL;
    if (consts_inline) {}
    else if (dr && dr->fp_snap && s_fp_ucode_override && dr->fp_scan_id && s_fp_scan[dr->fp_scan_at].id == dr->fp_scan_id)
        scan = &s_fp_scan[dr->fp_scan_at];                    /* looked up when the draw was recorded */
    else scan = fp_scan(off, fpu);
    if (scan) uhash = scan->hash;
    else {
        u32 usz = rsx_fp_program_size(fpu, FP_MAX_BYTES);
        if (usz == 0) usz = 64;
        s_perf_pso_hashbytes += (int)usz;
        if (consts_inline) {
            uhash = 2166136261u;
            const u8* up = fpu;
            for (u32 i = 0; i < usz; i++) { uhash ^= up[i]; uhash *= 16777619u; }
        } else {
            uhash = rsx_fp_code_hash(fpu, FP_MAX_BYTES);
        }
    }

    const u32 code_hash = uhash;
    s_perf_pso_calls++;
    /* Keyed on the code, not on where it lives. The compiled shader reads its
     * inline constants from the draw's own fp_addr (fp_k[], refilled per draw),
     * so a program's pipeline is the same wherever the title puts it. God of
     * War HD uploads its fragment programs into a ring every frame: keyed on the
     * address, every draw of every frame missed and went through a full
     * decompile + D3DCompile (179 draws -> seconds per frame on its menu). */
    u8 gamma[16] = {0}, expand[16] = {0};
    static int color_on = -1;
    if (color_on < 0) { const char* e = getenv("RSX_TEXTURE_COLOR"); color_on = !(e && e[0] == '0'); }
    if (color_on && dr) {
        FOR_TEX(dr, i) {
            gamma[i] = rsx_texture_gamma_mask(dr->tex[i].fmt, dr->tex[i].ctrl1, dr->tex[i].filter, dr->tex[i].addr);
            expand[i] = rsx_texture_expand_mask(dr->tex[i].fmt, dr->tex[i].ctrl1, dr->tex[i].filter, dr->tex[i].addr);
        }
        /* Only sampled units affect code, so stale state on unused units must
         * not multiply otherwise identical pipelines. BX2/sign precedence is
         * owned by the shared NV40 decoder. */
        const u32 gu = scan ? scan->gamma : rsx_fp_texture_gamma_units(fpu, FP_MAX_BYTES, gamma);
        const u32 eu = scan ? scan->expand : rsx_fp_texture_expand_units(fpu, FP_MAX_BYTES, expand);
        for (int i = 0; i < 16; i++) { if (!(gu & (1u << i))) gamma[i] = 0; if (!(eu & (1u << i))) expand[i] = 0; }
    }
    /* The guest's float depth view aliases a GPU depth attachment. Its
     * SRV already returns normalized depth, so use the shared comparison
     * lowering for normalized depth, without decoding guest float bits. */
    rsx_fp_shadow_desc shadow[16] = {0};
    if (dr) FOR_TEX(dr, u) {
        if ((dr->tex[u].fmt & 0x9Fu) != 0x93u ||
            !((scan ? scan->tex : rsx_fp_texture_units(fpu, FP_MAX_BYTES)) & (1u << u))) continue;
        rsx_fp_shadow_desc_from_texture(&shadow[u], dr->tex[u].fmt & ~1u,
            2, dr->tex[u].cube, dr->tex[u].mips, dr->tex[u].filter,
            dr->tex[u].addr, dr->tex[u].ctrl0);
        if (shadow[u].enabled != 1) { shadow[u].enabled = 0; continue; }
        /* Comparison mode changes the shader even for identical microcode. */
        uhash = (uhash ^ (0xD1600000u | (u << 8) | (shadow[u].linear << 5) |
                  (shadow[u].unnormalized << 4) | shadow[u].func)) * 16777619u;
    }
    VPFPEntry _fk; memset(&_fk, 0, sizeof _fk);
    memcpy(_fk.gamma, gamma, sizeof gamma); memcpy(_fk.expand, expand, sizeof expand);
    _fk.ucode_hash = uhash; _fk.vs_idx = vs_idx; _fk.vs_hash = vs_hash; _fk.gen = s_d3d.vp_gen;
    _fk.blend = blend; _fk.nrt = nrt; _fk.rtfmt = (u32)rtfmt; _fk.ctrl = ctrl; _fk.cmask = cmask;
    _fk.cull = cull; _fk.cube_mask = cube_mask; _fk.zs = zs; _fk.unnorm_mask = unnorm_mask;
    u32 _fsl = fp_hash_entry(&_fk) & (FP_IDX_N - 1);
    for (u32 _pr = 0; _pr < FP_IDX_N && s_fp_idx[_fsl]; _pr++, _fsl = (_fsl + 1) & (FP_IDX_N - 1))
      for (int i = s_fp_idx[_fsl] - 1, _once = 1; _once; _once = 0)
        if (s_d3d.vp_fp[i].ucode_hash != uhash) continue;   /* cheap reject first */
        else if (s_d3d.vp_fp[i].vs_idx == vs_idx &&
            s_d3d.vp_fp[i].vs_hash == vs_hash && s_d3d.vp_fp[i].gen == s_d3d.vp_gen &&
            s_d3d.vp_fp[i].blend == blend && s_d3d.vp_fp[i].nrt == nrt &&
            s_d3d.vp_fp[i].rtfmt == (u32)rtfmt && s_d3d.vp_fp[i].ctrl == ctrl &&
            s_d3d.vp_fp[i].ucode_hash == uhash && s_d3d.vp_fp[i].cmask == cmask &&
            s_d3d.vp_fp[i].cull == cull &&
            s_d3d.vp_fp[i].cube_mask == cube_mask && s_d3d.vp_fp[i].zs == zs &&
            s_d3d.vp_fp[i].unnorm_mask == unnorm_mask &&
            !memcmp(s_d3d.vp_fp[i].gamma, gamma, sizeof gamma) &&
            !memcmp(s_d3d.vp_fp[i].expand, expand, sizeof expand) &&
            (!unnorm_mask || memcmp(s_d3d.vp_fp[i].unnorm_dim, unnorm_dim, sizeof(s_d3d.vp_fp[i].unnorm_dim)) == 0))
            return s_d3d.vp_fp[i].pso;
    s_perf_pso_miss++;
    RsxPipeKey pk; memset(&pk, 0, sizeof pk);
    pk.zs = zs; pk.vs = vs_hash; pk.fs = code_hash; pk.blend = blend; pk.rtfmt = (u32)rtfmt; pk.ctrl = ctrl; pk.cull = cull; pk.cube_mask = cube_mask;
    pk.unnorm_mask = unnorm_mask; pk.zb_scale = zb_s; pk.zb_bias = zb_b; pk.nrt = (u8)nrt; pk.cmask = (u8)(cmask & 0xFu);
    for (int i = 0; i < 16; i++) if (unnorm_mask & (1u << i)) memcpy(pk.unnorm_dim[i], unnorm_dim[i], sizeof pk.unnorm_dim[i]);
    memcpy(pk.gamma, gamma, sizeof gamma); memcpy(pk.expand, expand, sizeof expand); memcpy(pk.shadow, shadow, sizeof shadow);
    /* PSOMISSHIST=1: PSO miss histogram (every 20000 misses): against the cached
     * entry for the same program that differs in the fewest key fields, which
     * fields differ. Names the key that thrashes the cache. */
    { static unsigned long long nm, f_new, f[12];
      static const char* nm_f[12] = { "vs_idx", "vs_hash", "gen", "blend", "nrt", "rtfmt",
                                      "ctrl", "cmask", "cull", "cube", "zs", "unnorm" };
      static int on = -1; if (on < 0) on = getenv("PSOMISSHIST") ? 1 : 0;
      int best = -1, bestc = 99; unsigned bm = 0;
      for (int i = 0; on && i < s_d3d.vp_fp_n; i++) {
          const VPFPEntry* q = &s_d3d.vp_fp[i];
          if (q->ucode_hash != uhash) continue;
          unsigned m = 0;
          m |= (q->vs_idx != vs_idx) << 0;       m |= (q->vs_hash != vs_hash) << 1;
          m |= (q->gen != s_d3d.vp_gen) << 2;    m |= (q->blend != blend) << 3;
          m |= (q->nrt != nrt) << 4;             m |= (q->rtfmt != (u32)rtfmt) << 5;
          m |= (q->ctrl != ctrl) << 6;           m |= (q->cmask != cmask) << 7;
          m |= (q->cull != cull) << 8;           m |= (q->cube_mask != cube_mask) << 9;
          m |= (q->zs != zs) << 10;
          m |= (q->unnorm_mask != unnorm_mask ||
                (unnorm_mask && memcmp(q->unnorm_dim, unnorm_dim, sizeof q->unnorm_dim))) << 11;
          int c = __builtin_popcount(m);
          if (c < bestc) { bestc = c; best = i; bm = m; }
      }
      nm++;
      if (best < 0) f_new++; else for (int b = 0; b < 12; b++) if (bm & (1u << b)) f[b]++;
      if (on && nm % 20000 == 0) {
          char line[512]; int p = snprintf(line, sizeof line, "[PSOMISSHIST] %llu misses, %llu new programs, cache %d:",
                                           nm, f_new, s_d3d.vp_fp_n);
          for (int b = 0; b < 12 && p < (int)sizeof line - 32; b++)
              if (f[b]) p += snprintf(line + p, sizeof line - p, " %s=%llu", nm_f[b], f[b]);
          fprintf(stderr, "%s%c", line, 10);
      } }
    /* PSOMISSDBG=1: on a miss, name the key field that differs from an existing
     * entry for the same program. "the cache misses" is not actionable; "it
     * misses on ucode_hash" is. */
    /* HASHDBG=1: how many DISTINCT ucode hashes each program produces. Inline
     * constants are patched into the shader bytes, so a program whose constants
     * animate yields a new hash -- and a new pipeline -- every time. */
    { static int hd = -1;
      if (hd < 0) { const char* e = getenv("HASHDBG"); hd = e ? atoi(e) : 0; }
      if (hd) { static u32 fps[32]; static u32 cnt[32]; static int nf = 0;
        int idx = -1;
        for (int i = 0; i < nf; i++) if (fps[i] == fp_addr) idx = i;
        if (idx < 0 && nf < 32) { idx = nf++; fps[idx] = fp_addr; cnt[idx] = 0; }
        if (idx >= 0) { cnt[idx]++;
          if ((cnt[idx] % 200) == 0)
            fprintf(stderr, "[HASHDBG] fp=0x%X has produced %u distinct compiles%c",
                    fp_addr, cnt[idx], 10); } } }
    { static int md = -1;
      if (md < 0) { const char* e = getenv("PSOMISSDBG"); md = e ? atoi(e) : 0; }
      if (md) { static int n = 0;
        for (int i = 0; i < s_d3d.vp_fp_n && n < 12; i++) {
            VPFPEntry* q = &s_d3d.vp_fp[i];
            if (q->fp_addr != fp_addr) continue;
            n++;
            fprintf(stderr, "[PSOMISS] fp=0x%X differs:%s%s%s%s%s%s%s%s%c", fp_addr,
                    q->vs_idx != vs_idx        ? " vs_idx"     : "",
                    q->vs_hash != vs_hash      ? " vs_hash"    : "",
                    q->gen != s_d3d.vp_gen     ? " gen"        : "",
                    q->blend != blend          ? " blend"      : "",
                    q->nrt != nrt              ? " nrt"        : "",
                    q->rtfmt != (u32)rtfmt     ? " rtfmt"      : "",
                    q->ucode_hash != uhash     ? " ucode_hash" : "",
                    q->cube_mask != cube_mask  ? " cube_mask"  : "", 10);
            break;
        } } }
    /* CUBEKEYDBG=1: which (program, cube mask) pairs are being compiled. If one
     * program shows several masks, the mask is unstable and is the reason the
     * pipeline cache thrashes with cube support on. */
    { static int ck = -1;
      if (ck < 0) { const char* e = getenv("CUBEKEYDBG"); ck = e ? atoi(e) : 0; }
      if (ck) { static u32 seen[64][2]; static int ns = 0; int known = 0;
        for (int i = 0; i < ns; i++)
            if (seen[i][0] == fp_addr && seen[i][1] == cube_mask) known = 1;
        if (!known && ns < 64) { seen[ns][0] = fp_addr; seen[ns][1] = cube_mask; ns++;
            fprintf(stderr, "[CUBEKEY] fp=0x%X cube_mask=0x%X (distinct pairs=%d)%c",
                    fp_addr, cube_mask, ns, 10); } } }
    /* FP_DUMP_TINY=<dir>: the HLSL of draws into a 1x1 target (the auto-exposure reduction), each program once. */
    if (s_fp_dump_tiny) {
        static const char* td = (const char*)1; static u32 seen[32]; static int ns = 0; static char h[FP_TEXT_MAX], t[FP_TEXT_MAX];
        if (td == (const char*)1) td = getenv("FP_DUMP_TINY");
        int known = 0; for (int q = 0; q < ns; q++) if (seen[q] == uhash) known = 1;
        if (td && !known && ns < 32 && pipe_ps_text(&pk, fpu, fp_addr, h, t)) { seen[ns++] = uhash;
            char pth[600]; snprintf(pth, sizeof pth, "%s/tiny_%02d_fp%08X.hlsl", td, ns, fp_addr);
            FILE* f = fopen(pth, "w"); if (f) { fputs(h, f); fclose(f); } }
    }
    ID3D12PipelineState* pso;
    if (vs_idx < 0) pso = rsx_pipe_now(&pk, s_d3d.vp_vs_blob, fpu, fp_addr);
    else {
        u32 usz = scan ? scan->size : rsx_fp_program_size(fpu, FP_MAX_BYTES);
        rsx_pipe_draw_program(1, code_hash, fpu, usz ? usz : 64);
        int pending = 0;
        pso = rsx_pipe_get(&pk, fp_addr, !s_pso_nowait, &pending);
        if (pending) { s_pso_pending = 1; return NULL; }
    }
    if (!pso) return NULL;

    /* insert (evict oldest when full) */
    if (s_d3d.vp_fp_n >= VP_FP_CACHE) {   /* full: drop the oldest quarter at once, reindex once */
        const int drop = VP_FP_CACHE / 4;
        { static int _w = 0; if (PS3_LOG_FIRST(_w, 8))
              fprintf(stderr, "[FP] PSO cache full (%d): retiring the oldest %d%c", VP_FP_CACHE, drop, 10); }
        for (int i = 0; i < drop; i++) pso_retire(s_d3d.vp_fp[i].pso);
        memmove(&s_d3d.vp_fp[0], &s_d3d.vp_fp[drop], sizeof(VPFPEntry) * (VP_FP_CACHE - drop));
        s_d3d.vp_fp_n = VP_FP_CACHE - drop;
        fp_idx_rebuild();
    }
    s_d3d.vp_fp[s_d3d.vp_fp_n].fp_addr = fp_addr;
    s_d3d.vp_fp[s_d3d.vp_fp_n].vs_idx  = vs_idx;
    s_d3d.vp_fp[s_d3d.vp_fp_n].vs_hash = vs_hash;
    s_d3d.vp_fp[s_d3d.vp_fp_n].gen     = s_d3d.vp_gen;
    s_d3d.vp_fp[s_d3d.vp_fp_n].blend   = blend;
    s_d3d.vp_fp[s_d3d.vp_fp_n].nrt     = nrt;
    s_d3d.vp_fp[s_d3d.vp_fp_n].rtfmt   = (u32)rtfmt;
    s_d3d.vp_fp[s_d3d.vp_fp_n].ctrl    = ctrl;
    s_d3d.vp_fp[s_d3d.vp_fp_n].ucode_hash = uhash;
    s_d3d.vp_fp[s_d3d.vp_fp_n].cmask   = cmask;
    s_d3d.vp_fp[s_d3d.vp_fp_n].cull    = cull;
    s_d3d.vp_fp[s_d3d.vp_fp_n].cube_mask = cube_mask;
    s_d3d.vp_fp[s_d3d.vp_fp_n].unnorm_mask = unnorm_mask;
    if (unnorm_mask)
        memcpy(s_d3d.vp_fp[s_d3d.vp_fp_n].unnorm_dim, unnorm_dim, sizeof(s_d3d.vp_fp[s_d3d.vp_fp_n].unnorm_dim));
    else
        memset(s_d3d.vp_fp[s_d3d.vp_fp_n].unnorm_dim, 0, sizeof(s_d3d.vp_fp[s_d3d.vp_fp_n].unnorm_dim));
    memcpy(s_d3d.vp_fp[s_d3d.vp_fp_n].gamma, gamma, sizeof gamma);
    memcpy(s_d3d.vp_fp[s_d3d.vp_fp_n].expand, expand, sizeof expand);
    s_d3d.vp_fp[s_d3d.vp_fp_n].zs      = zs;
    s_d3d.vp_fp[s_d3d.vp_fp_n].pso     = pso;
    fp_idx_add(s_d3d.vp_fp_n);
    s_d3d.vp_fp_n++;
    return pso;
}

/* Upload the guest texture for a VP draw into a per-frame texture slot
 * (re-uploaded every frame: gcm/cube's plasma animates in guest memory).
 * Returns the slot index or -1. Must run while the command list is open,
 * before the draw passes. */
/* NV4097 TEXTURE_CONTROL1 component remap -> D3D12 Shader4ComponentMapping.
 * The crossbar decode itself is RSX semantics and lives in
 * rsx_texture_layout.c; all that is left here is packing the four selectors
 * into D3D12's word. Its force-zero/force-one encodings are 4 and 5, which is
 * what RSX_REMAP_ZERO/ONE already are, so the selectors pass straight through.
 *
 * out[] arrives in the crossbar's field order A,R,G,B; D3D12 wants
 * destR | destG<<3 | destB<<6 | destA<<9 | valid<<12. */
static u32 rsx_remap_to_d3d(u32 c1, u32 basef)
{
    u8 out[4];
    rsx_texture_component_remap(c1, basef, out);
    /* TEX_REMAP_ID=<n>: override the derived crossbar with a fixed mapping, to
     * test channel order directly. The resource holds the guest's A8R8G8B8
     * bytes straight through, so its components are (R=A, G=R, B=G, A=B) and
     * the shader needs destR=1, destG=2, destB=3, destA=0 to see real RGBA.
     *   1 = identity   2 = rotate (the ARGB fix)   3 = BGRA swap */
    { static int fixed = -1;
      if (fixed < 0) { const char* e = getenv("TEX_REMAP_ID"); fixed = e ? atoi(e) : 0; }
      if (fixed == 1) return 0u | (1u<<3) | (2u<<6) | (3u<<9) | (1u<<12);
      if (fixed == 2) return 1u | (2u<<3) | (3u<<6) | (0u<<9) | (1u<<12);
      if (fixed == 3) return 2u | (1u<<3) | (0u<<6) | (3u<<9) | (1u<<12); }
    /* D3D12 mapping: destR | destG<<3 | destB<<6 | destA<<9 | valid bit */
    { static int _rd = -1; if (_rd < 0) _rd = getenv("REMAPDBG") ? 1 : 0;
      if (_rd) { static u32 seen[32]; static int ns=0;
        u32 k = (basef << 16) | (c1 & 0xFFFFu); int f=0;
        for (int i2=0;i2<ns;i2++) if (seen[i2]==k) f=1;
        if (!f && ns<32) { seen[ns++]=k;
            fprintf(stderr, "[REMAP] basef=0x%02X c1=0x%04X -> destR=%u destG=%u destB=%u destA=%u%c",
                    basef, c1 & 0xFFFFu, out[1], out[2], out[3], out[0], 10); } } }
    return out[1] | (out[2] << 3) | (out[3] << 6) | (out[0] << 9) | (1u << 12);
}

/* Morton/Z-order texel offset for RSX swizzled textures (LN bit clear).
 * Interleaves x (even bit positions) and y (odd) until the smaller dimension's
 * bits run out, then the larger dimension's remaining bits ride above -- the
 * NV40 layout (matches RPCS3 convert_linear_swizzle). POT dims only, which is
 * what the hardware requires for swizzled textures. */

/* Sparse FNV-1a over a texture's source bytes -- enough to notice an animated
 * surface changing, cheap enough to run on every bind. Kept a function rather
 * than a statement-expression macro so the file still compiles under MSVC;
 * ps3recomp builds with clang-cl, but titles like Tokyo Jungle drive the build
 * through the Visual Studio generator. */
#define TEX_HINT_N 8192u
static short s_tex_hint[TEX_HINT_N];   /* slot+1, 0 = none */
static u32 s_tex_epoch = 1;            /* guest flip count, set per render_frame */
/* binds | used-hits | epoch-hits | csum-hits | stale reuploads | new | evictions */
static unsigned long long s_tex_ctr[7];
/* Checksum every batch: once per flip skipped mid-frame writes to dynamic
 * textures (NCAA 14 adds glyphs to its font atlas during a frame, and text lost
 * letters). TEX_CSUM_EPOCH=1 checks once per guest flip. */
static int tex_csum_every(void) { static int v = -1; if (v < 0) v = getenv("TEX_CSUM_EPOCH") ? 0 : 1; return v; }
static u32 tex_csum(const u8* base, u32 nbytes)
{
    u32 h = 2166136261u;
    u32 step = nbytes > 4096u ? nbytes / 1024u : 4u;
    for (u32 i = 0; i + 3 < nbytes; i += step) {
        u32 w32; memcpy(&w32, base + i, sizeof w32);
        h ^= w32; h *= 16777619u;
    }
    return h;
}

/* Dynamic glyph edits can fall between sparse checksum samples. Cover B8/G8B8
 * and small linear ARGB atlases completely: NCAA uses 256x256 ARGB, with glyph
 * coverage in a remapped channel. TEX_CSUM_SPARSE=1 restores sparse checking. */
static u32 tex_csum_fmt(const u8* base, u32 nbytes, u32 fmt)
{
    static int sparse = -1; if (sparse < 0) sparse = getenv("TEX_CSUM_SPARSE") ? 1 : 0;
    const u32 bf = fmt & 0x9Fu;
    const int full = bf == 0x81u || bf == 0x8Bu ||
                     (bf == 0x85u && (fmt & 0x20u) && nbytes <= 256u * 256u * 4u);
    if (!sparse && nbytes <= 4096u) return (u32)rsx_bytes_hash(base, nbytes, 13);
    if (sparse || !full || nbytes > (4u << 20)) return tex_csum(base, nbytes);
    const u64 h = rsx_bytes_hash(base, nbytes, 13);
    return (u32)(h ^ (h >> 32));
}

/* The DXGI format a guest texture is uploaded as -- the DECODED image's, which
 * is not always the guest's: the packed 16-bit colour formats arrive unpacked
 * to RGBA8, and DEPTH24_D8 as a float. rsx_texture_layout.h says which class
 * each format byte lands in. The SRV over the upload must name the same one. */
static DXGI_FORMAT vp_tex_dxgi(u32 fmt)
{
    rsx_tex_layout tl;
    rsx_texture_layout(fmt, 4, 4, &tl);
    switch (tl.fmt) {
    case RSX_TEXFMT_R8G8B8A8:      return DXGI_FORMAT_R8G8B8A8_UNORM;
    case RSX_TEXFMT_R8G8:          return DXGI_FORMAT_R8G8_UNORM;
    case RSX_TEXFMT_BC1:           return DXGI_FORMAT_BC1_UNORM;
    case RSX_TEXFMT_BC2:           return DXGI_FORMAT_BC2_UNORM;
    case RSX_TEXFMT_BC3:           return DXGI_FORMAT_BC3_UNORM;
    case RSX_TEXFMT_R16:           return DXGI_FORMAT_R16_UNORM;
    case RSX_TEXFMT_R16G16:        return DXGI_FORMAT_R16G16_UNORM;
    case RSX_TEXFMT_R16G16F:       return DXGI_FORMAT_R16G16_FLOAT;
    case RSX_TEXFMT_R16G16B16A16F: return DXGI_FORMAT_R16G16B16A16_FLOAT;
    case RSX_TEXFMT_R32F:          return DXGI_FORMAT_R32_FLOAT;
    case RSX_TEXFMT_R32G32B32A32F: return DXGI_FORMAT_R32G32B32A32_FLOAT;
    default:                       return DXGI_FORMAT_R8_UNORM;
    }
}

/* Checking the textures of a frame was the largest single cost of the graphics thread: a thousand samples of every large
 * level of every texture, each from another cache line. Block-compressed and swizzled textures are art, replaced as a
 * whole when they are, so a check of one takes every fourth sample, and the next check the ones beside them. Linear
 * textures, which titles draw text and numbers into, are sampled in full each time. part -1: all that is read at every
 * check; 0-3: one set of the samples that take turns. TEX_CSUM_ALL=1 has no turns.
 *
 * A sample is 16 bytes, a whole block of DXT2 to DXT5. It was the first 4, and there those are the alpha of the block: the same in
 * every picture without transparency, so one such picture put in the place of another was never noticed. TEX_CSUM_WORD=1: as before. */
static int tex_csum_word(void) { static int v = -1; if (v < 0) { const char* e = getenv("TEX_CSUM_WORD"); v = e && *e == '1'; } return v; }
static int tex_csum_turns(u32 fmt, u32 nbytes)
{
    static int all = -1; if (all < 0) all = getenv("TEX_CSUM_ALL") || getenv("TEX_CSUM_SPARSE") ? 1 : 0;
    const u32 bf = fmt & 0x9Fu;
    return !all && nbytes > 4096u && ((bf >= 0x86u && bf <= 0x88u) || (bf == 0x85u && !(fmt & 0x20u)));
}
static u32 vp_tex_chain_csum(const u8* base, u32 fmt, const rsx_tex_level* levels,
                              u32 count, u32 faces, u32 stride, int part)
{
    u32 hash = 2166136261u;
    for (u32 f = 0; f < faces; f++)
        for (u32 l = 0; l < count; l++) {
            const u8* const p = base + f * stride + levels[l].offset;
            const u32 n = levels[l].tl.face_bytes;
            const u32 bf = fmt & 0x9Fu, step = n / 1024u;
            const int turns = tex_csum_turns(fmt, n), blocks = bf >= 0x86u && bf <= 0x88u && n > 4096u && !tex_csum_word();
            if (!turns && !blocks) {
                if (part < 0) hash = (hash ^ tex_csum_fmt(p, n, fmt)) * 16777619u;
            } else if (turns ? part >= 0 : part < 0) {
                const u32 from = turns ? (u32)part * step : 0u, by = turns ? 4u * step : step;
                if (tex_csum_word()) {
                    for (u32 i = from; i + 3 < n; i += by) { u32 w; memcpy(&w, p + i, 4); hash = (hash ^ w) * 16777619u; }
                } else {
                    u64 h = hash, other = ~h;              /* two sums in turn: neither sample waits for the one before */
                    for (u32 i = from; i + 15 < n; i += by) {
                        u64 w[2]; memcpy(w, p + i, 16);
                        const u64 sum = (h ^ w[0] ^ (w[1] << 23 | w[1] >> 41)) * 0x9E3779B97F4A7C15ull;
                        h = other; other = sum ^ (sum >> 32);
                    }
                    h = (h * 0x9E3779B97F4A7C15ull) ^ other;
                    hash = (u32)(h ^ (h >> 32));
                }
            }
        }
    return hash;
}

#include "rsx_d3d12_texearly.h"

/* The checks of the textures the last batch used, by the helpers (rsx_d3d12_jobs.h) from the start of render_frame. A piece
 * works on a copy of what it needs; the graphics thread takes the answer when a draw binds the texture. */
/* ---- Meshes and textures whose guest pages are watched (runtime/memory/vm_watch.h) ----
 * One that stayed the same for a while has its pages made read-only, is compared once more under that protection, and is from
 * then on used without reading its bytes until one of its pages is written. A write takes it back to comparing.
 * MESH_WATCH=0 and TEX_WATCH=0 turn it off; =check goes on comparing as well and reports every change the watch missed.
 * WATCH_STATS=1 prints every 600 batches what it does. */
#define WATCH_MESH_AFTER 60u             /* unchanged batches in a row */
#define WATCH_TEX_AFTER  30u
static int s_watch_mesh = -1, s_watch_tex;                   /* 0 off, 1 on, 2 check */
static u32 s_watch_mesh_left, s_watch_tex_left;              /* how many may start in this batch */
static struct { unsigned long long skip[2], start[2], stop[2], late[2], missed[2], checked[2]; } s_watch_n;      /* 0 meshes, 1 textures */
static int watch_mode(const char* name) { const char* e = getenv(name); return !e ? 1 : !strcmp(e, "check") ? 2 : atoi(e) != 0; }
static void watch_batch(void)
{
    if (s_watch_mesh < 0) {
        s_watch_mesh = watch_mode("MESH_WATCH"); s_watch_tex = watch_mode("TEX_WATCH");
        if ((s_watch_mesh || s_watch_tex) && !vm_watch_start()) s_watch_mesh = s_watch_tex = 0;
        fprintf(stderr, "[WATCH] meshes %d, textures %d%c", s_watch_mesh, s_watch_tex, 10);
    }
    if (!s_watch_mesh && !s_watch_tex) return;
    vm_watch_tick(); s_watch_mesh_left = 32u; s_watch_tex_left = 8u;
    static int on = -1; if (on < 0) on = getenv("WATCH_STATS") || s_watch_mesh == 2 || s_watch_tex == 2;
    static u32 n; if (!on || ++n % 600u) return;
    vm_watch_counts c; vm_watch_take_counts(&c);
    fprintf(stderr, "[WATCH] 600 batches: meshes %llu used unread, %llu started, %llu stopped, %llu changed meanwhile; textures %llu, %llu, %llu, %llu; "
            "%llu pages closed, %llu refusals, %llu faults, %llu announced writes met them, %llu commits; checked %llu and %llu, MISSED %llu and %llu%c",
            s_watch_n.skip[0], s_watch_n.start[0], s_watch_n.stop[0], s_watch_n.late[0], s_watch_n.skip[1], s_watch_n.start[1], s_watch_n.stop[1],
            s_watch_n.late[1], c.pages, c.refused, c.faults, c.announced, c.commits, s_watch_n.checked[0], s_watch_n.checked[1],
            s_watch_n.missed[0], s_watch_n.missed[1], 10);
    const unsigned long long m0 = s_watch_n.missed[0], m1 = s_watch_n.missed[1]; memset(&s_watch_n, 0, sizeof s_watch_n);
    s_watch_n.missed[0] = m0; s_watch_n.missed[1] = m1;
}
static vm_watch_span watch_span(u32 ea, u64 bytes)           /* first > last when it does not fit in guest memory */
{
    vm_watch_span s = { 1u, 0u };
    const u64 last = (u64)ea + bytes - 1u;
    if (bytes && last < (1ull << 32)) { s.first = ea >> 12; s.last = (u32)(last >> 12); }
    return s;
}

typedef struct { u32 off, w, h, fmt, pitch, mips; int cube, vol; u32 turn, part, rest; volatile LONG ready; } TexCheck;
static TexCheck s_tck[VP_TEX_SLOTS]; static short s_tck_of[VP_TEX_SLOTS];     /* the slot's check + 1, 0 = none */
static void tex_check_piece(u32 i)
{
    extern uint8_t* vm_base;
    TexCheck* t = &s_tck[i]; rsx_tex_level lv[RSX_MAX_TEXTURE_LEVELS];
    const u32 n = rsx_texture_mip_chain(t->fmt, t->w, t->h, t->vol ? 1u : t->mips, t->pitch, lv);      /* as vp_upload_tex_slot does */
    const u32 bytes = lv[n - 1].offset + lv[n - 1].tl.face_bytes, stride = t->cube ? ((bytes + 127u) & ~127u) : bytes;
    const u32 faces = t->cube ? 6u : (t->vol ? (u32)t->vol : 1u);
    t->part = vp_tex_chain_csum(vm_base + t->off, t->fmt, lv, n, faces, stride, (int)t->turn);
    t->rest = vp_tex_chain_csum(vm_base + t->off, t->fmt, lv, n, faces, stride, -1);
    WriteRelease(&t->ready, 1);
}
static void tex_checks_start(void)
{
    if (!jobs_on() || !tex_csum_every()) return;
    jobs_join();                /* none of the last batch's is still at work */
    memset(s_tck_of, 0, sizeof s_tck_of);
    u32 n = 0;
    for (int i = 0; i < VP_TEX_SLOTS; i++) {
        const VPTexSlot* c = &s_d3d.vp_tex[i];
        if (!c->res || (u64)c->last_frame + 1u < (u64)s_d3d.frame_count) continue;      /* `used` still says the last batch */
        if (c->watched && s_watch_tex == 1) continue;       /* not read unless one of its pages is written */
        TexCheck* t = &s_tck[n]; t->off = c->off; t->w = c->w; t->h = c->h; t->fmt = c->fmt; t->pitch = c->pitch; t->mips = c->mips_arg;
        t->cube = c->cube; t->vol = c->vol; t->turn = c->csum_turn & 3u; t->ready = 0;
        s_tck_of[i] = (short)++n;
    }
    if (n) jobs_start(tex_check_piece, n);
}
static int tex_checked(int slot, u32 turn, const VPTexSlot* c)      /* -1: not asked for; else whether the texture is as it was */
{
    const int k = s_tck_of[slot]; if (!k) return -1;
    TexCheck* t = &s_tck[k - 1]; s_tck_of[slot] = 0;
    if (t->turn != turn || t->off != c->off) return -1;
    jobs_until(&t->ready);
    return t->part == c->csum_part[turn] && t->rest == c->csum;
}

static int vp_upload_tex_slot(u32 off, u32 w, u32 h, u32 fmt, int cube, u32 mips, u32 pitch_arg)
{
    /* cube >= 2 is a volume texture of that depth (cube == 1: a cube map). */
    const int vol = (cube >= 2) ? cube : 0;
    if (vol) cube = 0;
    /* TEX_BUDGET=<n>: cap texture uploads per frame. Off by default -- it was
     * tried against the TDR and does not help, because PERF shows the upload
     * path costing 0.01s for 775 calls. Kept because it is the right lever if a
     * title ever does hit an upload-bound frame. */
    { static int budget = -1;
      if (budget < 0) { const char* e = getenv("TEX_BUDGET"); budget = e ? atoi(e) : 0; }
      if (budget > 0) {
          static u64 last_frame = ~0ull; static int used = 0;
          if (last_frame != (u64)s_d3d.frame_count) { last_frame = (u64)s_d3d.frame_count; used = 0; }
          if (++used > budget) return -1;   /* try again next frame */
      } }
    extern uint8_t* vm_base;

    if (!off || !w || !h || !vm_base || !s_d3d.srv_heap) return -1;
    /* Bound and checked by an earlier draw of this batch, as most are. */
    const u32 mips_arg = mips, hint_i = ((off >> 4) ^ (off >> 14) ^ (w * 31u) ^ h) & (TEX_HINT_N - 1u);
    { const int hi = s_tex_hint[hint_i];
      if (hi > 0) {
        VPTexSlot* c = &s_d3d.vp_tex[hi - 1];
        if (c->used && c->res && c->key == off && c->w == w && c->h == h && c->fmt == fmt && c->cube == cube &&
            c->vol == vol && c->pitch == pitch_arg && c->mips_arg == mips_arg) {
            c->last_frame = s_d3d.frame_count; s_tex_ctr[0]++; s_tex_ctr[1]++;
            return hi - 1;
        } } }
    /* Format classes (base = fmt & 0x9F). The LBP loading screen uses:
     * 0x85 A8R8G8B8 (swizzled UI art), 0x8B G8B8 (the 1024x2048 linear FONT
     * atlas -- without it no text renders at all), 0x86/87/88 DXT1/23/45
     * (512x512 detail/LUT layers bound at t1/t3 on every draw). */
    /* Format class, row sizes and swizzling are RSX semantics: rsx_texture_
     * layout.c owns them so the Metal backend can read a guest texture without
     * re-deriving any of it. Only the DXGI mapping below is ours. */
    rsx_tex_layout tl;
    rsx_texture_layout_pitched(fmt, w, h, pitch_arg, &tl);
    int argb = (tl.fmt == RSX_TEXFMT_R8G8B8A8);
    int dxt  = tl.compressed;
    /* Compressed rows are counted in blocks, so keep bpp at 1 for the byte
     * arithmetic the diagnostics below do. */
    u32 bpp = tl.compressed ? 1u : tl.bytes_per_texel;
    /* The DECODED image's format, which is not always the guest's: the packed
     * 16-bit colour formats arrive here unpacked to RGBA8, and DEPTH24_D8 as a
     * float. rsx_texture_layout.h says which class each format byte lands in. */
    DXGI_FORMAT dxfmt = vp_tex_dxgi(fmt);
    /* DXT data is stored as linear 4x4 block rows (compressed formats are
     * never Morton-swizzled on RSX). Row of blocks = (w/4)*blocksize. */
    u32 blkrow  = dxt ? tl.row_bytes : 0;
    u32 blkrows = dxt ? tl.rows      : 0;
    rsx_tex_level levels[RSX_MAX_TEXTURE_LEVELS];
    /* Volume decoding retains its existing slice layout; 2D/cube mip chains
     * use the shared RSX layout helper, including rectangular tails to 1x1. */
    mips = rsx_texture_mip_chain(fmt, w, h, vol ? 1u : mips, pitch_arg, levels);
    const u32 chain_bytes = levels[mips - 1].offset + levels[mips - 1].tl.face_bytes;
    const u32 face_stride = cube ? ((chain_bytes + 127u) & ~127u) : chain_bytes;
    const u32 checksum_faces = cube ? 6u : (vol ? (u32)vol : 1u);
    const u32 key_off = off;         /* lookup key: the offset as bound */
    /* Sparse checksum of a texture's source bytes -- enough to notice an
     * animated surface changing, cheap enough to run on every bind. */
    /* (portable helper tex_csum() -- see above; a statement-expression macro
     * here was a GCC/Clang extension MSVC rejects.) */
    #define TEX_CSUM(base, part) vp_tex_chain_csum((base), fmt, levels, mips, checksum_faces, face_stride, part)
    int slot = -1, freeslot = -1;
    const TexEarly* const te = s_te_n ? te_find(off, w, h, fmt, pitch_arg, mips_arg) : NULL;       /* its bytes at its draw */
    s_tex_ctr[0]++;
    /* Direct-mapped hint: NCAA 14 in-game binds ~12k textures per frame, and a
     * linear scan of every slot per bind was a measurable part of the frame. */
    { int hi = s_tex_hint[hint_i];
      if (hi > 0) {
        VPTexSlot* c = &s_d3d.vp_tex[hi - 1];
        if (c->res && c->key == key_off && c->w == w && c->h == h && c->fmt == fmt
            && c->cube == cube && c->vol == vol && c->pitch == pitch_arg && c->mips == mips) {
            c->last_frame = s_d3d.frame_count;
            if (c->used) { s_tex_ctr[1]++; return hi - 1; }
            if (c->csum_epoch == s_tex_epoch && !tex_csum_every()) { c->used = 1; s_tex_ctr[2]++; return hi - 1; }
        } } }
    for (int i = 0; i < VP_TEX_SLOTS; i++) {
        VPTexSlot* c = &s_d3d.vp_tex[i];
        if (c->res && c->key == key_off && c->w == w && c->h == h && c->fmt == fmt
            && c->cube == cube && c->vol == vol && c->pitch == pitch_arg && c->mips == mips) {
            c->last_frame = s_d3d.frame_count;
            s_tex_hint[hint_i] = (short)(i + 1);
            if (c->used) { s_tex_ctr[1]++; return i; }   /* already bound this frame */
            /* Checked already during this guest frame: a mid-frame flush resets
             * `used`, and re-checksumming every texture after each one cost more
             * than the draws. TEX_CSUM_EVERY=1 checks on every batch again. */
            if (c->csum_epoch == s_tex_epoch && !tex_csum_every()) { c->used = 1; s_tex_ctr[2]++; return i; }
            { static int nocache = -1;            /* TEX_NOCACHE=1: always re-upload */
              if (nocache < 0) { const char* e = getenv("TEX_NOCACHE");
                                 nocache = e ? atoi(e) : 0; }
              if (nocache) { slot = i; break; } }
            /* Held from an earlier frame: re-upload only if the guest bytes
             * changed. Most of this scene's textures are static, and converting
             * every one of them every frame was ~70% of the frame's CPU time. */
            const vm_watch_span span = watch_span(c->off, (u64)(checksum_faces - 1u) * face_stride + chain_bytes);
            if (c->watched) {
                if (vm_watch_unwritten(&span, 1, &c->mark)) {
                    if (s_watch_tex == 2) {
                        int same = TEX_CSUM(vm_base + c->off, -1) == c->csum;
                        for (int k = 0; k < 4; k++) same &= TEX_CSUM(vm_base + c->off, k) == c->csum_part[k];
                        s_watch_n.checked[1]++;
                        /* A write between the two looks is the watch's to report at the next one, not a miss. */
                        if (!same && vm_watch_unwritten(&span, 1, &c->mark) && s_watch_n.missed[1]++ < 16)
                            fprintf(stderr, "[WATCH] MISSED: texture 0x%08X %ux%u fmt 0x%X changed unseen%c", c->off, w, h, fmt, 10);
                    }
                    c->used = 1; c->csum_epoch = s_tex_epoch; s_tex_ctr[3]++; s_watch_n.skip[1]++; return i;
                }
                c->watched = 0; c->stable = 0; s_watch_n.stop[1]++;
            }
            if (c->early == s_te_batch) { c->used = 1; c->csum_epoch = s_tex_epoch; s_tex_ctr[3]++; return i; }      /* compared at its draw */
            const u32 turn = c->csum_turn++ & 3u;
            const int ahead = te ? TEX_CSUM(te->at, (int)turn) == c->csum_part[turn] && TEX_CSUM(te->at, -1) == c->csum : tex_checked(i, turn, c);
            if (ahead >= 0 ? ahead : TEX_CSUM(vm_base + c->off, (int)turn) == c->csum_part[turn] && TEX_CSUM(vm_base + c->off, -1) == c->csum) {
                c->used = 1; c->csum_epoch = s_tex_epoch; s_tex_ctr[3]++; if (c->proven < TE_PROVEN) c->proven++;
                if (s_watch_tex && ++c->stable >= WATCH_TEX_AFTER && s_watch_tex_left) {
                    c->stable = 0;
                    if (vm_watch_protect(&span, 1)) {
                        s_watch_tex_left--;
                        int same = TEX_CSUM(vm_base + c->off, -1) == c->csum;
                        for (int k = 0; k < 4 && same; k++) same = TEX_CSUM(vm_base + c->off, k) == c->csum_part[k];
                        if (same && vm_watch_mark_now(&span, 1, &c->mark)) { c->watched = 1; s_watch_n.start[1]++; }
                        else s_watch_n.late[1]++;       /* the next check finds the change */
                    }
                }
                return i;
            }
            s_tex_ctr[4]++;
            slot = i; break;                      /* stale: fall through and redo */
        }
        /* A new texture takes an empty slot, else the one used least
         * recently. Taking the first slot not used this frame evicted
         * textures the next frame needed again. */
        if (!c->used && (freeslot < 0 ||
                         (s_d3d.vp_tex[freeslot].res &&
                          (!c->res || c->last_frame < s_d3d.vp_tex[freeslot].last_frame))))
            freeslot = i;
    }
    /* TEX_OFF_BIAS=1: sample the image one whole level-0 BELOW the bound offset.
     * Measured on the Rubber Ducky demo: at the bind offset every texture reads
     * as all-zero, while [off - w*h*bpp, off) holds the image (3800-4160 of 4298
     * sampled bytes non-zero, for four different textures at three sizes). So
     * the offset the guest programs points PAST level 0 rather than at it. */
    /* TEX_OFF_BIAS: 1 = one level-0 below the bound offset, 2 = one full MIP
     * CHAIN above it. The measured upload-to-bind deltas on the Rubber Ducky
     * demo are 0x2AAB00 for a 2MB level 0 and 0x555580 for a 4MB one -- both
     * exactly the mipmap pyramid total (L0 * 4/3), which is what the guest
     * reserves per texture. */
    { static int bias = -1;
      if (bias < 0) { const char* e = getenv("TEX_OFF_BIAS"); bias = e ? atoi(e) : 0; }
      if (bias == 1) { u32 sz = w * h * bpp; if (off > sz) off -= sz; }
      else if (bias >= 2) {
          u32 chain = 0;
          for (u32 mw = w, mh = h; mw && mh; mw >>= 1, mh >>= 1) {
              chain += mw * mh * bpp;
              if (mw == 1 && mh == 1) break;
          }
          /* bias 3: only shift when the bound offset really is empty, so a
           * texture that IS bound correctly keeps its own data. Applying the
           * chain unconditionally fixes the mis-bound majority but breaks any
           * correctly-bound minority, which shows up as objects going black. */
          int shift = 1;
          if (bias >= 3) {
              u32 nz = 0, sz = w * h * bpp;
              for (u32 i = 0; i < sz && i < 0x20000u; i += 97) if (vm_base[off + i]) nz++;
              shift = (nz == 0);
          }
          if (shift) off += chain;
      } }
    /* TEX_REMAP=1: if the bound offset holds nothing, look the image up by size
     * in the VRAM upload registry (cellGcmSys). For a title whose upload address
     * and SET_TEXTURE_OFFSET disagree this puts the real bytes under the sampler
     * without guessing a delta. */
    { static int remap = -1;
      if (remap < 0) { const char* e = getenv("TEX_REMAP"); remap = e ? atoi(e) : 0; }
      if (remap) {
        u32 nz = 0, sz = w * h * bpp;
        for (u32 i = 0; i < sz && i < 0x20000u; i += 97) if (vm_base[off + i]) nz++;
        if (!nz) {
            extern u32 rsx_find_vram_upload(u32);
            u32 alt = rsx_find_vram_upload(sz);
            if (alt) {
                static int _n = 0;
                if (PS3_LOG_FIRST(_n, 8)) fprintf(stderr, "[TEXREMAP] 0x%08X (%ux%u, %u bytes) -> 0x%08X%c",
                                      off, w, h, sz, alt, 10);
                off = alt;
            }
        } } }
    /* A stale cache entry (slot >= 0) re-uses its own slot; otherwise take a
     * free one. Without this the stale path fell through to freeslot and either
     * duplicated the texture into a second slot or bailed when none was free. */
    if (slot < 0 && freeslot < 0) return -1;      /* out of slots this frame */
    /* TEX_SRCDBG=<N>: is the guest memory this slot uploads FROM actually
     * populated? An empty source and a broken sampler both render flat. */
    { static int cap = -1, n = 0;
      if (cap < 0) { const char* e = getenv("TEX_SRCDBG"); cap = e ? atoi(e) : 0; }
      if (cap && n < cap) { n++;
        u32 nz = 0, tot = 0;
        for (u32 i = 0; i < w * h * bpp && i < 0x40000u; i += 61) { tot++; if (vm_base[off + i]) nz++; }
        /* Several of this title's textures are bound at EXACTLY the end address
         * of an upload, so also sample the block immediately BELOW the bind
         * offset: if that holds the image, the bind is one whole texture high. */
        u32 nzb = 0, totb = 0;
        { u32 sz = w * h * bpp; u32 base = (off > sz) ? off - sz : 0;
          for (u32 i = 0; i < sz && i < 0x40000u; i += 61) { totb++; if (vm_base[base + i]) nzb++; } }
        long nearest = 0; u32 found = 0;
        if (!nz) {   /* empty: where IS the data? scan out from the bind offset */
            for (long d = 0x1000; d <= 0x1000000 && !found; d += 0x1000) {
                for (int s = 0; s < 2 && !found; s++) {
                    long a = (long)off + (s ? -d : d);
                    if (a < 0x1000) continue;
                    u32 c = 0;
                    for (u32 i = 0; i < 0x1000u; i += 61) if (vm_base[a + i]) c++;
                    if (c > 8) { nearest = (s ? -d : d); found = c; }
                }
            }
        }
        fprintf(stderr, "[TEXSRC] off=0x%08X %ux%u fmt=0x%02X bpp=%u nonzero=%u/%u"
                        "%s%+ld (page nonzero=%u)\n",
                off, w, h, fmt, bpp, nz, tot,
                nz ? "" : "  nearest data at ", nz ? 0L : nearest, found);
        fprintf(stderr, "[TEXSRC]    block BELOW bind (off-%u): nonzero=%u/%u%c",
                w * h * bpp, nzb, totb, 10);
        /* Walk DOWN in 4KB steps to the first populated page whose predecessor
         * is empty: that is where this texture's data actually begins, and the
         * delta from the bound offset is the rule we are missing. */
        { u32 step = 0x1000, prev_pop = 0; long start_delta = 0;
          for (long d = 0; d >= -(long)(w * h * bpp) * 2; d -= step) {
              u32 a = (u32)((long)off + d); u32 pop = 0;
              if (a < 0x1000) break;
              for (u32 i = 0; i < step; i += 53) if (vm_base[a + i]) pop++;
              if (!pop && prev_pop) { start_delta = d + step; break; }
              prev_pop = pop;
          }
          fprintf(stderr, "[TEXSRC]    data starts at off%+ld (level0=%u bytes)%c",
                  start_delta, w * h * bpp, 10); } } }
    if (slot < 0) { slot = freeslot; s_tex_ctr[5]++; if (slot >= 0 && s_d3d.vp_tex[slot].res) s_tex_ctr[6]++; }
    if (slot < 0) return -1;
    s_tex_hint[hint_i] = (short)(slot + 1);
    VPTexSlot* t = &s_d3d.vp_tex[slot];
    t->last_frame = s_d3d.frame_count;
    /* The upload buffer's rows hold the DECODED image, so they are sized from
     * dst_row_bytes -- w * bpp is the source row, which is narrower for any
     * format rsx_texture_decode unpacks. */
    D3D12_RESOURCE_DESC tex_desc = {0};
    tex_desc.Dimension = vol ? D3D12_RESOURCE_DIMENSION_TEXTURE3D : D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    tex_desc.Width = w; tex_desc.Height = h;
    tex_desc.DepthOrArraySize = (UINT16)(cube ? 6 : (vol ? vol : 1));
    tex_desc.MipLevels = (UINT16)mips;
    tex_desc.Format = dxfmt; tex_desc.SampleDesc.Count = 1;
    tex_desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    const u32 sub_count = mips * (cube ? 6u : 1u);
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprints[6 * RSX_MAX_TEXTURE_LEVELS];
    UINT rows[6 * RSX_MAX_TEXTURE_LEVELS];
    UINT64 up_bytes = 0;
    s_d3d.device->lpVtbl->GetCopyableFootprints(s_d3d.device, &tex_desc, 0, sub_count,
                                              0, footprints, rows, NULL, &up_bytes);
    u32 pitch = footprints[0].Footprint.RowPitch;
    int fresh = 0;

    /* Also recreate when the CUBE-ness changes: a slot holding a 2D texture of
     * the same dimensions would otherwise be reused with 1 array slice while the
     * cube path copies 6 subresources and writes a 6x upload buffer -- which
     * crashes. */
    if (t->res && (t->w != w || t->h != h || t->fmt != fmt || t->cube != cube || t->vol != vol || t->pitch != pitch_arg || t->mips != mips)) {
        res_retire_mem(t->res, t->mem); t->res = NULL; t->mem.first = 0;
        res_retire(t->up); t->up = NULL;
    }
    if (!t->res) {
        D3D12_HEAP_PROPERTIES hp = {0}; hp.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC td = tex_desc;
        const u64 t0 = tm_clock();
        t->res = tm_texture(&td, &t->mem);
        if (!t->res && FAILED(s_d3d.device->lpVtbl->CreateCommittedResource(
                s_d3d.device, &hp, D3D12_HEAP_FLAG_NONE, &td,
                D3D12_RESOURCE_STATE_COPY_DEST, NULL,
                &IID_ID3D12Resource, (void**)&t->res)))
            return -1;
        tm_count(t0, t->mem.first != 0);
        { static u64 uids; t->uid = ++uids; }
        fresh = 1;
    }
    /* Stage the decoded image in the ring, or in the slot's own upload
     * buffer when the ring is full or could not be made. */
    const u32 fi = s_batch_part;
    if (!s_d3d.tex_ring) {
        D3D12_HEAP_PROPERTIES hu = {0}; hu.Type = D3D12_HEAP_TYPE_UPLOAD;
        D3D12_RESOURCE_DESC bd = {0};
        bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        bd.Width = (u64)TEX_RING_PART * FRAME_COUNT;
        bd.Height = 1; bd.DepthOrArraySize = 1;
        bd.MipLevels = 1; bd.SampleDesc.Count = 1; bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        void* rp = NULL; D3D12_RANGE nr0 = {0, 0};
        if (SUCCEEDED(s_d3d.device->lpVtbl->CreateCommittedResource(
                s_d3d.device, &hu, D3D12_HEAP_FLAG_NONE, &bd,
                D3D12_RESOURCE_STATE_GENERIC_READ, NULL,
                &IID_ID3D12Resource, (void**)&s_d3d.tex_ring))) {
            if (SUCCEEDED(s_d3d.tex_ring->lpVtbl->Map(s_d3d.tex_ring, 0, &nr0, &rp)) && rp)
                s_d3d.tex_ring_ptr = (u8*)rp;
            else { s_d3d.tex_ring->lpVtbl->Release(s_d3d.tex_ring); s_d3d.tex_ring = NULL; }
        }
    }
    ID3D12Resource* up_res = NULL;
    u64 up_base = 0;
    const u64 ring_at = (s_d3d.tex_ring_used[fi] + 511u) & ~(u64)511u;   /* placement alignment */
    if (s_d3d.tex_ring_ptr && ring_at + up_bytes <= TEX_RING_PART) {
        up_res = s_d3d.tex_ring;
        up_base = (u64)fi * TEX_RING_PART + ring_at;
        s_d3d.tex_ring_used[fi] = ring_at + up_bytes;
    } else {
        if (gpu_overlap()) { res_retire(t->up); t->up = NULL; }      /* the batch before may still copy from it */
        if (!t->up) {
            D3D12_HEAP_PROPERTIES hu = {0}; hu.Type = D3D12_HEAP_TYPE_UPLOAD;
            D3D12_RESOURCE_DESC bd = {0};
            bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            bd.Width = up_bytes;
            bd.Height = 1; bd.DepthOrArraySize = 1;
            bd.MipLevels = 1; bd.SampleDesc.Count = 1; bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            if (FAILED(s_d3d.device->lpVtbl->CreateCommittedResource(
                    s_d3d.device, &hu, D3D12_HEAP_FLAG_NONE, &bd,
                    D3D12_RESOURCE_STATE_GENERIC_READ, NULL,
                    &IID_ID3D12Resource, (void**)&t->up)))
                return -1;
        }
        up_res = t->up;
    }
    rdoc_name((ID3D12Object*)t->res, "gtex 0x%08X fmt %02X %ux%u%s", off, fmt, w, h, cube ? " cube" : "");

    void* mapped = NULL; D3D12_RANGE nr = {0,0};
    if (up_res == s_d3d.tex_ring) mapped = s_d3d.tex_ring_ptr + up_base;
    else if (FAILED(t->up->lpVtbl->Map(t->up, 0, &nr, &mapped)) || !mapped) return -1;
    { static int _tp=0; if (env_str("RTT_DUMP", &s_env_rtt_dump) && PS3_LOG_FIRST(_tp, 6)) {
        const u8* sp = vm_base + off;
        fprintf(stderr, "[TEXUP] off=0x%X fmt=0x%X row0:", off, fmt);
        for (int _b=0;_b<8;_b++) fprintf(stderr, " %02X", sp[_b]);
        fprintf(stderr, "  row240:");
        for (int _b=0;_b<8;_b++) fprintf(stderr, " %02X", sp[240*w*bpp+_b]);
        fprintf(stderr, "  mid:");
        for (int _b=0;_b<8;_b++) fprintf(stderr, " %02X", sp[240*w*bpp+320*bpp+_b]);
        fprintf(stderr, "%s", "\n");
    } }
    /* Swizzled (LN bit 0x20 clear): texels live in Morton/Z-order, not rows.
     * Uploading them as linear rows produced the diagonal-stripe garbage on
     * LBP's loading screen (every texture there is 0x85 swizzled). POT dims
     * only -- the hardware requires that for swizzled textures anyway. */
    int swz = tl.swizzled;
    /* Cube textures store their 6 faces consecutively. Convert each into its own
     * slice of the upload buffer; the conversion below is unchanged and simply
     * runs once per face with off/mapped rebased. */
    const u32 _face_rows  = dxt ? blkrows : h;
    /* The face stride is NOT one mip-0 image: RSX stores each cube face as its
     * own complete mip pyramid, so face f starts a whole pyramid (128-byte
     * aligned) in. Assuming mip-0-sized strides made face 1 land inside face 0's
     * mip chain -- which is exactly what the dumps showed, every face after the
     * first a progressively smaller copy of the first. */
    u32 _face_bytes = face_stride;
    const u32 _nfaces     = cube ? 6u : (vol ? (u32)vol : 1u);
    if (vol) { static int _n = 0; if (PS3_LOG_FIRST(_n, 6)) {
        u32 nz = 0, tot = 0; const u8* sp = vm_base + off;
        for (u32 i = 0; i < _face_bytes * (u32)vol; i += 61) { tot++; if (sp[i]) nz++; }
        fprintf(stderr, "[VOLTEX] upload off=0x%08X %ux%ux%d fmt=0x%02X pitch=%u slice=%u bytes, nonzero %u/%u%c",
                off, w, h, vol, fmt, pitch_arg, _face_bytes, nz, tot, 10); } }
    const u32 _off0 = off; u8* const _map0 = (u8*)mapped;
    const u8* const from = te && off == key_off ? te->at : vm_base + off;
    for (u32 _f = 0; _f < _nfaces; _f++) {
    off    = _off0 + _f * _face_bytes;
    if (cube && getenv("CUBEDBG")) { u32 _s=0; const u8* _p = vm_base + off;
        for (u32 _i = 0; _i < _face_bytes; _i += 97) _s = _s*131 + _p[_i];
        fprintf(stderr, "[CUBEFACE] f=%u off=0x%X bytes=%u bpp=%u swz=%d csum=%08X%c",
                _f, off, _face_bytes, bpp, swz, _s, 10); }
    mapped = _map0 + (vol ? (u64)_f * pitch * _face_rows : footprints[_f * mips].Offset);
    /* Pixel conversion -- deswizzle, channel order, block copy -- is RSX
     * semantics and lives in rsx_texture_layout.c, so a second backend gets
     * it by calling this rather than porting the loops again. */
    rsx_texture_decode(mapped, pitch, from + (u64)_f * _face_bytes, w, h, &tl,
                       rsx_texture_argb_is_rgba());

    /* The diagnostics below only apply to the linear 8-bit case (Bink video
     * planes); they used to sit inside that branch of the conversion. */
    if (!tl.compressed && tl.bytes_per_texel == 1 && !tl.swizzled) {
        /* MOVIE_FIND=1: when a 640x360 movie plane uploads ZERO, scan a wide
         * guest window for the REAL frame (a 640-wide region with content) so
         * we learn where the video decode actually wrote vs where the texture
         * points -- ends the frame-buffer-address guessing. */
        if (getenv("MOVIE_FIND") && w == 640 && h == 360) {
            extern uint8_t* vm_base;
            const u8* here = vm_base + off;
            u32 hz = 0; for (u32 i=0;i<w*h;i+=137) if (here[i]) { hz=1; break; }
            static int _mf = 0;
            if (!hz && PS3_LOG_FIRST(_mf, 3)) {
                fprintf(stderr, "[movie-find] bound plane ea=0x%X is ZERO; full scan...\n", off);
                /* Scan FULL VRAM + main heap in 0x8000 steps for a 640x360
                 * content block -- NO early cap (the previous found<6 stopped in
                 * the low-VRAM display buffers before ever reaching the movie
                 * region ~0x40E80000). Report the near-plane hits explicitly so
                 * ring-desync (frame present at a DIFFERENT slot) is separable
                 * from decode-never-ran (region entirely zero). */
                struct { u32 lo, hi; const char* tag; } rng[] = {
                    {0x40000000u, 0x41000000u, "VRAM"}, {0x00100000u, 0x10000000u, "MAIN"},
                    {0x48000000u, 0x4A000000u, "BINK"} };  /* Bink working set (handle ~0x4849E760, SPU I/O 0x4847/0x4945) */
                u32 plane_lo = (off > 0x400000u) ? off - 0x400000u : 0;
                u32 plane_hi = off + 0x400000u;
                int found = 0, nearc = 0;
                for (int r = 0; r < (int)(sizeof(rng)/sizeof(rng[0])); r++) {
                    u32 best_a = 0, best_nz = 0; u32 best_span = 0;
                    for (u32 a = rng[r].lo; a + w*h < rng[r].hi; a += 0x8000) {
                        const u8* p = vm_base + a;
                        u32 nz = 0; u8 mn2 = 255, mx2 = 0;
                        for (u32 i = 0; i < w*h; i += 257) { u8 v = p[i]; if (v) nz++; if (v<mn2) mn2=v; if (v>mx2) mx2=v; }
                        u32 span = mx2 - mn2;
                        if (nz > best_nz) { best_nz = nz; best_a = a; best_span = span; }
                        if (nz > 400 && span > 60) {  /* looks like image content */
                            int isnear = (a >= plane_lo && a <= plane_hi);
                            if (isnear) nearc++;
                            if (found < 40)
                                fprintf(stderr, "[movie-find]   CONTENT @0x%08X (%s) nz=%u span=%u%s\n",
                                        a, rng[r].tag, nz, span, isnear ? " <== NEAR bound plane" : "");
                            found++;
                        }
                    }
                    /* Always report the densest block in this range even below the
                     * content threshold -- the MM intro fades in from black, so the
                     * real first frames are low-span and would otherwise be invisible. */
                    fprintf(stderr, "[movie-find]   %s best @0x%08X nz=%u span=%u%s\n",
                            rng[r].tag, best_a, best_nz, best_span,
                            (best_a >= plane_lo && best_a <= plane_hi) ? " <== NEAR bound plane" : "");
                    /* Dump the densest block as a 640x360 grayscale BMP so the
                     * "is this the decoded movie frame" question is answered by
                     * eye. One dump per range per process. */
                    if (best_nz > 400 && best_span > 40) {
                        static int _bd[4] = {0,0,0,0};
                        if (r < 4 && !_bd[r]) { _bd[r] = 1;
                            const u8* sp = vm_base + best_a;
                            char pn[128];
                            snprintf(pn, sizeof(pn), "binkscan_%s_%08X.bmp", rng[r].tag, best_a);
                            FILE* f = fopen(pn, "wb");
                            if (f) {
                                u32 rowb = w*3, rowp = (rowb+3)&~3u, fsz = 54 + rowp*h;
                                u8 hd[54] = {'B','M'};
                                hd[2]=(u8)fsz; hd[3]=(u8)(fsz>>8); hd[4]=(u8)(fsz>>16); hd[5]=(u8)(fsz>>24);
                                hd[10]=54; hd[14]=40;
                                hd[18]=(u8)w; hd[19]=(u8)(w>>8); hd[22]=(u8)h; hd[23]=(u8)(h>>8);
                                hd[26]=1; hd[28]=24;
                                fwrite(hd,1,54,f);
                                for (int y=(int)h-1; y>=0; y--) {
                                    const u8* srow = sp + (u64)y*w;
                                    for (u32 x=0;x<w;x++){ u8 px[3]; px[0]=px[1]=px[2]=srow[x]; fwrite(px,1,3,f); }
                                    { u8 z[3]={0,0,0}; fwrite(z,1,rowp-rowb,f); }
                                }
                                fclose(f);
                                fprintf(stderr, "[movie-find]   dumped %s\n", pn);
                            }
                        }
                    }
                }
                fprintf(stderr, "[movie-find]   total=%d near-plane=%d (window 0x%X..0x%X)\n",
                        found, nearc, plane_lo, plane_hi);
                if (!found) fprintf(stderr, "[movie-find]   no 640x360 content block (>thresh) found anywhere\n");
            }
        }
        /* TEX_SAVE=1: also dump wide B8 uploads (Bink video planes are B8 --
         * the Y plane IS the movie frame in grayscale) + a content stat, so
         * "is the decoder producing pixels" is answerable by looking at a BMP. */
        if (getenv("TEX_SAVE") && w >= 256) {
            static int _bs = 0;
            const u8* sp = vm_base + off;
            u32 nz = 0; u8 mn = 255, mx = 0;
            for (u32 i = 0; i < w * h; i += 17) {
                u8 v = sp[i]; if (v) nz++; if (v < mn) mn = v; if (v > mx) mx = v;
            }
            fprintf(stderr, "[TEXB8] off=0x%X %ux%u nz=%u/%u min=%u max=%u\n",
                    off, w, h, nz, (w * h) / 17, mn, mx);
            if (_bs < 8 && mx > mn) { _bs++;
                char pn[128];
                snprintf(pn, sizeof(pn), "texb8_%08X_%ux%u_%d.bmp", off, w, h, _bs);
                FILE* f = fopen(pn, "wb");
                if (f) {
                    u32 rowb = w * 3, rowp = (rowb + 3) & ~3u;
                    u32 fsz = 54 + rowp * h;
                    u8 hd[54] = {'B','M'};
                    hd[2]=(u8)fsz; hd[3]=(u8)(fsz>>8); hd[4]=(u8)(fsz>>16); hd[5]=(u8)(fsz>>24);
                    hd[10]=54; hd[14]=40;
                    hd[18]=(u8)w; hd[19]=(u8)(w>>8); hd[22]=(u8)h; hd[23]=(u8)(h>>8);
                    hd[26]=1; hd[28]=24;
                    fwrite(hd, 1, 54, f);
                    for (int y = (int)h - 1; y >= 0; y--) {
                        const u8* srow = sp + (u64)y * w;
                        for (u32 x = 0; x < w; x++) {
                            u8 px[3]; px[0]=px[1]=px[2]=srow[x];
                            fwrite(px, 1, 3, f);
                        }
                        { u8 z[3] = {0,0,0}; fwrite(z, 1, rowp - rowb, f); }
                    }
                    fclose(f);
                    fprintf(stderr, "[TEX_SAVE] %s\n", pn);
                }
            }
        }
    }
    /* TEX_SAVE=1: dump the first few converted ARGB uploads as BMPs (rgb +
     * alpha channel separately) -- ground-truth for "is the guest texture
     * wrong or is the sampling wrong" questions (wave's hue palette). */
    if (argb && _f + 1 == _nfaces && getenv("TEX_SAVE")) { static int _ts = 0; if (_ts < 8) { _ts++;
        /* For a cube, write every face: the point of the dump is to check the
         * assumed 6-face layout against the game's cubemap art. */
        for (u32 _face = 0; _face < _nfaces; _face++)
        for (int pass = 0; pass < 2; pass++) {
            char pn[128];
            if (_nfaces > 1)
                snprintf(pn, sizeof(pn), "cube_%08X_%ux%u_f%u_%s.bmp", _off0, w, h,
                         _face, pass ? "a" : "rgb");
            else
                snprintf(pn, sizeof(pn), "tex_%08X_%ux%u_%s.bmp", off, w, h,
                     pass ? "a" : "rgb");
            FILE* f = fopen(pn, "wb");
            if (f) {
                u32 rowb = w * 3, rowp = (rowb + 3) & ~3u;
                u32 fsz = 54 + rowp * h;
                u8 hd[54] = {'B','M'};
                hd[2]=(u8)fsz; hd[3]=(u8)(fsz>>8); hd[4]=(u8)(fsz>>16); hd[5]=(u8)(fsz>>24);
                hd[10]=54; hd[14]=40;
                hd[18]=(u8)w; hd[19]=(u8)(w>>8); hd[22]=(u8)h; hd[23]=(u8)(h>>8);
                hd[26]=1; hd[28]=24;
                fwrite(hd, 1, 54, f);
                for (int y = (int)h - 1; y >= 0; y--) {
                    const u8* srow = _map0 + (u64)_face * pitch * _face_rows
                                     + (u64)y * pitch;
                    for (u32 x = 0; x < w; x++) {
                        u8 px[3];
                        if (pass) { px[0]=px[1]=px[2]=srow[x*4+3]; }
                        else { px[0]=srow[x*4+2]; px[1]=srow[x*4+1]; px[2]=srow[x*4+0]; }
                        fwrite(px, 1, 3, f);
                    }
                    { u8 z[3] = {0,0,0}; fwrite(z, 1, rowp - rowb, f); }
                }
                fclose(f);
                fprintf(stderr, "[TEX_SAVE] %s\n", pn);
            }
        }
    } }
    /* TEX_AVGDBG=1: one line per distinct bound texture offset with its average
     * source colour. duck.tga is overwhelmingly yellow (avg ~243,191,23), so this
     * says whether the duck's image is bound at all -- and if it is, the duck is
     * being drawn somewhere and the question is where, not whether. */
    { static int avgd = -1;
      if (avgd < 0) { const char* e = getenv("TEX_AVGDBG"); avgd = e ? atoi(e) : 0; }
      if (avgd && !dxt && bpp == 4) {
        static u32 seen[64]; static int nseen = 0;
        int known = 0;
        for (int i2 = 0; i2 < nseen; i2++) if (seen[i2] == off) { known = 1; break; }
        if (!known && nseen < 64) {
            seen[nseen++] = off;
            /* Report the source as R,G,B,A -- the layout TEX_RGBA uploads (PSGL
             * writes GL_RGBA/UNSIGNED_INT_8_8_8_8, so bytes land R,G,B,A). Alpha
             * matters as much as colour here: a blended surface whose alpha is a
             * flat 255 renders opaque no matter how correct the blend state is. */
            u64 sr = 0, sg = 0, sb = 0, sa = 0; u32 cnt = 0, amin = 255, amax = 0;
            for (u32 i2 = 0; i2 + 3 < w * h * 4u; i2 += 4 * 37) {
                const u8* q = vm_base + off + i2;
                sr += q[0]; sg += q[1]; sb += q[2]; sa += q[3]; cnt++;
                if (q[3] < amin) amin = q[3];
                if (q[3] > amax) amax = q[3];
            }
            if (cnt) fprintf(stderr, "[TEXAVG] raw=0x%08X %4ux%-4u fmt=0x%02X"
                                     " avgRGBA=(%3u,%3u,%3u,%3u) alpha[%u..%u]%c",
                             key_off, w, h, fmt, (u32)(sr/cnt), (u32)(sg/cnt),
                             (u32)(sb/cnt), (u32)(sa/cnt), amin, amax, 10);
        }
      } }
    /* Content-identify the duck's texture so filters can say "duck". */
    if (!dxt && bpp == 4 && w == 512 && h == 512 && s_duck_raw != key_off) {
        u64 ar = 0, ag = 0, ab = 0; u32 n = 0;
        for (u32 i2 = 0; i2 + 3 < w * h * 4u; i2 += 4 * 211) {
            const u8* q = vm_base + off + i2;
            ar += q[0]; ag += q[1]; ab += q[2]; n++;
        }
        if (n && ar/n > 200 && ag/n > 140 && ab/n < 90) {
            s_duck_off = key_off;
            { static u32 last = 0; if (last != key_off) { last = key_off;
                fprintf(stderr, "[DUCKTEX] resolved=0x%08X identified by content%c", key_off, 10); } }
        }
    }
    /* TEX_HILITE=1: paint the duck's texture pure red. duck.tga is overwhelmingly
     * yellow (avg 243,191,23); with the R,G,B,A source order that is bytes
     * s[0] high, s[1] mid, s[2] low. Flooding it with an unmistakable colour
     * answers "where on screen is the duck drawn" directly, which neither the
     * vertex data nor a pixel count can. Diagnostic only. */
    { static int hil = -1;
      if (hil < 0) { const char* e = getenv("TEX_HILITE"); hil = e ? atoi(e) : 0; }
      if (hil && !dxt && bpp == 4 && w == 512 && h == 512) {
        u64 sr = 0, sg = 0, sb = 0; u32 cnt = 0;
        for (u32 i2 = 0; i2 + 3 < w * h * 4u; i2 += 4 * 37) {
            const u8* q = vm_base + off + i2;
            sr += q[0]; sg += q[1]; sb += q[2]; cnt++;
        }
        if (cnt) {
            u32 ar = (u32)(sr/cnt), ag = (u32)(sg/cnt), ab = (u32)(sb/cnt);
            if (ar > 200 && ag > 140 && ab < 90) {
                for (u32 y = 0; y < h; y++) {
                    u8* drow = (u8*)mapped + (u64)y * pitch;
                    for (u32 x = 0; x < w; x++) {
                        drow[x*4+0] = 0xFF; drow[x*4+1] = 0x00;
                        drow[x*4+2] = 0x00; drow[x*4+3] = 0xFF;
                    }
                }
                { static int _n = 0; if (PS3_LOG_FIRST(_n, 4))
                    fprintf(stderr, "[TEXHILITE] duck texture off=0x%08X avg=(%u,%u,%u) -> red%c",
                            off, ar, ag, ab, 10); }
            }
        }
      } }
    /* TEX_MARKEMPTY=1: paint any texture whose guest source is entirely zero a
     * flat magenta instead of uploading the empty bytes. An unresolved texture
     * and a legitimately black surface are indistinguishable on screen, so this
     * says WHICH geometry is missing its image -- diagnostic only. */
    { static int mark = -1;
      if (mark < 0) { const char* e = getenv("TEX_MARKEMPTY"); mark = e ? atoi(e) : 0; }
      if (mark && !dxt) {
        u32 nz = 0, sz = w * h * bpp;
        for (u32 i2 = 0; i2 < sz && i2 < 0x40000u; i2 += 61) if (vm_base[off + i2]) nz++;
        if (!nz) {
            for (u32 y = 0; y < h; y++) {
                u8* drow = (u8*)mapped + (u64)y * pitch;
                for (u32 x = 0; x < w; x++) {
                    /* Pure RED. Magenta collided with this title's wall tint,
                     * so the marker was indistinguishable from real geometry. */
                    drow[x*4+0] = 0xFF; drow[x*4+1] = 0x00;
                    drow[x*4+2] = 0x00; drow[x*4+3] = 0xFF;
                }
            }
            { static int _n = 0; if (PS3_LOG_FIRST(_n, 8))
                fprintf(stderr, "[TEXEMPTY] off=0x%08X %ux%u fmt=0x%02X -> magenta%c",
                        off, w, h, fmt, 10); }
        }
      } }
    }   /* end per-face conversion */
    off = _off0; mapped = _map0;
    for (u32 f = 0; f < (cube ? 6u : 1u); f++) {
        for (u32 l = 1; l < mips; l++) {
            const D3D12_PLACED_SUBRESOURCE_FOOTPRINT* fp = &footprints[f * mips + l];
            rsx_texture_decode(_map0 + fp->Offset, fp->Footprint.RowPitch,
                               from + (u64)f * face_stride + levels[l].offset,
                               levels[l].w, levels[l].h, &levels[l].tl,
                               rsx_texture_argb_is_rgba());
        }
    }
    if (up_res != s_d3d.tex_ring) t->up->lpVtbl->Unmap(t->up, 0, NULL);

    if (!fresh) {   /* reused resource: PSR -> COPY_DEST first */
        D3D12_RESOURCE_BARRIER b = {0};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition.pResource = t->res;
        b.Transition.StateBefore = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        b.Transition.StateAfter  = D3D12_RESOURCE_STATE_COPY_DEST;
        b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        s_d3d.cmd_list->lpVtbl->ResourceBarrier(s_d3d.cmd_list, 1, &b);
    }
    D3D12_TEXTURE_COPY_LOCATION dst = {0}, src = {0};
    dst.pResource = t->res; dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    src.pResource = up_res; src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    for (u32 sub = 0; sub < sub_count; sub++) {
        dst.SubresourceIndex = sub;
        src.PlacedFootprint = footprints[sub];
        src.PlacedFootprint.Offset += up_base;
        s_d3d.cmd_list->lpVtbl->CopyTextureRegion(s_d3d.cmd_list, &dst, 0, 0, 0, &src, NULL);
    }
    {
        D3D12_RESOURCE_BARRIER b = {0};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition.pResource = t->res;
        b.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
        b.Transition.StateAfter  = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        s_d3d.cmd_list->lpVtbl->ResourceBarrier(s_d3d.cmd_list, 1, &b);
    }

    t->watched = 0; t->stable = 0;
    t->off = off; t->key = key_off; t->w = w; t->h = h; t->fmt = fmt;
    t->cube = cube; t->vol = vol; t->used = 1; t->mips = mips; t->mips_arg = mips_arg; t->pitch = pitch_arg;
    t->proven = 0; t->early = te ? s_te_batch : 0;
    { t->csum = TEX_CSUM(from, -1); t->csum_epoch = s_tex_epoch;
      for (int i = 0; i < 4; i++) t->csum_part[i] = TEX_CSUM(from, i); }
    #undef TEX_CSUM
    return slot;
}

/* ---------------------------------------------------------------------------
 * Render-to-texture: offscreen RT pool.
 *
 * Draws/clears targeting a non-display surface (SET_SURFACE_COLOR_xOFFSET
 * not registered via cellGcmSetDisplayBuffer) render into a pooled RGBA8
 * texture keyed by the surface's resolved vm offset; a later draw binding a
 * texture at that offset samples the RT directly instead of guest memory.
 * RGBA8 for every RT (even half-float guest surfaces) keeps the existing
 * PSO/RTV formats -- values clamp to [0,1], which demosaic's RGB data fits.
 * -----------------------------------------------------------------------*/

static void bt_record(u32 slot, int vs, const rsx_state* st);
static unsigned long long s_fp_reused, s_mesh_again, s_vtx_run, s_vtx_one;             /* DRAW_COST_STATS=1 */

/* ---- Vertex constants of a draw --------------------------------------------
 * A slot holds 512 rows of 16 bytes, and writing all of them for each draw was 8 KB of upload memory a time. More than half
 * of a frame's draws have the very constants of the draw before, and most programs read a few dozen rows.
 *   VC_DEDUP=0   a draw never points at an earlier draw's slot
 *   VC_ROWS=0    a slot gets all rows, not only the ones the draw's program can read
 * With pictures in between (RSX_FPS) nothing is shared: they move each draw by its own motion, in its own slot. */
static u32 vc_slot(const D3D12DrawRecord* dr) { return dr->vc_from ? dr->vc_from - 1u : dr->cb_slot; }
static struct { unsigned long long draws, shared, more, part, rows; } s_vc_n;     /* DRAW_COST_STATS=1 */
/* The rows a program reads, in groups of four: 64 bytes, what write-combined memory takes at once. 0 = any of them. */
static int vc_reads(int vs, u64 m[8])
{
    if (vs < 0 || vs >= s_d3d.vp_vs_n || s_d3d.vp_vs[vs].c_indexed) return 0;
    const u32* const u = s_d3d.vp_vs[vs].c_used;
    for (int w = 0; w < 8; w++) {
        u64 b = (u64)u[w * 2 + 1] << 32 | u[w * 2];
        b |= b >> 1; b |= b >> 2; b &= 0x1111111111111111ull;
        m[w] = b * 15u;
    }
    return 1;
}
static void vc_copy_rows(char* dst, const rsx_state* st, const u64 m[8])
{
    for (u32 w = 0; w < 8; w++)
        for (u64 b = m[w]; b; ) {
            const u32 at = (u32)__builtin_ctzll(b); const u64 rest = ~(b >> at); const u32 n = rest ? (u32)__builtin_ctzll(rest) : 64u;
            memcpy(dst + (w * 64u + at) * 16u, &st->vertex_constants[w * 64u + at][0], (size_t)n * 16u);
            s_vc_n.rows += n;
            b = at + n >= 64u ? 0 : b >> (at + n) << (at + n);
        }
}
/* The constants and what follows them (vp_posscale, vp_posoffset) for the draw in `slot`. fix: these stand for the first
 * four rows. */
static void vc_store(u32 slot, int vs, const rsx_state* st, const float vpx[8], const float* fix)
{
    static _Alignas(64) float bank[RSX_MAX_VERTEX_CONSTANTS][4];    /* the constants at the last draw: st's, before what was written since */
    static float tail[8]; static u64 have[8];                       /* of the last slot written: what follows, and its rows */
    static u32 last = 0xFFFFFFFFu; static int par = -1, odd; static u64 batch; static const rsx_state* of;
    static int share = -1, part;
    if (share < 0) { const char* e = getenv("VC_DEDUP"); share = !(e && *e == '0'); e = getenv("VC_ROWS"); part = !(e && *e == '0'); }
    char* const base = (char*)s_d3d.vp_cb_mapped + (u64)s_d3d.vp_parity * MAX_DRAWS * VP_CB_STRIDE;
    char* const dst = base + (u64)slot * VP_CB_STRIDE;
    u32 lo = 0, n = st == of ? 0 : RSX_MAX_VERTEX_CONSTANTS;
    if (!n && st->vertex_constants_dirty) {
        u32 hi = st->vertex_constants_hi; if (hi >= RSX_MAX_VERTEX_CONSTANTS) hi = RSX_MAX_VERTEX_CONSTANTS - 1u;
        lo = st->vertex_constants_lo; if (lo > hi) lo = 0;
        n = hi - lo + 1u;
    }
    ((rsx_state*)st)->vertex_constants_dirty = 0;                   /* only this backend asks */
    const int same = !n || !memcmp(&st->vertex_constants[lo][0], &bank[lo][0], (size_t)n * 16u);
    if (!same) memcpy(&bank[lo][0], &st->vertex_constants[lo][0], (size_t)n * 16u);
    u64 need[8]; if (!part || fix || !vc_reads(vs, need)) memset(need, 0xFF, sizeof need);
    s_vc_n.draws++;
    /* The slot is below this one, so nothing in this batch writes it again, and each write anywhere moves `last`. */
    if (share && !s_bt_on && same && !fix && !odd && st == of && last < slot && batch == s_batch_no && par == s_d3d.vp_parity &&
        !memcmp(vpx, tail, sizeof tail)) {
        u64 any = 0;
        for (int w = 0; w < 8; w++) { need[w] &= ~have[w]; any |= need[w]; have[w] |= need[w]; }
        if (any) { vc_copy_rows(base + (u64)last * VP_CB_STRIDE, st, need); s_vc_n.more++; }
        s_d3d.draws[slot].vc_from = last + 1u;
        s_vc_n.shared++;
        return;
    }
    vc_copy_rows(dst, st, need);
    if (fix) memcpy(dst, fix, 64);
    memcpy(dst + RSX_MAX_VERTEX_CONSTANTS * 16, vpx, 32);
    memcpy(tail, vpx, sizeof tail); memcpy(have, need, sizeof have);
    s_vc_n.part += need[7] != ~0ull || need[6] != ~0ull;
    last = slot; par = s_d3d.vp_parity; batch = s_batch_no; of = st; odd = fix != NULL;
    s_d3d.draws[slot].vc_from = 0;
}

/* ---- RSX_ASPECT: a picture wider than the title's (NCAA Football 14) ---------
 * After the ultrawide work of another port of this title (recomp-ultrawide-handoff-b36), on this renderer's own render
 * size. Three parts: the camera, the 2D, and three pictures that follow neither rule.
 *   RSX_ASPECT_DBG=1  each camera once, and the scenes with a camera of their own
 *   RSX_ASPECT_DBG=2  also the wide 2D draws, each with the rule it got; 3: all 2D draws */
static void wide_shape(void)        /* what RSX_ASPECT asks for: once, from the environment alone (ncaa_wide_on) */
{
    static int done;
    if (done) return;
    done = 1;
    const char* const v = getenv("RSX_ASPECT"); unsigned w = 0, h = 0;
    if (!v || !*v) return;
    if (rsx_enhance_aspect(v, &w, &h) == 2) {       /* auto: the main display, in real pixels whatever Windows scales */
        DEVMODEA dm; memset(&dm, 0, sizeof dm); dm.dmSize = sizeof dm;
        if (EnumDisplaySettingsA(NULL, ENUM_CURRENT_SETTINGS, &dm)) rsx_enhance_display_shape(dm.dmPelsWidth, dm.dmPelsHeight, &w, &h);
    }
    s_wide.w = w; s_wide.h = h;
}
static int wide_dbg(void) { static int v = -1; if (v < 0) { const char* e = getenv("RSX_ASPECT_DBG"); v = e ? atoi(e) : 0; } return v; }
/* RSX_ASPECT_QUARTERS=1: a photo over the whole screen that is drawn as four quarters fills the width like one drawn whole
 * (wide_2d). From another contributor's patch 0128, who saw it on the title screen of the CFBR mod. Off until that screen
 * has been looked at in a wide picture here: no recorded frame has such a draw. */
static int wide_quarters(void) { static int v = -1; if (v < 0) { const char* e = getenv("RSX_ASPECT_QUARTERS"); v = e && *e == '1'; } return v; }

/* The camera. Every ordinary 3D scene hands its camera to the title's renderer through SetCamera, guest function 005A8730
 * (the virtual entry 005A87F0 and two callers inside the renderer), right before the scene is culled and drawn:
 *   r3 this, r4 view number, r5 a flag byte, r6 view matrix, r7 projection, r8 a vector, f1 horizontal angle, f2 height / width,
 *   f3 near, f4 far, and flags on the stack at +0x84
 * It copies them into one of its views, 0xC0 bytes each. This is that copy, and for a 16:9 perspective camera in a wide
 * picture the copy's projection is k times as large in x, with the angle and height / width the culling uses to match. The
 * vertical view stays the camera's, so the picture shows more at the sides. Shadow maps and other views are left alone,
 * and the title's own matrix is put back: it also places labels over players with it, and those belong to the 2D, which is
 * laid out for 16:9. ppu_loader.cpp puts this in the function's place; the body is here because a build with it there ran
 * slower in 16:9 too, where it is never called. */
extern uint8_t* vm_base;
static inline u32 wide_rd32(u32 a) { u32 v; memcpy(&v, vm_base + a, 4); return __builtin_bswap32(v); }
static inline void wide_wr32(u32 a, u32 v) { v = __builtin_bswap32(v); memcpy(vm_base + a, &v, 4); }
static inline float wide_rdf(u32 a) { const u32 v = wide_rd32(a); float x; memcpy(&x, &v, 4); return x; }
static inline void wide_wrf(u32 a, float x) { u32 v; memcpy(&v, &x, 4); wide_wr32(a, v); }
int ncaa_wide_on(void);                                             /* both for ppu_loader.cpp */
void ncaa_set_camera(uint64_t* gpr, double* fpr, uint32_t lr);
int ncaa_wide_on(void) { wide_shape(); return s_wide.w != 0; }      /* asked before the renderer starts: is the camera to be hooked? */
void ncaa_set_camera(uint64_t* gpr, double* fpr, uint32_t lr)
{
    const u32 m = (u32)gpr[7], v4 = (u32)gpr[8];
    const float k = s_wide.k; float x0[4]; int restore = 0;
    if (m && k < 1.0f) {
        const float x = wide_rdf(m), y = wide_rdf(m + 20u), w = wide_rdf(m + 44u);
        const int full = w == -1.0f && x > 0.0f && y > 0.0f && y / x > 1.70f && y / x < 1.86f;     /* a 16:9 view, not widened yet */
        if (wide_dbg()) {
            static struct { u32 lr, id; int r; float s; } seen[128]; static int n; int q = 0;
            const u32 id = (u32)gpr[4]; const int r = x > 0.0f ? (int)(y / x * 100.0f) : -1;
            while (q < n && !(seen[q].lr == lr && seen[q].id == id && seen[q].r == r && seen[q].s == wide_rdf(v4))) q++;
            if (q == n && n < 128) {
                seen[n].lr = lr; seen[n].id = id; seen[n].r = r; seen[n].s = wide_rdf(v4); n++;
                fprintf(stderr, "[WIDE] camera from %08X, view %u, matrix %08X: x %.4f y %.4f w %.1f, vector %.4f %.4f %.4f %.4f, angle %.4f, h/w %.4f: %s%c",
                        lr, id, m, (double)x, (double)y, (double)w, (double)wide_rdf(v4), (double)wide_rdf(v4 + 4u), (double)wide_rdf(v4 + 8u),
                        (double)wide_rdf(v4 + 12u), fpr[1], fpr[2], full ? "widened" : "as it is", 10);
            }
        }
        if (full) {     /* all of x: the player previews in the menus are off centre (row 2) */
            restore = 1;
            for (u32 i = 0; i < 4u; i++) { x0[i] = wide_rdf(m + 16u * i); wide_wrf(m + 16u * i, x0[i] * k); }
        }
        const double a = fpr[1], s = fpr[2];
        if (a > 0.01 && a < 3.1 && s > 0.55 && s < 0.575) {
            fpr[1] = (double)(float)(2.0 * atan(tan(a * 0.5) / (double)k)); fpr[2] = (double)(float)(s * (double)k);
        }
    }
    {
        const u32 v = (u32)gpr[3] + (u32)gpr[4] * 0xC0u;
        vm_base[v + 0xE0u] = (uint8_t)gpr[5];
        memmove(vm_base + ((v + 0xF0u) & ~15u), vm_base + ((u32)gpr[6] & ~15u), 64);
        memmove(vm_base + ((v + 0x130u) & ~15u), vm_base + (m & ~15u), 64);
        memmove(vm_base + ((v + 0x170u) & ~15u), vm_base + (v4 & ~15u), 16);
        wide_wr32(v + 0x190u, wide_rd32((u32)gpr[1] + 0x84u));
        for (u32 i = 0; i < 4u; i++) wide_wrf(v + 0x180u + 4u * i, (float)fpr[1 + i]);
    }
    if (restore) for (u32 i = 0; i < 4u; i++) wide_wrf(m + 16u * i, x0[i]);
}

/* The 2D. The title's menus, HUD and wipes are laid out for a 16:9 screen and drawn with a few vertex programs of their
 * own into the display's surfaces, which are wider now. Each such draw gets one rule when it is recorded:
 *   KEEP     x pressed by k around the middle of the screen: text, logos, panels keep their shape. Everything else
 *   STRETCH  left alone: a plain bar or fade that covers both edges still does
 *   FILL     a full-screen photo fills the width and keeps its shape, and loses some at the top and at the bottom
 *   PIN      a strip or band that reaches a screen edge: its corners there go to the edge of the picture
 *   CUT      a piece of the score bar parked just outside the screen: pressed, and nothing drawn outside the 16:9 part
 * KEEP, STRETCH and FILL only change vp_posscale and vp_posoffset; PIN and CUT need wide_vs_lines. */
static _Alignas(64) struct { u32 prim, first, count; int indexed; u32 pad[12]; } s_wd_req;      /* the draw being recorded, as the title asked for it */
/* b: the draw's bounds on the title's screen, -1 to 1. *out: one of its triangles or quads lies wholly left or right of it.
 * Returns 0 when they are not known: more than 96 vertices (a long run of quads is text) or one behind the eye. */
static __attribute__((noinline)) int wide_bounds(const rsx_state* st, float b[4], int* out)
{
    extern u32 cellGcmResolveLocated(int local, u32 offset);
    const u32 n = s_wd_req.count;
    if (!n || n > 96u) return 0;
    const float (*c)[4] = (const float (*)[4])st->vertex_constants;
    const int wide = ((st->index_array_dma >> 4) & 0xF) != 1;       /* 32-bit indices */
    const u8* ip = NULL;
    if (s_wd_req.indexed) {
        const u32 ea = cellGcmResolveLocated((st->index_array_dma & 0xF) == 0, st->index_array_offset);
        if (ea == 0xFFFFFFFFu || !vm_base) return 0;
        ip = vm_base + ea + (size_t)s_wd_req.first * (wide ? 4u : 2u);
    }
    b[0] = b[1] = 1e9f; b[2] = b[3] = -1e9f; *out = 0;
    const u32 group = s_wd_req.prim == RSX_PRIMITIVE_TRIANGLES ? 3u : s_wd_req.prim == RSX_PRIMITIVE_QUADS ? 4u : n;
    float g0 = 1e9f, g1 = -1e9f;
    for (u32 i = 0; i < n; i++) {
        u32 vi = s_wd_req.first + i;
        if (ip) vi = wide ? ((u32)ip[i * 4] << 24 | (u32)ip[i * 4 + 1] << 16 | (u32)ip[i * 4 + 2] << 8 | ip[i * 4 + 3])
                          : ((u32)ip[i * 2] << 8 | ip[i * 2 + 1]);
        float v[4] = { 0, 0, 0, 1 }, r[4], q[4], o[4];
        rsx_fetch_attrib(st, 0, vi, v);
        for (int k = 0; k < 4; k++) r[k] = v[0] * c[256][k] + v[1] * c[257][k] + v[2] * c[258][k] + c[259][k];
        for (int k = 0; k < 4; k++) q[k] = r[0] * c[260][k] + r[1] * c[261][k] + r[2] * c[262][k] + c[263][k];
        for (int k = 0; k < 4; k++) o[k] = q[0] * c[264][k] + q[1] * c[265][k] + q[2] * c[266][k] + q[3] * c[267][k];
        if (!(o[3] > 1e-6f)) return 0;
        const float x = o[0] / o[3], y = o[1] / o[3];
        if (x < b[0]) b[0] = x;
        if (y < b[1]) b[1] = y;
        if (x > b[2]) b[2] = x;
        if (y > b[3]) b[3] = y;
        if (x < g0) g0 = x;
        if (x > g1) g1 = x;
        if (i % group == group - 1u) { if (g0 >= 0.999f || g1 <= -0.999f) *out = 1; g0 = 1e9f; g1 = -1e9f; }
    }
    return 1;
}
/* vpx: vp_posscale and vp_posoffset of the draw being recorded, four numbers each. */
static __attribute__((noinline)) void wide_2d(const rsx_state* st, int vs_idx, const D3D12DrawRecord* dr, float* vpx)
{
    if (!dr || vs_idx < 0 || vs_idx >= s_d3d.vp_vs_n) return;
    const VPVSEntry* const vs = &s_d3d.vp_vs[vs_idx];
    const u32 h = vs->hash;
    const int wall = wide_vs_is(h, WIDE_VS_WALL), paste = wide_vs_is(h, WIDE_VS_PASTE), lines = wide_vs_is(h, WIDE_VS_MAIN);
    const int on_wide = (dr_scale(dr) & GX_WIDE) != 0;       /* drawn into a surface of the picture's shape, not into a texture */
    const float k = s_wide.k;
    if (!wall && !paste && !lines && !wide_vs_is(h, WIDE_VS_OTHER)) {
        /* A 3D scene. Its camera is wide already (ncaa_set_camera), except the one of the conference logo between a play and
         * its replay, which never goes through SetCamera: a 16:9 projection that got here as it was is widened here, in
         * clip space. A scene that is wide already fails the test, so nothing is widened twice. */
        const float (*c)[4] = (const float (*)[4])st->vertex_constants;
        const int cam = (vs->c_used[156 >> 5] >> (156 & 31) & 1u) || (vs->c_used[160 >> 5] >> (160 & 31) & 1u);    /* reads vp_c[156] or [160] */
        if (cam && on_wide && c[162][3] == -1.0f && c[163][3] == 0.0f && c[160][0] > 0.0f && c[160][1] == 0.0f &&
            c[161][1] > c[160][0] * 1.70f && c[161][1] < c[160][0] * 1.86f) {
            vpx[0] *= k;
            static u64 last;
            if (wide_dbg()) { if (s_d3d.frame_count > last + 100u) fprintf(stderr, "[WIDE] frame %u: a scene with a camera of its own, x %.4f y %.4f, program %08X%c", (unsigned)s_d3d.frame_count, (double)c[160][0], (double)c[161][1], h, 10); last = s_d3d.frame_count; }
        }
        return;
    }
    if (!on_wide) return;
    /* The dark wall behind the menus is a model that ends at the edges of a 16:9 view: undo the wider camera for it. */
    static u64 menu_at;                                               /* the last frame with that wall */
    if (wall) { vpx[0] /= k; menu_at = s_d3d.frame_count; return; }
    enum { KEEP, STRETCH, FILL, PIN, CUT }; int how = KEEP, out = 0;
    float b[4] = { 0, 0, 0, 0 }, fill = 1.0f;
    const int ok = wide_bounds(st, b, &out), dbg = wide_dbg();
    const u32 tw = TEX_ON(dr, 0) ? dr->tex[0].w : 0u, th = TEX_ON(dr, 0) ? dr->tex[0].h : 0u;
    /* A 3D scene drawn into a picture of its own and laid over the menu (the player in Edit Player, 160 pixels to the right):
     * that picture is wide already, so it keeps its size and only its distance from the middle follows the menu. */
    if (paste && ok && tw == s_d3d.width && th == s_d3d.height) {
        if (dbg) { static int n; if (n < 40) { n++; fprintf(stderr, "[WIDE2D] frame %u: pasted picture, x %.3f..%.3f y %.3f..%.3f%c", (unsigned)s_d3d.frame_count, (double)b[0], (double)b[2], (double)b[1], (double)b[3], 10); } }
        vpx[4] += (k - 1.0f) * (b[0] + b[2]) * 0.5f; return;
    }
#define NEAR_(v, t) ((v) > (t) - 0.012f && (v) < (t) + 0.012f)
    if (ok) {
        const float hh = b[3] - b[1];
        const int l = b[0] <= -0.985f, r = b[2] >= 0.985f;
        const int le = l && b[0] >= -1.03f, re = r && b[2] <= 1.03f;       /* ends at that edge */
        if (tw >= 1024u && th >= 512u && b[2] - b[0] > 1.6f && hh > 1.2f && tw * 9u == th * 16u) {
            /* A photo behind a menu or a loading screen keeps its shape and fills the width: it grows, and its top and
             * bottom go. One that shrinks into a card ends up at the size of the elements around it. */
            how = FILL; fill = ((b[2] - b[0]) * 0.5f - 0.82f) / 0.16f; fill = fill < 0.0f ? 0.0f : fill > 1.0f ? 1.0f : fill;
        } else if (((NEAR_(b[0], -1.0f) && NEAR_(b[2], 0.6f)) || (NEAR_(b[0], 0.6f) && NEAR_(b[2], 1.0f))) &&
                   ((NEAR_(b[1], -0.422f) && NEAR_(b[3], 1.0f)) || NEAR_(b[3], -0.422f)) && s_wd_req.count == 6u && tw >= 256u) {
            how = FILL;                                    /* the same, cut into 1024 + 256 by 512 + 208 pixels */
        } else if (wide_quarters() && ((NEAR_(b[0], -1.0f) && NEAR_(b[2], 0.0f)) || (NEAR_(b[0], 0.0f) && NEAR_(b[2], 1.0f))) &&
                   ((NEAR_(b[1], -1.0f) && NEAR_(b[3], 0.0f)) || (NEAR_(b[1], 0.0f) && NEAR_(b[3], 1.0f))) && s_wd_req.count <= 6u && tw >= 512u) {
            how = FILL;                                    /* the same, cut into four quarters (the title screen of the CFBR mod) */
        } else if (((le || re) && hh < 0.2f && (tw <= 64u || th <= 8u) && s_wd_req.count <= 12u) ||
                   (le && re && s_wd_req.count <= 12u)) {        /* (or a band, or a piece left and a piece right of a panel) */
            how = PIN;      /* pieces of a strip that reach an edge: their ends there stay there, the rest goes with the strip */
        } else if (l && r) how = STRETCH;
        /* The score bar parks pieces just off the title's screen; a wider picture would show them. The rows of tiles of a
         * menu that run off the screen go on to the edge of the picture instead. Only below y -0.65: used more widely, CUT
         * took the last letter of QUIT GAME in the pause menu. */
        else if (out && b[3] < -0.65f && s_d3d.frame_count > menu_at + 2u) how = CUT;
        if (!lines) how = how == PIN ? (l && r ? STRETCH : KEEP) : how == CUT ? KEEP : how;      /* its shader has no such lines */
    }
#undef NEAR_
    if (dbg >= 2) {
        static struct { u32 raw; int x0, y0, x1, y1; } seen[2048]; static u32 ns;
        const u32 raw = TEX_ON(dr, 0) ? dr->tex[0].raw : 0u;
        const int x0 = (int)(b[0] * 50), y0 = (int)(b[1] * 50), x1 = (int)(b[2] * 50), y1 = (int)(b[3] * 50); u32 i = 0;
        for (; i < ns; i++) if (seen[i].raw == raw && seen[i].x0 == x0 && seen[i].y0 == y0 && seen[i].x1 == x1 && seen[i].y1 == y1) break;
        if (i == ns && ns < 2048u && (dbg >= 3 || (ok && (out || b[2] - b[0] > 1.0f)))) {
            seen[ns].raw = raw; seen[ns].x0 = x0; seen[ns].y0 = y0; seen[ns].x1 = x1; seen[ns].y1 = y1; ns++;
            fprintf(stderr, "[WIDE2D] frame %u: %u vertices%s, bounds %s x %.3f..%.3f y %.3f..%.3f, texture 0x%X %ux%u, viewport %u,%u %ux%u, fp 0x%X: %s%c",
                    (unsigned)s_d3d.frame_count, s_wd_req.count, s_wd_req.indexed ? " by index" : "", ok ? "known" : "not known", (double)b[0], (double)b[2],
                    (double)b[1], (double)b[3], raw, tw, th, dr->vp_x, dr->vp_y, dr->vp_w, dr->vp_h, dr->fp_addr,
                    how == STRETCH ? "STRETCH" : how == FILL ? "FILL" : how == PIN ? "PIN" : how == CUT ? "CUT" : "KEEP", 10);
        }
    }
    if (how == STRETCH) return;
    if (how == FILL) { const float f = k + (1.0f - k) * fill; vpx[0] *= f; vpx[1] *= f / k; return; }
    if (how == PIN) { vpx[0] *= k; vpx[7] = 0.97f; return; }       /* read by the lines wide_vs_lines adds */
    if (how == CUT) { vpx[0] *= k; vpx[7] = -k; return; }
    /* KEEP, around the middle of the screen, which is not the middle of a viewport that is only part of it. */
    const float vw = dr->vp_w >= 2u ? (float)dr->vp_w : (float)s_d3d.width;
    vpx[0] *= k;
    vpx[4] = vpx[4] * k + (1.0f - k) * ((float)s_d3d.width - 2.0f * (float)(dr->vp_w >= 2u ? dr->vp_x : 0u) - vw) / vw;
}

/* Snapshot the VP constant bank + viewport epilogue for one draw into its
 * vp_cb slot. Runs at record time so every draw keeps the constants that
 * were live when the guest issued it. */
static void vp_record_cb(u32 slot, int vs_idx, const D3D12DrawRecord* dr)
{
    const rsx_state* st = s_d3d.current_rsx_state;
    if (!s_d3d.vp_cb_mapped || !st || slot >= MAX_DRAWS) return;
    if (dr && gx_light_on()) gx_light_record(slot, dr, st);
    /* FP texcoord scale (b1): 1/size for UNnormalized textures (fmt bit
     * 0x40 -- wave samples everything in texel space), 1.0 otherwise. */
    if (s_d3d.vp_fpcb_mapped) {
        float* ts = (float*)((char*)s_d3d.vp_fpcb_mapped
            + ((u64)s_d3d.vp_parity * MAX_DRAWS + slot) * VP_FPCB_STRIDE);
        for (int _u = 0; _u < 4; _u++) {
            float sx = 1.0f, sy = 1.0f;
            if (dr && TEX_ON(dr, _u) && (dr->tex[_u].fmt & 0x40) &&
                dr->tex[_u].w && dr->tex[_u].h) {
                sx = 1.0f / (float)dr->tex[_u].w;
                sy = 1.0f / (float)dr->tex[_u].h;
            }
            ts[_u*4+0] = sx; ts[_u*4+1] = sy; ts[_u*4+2] = 0.0f; ts[_u*4+3] = 0.0f;
        }
        /* rsx_alphatest (b1[4]): x=enable, y=ref/255, z=func-0x200. D3D12
         * has no fixed alpha test; guest FPs discard on it dynamically
         * (wave's colour wheel is a disc via alpha test -- without it the
         * palette drew as an opaque square). */
        if (dr && !env_on("NO_ALPHATEST", &s_env_noalphatest)) {
            { static int _at = 0;
              if (((dr->alpha_ctl >> 16) & 1u) && PS3_LOG_FIRST(_at, 4))
                  printf("[ALPHATEST] enable func=%u ref=%u\n",
                         (dr->alpha_ctl >> 8) & 0xFFu, dr->alpha_ctl & 0xFFu); }
            ts[16] = (float)((dr->alpha_ctl >> 16) & 1u);
            ts[17] = (float)(dr->alpha_ctl & 0xFFu) / 255.0f;
            ts[18] = (float)((dr->alpha_ctl >> 8) & 0x07u);
            ts[19] = 0.0f;
        } else {
            ts[16] = 0.0f; ts[17] = 0.0f; ts[18] = 7.0f; ts[19] = 0.0f;
        }
        if (dr && gx_scaled()) {                                        /* fp_wpos_to_guest */
            const u32 s4 = dr_scale(dr);
            ts[19] = 4.0f / (float)(s4 & 0xFFu);
            if (s_wide.on) ts[2] = s4 & GX_WIDE ? (float)s_d3d.width / (float)s_d3d.hw : ts[19];
        }
        if (s_gfx.grass) {                                              /* rsx_grass.h: the camera's height, the sun */
            const float (*c)[4] = st->vertex_constants;
            const int sun = fabsf(rsx_dot3(c[204], c[204]) - 1.0f) < 1e-3f && c[204][1] > 0.02f;
            ts[3] = c[208][1]; ts[7] = sun ? c[204][0] : 0.0f; ts[11] = sun ? c[204][1] : 1.0f; ts[15] = sun ? c[204][2] : 0.0f;
        }

        /* fp_k[]: the program's inline fragment constants, re-read from the
         * guest ucode every draw. The decompiler emits fp_k[i] lookups instead
         * of baking these in as literals, so the compiled shader no longer
         * changes when the title re-patches them -- which is what forced the
         * pipeline cache to key on a hash of the ucode bytes. */
        if (dr && dr->fp_addr) {
            extern uint8_t* vm_base;
            extern u32 cellGcmResolveLocated(int, u32);
            u32 foff = cellGcmResolveLocated((dr->fp_addr & 0x3u) == 1,
                                             dr->fp_addr & ~0x3u);
            if (vm_base && foff != 0xFFFFFFFFu) {
                const u8* src = vm_base + foff;
                /* The RSX has a program once SET_SHADER_PROGRAM named it, and keeps it (FP_LATCH=0: read for every draw). NCAA 14
                 * sets one for a pass, and the piece of its ring that holds it may be written again while draws still use it.
                 * The program is copied at the first draw after each set; later draws read the copy. */
                static int latch = -1; if (latch < 0) { const char* e = getenv("FP_LATCH"); latch = !(e && *e == '0'); }
                static u8 s_lat[FP_MAX_BYTES + 128u]; static u32 s_lat_sets, s_lat_foff = 0xFFFFFFFFu, s_lat_n, s_lat_gen;
                static const FPScan* s_lat_scan; static u32 s_lat_id;                /* FP_KNOWN: what fp_scan knows the copy as */
                if (latch && st) {
                    if (s_lat_foff != foff || s_lat_sets != st->shader_program_sets) {
                        s_lat_sets = st->shader_program_sets;
                        if (s_lat_foff != foff || memcmp(s_lat, src, s_lat_n)) {
                            u32 z;
                            s_lat_scan = fp_scan_copy(foff, src, s_lat);
                            if (s_lat_scan) { z = s_lat_scan->size; s_lat_id = s_lat_scan->id; }
                            else { z = rsx_fp_program_size(src, FP_MAX_BYTES); if (z == 0 || z > FP_MAX_BYTES) z = FP_MAX_BYTES; memcpy(s_lat, src, z); }
                            s_lat_n = z; s_lat_foff = foff; memset(s_lat + z, 0, 128); s_lat_gen++;
                        }
                    }
                    src = s_lat;
                }
                const int lat_known = src == s_lat && s_lat_scan && s_lat_scan->size && s_lat_scan->id == s_lat_id;
                static int kdbg = -1; if (kdbg < 0) kdbg = getenv("FP_KDBG") ? 1 : 0;      /* reported by the walk */
                /* The copy has not changed since the draw before, and that draw's snapshot is still the newest: this draw has
                 * the same scan, snapshot and constants (FP_REUSE=0: found again for every draw). */
                static int reuse = -1; if (reuse < 0) { const char* e = getenv("FP_REUSE"); reuse = !(e && *e == '0'); }
                static struct { const FPScan* scan; u32 id, gen, snap, n; float k[FP_K_MAX * 4u]; } same;
                const int keeps = reuse && latch && !kdbg;
                if (keeps && same.scan && same.gen == s_lat_gen && same.snap == s_fps_last && same.scan->id == same.id) {
                    s_d3d.draws[slot].fp_scan_id = same.id;
                    s_d3d.draws[slot].fp_scan_at = (u32)(same.scan - s_fp_scan);
                    s_d3d.draws[slot].fp_snap = same.snap;
                    memcpy(&ts[20], same.k, (size_t)same.n * 16u);
                    s_fp_reused++;
                    goto program_done;
                }
                same.scan = NULL;
                const FPScan* const scan = kdbg ? NULL : lat_known ? s_lat_scan : fp_scan(foff, src);
                s_d3d.draws[slot].fp_scan_id = scan ? scan->id : 0;
                s_d3d.draws[slot].fp_scan_at = scan ? (u32)(scan - s_fp_scan) : 0;
                /* snapshot the program for the PSO build at render time */
                if (!s_fps_arena) s_fps_arena = (u8*)malloc(FPS_ARENA_SIZE + 2u * FP_MAX_BYTES);
                if (s_fps_arena && slot < MAX_DRAWS) {
                    u32 psz = scan ? scan->size : rsx_fp_program_size(src, FP_MAX_BYTES);
                    if (psz == 0 || psz > FP_MAX_BYTES) psz = FP_MAX_BYTES;
                    u32 cpy = psz + 64u; if (cpy > FP_MAX_BYTES) cpy = FP_MAX_BYTES;
                    if (s_fps_last && memcmp(s_fps_arena + s_fps_last - 1u, src, cpy) == 0)
                        s_d3d.draws[slot].fp_snap = s_fps_last;
                    else if (s_fps_off + cpy <= FPS_ARENA_SIZE) {
                        memcpy(s_fps_arena + s_fps_off, src, cpy);
                        memset(s_fps_arena + s_fps_off + cpy, 0, 64);
                        if (scan && !lat_known && !fp_same_program(scan, s_fps_arena + s_fps_off))
                            s_d3d.draws[slot].fp_scan_id = 0;      /* the guest wrote to it in between; not to a copy that was compared */
                        s_fps_last = s_fps_off + 1u;
                        s_d3d.draws[slot].fp_snap = s_fps_last;
                        s_fps_off = (s_fps_off + cpy + 64u + 15u) & ~15u;
                    } else s_d3d.draws[slot].fp_snap = 0;
                    if (s_d3d.draws[slot].fp_snap) src = s_fps_arena + s_d3d.draws[slot].fp_snap - 1u;
                }
                if (keeps && scan && s_d3d.draws[slot].fp_snap && s_d3d.draws[slot].fp_scan_id == scan->id) {
                    fp_scan_consts(scan, src, same.k);
                    same.n = scan->nk < FP_K_MAX ? scan->nk : FP_K_MAX;
                    memcpy(&ts[20], same.k, (size_t)same.n * 16u);
                    same.id = scan->id; same.gen = s_lat_gen; same.snap = s_d3d.draws[slot].fp_snap; same.scan = scan;
                }
                else if (scan) fp_scan_consts(scan, src, &ts[20]);
                else rsx_fp_extract_consts(src, FP_MAX_BYTES, &ts[20], (int)FP_K_MAX);   /* fp_k[FP_K_MAX] */
            }
            program_done:;
            /* FPK_DBG=1: the fragment constants as the shader will see them.
             * A program whose only output is fp_k[0].xxxx renders black if
             * those constants never arrive, which looks identical from the
             * outside to geometry that never rasterised. */
            { static int fk = -1; if (fk < 0) fk = getenv("FPK_DBG") ? 1 : 0;
              static int n = 0;
              if (fk && n < 12 && dr->fp_addr != 0x00EC2B02u) { n++;
                  fprintf(stderr, "[FPK] tex0=0x%08X fp=0x%08X k0=(%g %g %g %g)"
                                  " k1=(%g %g %g %g)%c",
                          dr->tex[0].raw, dr->fp_addr,
                          ts[20], ts[21], ts[22], ts[23],
                          ts[24], ts[25], ts[26], ts[27], 10);
                  const u32 raw = dr->fp_addr & ~0x3u;
                  const u32 ea_main  = cellGcmResolveLocated(0, raw);
                  const u32 ea_local = cellGcmResolveLocated(1, raw);
                  fprintf(stderr, "[FPK]   ucode main@0x%08X:", ea_main);
                  for (int b = 0; b < 48; b++) fprintf(stderr, "%s%02X", (b%16)?" ":"  |", vm_base[ea_main + b]);
                  fputc(10, stderr); }
              /* distinct fragment programs seen -- if every draw shares one,
               * SET_SHADER_PROGRAM is not being tracked per draw. */
              if (fk) { static u32 seen[16]; static int ns = 0; int f = 0;
                  for (int q = 0; q < ns; q++) if (seen[q] == dr->fp_addr) f = 1;
                  if (!f && ns < 16) { seen[ns++] = dr->fp_addr;
                      fprintf(stderr, "[FPK] distinct fp #%d = 0x%08X%c", ns, dr->fp_addr, 10); } } }
        }
    }
    if (s_bt_on) bt_record(slot, vs_idx, st);
    char* dst = (char*)s_d3d.vp_cb_mapped
        + ((u64)s_d3d.vp_parity * MAX_DRAWS + slot) * VP_CB_STRIDE;
    static int looks = -1; if (looks < 0) looks = getenv("VP_MVP") || getenv("RSX_DBG_CB");      /* the two below read the slot */
    if (looks) memcpy(dst, st->vertex_constants, RSX_MAX_VERTEX_CONSTANTS * 16);
    /* VP_MVP=<N>: the constant bank as the shader will see it, for the first N
     * draws. A snapshot taken from a stale rsx_state looks exactly like a broken
     * vertex program from the outside -- both give zero fragments. */
    { static int cap = -1, seen = 0;
      if (cap < 0) { const char* e = getenv("VP_MVP"); cap = e ? atoi(e) : 0; }
      if (cap && seen < cap) { seen++;
        const float* c = (const float*)dst;
        int last_nz = -1;
        for (int i = 0; i < RSX_MAX_VERTEX_CONSTANTS * 4; i++)
            if (c[i] > 1e-9f || c[i] < -1e-9f) last_nz = i / 4;
        { const char* rows = getenv("VP_MVP_ROWS");   /* e.g. "156,157,158,159" */
          if (rows) { fprintf(stderr, "[VPMVP] slot=%u vs=%d", slot, vs_idx);
            for (const char* p = rows; *p; ) { char* q; long r = strtol(p, &q, 10); if (q == p) break;
              if (r >= 0 && r < RSX_MAX_VERTEX_CONSTANTS)
                  fprintf(stderr, " c%ld=(%g %g %g %g)", r, c[r*4+0], c[r*4+1], c[r*4+2], c[r*4+3]);
              p = (*q == ',') ? q + 1 : q; }
            fprintf(stderr, "\n"); } }
        fprintf(stderr, "[VPMVP] slot=%u vs=%d lastNZ=c%d  c260=(%g %g %g %g) c466=(%g %g %g %g) c467=(%g %g %g %g)\n",
                slot, vs_idx, last_nz,
                c[260*4+0], c[260*4+1], c[260*4+2], c[260*4+3],
                c[466*4+0], c[466*4+1], c[466*4+2], c[466*4+3],
                c[467*4+0], c[467*4+1], c[467*4+2], c[467*4+3]); } }
    /* RSX_DBG_CB=<hex tex0 offset>: the constants as they land in the per-draw
     * constant buffer for that texture's draws -- i.e. exactly what the shader
     * samples, not what the CPU-side rsx_state holds. Those two agreeing is an
     * assumption worth checking directly when a draw transforms to nothing. */
    const float* vpx_dbg = (const float*)(dst + RSX_MAX_VERTEX_CONSTANTS * 16);
    { static const char* dc = (const char*)1; static u32 wantc = 0; static int n = 0;
      if (dc == (const char*)1) { dc = getenv("RSX_DBG_CB");
                                  wantc = dc ? (u32)strtoul(dc, NULL, 16) : 0; }
      if (wantc && dr && dr->tex[0].raw == wantc && n < 4) { n++;
          const float* c = (const float*)dst;
          fprintf(stderr, "[DUCKCB] slot=%u vs_idx=%d posscale=(%g %g %g) posoffset=(%g %g %g)%c",
                  slot, vs_idx, vpx_dbg[0], vpx_dbg[1], vpx_dbg[2],
                  vpx_dbg[4], vpx_dbg[5], vpx_dbg[6], 10);
          for (int r = 256; r <= 259; r++)
              fprintf(stderr, "[DUCKCB]   c%d=(%g %g %g %g)%c", r,
                      c[r*4+0], c[r*4+1], c[r*4+2], c[r*4+3], 10);
      } }

    /* Viewport epilogue (see the render_frame notes this logic came from):
     * x/y identity, z lane remaps GL clip z when the guest programs one. */
    float vpx[8];
    const float* vs_ = st->viewport_scale;
    const float* vo_ = st->viewport_offset;
    vpx[0] = vpx[1] = vpx[3] = 1.0f;
    vpx[4] = vpx[5] = vpx[7] = 0.0f;
    if (vs_[2] != 0.0f) { vpx[2] = vs_[2]; vpx[6] = vo_[2]; }
    else                { vpx[2] = 1.0f;   vpx[6] = 0.0f;   }
    /* DBG_ZOOM=<k> with DBG_CENTER="cx,cy": a debug camera applied in CLIP space,
     * not a framebuffer crop -- the geometry is re-rasterized at full resolution.
     * The shader epilogue already computes
     *     pos.xyz = _p.xyz * vp_posscale + _p.w * vp_posoffset
     * so recentring NDC point c and magnifying by k is exactly
     *     pos.xy = _p.xy * k + _p.w * (-c * k).
     * Rubber Ducky frames its ducks near the bottom edge of the viewport and its
     * camera only moves from the analog sticks, so without this there is no way
     * to look at the subject of the demo. It changes the view, nothing else:
     * same draws, same transform, same textures. */
    { static int z = -1; static float k = 1.0f, cx = 0.0f, cy = 0.0f;
      if (z < 0) { const char* e = getenv("DBG_ZOOM");
                   k = e ? (float)atof(e) : 1.0f;
                   z = (e && k > 0.0f) ? 1 : 0;
                   const char* ce = getenv("DBG_CENTER");
                   if (ce) { double a = 0, b = 0; sscanf(ce, "%lf,%lf", &a, &b);
                             cx = (float)a; cy = (float)b; } }
      if (z) { float ux = cx, uy = cy;
               static int lock = -1;
               if (lock < 0) { const char* le = getenv("DBG_LOCK"); lock = le ? atoi(le) : 0; }
               if (lock && s_lock_valid) { ux = s_lock_x; uy = s_lock_y; }
               vpx[0] = k; vpx[1] = k; vpx[4] = -ux * k; vpx[5] = -uy * k; } }
    if (s_wide.on) wide_2d(st, vs_idx, dr, vpx);      /* RSX_ASPECT */

    /* Garbage-projection fallback (vkcube; see the original comment). */
    int uses_c03 = (vs_idx >= 0 && vs_idx < s_d3d.vp_vs_n)
                       ? s_d3d.vp_vs[vs_idx].uses_c03 : s_d3d.vp_uses_c03;
    float c[16]; int fixed = 0;
    float c00 = st->vertex_constants[0][0];      /* not c[0]: reading upload memory back is slow */
    int garbage = !(c00 > 0.0f && c00 < 8.0f);
    if (env_on("VP_NOFIXPROJ", &s_env_vp_nofixproj)) garbage = 0;
    if ((garbage && uses_c03) || env_on("VP_FIXPROJ", &s_env_vp_fixproj)) {
        { static int _fb = 0; if (PS3_LOG_FIRST(_fb, 6))
            printf("[VPFB] fallback proj on draw slot %u (c00=%g vs_idx=%d)\n",
                   slot, c00, vs_idx); }
        for (int _i = 0; _i < 16; _i++) c[_i] = 0.0f;
        c[0]=1.358f; c[5]=2.414f; c[11]=1.0f;
        c[10]=1.0f/99.0f; c[14]=-1.0f/99.0f;
        vpx[2] = 1.0f; vpx[6] = 0.0f; fixed = 1;
    }
    vc_store(slot, vs_idx, st, vpx, fixed ? c : NULL);
}

/* The SET_SHADER_CONTROL bits a guest FP's translation depends on. */
#define FP_CTRL_BITS (CELL_GCM_SHADER_CONTROL_32_BITS_EXPORTS | CELL_GCM_SHADER_CONTROL_DEPTH_EXPORT)
/* Not a SHADER_CONTROL bit: the draw's SET_SHADER_PACKER asks for sRGB-encoded
 * colour writes (rsx_fp_srgb_output_enabled). Carried in fp_ctrl so it is part
 * of the pipeline key; stripped before the decompiler sees the word. NCAA 14
 * composites its UI layer with a gamma-decoding fetch and relies on this to
 * re-encode: without it every menu came out at in^2.2 (near black).
 * RSX_NO_SRGB_OUT=1 ignores the register. */
static u32 rec_fp_ctrl(void)
{
    const rsx_state* st = s_d3d.current_rsx_state;
    if (!st) return CELL_GCM_SHADER_CONTROL_32_BITS_EXPORTS;
    u32 c = st->shader_control & FP_CTRL_BITS;
    static int off = -1; if (off < 0) off = getenv("RSX_NO_SRGB_OUT") ? 1 : 0;
    if (!off && rsx_fp_srgb_output_enabled(st->shader_packer, st->shader_control,
                                           st->surface_format & 0x1Fu))
        c |= FP_CTRL_SRGB_OUT;
    return c;
}

/* The texture units as they are at this draw. Unit 0 always, as some diagnostics read it unasked. */
static void rec_textures(D3D12DrawRecord* dr)
{
    u32 m = 0;
    for (int u = 0; u < 16; u++) m |= (u32)(s_d3d.cur_texs[u].set != 0) << u;
    dr->tex_mask = m;
    memset(dr->tex_rt, 0xFF, sizeof dr->tex_rt); memset(dr->tex_ds, 0xFF, sizeof dr->tex_ds); memset(dr->tex_chain, 0xFF, sizeof dr->tex_chain);
    for (m |= 1u; m; m &= m - 1u) {
        const int _u = __builtin_ctz(m);
        dr->tex[_u].off = s_d3d.cur_texs[_u].off;       dr->tex[_u].raw = s_d3d.cur_texs[_u].raw;
        dr->tex[_u].w = s_d3d.cur_texs[_u].w;           dr->tex[_u].h = s_d3d.cur_texs[_u].h;
        dr->tex[_u].fmt = s_d3d.cur_texs[_u].fmt;       dr->tex[_u].ctrl1 = s_d3d.cur_texs[_u].ctrl1;
        dr->tex[_u].cube = s_d3d.cur_texs[_u].cube;     dr->tex[_u].vol = s_d3d.cur_texs[_u].vol;
        dr->tex[_u].mips = s_d3d.cur_texs[_u].mips;     dr->tex[_u].pitch = s_d3d.cur_texs[_u].pitch;
        dr->tex[_u].addr = s_d3d.cur_texs[_u].addr;     dr->tex[_u].filter = s_d3d.cur_texs[_u].filter;
        dr->tex[_u].ctrl0 = s_d3d.cur_texs[_u].ctrl0;   dr->tex[_u].border = s_d3d.cur_texs[_u].border;
        dr->tex[_u].set = s_d3d.cur_texs[_u].set;
        if (s_d3d.cur_texs[_u].set && te_on()) te_take(_u);
    }
}

/* The draw's depth surface (none when the surface format has no depth), and
 * whether it is a depth-only pass: colour target NONE with a depth surface. */
static void rec_zeta(D3D12DrawRecord* dr)
{
    const rsx_state* st = s_d3d.current_rsx_state;
    dr->zeta_off = 0;
    dr->no_color = 0;
    if (!st || !((st->surface_format >> 5) & 7u)) return;
    dr->zeta_off = st->surface_zeta_offset;
    dr->no_color = st->color_target == 0 && dr->zeta_off != 0;
}

/* Guest pitch of the colour surfaces current_rt_off() returned for this draw. A
 * surface can be narrower than its pitch: every level of a linear mip chain
 * keeps the base level's. */
static void rec_rt_pitch(D3D12DrawRecord* dr)
{
    const rsx_state* st = s_d3d.current_rsx_state;
    memset(dr->rt_pitch, 0, sizeof dr->rt_pitch);
    if (!st) return;
    dr->rt_pitch[0] = st->surface_color_pitch[st->color_target == 2 ? 1 : 0];
    for (int m = 0; m < 3; m++) if (dr->rt_mrt[m]) dr->rt_pitch[m + 1] = st->surface_color_pitch[m + 1];
}

/* Which offscreen surface (if any) does the current RSX state render to?
 * Returns 0 for a display buffer (backbuffer), else the surface's RAW RSX
 * offset. RTs are keyed by raw offset -- a texture bound at the same raw
 * offset is the same buffer (surface and texture registers share the offset
 * space; location bits differ but one title doesn't alias local vs main at
 * one offset), which sidesteps guessing the surface's context DMA location. */
static u32 current_rt_off(u32* out_w, u32* out_h, u32 out_mrt[3])
{
    extern int cellGcmOffsetIsDisplay(u32 offset);
    const rsx_state* st = s_d3d.current_rsx_state;
    if (out_w) *out_w = 0;
    if (out_h) *out_h = 0;
    if (out_mrt) out_mrt[0] = out_mrt[1] = out_mrt[2] = 0;
    if (!st) return 0;
    /* SET_SURFACE_COLOR_TARGET: 1 = A, 2 = B, 0x13 = MRT1 (A+B),
     * 0x17 = MRT2 (A+B+C), 0x1F = MRT3 (A+B+C+D). */
    int sel = (st->color_target == 2) ? 1 : 0;
    u32 raw = st->surface_color_offset[sel];
    if (out_mrt) {
        if (st->color_target >= 0x13) out_mrt[0] = st->surface_color_offset[1];
        if (st->color_target >= 0x17) out_mrt[1] = st->surface_color_offset[2];
        if (st->color_target >= 0x1F) out_mrt[2] = st->surface_color_offset[3];
    }
    { static int _rs = -1; if (_rs < 0) _rs = getenv("RT_SEQDBG") ? 1 : 0;
      static u32 _last = 0, _lastz = 0, _lastw = 0, _lasth = 0, _lastt = 0; static int _n2 = 0;
      /* A depth-only pass (a shadow map) changes zeta, not colour: log both, with the clip size. */
      if (_rs && (st->surface_color_offset[0] != _last || st->surface_zeta_offset != _lastz ||
                  st->surface_clip_w != _lastw || st->surface_clip_h != _lasth ||
                  st->color_target != _lastt) && _n2 < 400000) {
          _last = st->surface_color_offset[0]; _lastz = st->surface_zeta_offset;
          _lastw = st->surface_clip_w; _lasth = st->surface_clip_h; _lastt = st->color_target; _n2++;
          fprintf(stderr, "[RTSEQ] #%d -> 0x%X zeta=0x%X clip=%ux%u tgt=0x%X fmt=0x%X\n", _n2, _last,
                  _lastz, _lastw, _lasth, _lastt, st->surface_format); } }
    { static int _ro = -1; if (_ro < 0) _ro = getenv("RT_OFFDBG") ? 1 : 0;
      static u32 _seen[32]; static int _ns = 0;
      if (_ro) { u32 _k = st->surface_color_offset[0] ^ (st->color_target << 24)
                        ^ (st->surface_clip_w << 8) ^ st->surface_format;
        int _f = 0; for (int _i = 0; _i < _ns; _i++) if (_seen[_i] == _k) _f = 1;
        if (!_f && _ns < 32) { _seen[_ns++] = _k;
        fprintf(stderr, "[RTOFF] fmt=0x%X tgt=0x%X off[0]=0x%X off[1]=0x%X zeta=0x%X clip=%ux%u disp=%d -> 0x%X\n",
                st->surface_format, st->color_target, st->surface_color_offset[0], st->surface_color_offset[1],
                st->surface_zeta_offset, st->surface_clip_w, st->surface_clip_h,
                cellGcmOffsetIsDisplay(raw), cellGcmOffsetIsDisplay(raw) ? 0 : raw); } } }
    if (cellGcmOffsetIsDisplay(raw)) return 0;
    /* RT_DISPLAY_BY_SIZE=1: also treat a single-target surface whose clip
     * exactly matches the display resolution as the backbuffer.
     *
     * cellGcmSetDisplayBuffer only registers the buffers the FLIP may point at;
     * a guest is free to render into a different surface of the same size and
     * flip to it later (PSGL does). Matching offsets alone then classifies every
     * draw as offscreen, has_display stays 0, and render_frame() -- which is
     * what draws ALL recorded geometry -- is never called. The backbuffer shows
     * only the clear, which looks exactly like "nothing rasterizes". */
    { static int _bs = -1; if (_bs < 0) _bs = getenv("RT_DISPLAY_BY_SIZE") ? 1 : 0;
      if (_bs && st->color_target < 0x13 &&
          st->surface_clip_w == s_d3d.width && st->surface_clip_h == s_d3d.height)
          return 0; }
    /* Surface clip dims when sane; else the window size. Any size works --
     * passes draw normalized full-surface quads -- this only picks resolution. */
    u32 w = st->surface_clip_w, h = st->surface_clip_h;
    /* Small surfaces are real: NCAA 14's auto-exposure reduces the scene to
     * 80x45 -> 20x11 -> 1x1. The old "< 16 means garbage" rule allocated the
     * 1x1 luminance target at the window size; the pass wrote only its top-left
     * pixel, the tone-map sampled the centre (never written, 0), exposure was 0
     * and every in-game frame tone-mapped to black. */
    if (w < 1 || w > 4096 || h < 1 || h > 4096) { w = 0; h = 0; }
    if (out_w) *out_w = w;
    if (out_h) *out_h = h;
    return raw;
}

/* RSX surface colour format (SET_SURFACE_FORMAT bits [4:0]) -> DXGI. Float
 * targets matter: wave's water height maps store SIGNED values (F_W16..),
 * demosaic's differential planes likewise -- RGBA8 clamps them to zero. */
static DXGI_FORMAT rsx_surface_dxgi(u32 fmt)
{
    switch (fmt & 0x1F) {
    case 0x0B: return DXGI_FORMAT_R16G16B16A16_FLOAT; /* F_W16Z16Y16X16 */
    case 0x0C: return DXGI_FORMAT_R32G32B32A32_FLOAT; /* F_W32Z32Y32X32 */
    case 0x0D: return DXGI_FORMAT_R32_FLOAT;          /* F_X32          */
    default:   return DXGI_FORMAT_R8G8B8A8_UNORM;
    }
}

/* Asked for every texture unit of every draw, and nearly always for a texture that is no target: one bit per hash of
 * the live targets' offsets answers that. Set when a target is made; a freed one's bit only costs a search. */
static u64 s_rt_bits[64];
static u8 s_rt_last[4096];     /* where the search for that hash ended. A new target may come first, so making one clears it */
static u32 s_srv_gen = 1;      /* goes up when a render target, depth surface or mip chain is freed: srv_write_key */
static u32 rt_bit(u32 off) { return ((off >> 6) * 2654435761u) >> 20; }
static void rt_bits_rebuild(void)
{
    memset(s_rt_bits, 0, sizeof s_rt_bits); memset(s_rt_last, 0, sizeof s_rt_last);
    for (int i = 0; i < MAX_OFF_RTS; i++)
        if (s_d3d.off_rt[i].res) { const u32 b = rt_bit(s_d3d.off_rt[i].off); s_rt_bits[b >> 6] |= 1ull << (b & 63u); }
}
static int off_rt_find(u32 off)
{
    if (!off) return -1;
    const u32 b = rt_bit(off);
    if (!(s_rt_bits[b >> 6] >> (b & 63u) & 1u)) return -1;
    const int l = s_rt_last[b];
    if (l && s_d3d.off_rt[l].res && s_d3d.off_rt[l].off == off) return l;
    for (int i = 0; i < MAX_OFF_RTS; i++)
        if (s_d3d.off_rt[i].res && s_d3d.off_rt[i].off == off) { s_rt_last[b] = (u8)i; return i; }
    return -1;
}

/* Can a sampler with this texture format read a colour render target in place?
 * A surface cache only aliases formats with the same texel layout. NCAA 14's
 * movie player decodes its 1280x720 Y plane (B8) into local memory that an
 * earlier frame used as an RGBA8 target; binding that stale target sampled its
 * red channel (last frame's output) instead of luma, and the video fed back
 * into itself, blown out and mirrored. 8-bit/16-bit single-channel and DXT
 * formats read guest memory instead; the same goes for the display-size
 * frame-copy rule (SCREEN_AS_TEX), which bound the frame being rendered to
 * that Y plane. RT_FMT_STRICT=0 restores the old binding. */
static int rt_tex_compatible(u32 fmt)
{
    static int strict = -1;
    if (strict < 0) { const char* e = getenv("RT_FMT_STRICT"); strict = !(e && e[0] == '0'); }
    if (!strict) return 1;
    const u32 bf = fmt & 0x9Fu;
    return !(bf == 0x81u || bf == 0x8Bu || (bf >= 0x86u && bf <= 0x88u));
}

/* The render target a sampler reads, or -1 for guest memory. A linear texture
 * has the pitch of the surface it was rendered to; another pitch means the title
 * has reused the address. (NCAA 14 keeps a 32x32, pitch 128 texture where its
 * 512x1024 jersey normal map was built: the score bar showed normal-map blue.)
 * Only a linear format carries a pitch. */
static int rt_for_texture(u32 raw, u32 fmt, u32 pitch)
{
    const int s = rt_tex_compatible(fmt) ? off_rt_find(raw) : -1;
    if (s < 0 || !(fmt & 0x20u) || !pitch) return s;
    const u32 rp = s_d3d.off_rt[s].pitch;
    return !rp || rp == pitch ? s : -1;
}

/* Stale-target check (after the NHL Legacy port's local patch #172/#243, MIT).
 * off_rt_find matches on the raw offset only. Once the title reuses a render
 * target's memory for a real texture (a CPU or DMA upload), the old surface was
 * sampled instead of the new texture. Nothing on the GPU side writes guest memory
 * under a surface (rsx_d3d12_guest_read forgets the fingerprint), so guest bytes
 * that changed since the title last drew into it mean a texture now lives there.
 * Opt-in (RT_ALIAS=1): on NCAA 14 it fires on three player/composite surfaces the
 * title rewrites itself, with no visible gain. Default logs only; [RTALIAS] logs the first 64. */
static u32 rt_guest_csum(const OffRT* r, u32* nbytes)
{
    extern u8* vm_base;
    u32 n = r->w * r->h * (r->dxgi == DXGI_FORMAT_R16G16B16A16_FLOAT ? 8u : 4u);
    if (n > (16u << 20)) n = 16u << 20;
    if (r->off >= 0x10000000u || r->off + n > 0x10000000u) { *nbytes = 0; return 0; }
    *nbytes = n;
    return tex_csum(vm_base + 0xC0000000u + r->off, n);
}
static void rt_guest_snap(int rt)
{
    OffRT* r = &s_d3d.off_rt[rt];
    const u32 fc = cellGcm_flip_request_count();
    if (r->gsnap_ok && r->snap_flip == fc) return;
    r->snap_flip = fc; r->chk_flip = 0; r->chk_alias = 0;
    r->gsnap = rt_guest_csum(r, &r->gbytes);
    r->gsnap_ok = r->gbytes != 0;
}
static int rt_alias_reject(const D3D12DrawRecord* dr, int u, int rt)
{
    static int mode = -1;
    if (mode < 0) { const char* e = getenv("RT_ALIAS"); mode = (e && *e == '1') ? 1 : 0; }
    OffRT* r = &s_d3d.off_rt[rt];
    if (!r->gsnap_ok) return 0;
    const u32 fc = cellGcm_flip_request_count();
    if (r->snap_flip == fc) return 0;   /* drawn this flip: the surface is current */
    if (r->chk_flip != fc) {
        u32 n; r->chk_flip = fc;
        r->chk_alias = rt_guest_csum(r, &n) != r->gsnap;
    }
    if (!r->chk_alias) return 0;
    { static int n = 0;
      if (n < 64) { n++;
          fprintf(stderr, "[RTALIAS] %s unit %d fp=0x%X tex raw=0x%08X %ux%u fmt=0x%02X vs rt %ux%u: guest rewritten\n",
                  mode ? "guest" : "kept-rt(log only)", u, dr->fp_addr, dr->tex[u].raw, dr->tex[u].w,
                  dr->tex[u].h, dr->tex[u].fmt, r->w, r->h); } }
    return mode;
}

static u64 s_rt_wseq_now;            /* the last write to any of them (s_rt_wseq) */
static void rt_note_write(int rt) { if (rt >= 0 && rt < MAX_OFF_RTS) s_rt_wseq[rt] = ++s_rt_wseq_now; }

/* The first contents of a new target go into an upload heap. That is write-combined memory, where single bytes are very
 * slow to store: 44 MB for a dozen new 720p targets at a change of scene. The same bytes, 16 at a time; returns how many
 * of the row are done, and the loops at the call do the rest. RT_FILL_SIMD=0: all of it is left to them. */
static u32 rt_fill_blocks(u8* d, const u8* s, u32 bytes, DXGI_FORMAT fmt)
{
    static int on = -1;
    if (on < 0) { const char* e = getenv("RT_FILL_SIMD"); on = !(e && e[0] == '0'); }
    const u32 n = on ? bytes & ~15u : 0;
    for (u32 i = 0; i < n; i += 16) {
        __m128i v = _mm_loadu_si128((const __m128i*)(s + i));
        if (fmt == DXGI_FORMAT_R8G8B8A8_UNORM)              /* A,R,G,B -> R,G,B,A */
            v = _mm_or_si128(_mm_srli_epi32(v, 8), _mm_slli_epi32(v, 24));
        else {                                              /* the bytes of every u16, then for floats the halves of every u32 */
            v = _mm_or_si128(_mm_srli_epi16(v, 8), _mm_slli_epi16(v, 8));
            if (fmt != DXGI_FORMAT_R16G16B16A16_FLOAT) v = _mm_or_si128(_mm_srli_epi32(v, 16), _mm_slli_epi32(v, 16));
        }
        _mm_storeu_si128((__m128i*)(d + i), v);
    }
    return n;
}

/* Ensure an RT resource exists for this surface; (re)creates the RTV at
 * rt_rtv_heap[i] and the SRV at srv_heap[RT_SRV_BASE+i]. */
static int off_rt_get(u32 off, u32 w, u32 h, u32 rsx_fmt)
{
    if (!off || !s_d3d.rt_rtv_heap || !s_d3d.srv_heap) return -1;
    if (!w) w = s_d3d.width;
    if (!h) h = s_d3d.height;
    DXGI_FORMAT want_fmt = rsx_surface_dxgi(rsx_fmt);
    /* RT_FORCE_RGBA8=1: allocate every offscreen target as R8G8B8A8 rather than
     * its native format. A title whose final composite reads a half-float
     * surface cannot be shown with a plain CopyTextureRegion, and giving it an
     * 8-bit target costs HDR precision but makes the composite a same-format
     * copy. A stopgap for looking at the frame, not a rendering fix. */
    { static int f8 = -1;
      if (f8 < 0) { const char* e = getenv("RT_FORCE_RGBA8"); f8 = e ? atoi(e) : 0; }
      if (f8) want_fmt = DXGI_FORMAT_R8G8B8A8_UNORM; }
    const u32 flip_now = cellGcm_flip_request_count();
    int slot = off_rt_find(off);
    if (slot >= 0) {
        OffRT* r = &s_d3d.off_rt[slot];
        if (r->w == w && r->h == h && r->dxgi == (u32)want_fmt) { r->used = 1; r->last_flip = flip_now; return slot; }
        /* The frame in flight still references this resource -- releasing it here
         * is "was deleted prior to closing the command list" (D3D12 message 921),
         * and every draw recorded against it silently lands nowhere while the
         * replacement reads back empty. It goes when that frame is done. Waiting for
         * the GPU here instead made a camera cut 10 to 15 ms late on a busy card. */
        res_retire(r->res); r->res = NULL;   /* dims/format changed */
        res_retire(r->low); r->low = NULL;
        s_srv_gen++;
        res_retire(r->up); r->up = NULL;
    } else {
        for (int i = 0; i < MAX_OFF_RTS; i++)
            if (!s_d3d.off_rt[i].res) { slot = i; break; }
        if (slot < 0) {   /* evict an entry not used this frame */
            /* Least recently used by guest flip (from the NHL Legacy port, MIT, its
             * local patch #243). "used" is per batch, and NCAA 14 renders a frame in
             * several batches, so the first unused slot was often a target a later
             * batch of the same frame samples, evicted and recreated from stale guest
             * memory. RT_LRU=0 restores the first-unused rule. */
            static int lru = -1;
            if (lru < 0) { const char* e = getenv("RT_LRU"); lru = (e && *e == '0') ? 0 : 1; }
            u32 best_age = 0;
            for (int i = 0; i < MAX_OFF_RTS; i++) {
                if (s_d3d.off_rt[i].used) continue;
                if (!lru) { slot = i; break; }
                const u32 age = flip_now - s_d3d.off_rt[i].last_flip;
                if (slot < 0 || age > best_age) { slot = i; best_age = age; }
            }
            if (slot < 0) {
                static int nf = 0;
                if (nf++ < 20) fprintf(stderr, "[OFFRT] table full (%d in use this batch): no RT for 0x%08X %ux%u\n",
                                       MAX_OFF_RTS, off, w, h);
                return -1;
            }
            { static int ed = -1; static int en = 0; if (ed < 0) ed = getenv("RT_EVICT_DBG") ? 1 : 0;
              if (ed && en < 4000) { en++; fprintf(stderr, "[RTEVICT] slot %d 0x%X %ux%u for new 0x%X %ux%u\n", slot,
                      s_d3d.off_rt[slot].off, s_d3d.off_rt[slot].w, s_d3d.off_rt[slot].h, off, w, h); } }
            /* same hazard as above: the frame may still use it */
            res_retire(s_d3d.off_rt[slot].res); s_d3d.off_rt[slot].res = NULL;
            res_retire(s_d3d.off_rt[slot].low); s_d3d.off_rt[slot].low = NULL;
            s_srv_gen++;
            res_retire(s_d3d.off_rt[slot].up); s_d3d.off_rt[slot].up = NULL;
        }
    }
    OffRT* r = &s_d3d.off_rt[slot];
    D3D12_HEAP_PROPERTIES hp = {0}; hp.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC td = {0};
    td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    r->s4 = gx_scale_of(w, h, 0);
    td.Width = gx_len_x(w, r->s4); td.Height = gx_len(h, r->s4); td.DepthOrArraySize = 1; td.MipLevels = 1;
    td.Format = want_fmt; td.SampleDesc.Count = 1;
    td.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    td.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    D3D12_CLEAR_VALUE cv = {0};
    cv.Format = td.Format;
    if (FAILED(s_d3d.device->lpVtbl->CreateCommittedResource(
            s_d3d.device, &hp, D3D12_HEAP_FLAG_NONE, &td,
            D3D12_RESOURCE_STATE_COPY_DEST, &cv,
            &IID_ID3D12Resource, (void**)&r->res)))
        return -1;
    r->off = off; r->w = w; r->h = h; r->dxgi = (u32)want_fmt; r->pitch = 0;
    rt_bits_rebuild();
    r->st = D3D12_RESOURCE_STATE_COPY_DEST;
    rt_note_write(slot);   /* new contents: never inherit the evicted target's place in the write order */
    r->used = 1; r->last_flip = flip_now; BT_USE(slot, BT_NEW);
    rdoc_name((ID3D12Object*)r->res, "rt 0x%08X %ux%u rsxfmt %02X", off, w, h, rsx_fmt);

    /* Populate the new RT from guest memory: titles CPU-initialise their
     * render-target buffers (wave fills the height fields with texels of
     * (0,0,0, 1.0f) -- the .w is 'inverse of mass'; from an all-zero GPU
     * resource the water simulation can never boot). Guest data is
     * big-endian and tightly packed. */
    {
        extern uint8_t* vm_base;
        extern u32 cellGcmResolveOffset(u32);
        u32 bpp = (want_fmt == DXGI_FORMAT_R16G16B16A16_FLOAT) ? 8u :
                  (want_fmt == DXGI_FORMAT_R32G32B32A32_FLOAT) ? 16u :
                  (want_fmt == DXGI_FORMAT_R32_FLOAT) ? 4u : 4u;
        u32 pitch = (w * bpp + 255) & ~255u;
        u32 src = cellGcmResolveOffset(off);
        if (vm_base && src != 0xFFFFFFFFu) {
            D3D12_HEAP_PROPERTIES hu = {0}; hu.Type = D3D12_HEAP_TYPE_UPLOAD;
            D3D12_RESOURCE_DESC bd = {0};
            bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            bd.Width = (u64)pitch * h; bd.Height = 1; bd.DepthOrArraySize = 1;
            bd.MipLevels = 1; bd.SampleDesc.Count = 1;
            bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            if (SUCCEEDED(s_d3d.device->lpVtbl->CreateCommittedResource(
                    s_d3d.device, &hu, D3D12_HEAP_FLAG_NONE, &bd,
                    D3D12_RESOURCE_STATE_GENERIC_READ, NULL,
                    &IID_ID3D12Resource, (void**)&r->up))) {
                void* mp = NULL; D3D12_RANGE nr = {0,0};
                if (SUCCEEDED(r->up->lpVtbl->Map(r->up, 0, &nr, &mp)) && mp) {
                    const u8* sp = vm_base + src;
                    for (u32 y = 0; y < h; y++) {
                        const u8* srow = sp + (u64)y * w * bpp;
                        u8* drow = (u8*)mp + (u64)y * pitch;
                        const u32 done = rt_fill_blocks(drow, srow, w * bpp, want_fmt);
                        if (want_fmt == DXGI_FORMAT_R8G8B8A8_UNORM) {
                            /* guest A8R8G8B8 (bytes A,R,G,B) -> R,G,B,A */
                            for (u32 x = done / 4; x < w; x++) {
                                drow[x*4+0] = srow[x*4+1];
                                drow[x*4+1] = srow[x*4+2];
                                drow[x*4+2] = srow[x*4+3];
                                drow[x*4+3] = srow[x*4+0];
                            }
                        } else if (want_fmt == DXGI_FORMAT_R16G16B16A16_FLOAT) {
                            for (u32 x = done / 2; x < w * 4; x++) {   /* u16 halves, BE */
                                drow[x*2+0] = srow[x*2+1];
                                drow[x*2+1] = srow[x*2+0];
                            }
                        } else {                                 /* u32 floats, BE */
                            u32 nw = (w * bpp) / 4;
                            for (u32 x = done / 4; x < nw; x++) {
                                drow[x*4+0] = srow[x*4+3];
                                drow[x*4+1] = srow[x*4+2];
                                drow[x*4+2] = srow[x*4+1];
                                drow[x*4+3] = srow[x*4+0];
                            }
                        }
                    }
                    r->up->lpVtbl->Unmap(r->up, 0, NULL);
                    D3D12_TEXTURE_COPY_LOCATION cdst = {0}, csrc = {0};
                    /* An enlarged target: into its reduced copy, which is then drawn up into it. */
                    const int via_low = r->s4 != 4u && rt_low(slot) == r->low;
                    if (via_low) rt_low_to(s_d3d.cmd_list, r, D3D12_RESOURCE_STATE_COPY_DEST);
                    cdst.pResource = via_low ? r->low : r->res;
                    cdst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                    csrc.pResource = r->up;
                    csrc.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                    csrc.PlacedFootprint.Footprint.Format   = want_fmt;
                    csrc.PlacedFootprint.Footprint.Width    = w;
                    csrc.PlacedFootprint.Footprint.Height   = h;
                    csrc.PlacedFootprint.Footprint.Depth    = 1;
                    csrc.PlacedFootprint.Footprint.RowPitch = pitch;
                    if (via_low || r->s4 == 4u)
                        s_d3d.cmd_list->lpVtbl->CopyTextureRegion(s_d3d.cmd_list, &cdst, 0, 0, 0, &csrc, NULL);
                    if (via_low) {
                        const D3D12_CPU_DESCRIPTOR_HANDLE rv = off_rt_rtv(slot);
                        rt_low_to(s_d3d.cmd_list, r, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
                        rec_sync(); s_d3d.device->lpVtbl->CreateRenderTargetView(s_d3d.device, r->res, NULL, rv);
                        off_rt_transition(slot, D3D12_RESOURCE_STATE_RENDER_TARGET);
                        gx_pass(s_d3d.cmd_list, GX_LINEAR, rv, want_fmt, gx_rect(0, 0, rt_hw(r), rt_hh(r)), r->low, NULL, NULL, 0);
                        off_rt_transition(slot, D3D12_RESOURCE_STATE_COPY_DEST);
                        BT_USE(BT_LOW + slot, BT_WHOLE); r->low_seq = s_rt_wseq[slot];
                    }
                }
            }
        }
        {
            D3D12_RESOURCE_BARRIER b = {0};
            b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            b.Transition.pResource   = r->res;
            b.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
            b.Transition.StateAfter  = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
            b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            s_d3d.cmd_list->lpVtbl->ResourceBarrier(s_d3d.cmd_list, 1, &b);
            r->st = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        }
    }

    D3D12_CPU_DESCRIPTOR_HANDLE rh;
    s_d3d.rt_rtv_heap->lpVtbl->GetCPUDescriptorHandleForHeapStart(s_d3d.rt_rtv_heap, &rh);
    rh.ptr += (u64)slot * s_d3d.device->lpVtbl->GetDescriptorHandleIncrementSize(
        s_d3d.device, D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    rec_sync(); s_d3d.device->lpVtbl->CreateRenderTargetView(s_d3d.device, r->res, NULL, rh);

    D3D12_SHADER_RESOURCE_VIEW_DESC sv = {0};
    sv.Format = td.Format;
    sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    sv.Texture2D.MipLevels = 1;
    D3D12_CPU_DESCRIPTOR_HANDLE sh;
    s_d3d.srv_heap->lpVtbl->GetCPUDescriptorHandleForHeapStart(s_d3d.srv_heap, &sh);
    sh.ptr += (u64)(RT_SRV_BASE + slot) * s_d3d.srv_inc;
    s_d3d.device->lpVtbl->CreateShaderResourceView(s_d3d.device, r->res, &sv, sh);

    static int _log = 0;
    if (PS3_LOG_FIRST(_log, 8))
        printf("[D3D12] offscreen RT %d: off=0x%X %ux%u (render-to-texture)\n",
               slot, off, w, h);
    return slot;
}

static D3D12_CPU_DESCRIPTOR_HANDLE off_rt_rtv(int slot)
{
    D3D12_CPU_DESCRIPTOR_HANDLE rh;
    s_d3d.rt_rtv_heap->lpVtbl->GetCPUDescriptorHandleForHeapStart(s_d3d.rt_rtv_heap, &rh);
    rh.ptr += (u64)slot * s_d3d.device->lpVtbl->GetDescriptorHandleIncrementSize(
        s_d3d.device, D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    return rh;
}

/* Write a texture SRV (or a null SRV when res == NULL) at h. */
static void srv_make(D3D12_CPU_DESCRIPTOR_HANDLE h, ID3D12Resource* res, DXGI_FORMAT fmt,
                     UINT mapping, int cube, float min_lod)
{
    D3D12_SHADER_RESOURCE_VIEW_DESC sv = {0};
    sv.Format = fmt;
    sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    sv.Shader4ComponentMapping = mapping;
    UINT mip_levels = 1;
    if (res) { D3D12_RESOURCE_DESC rd; res->lpVtbl->GetDesc(res, &rd); mip_levels = rd.MipLevels; }
    if (min_lod > (float)(mip_levels - 1u)) min_lod = (float)(mip_levels - 1u);
    sv.Texture2D.MipLevels = mip_levels;
    sv.Texture2D.ResourceMinLODClamp = min_lod;
    if (cube >= 2) {   /* volume: must match the Texture3D declaration */
        sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE3D;
        sv.Texture3D.MipLevels = mip_levels;
        sv.Texture3D.MostDetailedMip = 0;
        sv.Texture3D.ResourceMinLODClamp = min_lod;
    } else if (cube) {   /* must match the TextureCube declaration in the HLSL */
        sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURECUBE;
        sv.TextureCube.MipLevels = mip_levels;
        sv.TextureCube.MostDetailedMip = 0;
        sv.TextureCube.ResourceMinLODClamp = min_lod;
    }
    s_d3d.device->lpVtbl->CreateShaderResourceView(s_d3d.device, res, &sv, h);
}

/* Views that were made before, in a heap only the CPU sees: a draw's window gets a copy. When a scene moves, its draws change
 * places in the frame, and the windows were filled with thousands of new views although the textures were the same. The key
 * is srv_write_key's: it names everything a view is made from, and a resource by a number that is never used again.
 * SRV_VCACHE=0 makes each view where it is used. */
#define SRV_KEPT 16384u
static ID3D12DescriptorHeap* s_kept_heap; static ID3D12Device* s_kept_dev; static u64 s_kept_key[SRV_KEPT];
static struct { unsigned long long made, copied; } s_srv_n;      /* DRAW_COST_STATS=1 */
static void srv_place(u32 heap_slot, u64 key, ID3D12Resource* res, DXGI_FORMAT fmt, UINT mapping, int cube, float min_lod)
{
    static int on = -1; if (on < 0) { const char* e = getenv("SRV_VCACHE"); on = !(e && *e == '0'); }
    D3D12_CPU_DESCRIPTOR_HANDLE to, from;
    s_d3d.srv_heap->lpVtbl->GetCPUDescriptorHandleForHeapStart(s_d3d.srv_heap, &to);
    to.ptr += (u64)heap_slot * s_d3d.srv_inc;
    if (on && s_kept_dev != s_d3d.device) {
        D3D12_DESCRIPTOR_HEAP_DESC hd = {0};
        hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV; hd.NumDescriptors = SRV_KEPT;
        if (s_kept_heap) s_kept_heap->lpVtbl->Release(s_kept_heap);
        s_kept_heap = NULL; s_kept_dev = s_d3d.device; memset(s_kept_key, 0, sizeof s_kept_key);
        if (FAILED(s_d3d.device->lpVtbl->CreateDescriptorHeap(s_d3d.device, &hd, &IID_ID3D12DescriptorHeap, (void**)&s_kept_heap))) {
            s_kept_heap = NULL; on = 0; fprintf(stderr, "[D3D12] no heap for kept texture views%c", 10);
        }
    }
    if (!on) { srv_make(to, res, fmt, mapping, cube, min_lod); s_srv_n.made++; return; }
    const u32 i = (u32)(key ^ key >> 31) & (SRV_KEPT - 1u);
    s_kept_heap->lpVtbl->GetCPUDescriptorHandleForHeapStart(s_kept_heap, &from);
    from.ptr += (u64)i * s_d3d.srv_inc;
    if (s_kept_key[i] != key) { srv_make(from, res, fmt, mapping, cube, min_lod); s_kept_key[i] = key; s_srv_n.made++; }
    s_d3d.device->lpVtbl->CopyDescriptorsSimple(s_d3d.device, 1, to, from, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    s_srv_n.copied++;
}

/* Keep MostDetailedMip at zero: shader SampleLevel operands use the guest's
 * absolute level numbers. The resource clamp preserves fractional stream LODs. */
/* The same for a draw's window, 16 views a draw: skipped when the slot holds this very view since the last batch of its
 * half. Most units of a draw are empty, and most of the rest keep their texture. The key names the resource by a number
 * that is never used again, as an address is once its resource is freed: uid for a guest texture, s_srv_gen for the
 * others, which goes up whenever one of those is freed. SRV_KEEP=0 writes every view. */
static void srv_write_key(u32 heap_slot, ID3D12Resource* res, u64 uid, DXGI_FORMAT fmt, UINT mapping, int cube, float min_lod)
{
    static int keep = -1; if (keep < 0) { const char* e = getenv("SRV_KEEP"); keep = !(e && *e == '0'); }
    u32 lod; memcpy(&lod, &min_lod, 4);
    u64 h = (uid ^ (u64)(uintptr_t)res << 8) * 0x9E3779B97F4A7C15ull;
    h = (h ^ h >> 29 ^ ((u64)lod << 32 | (u32)fmt << 20 | (mapping & 0x1FFFu) << 4)) * 0xBF58476D1CE4E5B9ull;
    h = (h ^ h >> 32 ^ (u32)cube) * 0x94D049BB133111EBull | 1u;
    u64* const k = &s_srv_key[heap_slot - DRAW_SRV_BASE];
    if (*k == h && keep) return;
    *k = h;
    srv_place(heap_slot, h, res, fmt, mapping, cube, min_lod);
}

static void srv_write(u32 heap_slot, ID3D12Resource* res, DXGI_FORMAT fmt, UINT mapping)
{
    srv_write_key(heap_slot, res, res ? 1ull << 63 | s_srv_gen : 0, fmt, mapping, 0, 0.0f);
}

/* The view of a unit without a texture: twelve of a draw's sixteen, and nearly always there already. */
static void srv_write_null(u32 heap_slot)
{
    static u64 key; static int keep = -1;
    if (keep < 0) { const char* e = getenv("SRV_KEEP"); keep = !(e && *e == '0'); }
    if (keep && key && s_srv_key[heap_slot - DRAW_SRV_BASE] == key) return;
    srv_write(heap_slot, NULL, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING);
    key = s_srv_key[heap_slot - DRAW_SRV_BASE];
}

static void off_rt_transition(int slot, D3D12_RESOURCE_STATES to)
{
    OffRT* r = &s_d3d.off_rt[slot];
    BT_USE(slot, to == D3D12_RESOURCE_STATE_RENDER_TARGET || to == D3D12_RESOURCE_STATE_COPY_DEST ? BT_BIND : BT_OLD);
    if (r->st == to) return;
    D3D12_RESOURCE_BARRIER b = {0};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource   = r->res;
    b.Transition.StateBefore = r->st;
    b.Transition.StateAfter  = to;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    s_d3d.cmd_list->lpVtbl->ResourceBarrier(s_d3d.cmd_list, 1, &b);
    r->st = to;
}

/* Render-target feedback. RSX lets a draw sample the surface it renders to
 * and the read returns the surface's previous contents; NCAA 14's 1x1
 * auto-exposure pass reads last frame's exposure that way (temporal
 * adaptation). D3D12 cannot have one resource as render target and shader
 * resource at once -- the read was undefined and came back 0, so exposure
 * stayed 0 and the 3D view tone-mapped dark. Copy the target to a scratch
 * texture and sample the copy. RT_FEEDBACK=0 disables it. */
typedef struct { ID3D12Resource* res; u32 w, h, dxgi; D3D12_RESOURCE_STATES st; } FeedbackTex;
static FeedbackTex s_fbtex[8];
static ID3D12Resource* rt_feedback_copy(int rt)
{
    static int on = -1; if (on < 0) { const char* e = getenv("RT_FEEDBACK"); on = !(e && e[0] == '0'); }
    if (!on || rt < 0) return NULL;
    OffRT* r = &s_d3d.off_rt[rt]; BT_USE(rt, BT_OLD);
    if (!r->res) return NULL;
    FeedbackTex* f = NULL;
    for (int i = 0; i < 8; i++)
        if (s_fbtex[i].res && s_fbtex[i].w == r->w && s_fbtex[i].h == r->h && s_fbtex[i].dxgi == r->dxgi) { f = &s_fbtex[i]; break; }
    if (!f) {
        for (int i = 0; i < 8; i++) if (!s_fbtex[i].res) { f = &s_fbtex[i]; break; }
        if (!f) return NULL;
        D3D12_RESOURCE_DESC td; r->res->lpVtbl->GetDesc(r->res, &td);
        td.Flags = D3D12_RESOURCE_FLAG_NONE;
        D3D12_HEAP_PROPERTIES hp = {0}; hp.Type = D3D12_HEAP_TYPE_DEFAULT;
        if (FAILED(s_d3d.device->lpVtbl->CreateCommittedResource(s_d3d.device, &hp, D3D12_HEAP_FLAG_NONE, &td,
                D3D12_RESOURCE_STATE_COPY_DEST, NULL, &IID_ID3D12Resource, (void**)&f->res)))
            { f->res = NULL; return NULL; }
        f->w = r->w; f->h = r->h; f->dxgi = r->dxgi; f->st = D3D12_RESOURCE_STATE_COPY_DEST;
        { static int n = 0; if (PS3_LOG_FIRST(n, 8))
            fprintf(stderr, "[RTFEEDBACK] scratch %ux%u dxgi=%u for rt 0x%08X%c", r->w, r->h, r->dxgi, r->off, 10); }
    }
    const D3D12_RESOURCE_STATES rt_st = r->st;
    D3D12_RESOURCE_BARRIER b[2] = {{0}};
    int nb = 0;
    if (rt_st != D3D12_RESOURCE_STATE_COPY_SOURCE) {
        b[nb].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; b[nb].Transition.pResource = r->res;
        b[nb].Transition.StateBefore = rt_st; b[nb].Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
        b[nb].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES; nb++;
    }
    if (f->st != D3D12_RESOURCE_STATE_COPY_DEST) {
        b[nb].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; b[nb].Transition.pResource = f->res;
        b[nb].Transition.StateBefore = f->st; b[nb].Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;
        b[nb].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES; nb++;
    }
    if (nb) s_d3d.cmd_list->lpVtbl->ResourceBarrier(s_d3d.cmd_list, (UINT)nb, b);
    s_d3d.cmd_list->lpVtbl->CopyResource(s_d3d.cmd_list, f->res, r->res);
    nb = 0;
    if (rt_st != D3D12_RESOURCE_STATE_COPY_SOURCE) {
        b[nb].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; b[nb].Transition.pResource = r->res;
        b[nb].Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE; b[nb].Transition.StateAfter = rt_st;
        b[nb].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES; nb++;
    }
    b[nb].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; b[nb].Transition.pResource = f->res;
    b[nb].Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST; b[nb].Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    b[nb].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES; nb++;
    s_d3d.cmd_list->lpVtbl->ResourceBarrier(s_d3d.cmd_list, (UINT)nb, b);
    f->st = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    return f->res;
}

/* Mipmapped textures whose levels are render targets. A linear RSX texture's
 * levels follow each other at pitch * height, all with the base pitch, and a
 * title can build the pyramid itself by rendering each level as its own
 * surface at that address. NCAA 14 does this for its crowd sprite atlas
 * (2048x256 down to 256x32, pitch 8192) and for a 512x512 five-level map the
 * lit materials sample. off_rt_find matched the base surface alone, so the
 * sampler saw one level and every LOD > 0 read level 0. Copy the level
 * surfaces into one mipmapped texture, again only after one of them is drawn.
 * RT_MIPCHAIN=0 binds the base surface alone, as before. */
typedef struct {
    ID3D12Resource* res; u32 off, w, h, dxgi, levels;
    int lv[13]; ID3D12Resource* lvres[13];
    u64 seq; D3D12_RESOURCE_STATES st;
    u32 used_flip;   /* last guest flip that bound it (eviction) */
} MipChain;
static MipChain s_mipch[MIPCHAIN_MAX];
static int mip_chain_base(int c) { return s_mipch[c].lv[0]; }     /* the surface its largest level is copied from */
static u32 mip_chain_levels_of(int c) { return (c >= 0 && c < MIPCHAIN_MAX && s_mipch[c].res) ? s_mipch[c].levels : 0u; }

static int mip_chain_bind(const D3D12DrawRecord* dr, int u, int rt0)
{
    static int on = -1; if (on < 0) { const char* e = getenv("RT_MIPCHAIN"); on = !(e && e[0] == '0'); }
    const OffRT* r0 = &s_d3d.off_rt[rt0];
    const u32 mips = dr->tex[u].mips, pitch = dr->tex[u].pitch;
    if (!on || mips < 2 || !(dr->tex[u].fmt & 0x20u) || dr->tex[u].cube || dr->tex[u].vol || !pitch ||
        r0->w != dr->tex[u].w || r0->h != dr->tex[u].h || r0->s4 != 4u)
        return -1;
    int lv[13]; lv[0] = rt0;
    u32 off = r0->off, w = r0->w, h = r0->h, n = 1;
    for (; n < mips && n < 13 && (w > 1 || h > 1); n++) {
        off += pitch * h;
        if (w > 1) w >>= 1;
        if (h > 1) h >>= 1;
        const int s = off_rt_find(off);
        if (s < 0 || s_d3d.off_rt[s].w != w || s_d3d.off_rt[s].h != h || s_d3d.off_rt[s].dxgi != r0->dxgi) break;
        lv[n] = s;
    }
    if (n < 2) return -1;
    const u32 fc = cellGcm_flip_request_count();
    for (u32 k = 0; k < n; k++) s_d3d.off_rt[lv[k]].last_flip = fc;
    int c = -1, fr = -1;
    for (int i = 0; i < MIPCHAIN_MAX; i++) {
        const MipChain* m = &s_mipch[i];
        if (!m->res) { if (fr < 0) fr = i; continue; }
        if (m->off == r0->off && m->w == r0->w && m->h == r0->h && m->dxgi == r0->dxgi && m->levels == n) { c = i; break; }
    }
    if (c < 0 && fr < 0) {
        /* Full: NCAA 14's menus build dozens of mipmapped logo targets before the
         * stadium's crowd atlas is ever sampled. Reuse the chain bound longest ago,
         * never one bound this flip (a batch already recorded may sample it). */
        for (int i = 0; i < MIPCHAIN_MAX; i++)
            if (s_mipch[i].used_flip != fc && (fr < 0 || fc - s_mipch[i].used_flip > fc - s_mipch[fr].used_flip)) fr = i;
        if (fr < 0) return -1;
        res_retire(s_mipch[fr].res); s_mipch[fr].res = NULL;      /* an earlier frame in flight may still read it */
        s_srv_gen++;
    }
    if (c < 0) {
        MipChain* m = &s_mipch[fr];
        D3D12_RESOURCE_DESC td; r0->res->lpVtbl->GetDesc(r0->res, &td);
        td.MipLevels = (UINT16)n; td.Flags = D3D12_RESOURCE_FLAG_NONE;
        D3D12_HEAP_PROPERTIES hp = {0}; hp.Type = D3D12_HEAP_TYPE_DEFAULT;
        if (FAILED(s_d3d.device->lpVtbl->CreateCommittedResource(s_d3d.device, &hp, D3D12_HEAP_FLAG_NONE, &td,
                D3D12_RESOURCE_STATE_COPY_DEST, NULL, &IID_ID3D12Resource, (void**)&m->res)))
            { m->res = NULL; return -1; }
        m->off = r0->off; m->w = r0->w; m->h = r0->h; m->dxgi = r0->dxgi; m->levels = n;
        m->st = D3D12_RESOURCE_STATE_COPY_DEST; m->seq = 0;
        memset(m->lvres, 0, sizeof m->lvres);
        c = fr;
        { static int nl = 0; if (PS3_LOG_FIRST(nl, 64))
            fprintf(stderr, "[MIPCHAIN] 0x%08X %ux%u pitch=%u: %u of %u levels are render targets%c",
                    r0->off, r0->w, r0->h, pitch, n, mips, 10); }
    }
    memcpy(s_mipch[c].lv, lv, sizeof(int) * n);
    s_mipch[c].used_flip = fc;
    return c;
}

/* In the command list, before a draw that samples chain c. */
static void mip_chain_refresh(int c)
{
    MipChain* m = &s_mipch[c];
    int need = 0;
    for (u32 k = 0; k < m->levels; k++) {
        const int s = m->lv[k];
        if (s_d3d.off_rt[s].res != m->lvres[k] || s_rt_wseq[s] > m->seq) need = 1;
    }
    BT_USE(MAX_OFF_RTS + MAX_OFF_DS + c, need ? BT_WHOLE : BT_OLD);
    if (!need) return;
    for (u32 k = 0; k < m->levels; k++) BT_USE(m->lv[k], BT_OLD);
    D3D12_RESOURCE_BARRIER b[14] = {{0}};
    D3D12_RESOURCE_STATES before[13];
    int nb = 0;
    for (u32 k = 0; k < m->levels; k++) {
        OffRT* r = &s_d3d.off_rt[m->lv[k]];
        before[k] = r->st;
        if (r->st == D3D12_RESOURCE_STATE_COPY_SOURCE) continue;
        b[nb].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; b[nb].Transition.pResource = r->res;
        b[nb].Transition.StateBefore = r->st; b[nb].Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
        b[nb].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES; nb++;
    }
    if (m->st != D3D12_RESOURCE_STATE_COPY_DEST) {
        b[nb].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; b[nb].Transition.pResource = m->res;
        b[nb].Transition.StateBefore = m->st; b[nb].Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;
        b[nb].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES; nb++;
    }
    if (nb) s_d3d.cmd_list->lpVtbl->ResourceBarrier(s_d3d.cmd_list, (UINT)nb, b);
    for (u32 k = 0; k < m->levels; k++) {
        D3D12_TEXTURE_COPY_LOCATION dst = {0}, src = {0};
        dst.pResource = m->res; dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; dst.SubresourceIndex = k;
        src.pResource = s_d3d.off_rt[m->lv[k]].res; src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        s_d3d.cmd_list->lpVtbl->CopyTextureRegion(s_d3d.cmd_list, &dst, 0, 0, 0, &src, NULL);
        m->lvres[k] = s_d3d.off_rt[m->lv[k]].res;
    }
    nb = 0;
    for (u32 k = 0; k < m->levels; k++) {
        if (before[k] == D3D12_RESOURCE_STATE_COPY_SOURCE) continue;
        b[nb].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; b[nb].Transition.pResource = s_d3d.off_rt[m->lv[k]].res;
        b[nb].Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE; b[nb].Transition.StateAfter = before[k];
        b[nb].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES; nb++;
    }
    b[nb].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; b[nb].Transition.pResource = m->res;
    b[nb].Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST; b[nb].Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    b[nb].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES; nb++;
    s_d3d.cmd_list->lpVtbl->ResourceBarrier(s_d3d.cmd_list, (UINT)nb, b);
    m->st = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    m->seq = s_rt_wseq_now;
}

/* The component mapping for an offscreen target sampled as an A8R8G8B8
 * texture: the unit's remap (TEXTURE_CONTROL1), as for a guest texture.
 * Binding the identity instead lost NCAA 14's depth read: it samples its
 * D24S8 depth buffer as ARGB8 (depth bytes in A,R,G; stencil in B) with remap
 * 0xAA93, which rotates them into .rgb for the decode. Unremapped it decoded
 * (mid, low, stencil) bytes, every pixel tested as shadowed, and the field
 * lost its sunlight. RT_REMAP=0 binds the identity again. */
static u32 rsx_remap_to_d3d(u32 c1, u32 basef);
static UINT rt_srv_mapping(u32 dxgi, u32 fmt, u32 ctrl1)
{
    static int on = -1; if (on < 0) { const char* e = getenv("RT_REMAP"); on = !(e && e[0] == '0'); }
    if (!on || dxgi != (u32)DXGI_FORMAT_R8G8B8A8_UNORM || (fmt & 0x9Fu) != 0x85u)
        return D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    /* rsx_remap_to_d3d maps onto a guest texture's resource layout; a render
     * target holds logical R,G,B,A in place. Express the unit's remap relative
     * to the identity remap's mapping: a source slot that the identity sends to
     * logical lane j is lane j of the target. Constant codes (4/5) are kept. */
    if ((ctrl1 & 0xFFFFu) == 0xAAE4u) return D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    const u32 id = rsx_remap_to_d3d(0xAAE4u, 0x85u);
    const u32 m  = rsx_remap_to_d3d(ctrl1, 0x85u);
    u32 r = 1u << 12;
    for (int k = 0; k < 4; k++) {
        u32 v = (m >> (3 * k)) & 7u;
        if (v < 4u) {
            u32 lane = v;
            for (int j = 0; j < 4; j++) if (((id >> (3 * j)) & 7u) == v) { lane = (u32)j; break; }
            v = lane;
        }
        r |= v << (3 * k);
    }
    return (UINT)r;
}

static int off_ds_find(u32 off)
{
    if (!off) return -1;
    for (int i = 0; i < MAX_OFF_DS; i++)
        if (s_d3d.off_ds[i].res && s_d3d.off_ds[i].off == off) return i;
    return -1;
}
/* The same for passes of one scale. NCAA 14 draws 1280x720 and 640x640 passes on one depth surface, each clearing it
 * first: with RSX_SCALE the first is enlarged and the second is not, and they have a surface each. */
static int off_ds_find_at(u32 off, u32 s4)
{
    if (!gx_scaled()) return off_ds_find(off);
    for (int i = 0; off && i < MAX_OFF_DS; i++)
        if (s_d3d.off_ds[i].res && s_d3d.off_ds[i].off == off && s_d3d.off_ds[i].s4 == s4) return i;
    return -1;
}
/* The depth surface a texture unit reads. */
static int ds_for_texture(const D3D12DrawRecord* dr, int u)
{
    const int i = off_ds_find_at(dr->tex[u].raw, gx_scale_of(dr->tex[u].w, dr->tex[u].h, 1));
    return i >= 0 || !gx_scaled() ? i : off_ds_find(dr->tex[u].raw);
}

static D3D12_CPU_DESCRIPTOR_HANDLE off_ds_dsv(int i)
{
    D3D12_CPU_DESCRIPTOR_HANDLE h;
    s_d3d.ds_heap->lpVtbl->GetCPUDescriptorHandleForHeapStart(s_d3d.ds_heap, &h);
    h.ptr += (u64)i * s_d3d.device->lpVtbl->GetDescriptorHandleIncrementSize(
        s_d3d.device, D3D12_DESCRIPTOR_HEAP_TYPE_DSV);
    return h;
}

static void off_ds_transition(int i, D3D12_RESOURCE_STATES to)
{
    OffDS* z = &s_d3d.off_ds[i];
    BT_USE(MAX_OFF_RTS + i, to == D3D12_RESOURCE_STATE_DEPTH_WRITE ? BT_BIND : BT_OLD);
    if (z->st == to) return;
    D3D12_RESOURCE_BARRIER br = {0};
    br.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    br.Transition.pResource   = z->res;
    br.Transition.StateBefore = z->st;
    br.Transition.StateAfter  = to;
    br.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    s_d3d.cmd_list->lpVtbl->ResourceBarrier(s_d3d.cmd_list, 1, &br);
    z->st = to;
}

/* The depth surface at this zeta offset, made on first use at the size of the
 * pass that binds it. A larger pass on the same offset grows it (contents
 * lost); a smaller one uses it as it is, so passes of two sizes sharing one
 * depth surface do not recreate it every frame. With the pool full, an entry
 * no pass bound this frame makes way. */
static int off_ds_get(u32 off, u32 w, u32 h, u32 s4)
{
    if (!off || !w || !h) return off_ds_find(off);
    int i = off_ds_find_at(off, s4);
    if (i >= 0) {
        OffDS* z = &s_d3d.off_ds[i];
        z->last_frame = s_d3d.frame_count;
        if (w <= z->w && h <= z->h) return i;
        if (z->w > w) w = z->w;
        if (z->h > h) h = z->h;
    } else {
        for (i = 0; i < OFF_DS_USED && s_d3d.off_ds[i].res; i++) {}
        if (i >= OFF_DS_USED) {
            for (i = 0; i < OFF_DS_USED && s_d3d.off_ds[i].last_frame == s_d3d.frame_count; i++) {}
            if (i >= OFF_DS_USED) return -1;
        }
    }
    if (s_d3d.off_ds[i].res) {
        /* An earlier frame may still reference it (see off_rt_get). */
        wait_for_gpu();
        s_d3d.off_ds[i].res->lpVtbl->Release(s_d3d.off_ds[i].res);
        s_d3d.off_ds[i].res = NULL;
        s_srv_gen++;
    }
    if (!s_d3d.ds_heap) {
        D3D12_DESCRIPTOR_HEAP_DESC hd = {0};
        hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
        hd.NumDescriptors = MAX_OFF_DS;
        if (FAILED(s_d3d.device->lpVtbl->CreateDescriptorHeap(
                s_d3d.device, &hd, &IID_ID3D12DescriptorHeap, (void**)&s_d3d.ds_heap)))
            return -1;
    }
    D3D12_HEAP_PROPERTIES hp = {0}; hp.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC td = {0};
    td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    td.Width = gx_len_x(w, s4); td.Height = gx_len(h, s4); td.DepthOrArraySize = 1; td.MipLevels = 1;
    td.Format = DXGI_FORMAT_R24G8_TYPELESS; td.SampleDesc.Count = 1;
    td.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
    D3D12_CLEAR_VALUE cv = {0};
    cv.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
    cv.DepthStencil.Depth = 1.0f;
    OffDS* z = &s_d3d.off_ds[i];
    if (FAILED(s_d3d.device->lpVtbl->CreateCommittedResource(
            s_d3d.device, &hp, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_DEPTH_WRITE, &cv,
            &IID_ID3D12Resource, (void**)&z->res)))
        return -1;
    z->off = off; z->w = w; z->h = h; z->s4 = s4;
    z->st = D3D12_RESOURCE_STATE_DEPTH_WRITE;
    z->cleared = 0; z->gen = 0; z->conv_gen = 0xFFFFFFFFu; BT_USE(MAX_OFF_RTS + i, BT_NEW);
    z->last_frame = s_d3d.frame_count;
    D3D12_DEPTH_STENCIL_VIEW_DESC dv = {0};
    dv.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
    dv.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
    rec_sync(); s_d3d.device->lpVtbl->CreateDepthStencilView(s_d3d.device, z->res, &dv, off_ds_dsv(i));
    D3D12_SHADER_RESOURCE_VIEW_DESC sv = {0};
    sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    sv.Texture2D.MipLevels = 1;
    D3D12_CPU_DESCRIPTOR_HANDLE sh;
    s_d3d.srv_heap->lpVtbl->GetCPUDescriptorHandleForHeapStart(s_d3d.srv_heap, &sh);
    sh.ptr += (u64)(DS_SRV_BASE + i * 2) * s_d3d.srv_inc;
    sv.Format = DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
    s_d3d.device->lpVtbl->CreateShaderResourceView(s_d3d.device, z->res, &sv, sh);
    sh.ptr += s_d3d.srv_inc;
    sv.Format = DXGI_FORMAT_X24_TYPELESS_G8_UINT;
    sv.Texture2D.PlaneSlice = 1;
    s_d3d.device->lpVtbl->CreateShaderResourceView(s_d3d.device, z->res, &sv, sh);
    return i;
}

/* Pipeline for the colour copy of a depth surface: what a guest sampling the
 * surface as A8R8G8B8 reads. The D24S8 word sits big-endian in memory, depth in
 * the top 24 bits, so the bytes are A = depth[23:16], R = depth[15:8],
 * G = depth[7:0], B = stencil. */
static int dsconv_init(void)
{
    if (s_d3d.dsconv_pso) return 1;
    static int failed = 0;
    if (failed) return 0;
    failed = 1;
    static const char vs[] =
        "float4 main(uint id : SV_VertexID) : SV_Position {\n"
        "    float2 p = float2((id << 1) & 2, id & 2);\n"
        "    return float4(p * float2(2, -2) + float2(-1, 1), 0, 1);\n"
        "}\n";
    static const char ps[] =
        "Texture2D<float> dz : register(t0);\n"
        "Texture2D<uint2> dst : register(t1);\n"
        "float4 main(float4 pos : SV_Position) : SV_Target {\n"
        "    int3 p = int3(pos.xy, 0);\n"
        "    uint d = (uint)round(saturate(dz.Load(p)) * 16777215.0);\n"
        "    uint s = dst.Load(p).y;\n"
        "    return float4((d >> 8) & 255u, d & 255u, s & 255u, d >> 16) / 255.0;\n"
        "}\n";
    ID3DBlob *vb = NULL, *pb = NULL, *err = NULL;
    if (FAILED(D3DCompile(vs, sizeof vs - 1, "dsconv_vs", NULL, NULL, "main", "vs_5_0", 0, 0, &vb, &err)) ||
        FAILED(D3DCompile(ps, sizeof ps - 1, "dsconv_ps", NULL, NULL, "main", "ps_5_0", 0, 0, &pb, &err))) {
        printf("[D3D12] depth copy shader: %s%c", err ? (const char*)err->lpVtbl->GetBufferPointer(err) : "?", 10);
        return 0;
    }
    D3D12_DESCRIPTOR_RANGE rg = {0};
    rg.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    rg.NumDescriptors = 2;
    D3D12_ROOT_PARAMETER rp = {0};
    rp.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    rp.DescriptorTable.NumDescriptorRanges = 1;
    rp.DescriptorTable.pDescriptorRanges = &rg;
    rp.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    D3D12_ROOT_SIGNATURE_DESC rd = {0};
    rd.NumParameters = 1; rd.pParameters = &rp;
    ID3DBlob* sig = NULL;
    if (FAILED(D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1, &sig, &err)) ||
        FAILED(s_d3d.device->lpVtbl->CreateRootSignature(s_d3d.device, 0, sig->lpVtbl->GetBufferPointer(sig),
               sig->lpVtbl->GetBufferSize(sig), &IID_ID3D12RootSignature, (void**)&s_d3d.dsconv_rs)))
        return 0;
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pd = {0};
    pd.pRootSignature = s_d3d.dsconv_rs;
    pd.VS.pShaderBytecode = vb->lpVtbl->GetBufferPointer(vb);
    pd.VS.BytecodeLength  = vb->lpVtbl->GetBufferSize(vb);
    pd.PS.pShaderBytecode = pb->lpVtbl->GetBufferPointer(pb);
    pd.PS.BytecodeLength  = pb->lpVtbl->GetBufferSize(pb);
    pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    pd.RasterizerState.DepthClipEnable = TRUE;
    pd.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    pd.SampleMask = UINT_MAX;
    pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pd.NumRenderTargets = 1;
    pd.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
    pd.SampleDesc.Count = 1;
    if (FAILED(s_d3d.device->lpVtbl->CreateGraphicsPipelineState(
            s_d3d.device, &pd, &IID_ID3D12PipelineState, (void**)&s_d3d.dsconv_pso)))
        return 0;
    failed = 0;
    return 1;
}

/* Refresh the colour copy (offscreen RT `rt`) of depth surface `i`. Leaves
 * the guest path's root signature, heaps and targets unbound. */
static void ds_convert(int i, int rt)
{
    if (rt < 0 || !dsconv_init()) return;
    ID3D12GraphicsCommandList* cl = s_d3d.cmd_list;
    OffRT* r = &s_d3d.off_rt[rt];
    off_ds_transition(i, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    off_rt_transition(rt, D3D12_RESOURCE_STATE_RENDER_TARGET);
    D3D12_CPU_DESCRIPTOR_HANDLE rh = off_rt_rtv(rt);
    cl->lpVtbl->OMSetRenderTargets(cl, 1, &rh, FALSE, NULL);
    D3D12_VIEWPORT vp = {0, 0, (float)rt_hw(r), (float)rt_hh(r), 0.0f, 1.0f};
    D3D12_RECT sc = {0, 0, (LONG)rt_hw(r), (LONG)rt_hh(r)};
    cl->lpVtbl->RSSetViewports(cl, 1, &vp);
    cl->lpVtbl->RSSetScissorRects(cl, 1, &sc);
    cl->lpVtbl->SetGraphicsRootSignature(cl, s_d3d.dsconv_rs);
    cl->lpVtbl->SetPipelineState(cl, s_d3d.dsconv_pso);
    ID3D12DescriptorHeap* hp[] = { s_d3d.srv_heap };
    cl->lpVtbl->SetDescriptorHeaps(cl, 1, hp);
    D3D12_GPU_DESCRIPTOR_HANDLE gh;
    s_d3d.srv_heap->lpVtbl->GetGPUDescriptorHandleForHeapStart(s_d3d.srv_heap, &gh);
    gh.ptr += (u64)(DS_SRV_BASE + i * 2) * s_d3d.srv_inc;
    cl->lpVtbl->SetGraphicsRootDescriptorTable(cl, 0, gh);
    cl->lpVtbl->IASetPrimitiveTopology(cl, D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    cl->lpVtbl->DrawInstanced(cl, 3, 1, 0, 0);
    off_ds_transition(i, D3D12_RESOURCE_STATE_DEPTH_WRITE);
    s_d3d.off_ds[i].conv_gen = s_d3d.off_ds[i].gen;
}

/* Set by the present entry point: 1 = this batch ends with a swapchain
 * Present, 0 = execute the recorded draws only. An OFFSCREEN-only batch (a
 * render-to-texture pass) must still run -- it is what fills the texture a
 * later batch samples -- but presenting it would show a half-built frame. */
static int s_present_this_frame = 1;

/* Resolve a DRAW_*_TEX value: a hex raw offset, or the literal "duck" for the
 * content-identified duck texture. */
static u32 draw_filter_tex(const char* e)
{
    if (!e) return 0;
    if (e[0] == 'd' && e[1] == 'u') return s_duck_raw;
    return (u32)strtoul(e, NULL, 16);
}

/* Copy the current backbuffer into s_screen_copy. Called mid-frame the moment
 * the reduced-viewport passes finish -- this title renders its reflection into
 * the TOP-LEFT REGION of the render target and the main scene then overwrites
 * it, so a snapshot taken at end of frame contains the scene, not the
 * reflection. Also called at end of frame as a fallback for frames with no
 * reduced-viewport pass. */
static void screen_copy_capture(u32 fi)
{
    static int en = -1;
    if (en < 0) { const char* e = getenv("SCREEN_AS_TEX"); en = e ? atoi(e) : 1; }
    if (!en || !s_d3d.device) return;
            if (!s_screen_copy) {
                D3D12_HEAP_PROPERTIES hp = {0}; hp.Type = D3D12_HEAP_TYPE_DEFAULT;
                D3D12_RESOURCE_DESC td = {0};
                td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
                td.Width = s_d3d.hw; td.Height = s_d3d.hh;
                td.DepthOrArraySize = 1; td.MipLevels = 1;
                td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.SampleDesc.Count = 1;
                td.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
                if (FAILED(s_d3d.device->lpVtbl->CreateCommittedResource(
                        s_d3d.device, &hp, D3D12_HEAP_FLAG_NONE, &td,
                        D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, NULL,
                        &IID_ID3D12Resource, (void**)&s_screen_copy)))
                    s_screen_copy = NULL;
            }
            if (s_screen_copy) {
                BT_USE(BT_SCREEN, BT_WHOLE); s_screen_seq++;
                D3D12_RESOURCE_BARRIER bb[2] = {0};
                bb[0].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
                bb[0].Transition.pResource   = s_d3d.render_targets[fi];
                bb[0].Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
                bb[0].Transition.StateAfter  = D3D12_RESOURCE_STATE_COPY_SOURCE;
                bb[0].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
                bb[1] = bb[0];
                bb[1].Transition.pResource   = s_screen_copy;
                bb[1].Transition.StateBefore = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
                bb[1].Transition.StateAfter  = D3D12_RESOURCE_STATE_COPY_DEST;
                s_d3d.cmd_list->lpVtbl->ResourceBarrier(s_d3d.cmd_list, 2, bb);

                s_d3d.cmd_list->lpVtbl->CopyResource(s_d3d.cmd_list,
                    s_screen_copy, s_d3d.render_targets[fi]);

                bb[0].Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
                bb[0].Transition.StateAfter  = D3D12_RESOURCE_STATE_RENDER_TARGET;
                bb[1].Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
                bb[1].Transition.StateAfter  = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
                s_d3d.cmd_list->lpVtbl->ResourceBarrier(s_d3d.cmd_list, 2, bb);

                /* SCREENCOPY_DUMP=1: stage the captured image into the readback
                 * buffer so it can be written out and LOOKED AT. Claiming a
                 * capture happened is not the same as showing what is in it. */
                { static int sd = -1;
                  if (sd < 0) { const char* e = getenv("SCREENCOPY_DUMP"); sd = e ? atoi(e) : 0; }
                  if (sd && s_d3d.readback_buf && !s_out.on) {
                      D3D12_RESOURCE_BARRIER t = {0};
                      t.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
                      t.Transition.pResource   = s_screen_copy;
                      t.Transition.StateBefore = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
                      t.Transition.StateAfter  = D3D12_RESOURCE_STATE_COPY_SOURCE;
                      t.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
                      s_d3d.cmd_list->lpVtbl->ResourceBarrier(s_d3d.cmd_list, 1, &t);

                      D3D12_TEXTURE_COPY_LOCATION cd = {0}, cs = {0};
                      cd.pResource = s_d3d.readback_buf;
                      cd.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                      cd.PlacedFootprint.Footprint.Format   = DXGI_FORMAT_R8G8B8A8_UNORM;
                      cd.PlacedFootprint.Footprint.Width    = s_d3d.width;
                      cd.PlacedFootprint.Footprint.Height   = s_d3d.height;
                      cd.PlacedFootprint.Footprint.Depth    = 1;
                      cd.PlacedFootprint.Footprint.RowPitch = s_d3d.readback_pitch;
                      cs.pResource = s_screen_copy;
                      cs.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                      s_d3d.cmd_list->lpVtbl->CopyTextureRegion(s_d3d.cmd_list, &cd, 0, 0, 0, &cs, NULL);

                      t.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
                      t.Transition.StateAfter  = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
                      s_d3d.cmd_list->lpVtbl->ResourceBarrier(s_d3d.cmd_list, 1, &t);
                      s_sc_dump_pending = 1;
                  } }
            }

}

/* rsx_topology -> D3D_PRIMITIVE_TOPOLOGY. Spelled out rather than relying on
 * the two enums happening to agree: the draw record carries the neutral value
 * so a second backend can read it, and this is the one place it becomes a D3D
 * one. */
static D3D12_PRIMITIVE_TOPOLOGY topo_to_d3d(u32 t)
{
    switch (t) {
    case RSX_TOPOLOGY_POINTS:         return D3D_PRIMITIVE_TOPOLOGY_POINTLIST;
    case RSX_TOPOLOGY_LINES:          return D3D_PRIMITIVE_TOPOLOGY_LINELIST;
    case RSX_TOPOLOGY_LINE_STRIP:     return D3D_PRIMITIVE_TOPOLOGY_LINESTRIP;
    case RSX_TOPOLOGY_TRIANGLE_STRIP: return D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP;
    case RSX_TOPOLOGY_TRIANGLES:      return D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
    default:                          return D3D_PRIMITIVE_TOPOLOGY_UNDEFINED;
    }
}

/* GCM_GUEST_FB=<off>,<w>,<h>,<pitch> -- present the guest display buffer.
 *
 * A title that composites its final image with the RSX 2D engine assembles it
 * in GUEST memory: nv3089_blit is a CPU copy and never touches D3D12, and the
 * draw pass below only runs when a recorded draw targets the display surface,
 * which for such a title never happens. The frame is finished, in the wrong
 * memory, and the swapchain shows only the clear. Copy it across.
 *
 * Off unless the offset and geometry are given, so nothing else changes. */
/* GPU-side composite of an offscreen RT onto the backbuffer.
 *
 * A title that finishes its frame with the RSX 2D engine blits a rendered
 * surface into the display buffer. That surface lives in guest RAM, which the
 * D3D12 path never writes -- the scene is on the GPU -- so the CPU copy in
 * nv3089_blit faithfully moves zeros. The backend already holds the same
 * surface as a texture, so do the composite here instead. Triggered from
 * cellGcmSys under GCM_COMPOSITE_RT. */
static u32 s_composite_src = 0;
static int s_last_drawn_slot = -1;
static u32 s_last_drawn_off  = 0;

void rsx_d3d12_composite_from_offscreen(u32 raw_off) { s_composite_src = raw_off; }

static void composite_present(u32 fi)
{
    u32 want = s_composite_src;
    s_composite_src = 0;
    if (!want) return;
    /* want == 2 means "whatever this frame's draws targeted" -- the one thing
     * guaranteed to hold geometry, and immune to the offset collision above. */
    int i;
    if (want == 2u) { i = s_last_drawn_slot; want = s_last_drawn_off; }
    else            { i = off_rt_find(want); }
    if (i < 0 || !s_d3d.off_rt[i].res) return;
    OffRT* r = &s_d3d.off_rt[i];
    /* Same-format copy only; a half-float source would need a converting draw. */
    if (r->dxgi != DXGI_FORMAT_R8G8B8A8_UNORM) {
        static int w1 = 0;
        if (PS3_LOG_FIRST(w1, 2))
            fprintf(stderr, "[COMPOSITE] RT 0x%08X is dxgi=%u, not R8G8B8A8 -- needs a draw%c",
                    want, r->dxgi, 10);
        return;
    }
    u32 cw = r->w < s_d3d.width  ? r->w : s_d3d.width;
    u32 ch = r->h < s_d3d.height ? r->h : s_d3d.height;
    if (!cw || !ch) return;
    if (gx_shown() != 4u) {             /* two scales, or fractions of a texel: draw it */
        D3D12_CPU_DESCRIPTOR_HANDLE rv;
        const D3D12_RESOURCE_STATES was = r->st;
        const D3D12_RECT from = gx_rect(0, 0, gx_len_x(cw, r->s4), gx_len(ch, r->s4));
        s_d3d.rtv_heap->lpVtbl->GetCPUDescriptorHandleForHeapStart(s_d3d.rtv_heap, &rv);
        rv.ptr += (SIZE_T)fi * s_d3d.rtv_descriptor_size;
        off_rt_transition(i, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        gx_pass(s_d3d.cmd_list, r->s4 == gx_shown() ? GX_POINT : GX_LINEAR, rv, DXGI_FORMAT_R8G8B8A8_UNORM,
                gx_rect(0, 0, gx_len_x(cw, gx_shown()), gx_len(ch, gx_shown())), r->res, &from, NULL, 0);
        off_rt_transition(i, was);
        return;
    }
    { static int n = 0;
      if (PS3_LOG_FIRST(n, 3)) fprintf(stderr, "[COMPOSITE] RT 0x%08X %ux%u -> backbuffer%c",
                           want, cw, ch, 10); }

    D3D12_RESOURCE_BARRIER b[2] = {0};
    b[0].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b[0].Transition.pResource   = r->res;
    b[0].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b[0].Transition.StateBefore = r->st;
    b[0].Transition.StateAfter  = D3D12_RESOURCE_STATE_COPY_SOURCE;
    b[1] = b[0];
    b[1].Transition.pResource   = s_d3d.render_targets[fi];
    b[1].Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
    b[1].Transition.StateAfter  = D3D12_RESOURCE_STATE_COPY_DEST;
    s_d3d.cmd_list->lpVtbl->ResourceBarrier(s_d3d.cmd_list, 2, b);

    D3D12_TEXTURE_COPY_LOCATION dl = {0}, sl = {0};
    dl.pResource = s_d3d.render_targets[fi];
    dl.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; dl.SubresourceIndex = 0;
    sl.pResource = r->res;
    sl.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; sl.SubresourceIndex = 0;
    D3D12_BOX box = {0};
    box.left = 0; box.top = 0; box.front = 0;
    box.right = cw; box.bottom = ch; box.back = 1;
    s_d3d.cmd_list->lpVtbl->CopyTextureRegion(s_d3d.cmd_list, &dl, 0, 0, 0, &sl, &box);

    b[0].Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
    b[0].Transition.StateAfter  = r->st;
    b[1].Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
    b[1].Transition.StateAfter  = D3D12_RESOURCE_STATE_RENDER_TARGET;
    s_d3d.cmd_list->lpVtbl->ResourceBarrier(s_d3d.cmd_list, 2, b);
}


static void guest_fb_present(u32 fi)
{
    static int inited = 0;
    static u32 off, gw, gh, gpitch, up_pitch;
    static ID3D12Resource* up = NULL;
    if (!inited) {
        inited = 1;
        const char* e = getenv("GCM_GUEST_FB");
        unsigned a = 0, b = 0, c = 0, d = 0;
        if (!e || sscanf(e, "%i,%u,%u,%u", &a, &b, &c, &d) != 4 || !b || !c) return;
        off = a; gw = b; gh = c; gpitch = d;
        up_pitch = (gw * 4u + 255u) & ~255u;      /* D3D12 wants 256-byte rows */
        D3D12_HEAP_PROPERTIES hp = {0}; hp.Type = D3D12_HEAP_TYPE_UPLOAD;
        D3D12_RESOURCE_DESC bd = {0};
        bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        bd.Width  = (u64)up_pitch * gh; bd.Height = 1;
        bd.DepthOrArraySize = 1; bd.MipLevels = 1;
        bd.Format = DXGI_FORMAT_UNKNOWN; bd.SampleDesc.Count = 1;
        bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if (FAILED(s_d3d.device->lpVtbl->CreateCommittedResource(
                s_d3d.device, &hp, D3D12_HEAP_FLAG_NONE, &bd,
                D3D12_RESOURCE_STATE_GENERIC_READ, NULL,
                &IID_ID3D12Resource, (void**)&up)))
            up = NULL;
        fprintf(stderr, "[GUESTFB] presenting guest 0x%08X %ux%u pitch %u -> backbuffer%c",
                off, gw, gh, gpitch, 10);
    }
    if (!up) return;
    { extern u8* vm_base;
      if (!vm_base) return;
      /* RSX local memory is mapped at guest 0xC0000000. */
      const u8* srow = vm_base + 0xC0000000u + off;
      void* m = NULL; D3D12_RANGE nr = {0, 0};
      if (gpu_overlap()) wait_for_gpu();      /* one buffer for every frame */
      if (FAILED(up->lpVtbl->Map(up, 0, &nr, &m)) || !m) return;
      for (u32 y = 0; y < gh; y++) {
          const u8* s = srow + (size_t)y * gpitch;
          u8* dp = (u8*)m + (size_t)y * up_pitch;
          for (u32 x = 0; x < gw; x++) {   /* guest B,G,R,A -> backbuffer R,G,B,A */
              dp[x*4+0] = s[x*4+2]; dp[x*4+1] = s[x*4+1];
              dp[x*4+2] = s[x*4+0]; dp[x*4+3] = 0xFF;
          }
      }
      D3D12_RANGE wr = {0, (SIZE_T)up_pitch * gh};
      up->lpVtbl->Unmap(up, 0, &wr); }

    if (gx_shown() != 4u) { gx_show_upload(fi, up, gw, gh, up_pitch); return; }
    D3D12_RESOURCE_BARRIER gb = {0};
    gb.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    gb.Transition.pResource   = s_d3d.render_targets[fi];
    gb.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    gb.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
    gb.Transition.StateAfter  = D3D12_RESOURCE_STATE_COPY_DEST;
    s_d3d.cmd_list->lpVtbl->ResourceBarrier(s_d3d.cmd_list, 1, &gb);

    D3D12_TEXTURE_COPY_LOCATION dl = {0}, sl = {0};
    dl.pResource = s_d3d.render_targets[fi];
    dl.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; dl.SubresourceIndex = 0;
    sl.pResource = up; sl.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    sl.PlacedFootprint.Offset = 0;
    sl.PlacedFootprint.Footprint.Format   = DXGI_FORMAT_R8G8B8A8_UNORM;
    sl.PlacedFootprint.Footprint.Width    = gw;
    sl.PlacedFootprint.Footprint.Height   = gh;
    sl.PlacedFootprint.Footprint.Depth    = 1;
    sl.PlacedFootprint.Footprint.RowPitch = up_pitch;
    s_d3d.cmd_list->lpVtbl->CopyTextureRegion(s_d3d.cmd_list, &dl, 0, 0, 0, &sl, NULL);

    gb.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
    gb.Transition.StateAfter  = D3D12_RESOURCE_STATE_RENDER_TARGET;
    s_d3d.cmd_list->lpVtbl->ResourceBarrier(s_d3d.cmd_list, 1, &gb);
}

/* SCANOUT_FB=0 disables. Automatic CPU-blit scanout fallback: when the frame
 * recorded no RSX work at all (s_dbg_last_draws == 0) but the flip names a
 * registered VRAM display buffer, the title renders on the CPU and writes its
 * display buffer straight into guest VRAM (TanakaDOOM-cGcm: software 320x200
 * renderer, zero RSX commands, ever). The normal path presents a never-rendered
 * surface = black. Copy the guest bytes to the backbuffer instead,
 * A,R,G,B -> R,G,B,A (the guest is big-endian; its 32-bit pixels land as
 * A,R,G,B bytes -- verified against RPCS3 on TanakaDOOM: byte-as-is reads
 * alpha as red, R/B swap reads blue as red). Skipped when
 * GCM_GUEST_FB is set (that debug path pins its own fixed offset). */
static void scanout_auto_present(u32 fi)
{
    static int on = -1;
    if (on < 0) {
        const char* e = getenv("SCANOUT_FB");
        on = !(e && e[0] == '0') && !getenv("GCM_GUEST_FB");
    }
    if (!on || s_dbg_last_draws != 0) return;
    /* The display-buffer registry that matters is cellGcmSys's own: the
     * ticker-driven backend path never brings the draw engine up, so the
     * engine's table stays empty. cellGcm tracks the buffer the current flip
     * names (updated on every SetFlip path). */
    extern int cellGcm_current_scanout(u32*, u32*, u32*, u32*);
    u32 off = 0, gpitch = 0, gw = 0, gh = 0;
    const int got = cellGcm_current_scanout(&off, &gpitch, &gw, &gh);
    { static int dbg = -1;
      if (dbg < 0) dbg = getenv("SCANOUT_FB_DBG") ? 1 : 0;
      if (dbg) { static int n = 0;
                 if (n < 12) { n++;
                     fprintf(stderr, "[scanout-fb] last_draws=%u got=%d "
                                     "off=0x%X pitch=%u %ux%u\n",
                             s_dbg_last_draws, got, off, gpitch, gw, gh); } } }
    if (!got || !gpitch || !gw || !gh)
        return;
    extern u8* vm_base;
    if (!vm_base) return;
    const u32 up_pitch = (gw * 4u + 255u) & ~255u;   /* 256-byte rows */
    static ID3D12Resource* up = NULL;
    static u32 up_w = 0, up_h = 0;
    if (!up || up_w != gw || up_h != gh) {
        if (up) { wait_for_gpu(); up->lpVtbl->Release(up); up = NULL; }
        D3D12_HEAP_PROPERTIES hp = {0}; hp.Type = D3D12_HEAP_TYPE_UPLOAD;
        D3D12_RESOURCE_DESC bd = {0};
        bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        bd.Width  = (u64)up_pitch * gh; bd.Height = 1;
        bd.DepthOrArraySize = 1; bd.MipLevels = 1;
        bd.Format = DXGI_FORMAT_UNKNOWN; bd.SampleDesc.Count = 1;
        bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if (FAILED(s_d3d.device->lpVtbl->CreateCommittedResource(
                s_d3d.device, &hp, D3D12_HEAP_FLAG_NONE, &bd,
                D3D12_RESOURCE_STATE_GENERIC_READ, NULL,
                &IID_ID3D12Resource, (void**)&up)))
            return;
        up_w = gw; up_h = gh;
    }
    /* RSX local memory is mapped at guest 0xC0000000. The guest is a
     * big-endian PPC title: its 32-bit pixels land as A,R,G,B bytes, so
     * route R,G,B to the backbuffer and force alpha (verified against
     * RPCS3: byte-as-is copy reads alpha as red; a R/B swap reads blue
     * as red -- TanakaDOOM title screen). */
    { const u8* srow = vm_base + 0xC0000000u + off;
      void* m = NULL; D3D12_RANGE nr = {0, 0};
      if (gpu_overlap()) wait_for_gpu();      /* one buffer for every frame */
      if (FAILED(up->lpVtbl->Map(up, 0, &nr, &m)) || !m) return;
      for (u32 y = 0; y < gh; y++) {
          const u8* s = srow + (size_t)y * gpitch;
          u8* dp = (u8*)m + (size_t)y * up_pitch;
          for (u32 x = 0; x < gw; x++) {
              dp[x*4+0] = s[x*4+1];
              dp[x*4+1] = s[x*4+2];
              dp[x*4+2] = s[x*4+3];
              dp[x*4+3] = 0xFF;
          }
      }
      D3D12_RANGE wr = {0, (SIZE_T)up_pitch * gh};
      up->lpVtbl->Unmap(up, 0, &wr); }

    if (gx_shown() != 4u) { gx_show_upload(fi, up, gw, gh, up_pitch); return; }
    D3D12_RESOURCE_BARRIER gb = {0};
    gb.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    gb.Transition.pResource   = s_d3d.render_targets[fi];
    gb.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    gb.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
    gb.Transition.StateAfter  = D3D12_RESOURCE_STATE_COPY_DEST;
    s_d3d.cmd_list->lpVtbl->ResourceBarrier(s_d3d.cmd_list, 1, &gb);

    D3D12_TEXTURE_COPY_LOCATION dl = {0}, sl = {0};
    dl.pResource = s_d3d.render_targets[fi];
    dl.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; dl.SubresourceIndex = 0;
    sl.pResource = up; sl.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    sl.PlacedFootprint.Offset = 0;
    sl.PlacedFootprint.Footprint.Format   = DXGI_FORMAT_R8G8B8A8_UNORM;
    sl.PlacedFootprint.Footprint.Width    = gw;
    sl.PlacedFootprint.Footprint.Height   = gh;
    sl.PlacedFootprint.Footprint.Depth    = 1;
    sl.PlacedFootprint.Footprint.RowPitch = up_pitch;
    s_d3d.cmd_list->lpVtbl->CopyTextureRegion(s_d3d.cmd_list, &dl, 0, 0, 0, &sl, NULL);

    gb.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
    gb.Transition.StateAfter  = D3D12_RESOURCE_STATE_RENDER_TARGET;
    s_d3d.cmd_list->lpVtbl->ResourceBarrier(s_d3d.cmd_list, 1, &gb);
}

/* NCAA_DISPLAY_CMASK=1 (experiment): a draw to the display recorded with colour
 * mask 0 writes all channels. NCAA 14's in-game final composite (fp 0x0CF5FC01,
 * sampling the HUD 0x0E560000 and the tone-mapped scene) arrives with mask 0,
 * and the screen stays black. */
static u32 dr_cmask(const D3D12DrawRecord* dr)
{
    static int on = -1; if (on < 0) on = getenv("NCAA_DISPLAY_CMASK") ? 1 : 0;
    if (on && dr->rt_off == 0 && dr->cmask == 0) return 0xF;
    return dr->cmask;
}

/* Resolve slots at playback, after this batch's targets have been allocated.
 * Copy at the FIFO draw boundary, on the same queue as producer and reader. */
typedef struct { u32 at, src, sp, dst, dp, w, h; } PendingBlit;
static PendingBlit pending_blits[MAX_DRAWS];
static u32 blit_count;
/* The cached target whose pixels are what guest memory holds for a w x h rectangle
 * at raw/pitch. The cache keeps a surface after the title has moved on and reused
 * its memory, so several can contain the rectangle: the one written last owns it.
 * Its pitch must match too, or the rectangle is not made of that surface's rows.
 * (The highest base address used to win. NCAA 14 builds its field texture over the
 * frontend's old 1280x720 surfaces, so the middle of the field's second mip came
 * back as the pre-game menu: the dark rectangle at midfield.) */
static int rt_holding(u32 raw, u32 pitch, u32 w, u32 h, u32* x, u32* y)
{
    int slot = -1;
    for (int i = 0; i < MAX_OFF_RTS; i++) {
        const OffRT* r = &s_d3d.off_rt[i];
        if (!r->res || raw < r->off || r->dxgi != DXGI_FORMAT_R8G8B8A8_UNORM ||
            pitch != (r->pitch ? r->pitch : r->w * 4u)) continue;
        const u32 delta = raw - r->off, xx = (delta % pitch) / 4u, yy = delta / pitch;
        if ((delta & 3u) || xx + w > r->w || yy + h > r->h) continue;
        if (slot < 0 || s_rt_wseq[i] > s_rt_wseq[slot]) { slot = i; *x = xx; *y = yy; }
    }
    return slot;
}
void rsx_d3d12_blit_rt(u32 src_raw, u32 src_pitch, u32 dst_raw, u32 dst_pitch, u32 w, u32 h)
{
    static int on = -1;
    if (on < 0) { const char* e = getenv("RT_BLIT"); on = !(e && e[0] == '0'); }
    if (!on || !s_d3d.initialized || !w || !h) return;
    if (blit_count >= MAX_DRAWS) return;
    pending_blits[blit_count++] = (PendingBlit){s_d3d.draw_count, src_raw, src_pitch, dst_raw, dst_pitch, w, h};
    s_d3d.merge_prev_draw = 0;
}

static void record_blit(const PendingBlit* copy)
{
    const u32 src_raw = copy->src, dst_raw = copy->dst, src_pitch = copy->sp, dst_pitch = copy->dp;
    const u32 w = copy->w, h = copy->h;
    u32 sx, sy, dx, dy;
    const int s = rt_holding(src_raw, src_pitch, w, h, &sx, &sy);
    const int d = s >= 0 ? rt_holding(dst_raw, dst_pitch, w, h, &dx, &dy) : -1;
    { static int dbg = -1, nd = 0; if (dbg < 0) dbg = getenv("RT_BLIT_DBG") ? 1 : 0;
      if (dbg && PS3_LOG_FIRST(nd, 40)) fprintf(stderr, "[RTBLIT-DBG] src=0x%08X/%u dst=0x%08X/%u %ux%u -> rt %d, %d%c", src_raw, src_pitch, dst_raw, dst_pitch, w, h, s, d, 10); }
    if (s < 0 || d < 0 || s == d) return;
    const u32 s4 = s_d3d.off_rt[s].s4, d4 = s_d3d.off_rt[d].s4;
    const int via_low = s4 != 4u && d4 == 4u;       /* an enlarged surface into one that is not: its reduced copy */
    if (via_low) rt_low_refresh(s_d3d.cmd_list, s);
    const D3D12_RESOURCE_STATES ss = s_d3d.off_rt[s].st, ds = s_d3d.off_rt[d].st;
    /* (a wide surface: always, as its host pixels do not fall on the title's) */
    if (d4 != 4u && ((sx | sy | dx | dy | w | h) * d4 % 4u || s4 != d4 || (d4 & GX_WIDE))) {      /* the other way, or between host pixels */
        const D3D12_RECT from = gx_rect_of(sx, sy, w, h, s4);
        off_rt_transition(s, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        off_rt_transition(d, D3D12_RESOURCE_STATE_RENDER_TARGET);
        gx_pass(s_d3d.cmd_list, s4 == d4 ? GX_POINT : GX_LINEAR, off_rt_rtv(d), (DXGI_FORMAT)s_d3d.off_rt[d].dxgi,
                gx_rect_of(dx, dy, w, h, d4), s_d3d.off_rt[s].res, &from, NULL, 0);
    } else {
    off_rt_transition(s, D3D12_RESOURCE_STATE_COPY_SOURCE);
    off_rt_transition(d, D3D12_RESOURCE_STATE_COPY_DEST);
    if (via_low) rt_low_to(s_d3d.cmd_list, &s_d3d.off_rt[s], D3D12_RESOURCE_STATE_COPY_SOURCE);
    const u32 c4 = via_low ? 4u : s4;
    D3D12_TEXTURE_COPY_LOCATION dl = {0}, sl = {0};
    dl.pResource = s_d3d.off_rt[d].res; dl.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    sl.pResource = via_low ? s_d3d.off_rt[s].low : s_d3d.off_rt[s].res; sl.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    D3D12_BOX box = {gx_len(sx, c4), gx_len(sy, c4), 0, gx_len(sx + w, c4), gx_len(sy + h, c4), 1};
    s_d3d.cmd_list->lpVtbl->CopyTextureRegion(s_d3d.cmd_list, &dl, gx_len(dx, c4), gx_len(dy, c4), 0, &sl, &box);
    if (via_low) rt_low_to(s_d3d.cmd_list, &s_d3d.off_rt[s], D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    }
    off_rt_transition(d, ds);
    off_rt_transition(s, ss);
    s_d3d.off_rt[d].gsnap_ok = 0;
    rt_note_write(d);         /* a mip chain holding it copies it again */
    rt_guest_snap(d);         /* the guest copy just rewrote its memory: ours, not an upload */
    { static int n = 0; if (PS3_LOG_FIRST(n, 16))
        fprintf(stderr, "[RTBLIT] 0x%08X (%u,%u) -> 0x%08X (%u,%u) %ux%u on the GPU%c",
                s_d3d.off_rt[s].off, sx, sy, s_d3d.off_rt[d].off, dx, dy, w, h, 10); }
}

#include "rsx_d3d12_between.h"
static void half_wait(void)
{
    const double t0 = perf_now();
    s_half_owed = 0; bt_wait_for(s_bt.settled); grave_collect(s_batch_no - 2u);
    const double t = perf_now() - t0; s_wt_start += t; s_half_waited += t;
}
static void mesh_copies(void);
static void mesh_batch_end(void);
static ID3D12Resource* s_mc_buf; static u32 s_mc_size;
/* Most draws of a frame use a set of textures that an earlier draw used: the lookups and the window of views are made once
 * for each set. The targets have to be the same too: what a unit reads depends on them. TEX_SAME=0: for each draw. */
static unsigned long long s_tex_sets, s_tex_draws;               /* DRAW_COST_STATS=1 */
static void tex_same_find(void)
{
    enum { N = 1024 };
    static struct { u32 gen, draw; u64 h; } tab[N]; static u32 gen; static int on = -1;
    if (on < 0) { const char* e = getenv("TEX_SAME"); on = !(e && *e == '0') && !getenv("RTT_VIEWRT"); }
    if (++gen == 0) { memset(tab, 0, sizeof tab); gen = 1; }
    for (u32 d = 0; d < s_d3d.draw_count && d < MAX_DRAWS; d++) {
        D3D12DrawRecord* dr = &s_d3d.draws[d];
        dr->tex_same = 0; dr->tex_own = 0;
        if (!on || !dr->is_vp || dr->is_clear || dr->ui_trace_bytes) continue;
        u64 h = dr->tex_mask ^ (u64)dr->rt_off << 32 ^ (u64)dr->zeta_off << 7;
        FOR_TEX(dr, u) { h = (h ^ dr->tex[u].raw ^ (u64)dr->tex[u].ctrl1 << 32) * 0x9E3779B97F4A7C15ull; h ^= h >> 29; }
        for (u32 k = 0, i = (u32)(h >> 40) & (N - 1); k < 8; k++, i = (i + 1) & (N - 1)) {
            if (tab[i].gen != gen) { tab[i].gen = gen; tab[i].draw = d; tab[i].h = h; break; }
            if (tab[i].h != h) continue;
            const D3D12DrawRecord* q = &s_d3d.draws[tab[i].draw];
            int same = q->tex_mask == dr->tex_mask && q->rt_off == dr->rt_off && q->zeta_off == dr->zeta_off && q->no_color == dr->no_color &&
                       q->rt_w == dr->rt_w && q->rt_h == dr->rt_h && !memcmp(q->rt_mrt, dr->rt_mrt, sizeof dr->rt_mrt);
            if (same) FOR_TEX(dr, u) if (memcmp(&q->tex[u], &dr->tex[u], sizeof dr->tex[u])) same = 0;
            if (same) { dr->tex_same = tab[i].draw + 1u; break; }
        }
    }
}

/* DRAW_COST_STATS=1: every 600 batches, how much of the work per draw was left out. */
static void draw_cost_stats(void)
{
    static int on = -1; static u32 n; static unsigned long long was[13];
    if (on < 0) on = getenv("DRAW_COST_STATS") != NULL;
    if (!on || ++n % 600u) return;
    const unsigned long long now[13] = { s_vc_n.draws, s_vc_n.shared, s_vc_n.more, s_vc_n.part, s_vc_n.rows, s_srv_n.made, s_srv_n.copied,
                                         s_fp_reused, s_mesh_again, s_tex_draws, s_tex_sets, s_vtx_run, s_vtx_one };
    double a[13]; for (int i = 0; i < 13; i++) { a[i] = (double)(now[i] - was[i]) / 600.0; was[i] = now[i]; }
    fprintf(stderr, "[DRAWCOST] a batch: %.0f draws; constants: %.0f shared (%.0f with more rows), %.0f in part, %.0f rows written; views: %.1f made, "
            "%.0f copied; pixel programs: %.0f again; meshes: %.0f again; textures: %.0f sets for %.0f draws; vertices: %.0f in blocks, %.0f one by one%c",
            a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[10], a[9], a[11], a[12], 10);
}

static void render_frame(void)
{
    double _rf0 = perf_on() ? perf_now() : 0.0;
    half_ready(); frame_settle();
    u32 fi = s_d3d.frame_index;

    /* Drain the GPU before touching shared upload resources (vp_vb vertices,
     * vp_cb constants, per-frame texture staging): the previous frame's draws
     * may still be reading them, and overwriting mid-flight tears geometry
     * (gcm/cube: triangles mixing stale and new vertices -> missing/sliver
     * polygons). With GPU_OVERLAP they are in halves, and the last render_frame
     * ended by waiting for the one this batch uses. */
    double _wstart;
    { double _w0 = perf_now(); if (!gpu_overlap()) wait_for_gpu(); _wstart = perf_now() - _w0; s_wt_start += _wstart; s_wt_rf0 = _w0; }
    s_batch_part = (u32)s_d3d.vp_parity;
    gpu_time_read(); gp_read();
    { extern unsigned cellGcm_flip_request_count(void); s_tex_epoch = cellGcm_flip_request_count() + 1u; }
    tm_report(); watch_batch(); te_batch_start(); tex_checks_start();
    rdoc_frame_begin(s_d3d.draw_count);
    if (s_bt_on) bt_keys();

    /* Compile the real vertex program once its microcode is captured, and keep
     * the constant bank uploaded for the VS. */
    /* The base VP pipeline gates the ENTIRE vertex-program draw pass below
     * (`if (s_d3d.vp_ready ...)`). The old trigger also required the microcode
     * size to differ from the last compile, so a title whose first captured
     * program has the same byte count as vp_compiled_bytes never built the base
     * pipeline -- and then every is_vp draw record was silently dropped: draws
     * recorded, constants uploaded, per-draw VS compiled and cached, and not one
     * of them submitted. While !vp_ready there is nothing to be stale against,
     * so only the "have microcode" test belongs here. */
    if (s_d3d.current_rsx_state && !s_d3d.vp_ready &&
        s_d3d.current_rsx_state->vp_ucode_bytes >= 16)
        compile_vp();
    /* Per-draw VP constants are snapshotted at record time (vp_record_cb). */

    /* Lazily create the readback buffer the first time a dump is requested. */
    const u32 dump_w = s_out.on ? s_out.w : s_d3d.width, dump_h = s_out.on ? s_out.h : s_d3d.height;
    if (s_d3d.readback_buf && (s_dump_w != dump_w || s_dump_h != dump_h)) {     /* the window changed its size */
        wait_for_gpu();
        s_d3d.readback_buf->lpVtbl->Release(s_d3d.readback_buf); s_d3d.readback_buf = NULL;
    }
    if (s_d3d.dump_frames_left > 0 && !s_d3d.readback_buf) {
        s_dump_w = dump_w; s_dump_h = dump_h;
        s_d3d.readback_pitch = (dump_w * 4 + 255) & ~255u;
        D3D12_HEAP_PROPERTIES hp = {0};
        hp.Type = D3D12_HEAP_TYPE_READBACK;
        D3D12_RESOURCE_DESC rd = {0};
        rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        rd.Width = (u64)s_d3d.readback_pitch * dump_h;
        rd.Height = 1; rd.DepthOrArraySize = 1; rd.MipLevels = 1;
        rd.SampleDesc.Count = 1;
        rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        s_d3d.device->lpVtbl->CreateCommittedResource(
            s_d3d.device, &hp, D3D12_HEAP_FLAG_NONE, &rd,
            D3D12_RESOURCE_STATE_COPY_DEST, NULL,
            &IID_ID3D12Resource, (void**)&s_d3d.readback_buf);
    }

    /* Reset command allocator and list */
    if (s_bt_on) s_d3d.cmd_list = s_bt.list[s_batch_part];      /* the other half's may be run again */
    s_d3d.cmd_allocators[s_batch_part]->lpVtbl->Reset(s_d3d.cmd_allocators[s_batch_part]);
    s_d3d.cmd_list->lpVtbl->Reset(s_d3d.cmd_list, s_d3d.cmd_allocators[s_batch_part], NULL);
    gpu_time_begin(); gp_begin();
    s_d3d.tex_ring_used[s_batch_part] = 0;   /* this half's copies are done */
    s_gx.part = s_batch_part; s_gx.used[s_batch_part] = 0; s_gx.dirty = 0;
    mesh_copies();

    /* Upload the bound font atlas into an R8_UNORM texture and create its SRV.
     * The atlas is a linear 8-bit coverage map, so a straight row copy (no
     * deswizzle) suffices. It is a DYNAMIC glyph cache -- the game rasterizes
     * new glyphs into it over time -- so re-upload whenever it is dirty (set on
     * every bind), not just once. Uploading only on first bind left every glyph
     * added after frame 1 sampling stale texels -> torn text. The backend is
     * synchronous (wait_for_gpu each frame), so recreating the resource per
     * dirty frame is safe. */
    if (s_d3d.tex_bound && (!s_d3d.tex_ready || s_d3d.tex_dirty) && s_d3d.srv_heap && s_d3d.pipeline_state_tex) {
        extern uint8_t* vm_base;
        u32 w = s_d3d.tex_w, h = s_d3d.tex_h;
        u32 pitch = (w + 255) & ~255u;   /* D3D12 requires 256-byte row pitch */

        if (gpu_overlap()) wait_for_gpu();      /* one texture, one view */
        if (s_d3d.tex_resource) { s_d3d.tex_resource->lpVtbl->Release(s_d3d.tex_resource); s_d3d.tex_resource = NULL; }
        if (s_d3d.tex_upload)   { s_d3d.tex_upload->lpVtbl->Release(s_d3d.tex_upload);     s_d3d.tex_upload = NULL; }

        D3D12_HEAP_PROPERTIES hp_def = {0}; hp_def.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC td = {0};
        td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        td.Width = w; td.Height = h; td.DepthOrArraySize = 1; td.MipLevels = 1;
        td.Format = DXGI_FORMAT_R8_UNORM; td.SampleDesc.Count = 1;
        td.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
        HRESULT thr = s_d3d.device->lpVtbl->CreateCommittedResource(
            s_d3d.device, &hp_def, D3D12_HEAP_FLAG_NONE, &td,
            D3D12_RESOURCE_STATE_COPY_DEST, NULL,
            &IID_ID3D12Resource, (void**)&s_d3d.tex_resource);

        D3D12_HEAP_PROPERTIES hp_up = {0}; hp_up.Type = D3D12_HEAP_TYPE_UPLOAD;
        D3D12_RESOURCE_DESC ud = {0};
        ud.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        ud.Width = (u64)pitch * h; ud.Height = 1; ud.DepthOrArraySize = 1; ud.MipLevels = 1;
        ud.SampleDesc.Count = 1; ud.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if (SUCCEEDED(thr))
            thr = s_d3d.device->lpVtbl->CreateCommittedResource(
                s_d3d.device, &hp_up, D3D12_HEAP_FLAG_NONE, &ud,
                D3D12_RESOURCE_STATE_GENERIC_READ, NULL,
                &IID_ID3D12Resource, (void**)&s_d3d.tex_upload);

        if (SUCCEEDED(thr) && vm_base) {
            void* mapped = NULL;
            D3D12_RANGE nr = {0, 0};
            if (SUCCEEDED(s_d3d.tex_upload->lpVtbl->Map(s_d3d.tex_upload, 0, &nr, &mapped)) && mapped) {
                const u8* srcbase = vm_base + s_d3d.tex_src_offset;
                for (u32 y = 0; y < h; y++)
                    memcpy((u8*)mapped + (u64)y * pitch, srcbase + (u64)y * w, w);
                s_d3d.tex_upload->lpVtbl->Unmap(s_d3d.tex_upload, 0, NULL);

                D3D12_TEXTURE_COPY_LOCATION dst = {0}, src = {0};
                dst.pResource = s_d3d.tex_resource;
                dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                dst.SubresourceIndex = 0;
                src.pResource = s_d3d.tex_upload;
                src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                src.PlacedFootprint.Offset = 0;
                src.PlacedFootprint.Footprint.Format   = DXGI_FORMAT_R8_UNORM;
                src.PlacedFootprint.Footprint.Width    = w;
                src.PlacedFootprint.Footprint.Height   = h;
                src.PlacedFootprint.Footprint.Depth    = 1;
                src.PlacedFootprint.Footprint.RowPitch = pitch;
                s_d3d.cmd_list->lpVtbl->CopyTextureRegion(s_d3d.cmd_list, &dst, 0, 0, 0, &src, NULL);

                D3D12_RESOURCE_BARRIER tb = {0};
                tb.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
                tb.Transition.pResource   = s_d3d.tex_resource;
                tb.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
                tb.Transition.StateAfter  = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
                tb.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
                s_d3d.cmd_list->lpVtbl->ResourceBarrier(s_d3d.cmd_list, 1, &tb);

                D3D12_SHADER_RESOURCE_VIEW_DESC sv = {0};
                sv.Format = DXGI_FORMAT_R8_UNORM;
                sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
                sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
                sv.Texture2D.MipLevels = 1;
                D3D12_CPU_DESCRIPTOR_HANDLE sh;
                s_d3d.srv_heap->lpVtbl->GetCPUDescriptorHandleForHeapStart(s_d3d.srv_heap, &sh);
                s_d3d.device->lpVtbl->CreateShaderResourceView(s_d3d.device, s_d3d.tex_resource, &sv, sh);

                s_d3d.tex_ready = 1;
                s_d3d.tex_dirty = 0;   /* content now in sync with guest atlas */
                { static int _au = 0; if (PS3_LOG_FIRST(_au, 3))
                    printf("[D3D12] atlas uploaded (%ux%u R8) -> textured\n", w, h); }
            }
        }
    }

    /* Frames with no ops (init/boot presents) don't count against the cap --
     * PNG-decode-heavy titles burn hundreds of empty presents before the first
     * real draw. */
    if (env_str("RTT_DUMP", &s_env_rtt_dump) && s_d3d.draw_count > 0) { static int _f=0; int _cap = atoi(s_env_rtt_dump); if (_cap < 2) _cap = 14; if (PS3_LOG_FIRST(_f, _cap)) {
        fprintf(stderr, "[RTT] frame %d: %u ops\n", _f, s_d3d.draw_count);
        for (u32 _d = 0; _d < s_d3d.draw_count && _d < MAX_DRAWS; _d++) {
            D3D12DrawRecord* r = &s_d3d.draws[_d];
            fprintf(stderr, "[RTT]  op%02u %s rt=0x%X mrt=0x%X/0x%X/0x%X t0=0x%X fp=0x%X n=%u cmask=%X vp=%u,%u %ux%u blend=%d clr=%X fmt=%X\n",
                _d, r->is_clear?"CLR ":(r->is_vp?"draw":"leg "), r->rt_off,
                r->rt_mrt[0], r->rt_mrt[1], r->rt_mrt[2],
                r->tex[0].raw, r->fp_addr, r->vertex_count,
                r->cmask, r->vp_x, r->vp_y, r->vp_w, r->vp_h, r->blend, r->clear_mask, r->rt_fmt);
        }
    } }

    /* Debug: RTT_PASS=N shows pass N's output directly on screen (drops later
     * ops, retargets pass N to the backbuffer). */
    { const char* rp = env_str("RTT_PASS", &s_env_rtt_pass);
      if (rp) {
        int keep = atoi(rp), seen = 0; u32 cut = s_d3d.draw_count;
        int viewrt = getenv("RTT_VIEWRT") != NULL;
        for (u32 _d = 0; _d < s_d3d.draw_count && _d < MAX_DRAWS; _d++) {
            D3D12DrawRecord* r = &s_d3d.draws[_d];
            if (r->is_clear || !r->is_vp) continue;
            if (seen == keep) {
                /* Alone: retarget op N to the backbuffer. With RTT_VIEWRT:
                 * keep op N intact and pull the display composite forward so
                 * the chosen RT is shown as of this point in the chain. */
                if (!viewrt) { r->rt_off = 0; r->rt_mrt[0] = r->rt_mrt[1] = r->rt_mrt[2] = 0; }
                cut = _d + 1;
                break;
            }
            seen++;
        }
        if (viewrt) {
            for (u32 _j = cut; _j < s_d3d.draw_count && _j < MAX_DRAWS; _j++) {
                D3D12DrawRecord* r = &s_d3d.draws[_j];
                if (r->is_vp && !r->is_clear && r->rt_off == 0) {
                    if (cut < MAX_DRAWS) s_d3d.draws[cut++] = *r;
                    break;
                }
            }
        }
        s_d3d.draw_count = (cut < s_d3d.draw_count) ? cut : s_d3d.draw_count;
      } }

    /* DRAW_LIMIT=<N>: keep only the first N recorded ops this frame. The duck's
     * draws are ops 00..~03 of every frame, so a small limit shows the ducks
     * alone -- separating "the ducks never rasterize" from "later geometry is
     * painted over them". Diagnostic only. */
    { static int lim = -1;
      if (lim < 0) { const char* e = getenv("DRAW_LIMIT"); lim = e ? atoi(e) : 0; }
      if (lim > 0 && s_d3d.draw_count > (u32)lim) s_d3d.draw_count = (u32)lim; }

    /* DRAW_SKIP_TEX=<hex raw offset>: drop every op binding that texture on
     * unit 0. The ducks sit behind the water's slab geometry, so removing the
     * occluder is the way to see whether the duck itself renders. Diagnostic. */
    { static const char* sk = (const char*)1; static u32 want = 0;
      if (sk == (const char*)1) sk = getenv("DRAW_SKIP_TEX");
      want = draw_filter_tex(sk);
      if (want) {
        u32 keep = 0;
        for (u32 _d = 0; _d < s_d3d.draw_count && _d < MAX_DRAWS; _d++) {
            if (!s_d3d.draws[_d].is_clear && s_d3d.draws[_d].tex[0].raw == want) continue;
            if (keep != _d) s_d3d.draws[keep] = s_d3d.draws[_d];
            keep++;
        }
        s_d3d.draw_count = keep;
      } }

    /* DRAW_KEEP_TEX=<hex raw offset>: the inverse -- keep only the ops binding
     * that texture (plus clears). Isolates one object from everything drawn over
     * it, which is what finally shows the duck on its own. Diagnostic. */
    { static const char* kp = (const char*)1; static u32 want = 0;
      if (kp == (const char*)1) kp = getenv("DRAW_KEEP_TEX");
      want = draw_filter_tex(kp);
      /* DRAW_KEEP_NOCLEAR=1: also drop the clears. Keeping them preserves their
       * ORIGINAL position in the batch, so a clear that originally ran after the
       * kept draws still runs after them -- and wipes the very geometry being
       * isolated. That makes an object that renders fine look like it renders
       * nothing. */
      static int noclr = -1;
      if (noclr < 0) { const char* e = getenv("DRAW_KEEP_NOCLEAR"); noclr = e ? atoi(e) : 0; }
      /* DRAW_KEEP_BLEND=0|1: further restrict DRAW_KEEP_TEX to draws with that
       * blend flag. A mesh drawn twice -- once opaque, once blended -- is two
       * different passes (body vs reflection shell) that a texture filter alone
       * cannot separate. */
      static int kblend = -2;
      if (kblend == -2) { const char* e = getenv("DRAW_KEEP_BLEND");
                          kblend = e ? atoi(e) : -1; }
      if (want) {
        /* Emit the CLEARS FIRST, then the kept draws. Preserving the original
         * order means a clear that ran after them still runs after them and
         * wipes the isolated geometry; dropping the clears entirely (noclr)
         * leaves stale DEPTH that rejects most of its fragments. Neither shows
         * the object properly -- clear, then draw, does. */
        static D3D12DrawRecord kept[MAX_DRAWS];
        u32 nk = 0;
        if (!noclr)
            for (u32 _d = 0; _d < s_d3d.draw_count && _d < MAX_DRAWS; _d++)
                if (s_d3d.draws[_d].is_clear && nk < MAX_DRAWS) kept[nk++] = s_d3d.draws[_d];
        for (u32 _d = 0; _d < s_d3d.draw_count && _d < MAX_DRAWS; _d++)
            if (!s_d3d.draws[_d].is_clear && s_d3d.draws[_d].tex[0].raw == want
                && (kblend < 0 || s_d3d.draws[_d].blend == kblend)
                && nk < MAX_DRAWS)
                kept[nk++] = s_d3d.draws[_d];
        for (u32 _k = 0; _k < nk; _k++) s_d3d.draws[_k] = kept[_k];
        s_d3d.draw_count = nk;
      } }

    /* DRAW_LAST_TEX=<hex raw offset>: move the ops binding that texture to the
     * END of the batch so nothing is drawn over them. The duck's draws are ops
     * 00..03 of every frame and the tub wall is drawn afterwards across the same
     * screen area, so anything that defeats the depth sort hides the duck
     * completely. Reordering separates "occluded" from "not rendered". */
    { static const char* lt = (const char*)1; static u32 want = 0;
      if (lt == (const char*)1) lt = getenv("DRAW_LAST_TEX");
      want = draw_filter_tex(lt);
      if (want && s_d3d.draw_count > 1) {
        static D3D12DrawRecord moved[MAX_DRAWS];
        u32 nm = 0, keep = 0;
        for (u32 _d = 0; _d < s_d3d.draw_count && _d < MAX_DRAWS; _d++) {
            if (!s_d3d.draws[_d].is_clear && s_d3d.draws[_d].tex[0].raw == want) {
                if (nm < MAX_DRAWS) moved[nm++] = s_d3d.draws[_d];
                continue;
            }
            if (keep != _d) s_d3d.draws[keep] = s_d3d.draws[_d];
            keep++;
        }
        for (u32 _m = 0; _m < nm && keep < MAX_DRAWS; _m++)
            s_d3d.draws[keep++] = moved[_m];
        s_d3d.draw_count = keep;
      } }

    /* Render-to-texture pre-pass: make sure an offscreen RT resource exists for
     * every non-display surface targeted this frame (so draws binding it as a
     * texture can resolve to it below, whatever the op order). Depth surfaces
     * too, and the colour copy of each one a draw samples: both settle their
     * size here, before any draw's SRV window points at them. */
    for (int _i = 0; _i < MAX_OFF_RTS; _i++) s_d3d.off_rt[_i].used = 0;
    /* A render target this batch only SAMPLES (a ping-pong post-process buffer written by an
     * earlier batch) is not targeted here, so it stayed evictable: with the table full, creating
     * one of this batch's own targets could free exactly the surface the lit geometry then
     * samples, which resolved to no GPU resource. Pin sampled targets first.
     * RT_PIN_SAMPLED=0 restores the old behaviour for an A/B comparison. */
    tex_same_find();
    draw_cost_stats();
    { static int pin = -1; if (pin < 0) { const char* e = getenv("RT_PIN_SAMPLED"); pin = e ? atoi(e) : 1; }
      if (pin) for (u32 _d = 0; _d < s_d3d.draw_count && _d < MAX_DRAWS; _d++) {
          const D3D12DrawRecord* dr = &s_d3d.draws[_d];
          if (!dr->is_vp || dr->is_clear || dr->tex_same) continue;
          FOR_TEX(dr, _u) {
              const int s = off_rt_find(dr->tex[_u].raw);
              if (s >= 0) s_d3d.off_rt[s].used = 1; } } }
    for (u32 _d = 0; _d < s_d3d.draw_count && _d < MAX_DRAWS; _d++) {
        D3D12DrawRecord* dr = &s_d3d.draws[_d];
        if (dr->is_vp && dr->rt_off) {
            const int _s = off_rt_get(dr->rt_off, dr->rt_w, dr->rt_h, dr->rt_fmt);
            if (_s >= 0) { s_d3d.off_rt[_s].pitch = dr->rt_pitch[0]; rt_guest_snap(_s); }
        }
        for (int _m = 0; _m < 3; _m++)
            if (dr->is_vp && dr->rt_mrt[_m]) {
                const int _s = off_rt_get(dr->rt_mrt[_m], dr->rt_w, dr->rt_h, dr->rt_fmt);
                if (_s >= 0) { s_d3d.off_rt[_s].pitch = dr->rt_pitch[_m + 1]; rt_guest_snap(_s); }
            }
        if (dr->is_vp && dr->zeta_off && (dr->rt_off || dr->no_color))
            off_ds_get(dr->zeta_off, dr->rt_w, dr->rt_h, dr_scale(dr));
    }
    for (u32 _d = 0; _d < s_d3d.draw_count && _d < MAX_DRAWS; _d++) {
        const D3D12DrawRecord* dr = &s_d3d.draws[_d];
        if (dr->is_vp && !dr->is_clear && !dr->tex_same) FOR_TEX(dr, _u) {
            const int ds = ds_for_texture(dr, _u);
            if (ds < 0) continue;
            s_d3d.off_ds[ds].last_frame = s_d3d.frame_count;
            if ((dr->tex[_u].fmt & 0x9Fu) == 0x93u) continue;
            off_rt_get(dr->tex[_u].raw, s_d3d.off_ds[ds].w, s_d3d.off_ds[ds].h, 0x08u);
        }
    }

    /* Per-frame VP textures + guest-FP pipelines: for each VP draw, upload the
     * texture it had bound at submit time into a slot (plasma animates, so
     * contents re-upload every frame) and pre-build its FP PSO.
     * A texture whose offset matches an offscreen RT samples the RT directly
     * (tex_slot 1000+idx) -- no guest-memory upload. */
    double _pre0 = perf_on() ? perf_now() : 0.0;
    for (int _i = 0; _i < VP_TEX_SLOTS; _i++) s_d3d.vp_tex[_i].used = 0;
    int any_pending = 0;
    for (u32 _d = 0; _d < s_d3d.draw_count && _d < MAX_DRAWS; _d++) {
        D3D12DrawRecord* dr = &s_d3d.draws[_d];
        if (!dr->is_vp || dr->is_clear) continue;
        /* Debug: RTT_VIEWRT=<hex raw offset> makes display draws sample that
         * offscreen RT at t0 (the composite blit then shows it fullscreen). */
        { static const char* vr = (const char*)1;     /* hoisted: this runs per DRAW */
          if (vr == (const char*)1) vr = getenv("RTT_VIEWRT");
          if (vr && dr->rt_off == 0) {
              dr->tex[0].raw = (u32)strtoul(vr, NULL, 16);
              dr->tex[0].off = 0;
              dr->tex[0].set = 1; dr->tex_mask |= 1u;
          } }
        /* SCREENTEX=1: report draws that sample a DISPLAY-SIZED texture. On RSX
         * a title renders a reflection/refraction into a surface and then
         * samples it; our backend renders into a D3D backbuffer, so the guest
         * memory that sampler reads is never written and the texture comes back
         * empty. Finding which geometry does it is the first step to feeding it
         * the rendered image instead. */
        /* EMPTYTEX=1: which geometry binds a texture whose source is all zero.
         * An unresolved texture renders untextured, so this names the surfaces
         * affected instead of leaving it to guesswork. */
        { static int ed = -1;
          if (ed < 0) { const char* e = getenv("EMPTYTEX"); ed = e ? atoi(e) : 0; }
          extern uint8_t* vm_base;
          if (ed && vm_base) for (int _u = 0; _u < 16; _u++) {
              if (!TEX_ON(dr, _u) || !dr->tex[_u].off) continue;
              u32 nz = 0, sz = dr->tex[_u].w * dr->tex[_u].h * 4u;
              for (u32 i2 = 0; i2 < sz && i2 < 0x20000u; i2 += 997)
                  if (vm_base[dr->tex[_u].off + i2]) { nz = 1; break; }
              if (!nz) {
                  static u32 seen[24]; static int ns = 0; int known = 0;
                  for (int k = 0; k < ns; k++) if (seen[k] == dr->fp_addr) known = 1;
                  if (!known && ns < 24) { seen[ns++] = dr->fp_addr;
                      /* Scan a window around the resolved address: if the pass
                       * that fills this surface ran but landed elsewhere, the
                       * data is nearby; if the whole window is zero it was never
                       * produced. */
                      /* Same offset through BOTH context DMAs: a texture the
                       * guest put in main memory but that we resolve as LOCAL
                       * reads as untouched VRAM, i.e. all zeros. */
                      { extern u32 cellGcmResolveLocated(int, u32);
                        u32 la = cellGcmResolveLocated(1, dr->tex[_u].raw);
                        u32 ma = cellGcmResolveLocated(0, dr->tex[_u].raw);
                        u32 ln = 0, mn = 0;
                        for (u32 i4 = 0; i4 < 0x20000u; i4 += 997) {
                            if (vm_base[la + i4]) ln++;
                            if (vm_base[ma + i4]) mn++;
                        }
                        fprintf(stderr, "[TEXLOC] raw=0x%08X LOCAL@0x%08X nz=%u  MAIN@0x%08X nz=%u%c",
                                dr->tex[_u].raw, la, ln, ma, mn, 10); }
                      { u32 base = dr->tex[_u].off & ~0xFFFFFu;
                        for (u32 w = 0; w < 0x400000u; w += 0x100000u) {
                            u32 nzc = 0;
                            for (u32 i3 = 0; i3 < 0x100000u; i3 += 1021)
                                if (vm_base[base + w + i3]) nzc++;
                            fprintf(stderr, "[EMPTYSCAN] 0x%08X..+1MB nonzero %u/1027%c",
                                    base + w, nzc, 10);
                        } }
                      fprintf(stderr, "[EMPTYTEX] fp=0x%X unit=%d raw=0x%08X res=0x%08X %ux%u"
                                      " fmt=0x%02X verts=%u vp=%u,%u %ux%u%c",
                              dr->fp_addr, _u, dr->tex[_u].raw, dr->tex[_u].off, dr->tex[_u].w,
                              dr->tex[_u].h, dr->tex[_u].fmt, dr->vertex_count,
                              dr->vp_x, dr->vp_y, dr->vp_w, dr->vp_h, 10); }
              }
          } }
        { static int sd = -1;
          if (sd < 0) { const char* e = getenv("SCREENTEX"); sd = e ? atoi(e) : 0; }
          if (sd) for (int _u = 0; _u < 16; _u++)
              if (TEX_ON(dr, _u) && dr->tex[_u].w == s_d3d.width &&
                  dr->tex[_u].h == s_d3d.height) {
                  static u32 seen[16]; static int ns = 0; int known = 0;
                  for (int k = 0; k < ns; k++) if (seen[k] == dr->fp_addr) known = 1;
                  if (!known && ns < 16) { seen[ns++] = dr->fp_addr;
                      fprintf(stderr, "[SCREENTEX] unit=%d raw=0x%08X %ux%u fmt=0x%02X"
                                      " fp=0x%X verts=%u vp=%u,%u %ux%u%c",
                              _u, dr->tex[_u].raw, dr->tex[_u].w, dr->tex[_u].h,
                              dr->tex[_u].fmt, dr->fp_addr, dr->vertex_count,
                              dr->vp_x, dr->vp_y, dr->vp_w, dr->vp_h, 10); }
              } }
        /* Fill this draw's t0-t15 SRV window (DRAW_SRV_BASE + d*DRAW_SRV_STRIDE): each unit
         * resolves to an offscreen RT (sampled directly), an uploaded guest
         * texture, or a null SRV. */
        if (dr->ui_trace_bytes) {
            const u32 now = ui_guest_hash(dr->tex[0].off, dr->ui_trace_bytes);
            static int reports;
            if (reports < 200) { reports++;
                fprintf(stderr, "[UIATLAS] frame=%llu draw=%u ea=%08X pitch=%u record=%08X render=%08X changed=%d\n",
                        (unsigned long long)s_d3d.frame_count, _d, dr->tex[0].off, dr->tex[0].pitch, dr->ui_trace_hash, now, now != dr->ui_trace_hash);
            }
            dr->ui_trace_bytes = 0;
        }
        double _sv0 = perf_on() ? perf_now() : 0.0;
        if (dr->tex_same && s_d3d.draws[dr->tex_same - 1u].tex_own) dr->tex_same = 0;
        if (dr->tex_same) {                 /* that draw's answers; its window is bound below */
            const D3D12DrawRecord* q = &s_d3d.draws[dr->tex_same - 1u];
            FOR_TEX(dr, _u) { dr->tex_rt[_u] = q->tex_rt[_u]; dr->tex_ds[_u] = q->tex_ds[_u]; dr->tex_chain[_u] = q->tex_chain[_u]; }
        }
        s_tex_draws++; s_tex_sets += !dr->tex_same;
        for (int _u = 0; _u < DRAW_SRV_STRIDE && !dr->tex_same; _u++) {
            u32 wslot = DRAW_SRV_WINDOW(_d) + (u32)_u;
            if (!TEX_ON(dr, _u)) { srv_write_null(wslot); continue; }
            /* A depth surface read as a texture: its colour copy (made in the
             * RT pre-pass), refreshed from the depth buffer just before this
             * draw (ds_convert). */
            if (TEX_ON(dr, _u)) {
                const int ds = ds_for_texture(dr, _u);
                /* Bind depth itself, not a packed ARGB copy or the previous
                 * material. A missing or simultaneously written map is null. */
                if ((dr->tex[_u].fmt & 0x9Fu) == 0x93u) {
                    OffDS* z = ds >= 0 ? &s_d3d.off_ds[ds] : NULL;
                    if (z && z->off != dr->zeta_off && z->w == dr->tex[_u].w &&
                        z->h == dr->tex[_u].h) {
                        dr->tex_ds[_u] = ds;
                        static unsigned logged = 0;
                        if (logged++ < 4)
                            fprintf(stderr, "[SHADOW] t%d depth %08X %ux%u func=%u\n",
                                    _u, z->off, z->w, z->h, dr->tex[_u].addr >> 28);
                    } else z = NULL;
                    srv_write(wslot, z ? z->res : NULL, DXGI_FORMAT_R24_UNORM_X8_TYPELESS,
                              D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING);
                    continue;
                }
                const int crt = ds >= 0 ? off_rt_find(dr->tex[_u].raw) : -1;
                if (crt >= 0) {
                    dr->tex_rt[_u] = crt;
                    dr->tex_ds[_u] = ds;
                    srv_write(wslot, s_d3d.off_rt[crt].res, (DXGI_FORMAT)s_d3d.off_rt[crt].dxgi,
                              rt_srv_mapping(s_d3d.off_rt[crt].dxgi, dr->tex[_u].fmt, dr->tex[_u].ctrl1));
                    continue;
                }
            }
            /* A sampler whose source IS an offscreen render target reads that
             * target, before any display-size heuristic: NCAA 14 renders its
             * frame into a 1280x720 surface (0x0E560000) and composites it to
             * the display buffer; the screen-copy rule below bound the previous
             * backbuffer instead, so the composite showed a stale/cleared frame. */
            if (TEX_ON(dr, _u)) {
                int rt0 = rt_for_texture(dr->tex[_u].raw, dr->tex[_u].fmt, dr->tex[_u].pitch);
                if (rt0 >= 0 && rt_alias_reject(dr, _u, rt0)) rt0 = -1;
                const int ch = rt0 >= 0 ? mip_chain_bind(dr, _u, rt0) : -1;
                if (ch >= 0) {
                    dr->tex_chain[_u] = ch;
                    srv_write(wslot, s_mipch[ch].res, (DXGI_FORMAT)s_mipch[ch].dxgi,
                              rt_srv_mapping(s_mipch[ch].dxgi, dr->tex[_u].fmt, dr->tex[_u].ctrl1));
                    continue;
                }
                if (rt0 >= 0) {
                    dr->tex_rt[_u] = rt0;
                    srv_write(wslot, dr_reads_low(dr, _u) ? rt_low(rt0) : s_d3d.off_rt[rt0].res, (DXGI_FORMAT)s_d3d.off_rt[rt0].dxgi,
                              rt_srv_mapping(s_d3d.off_rt[rt0].dxgi, dr->tex[_u].fmt, dr->tex[_u].ctrl1));
                    continue;
                }
            }
            /* Display-sized sampler source -> the rendered frame. */
            if (TEX_ON(dr, _u) && s_screen_copy && rt_tex_compatible(dr->tex[_u].fmt) &&
                dr->tex[_u].w == s_d3d.width && dr->tex[_u].h == s_d3d.height) {
                static int en = -1;
                if (en < 0) { const char* e = getenv("SCREEN_AS_TEX"); en = e ? atoi(e) : 1; }
                if (en) {
                    { static int _n = 0; if (PS3_LOG_FIRST(_n, 3))
                        fprintf(stderr, "[SCREENTEX] bound frame copy at unit %d for"
                                        " fp=0x%X (%ux%u)%c", _u, dr->fp_addr,
                                dr->tex[_u].w, dr->tex[_u].h, 10); }
                    BT_USE(BT_SCREEN, BT_OLD);
                    srv_write(wslot, s_screen_copy, DXGI_FORMAT_R8G8B8A8_UNORM,
                              D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING);
                    continue;
                }
            }
            /* A sampler whose guest buffer was never written, at the size of a
             * reduced-viewport pass we captured: that pass IS its producer. */
            if (TEX_ON(dr, _u) && dr->tex[_u].off && s_subvp_n) {
                int hit = -1;
                for (int i = 0; i < s_subvp_n; i++)
                    if (s_subvp[i].res && s_subvp[i].w == dr->tex[_u].w &&
                        s_subvp[i].h == dr->tex[_u].h) { hit = i; break; }
                if (hit >= 0) {
                    extern uint8_t* vm_base;
                    u32 nz = 0, sz = dr->tex[_u].w * dr->tex[_u].h * 4u;
                    for (u32 i5 = 0; i5 < sz && i5 < 0x20000u; i5 += 997)
                        if (vm_base[dr->tex[_u].off + i5]) { nz = 1; break; }
                    if (!nz) {
                        { static int _n = 0; if (getenv("SUBVP_DBG") && PS3_LOG_FIRST(_n, 8))
                            fprintf(stderr, "[SUBVP] unit %d fp=0x%X <- captured %ux%u%c",
                                    _u, dr->fp_addr, dr->tex[_u].w, dr->tex[_u].h, 10); }
                        if (s_bt_on) bt_odd("it reads the picture before", 0);
                        srv_write(wslot, s_subvp[hit].res, DXGI_FORMAT_R8G8B8A8_UNORM,
                                  D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING);
                        continue;
                    }
                }
            }
            if (TEX_ON(dr, _u)) {
                int rt = rt_for_texture(dr->tex[_u].raw, dr->tex[_u].fmt, dr->tex[_u].pitch);
                if (rt >= 0 && rt_alias_reject(dr, _u, rt)) rt = -1;
                if (rt >= 0) {
                    dr->tex_rt[_u] = rt;
                    s_d3d.off_rt[rt].last_flip = cellGcm_flip_request_count();
                    srv_write(wslot, dr_reads_low(dr, _u) ? rt_low(rt) : s_d3d.off_rt[rt].res, (DXGI_FORMAT)s_d3d.off_rt[rt].dxgi,
                              rt_srv_mapping(s_d3d.off_rt[rt].dxgi, dr->tex[_u].fmt, dr->tex[_u].ctrl1));
                    continue;
                }
                u32 _bf = dr->tex[_u].fmt & 0x9F;
                /* The formats d3d12_bind_texture records. A half-float one
                 * that is not a render target found above is guest data too. */
                if (dr->tex[_u].off &&
                    (_bf == 0x81 || _bf == 0x85 || _bf == 0x8B ||
                     (_bf >= 0x86 && _bf <= 0x88) || _bf == 0x9A ||
                     _bf == 0x94 || _bf == 0x95 || _bf == 0x9C || _bf == 0x9F)) {
                    double _tt = perf_on() ? perf_now() : 0.0;
                    int _cube = dr->tex[_u].cube ? ((dr_cube_mask(dr) & (1u << _u)) ? 1 : 0)
                              : ((dr_vol_mask(dr) & (1u << _u)) ? (int)dr->tex[_u].vol : 0);
                    int ts = vp_upload_tex_slot(dr->tex[_u].off, dr->tex[_u].w,
                                                dr->tex[_u].h, dr->tex[_u].fmt,
                                                _cube, dr->tex[_u].mips, dr->tex[_u].pitch);
                    if (perf_on()) { s_perf_tex += perf_now() - _tt; s_perf_ntex++;
                        s_perf_texbytes += (u64)dr->tex[_u].w * dr->tex[_u].h * 4u; }
                    /* Both forms of the offset are in hand here; the filters
                     * compare the BOUND one. */
                    if (s_duck_off && dr->tex[_u].off == s_duck_off)
                        s_duck_raw = dr->tex[_u].raw;
                    if (ts >= 0) {
                        /* The upload's own format: an X16 font atlas bound
                         * as R8 over an R16 resource sampled nothing. */
                        DXGI_FORMAT sf = vp_tex_dxgi(dr->tex[_u].fmt);
                        srv_write_key(wslot, s_d3d.vp_tex[ts].res, s_d3d.vp_tex[ts].uid, sf,
                                  (_bf == 0x81) ? 0x1000
                                                : rsx_remap_to_d3d(dr->tex[_u].ctrl1, _bf),
                                  _cube, (((dr->tex[_u].filter >> 16) & 7u) >= 3u &&
                                          ((dr->tex[_u].filter >> 16) & 7u) <= 6u)
                                      ? (float)((dr->tex[_u].ctrl0 >> 19) & 0xFFFu) / 256.0f : 0.0f);
                        continue;
                    }
                }
            }
            /* TEX_BINDDBG=<N>: a unit that ends up with a NULL SRV. The draw is
             * still recorded, lit and transformed -- it just samples nothing,
             * which renders as a solid black object. */
            { static int cap = -1, n = 0;
              if (cap < 0) { const char* e = getenv("TEX_BINDDBG"); cap = e ? atoi(e) : 0; }
              if (cap && n < cap && TEX_ON(dr, _u)) { n++;
                fprintf(stderr, "[TEXBIND] null SRV unit=%d raw=0x%X off=0x%X %ux%u fmt=0x%02X%c",
                        _u, dr->tex[_u].raw, dr->tex[_u].off, dr->tex[_u].w,
                        dr->tex[_u].h, dr->tex[_u].fmt, 10); } }
            srv_write(wslot, NULL, DXGI_FORMAT_R8G8B8A8_UNORM,
                      D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING);
        }
        if (!dr->tex_same && (dr->rt_off || dr->rt_mrt[0] || dr->rt_mrt[1] || dr->rt_mrt[2])) {
            int own[4]; own[0] = off_rt_find(dr->rt_off); for (int m = 0; m < 3; m++) own[m + 1] = off_rt_find(dr->rt_mrt[m]);
            FOR_TEX(dr, _u) { const int r = dr->tex_rt[_u]; if (r >= 0 && (r == own[0] || r == own[1] || r == own[2] || r == own[3])) dr->tex_own = 1; }
        }
        if (perf_on()) s_perf_srv += perf_now() - _sv0;
        double _ps0 = perf_on() ? perf_now() : 0.0;
        u32 unnorm_dim[16][3];
        u32 unnorm_mask = dr_unnorm_units(dr, unnorm_dim);
        s_fp_ucode_override = (dr->fp_snap && s_fps_arena) ? s_fps_arena + dr->fp_snap - 1u : NULL;
        { int _tr = off_rt_find(dr->rt_off); s_fp_dump_tiny = (_tr >= 0 && s_d3d.off_rt[_tr].w == 1 && s_d3d.off_rt[_tr].h == 1); }
        dr->pso = NULL; dr->pso_pending = 0;
        if (dr->fp_addr) { s_pso_nowait = 1; s_pso_pending = 0; }
        if (dr->fp_addr) dr->pso = vp_get_fp_pso(dr->vs_idx, dr->fp_addr, dr->blend_key,
                                       dr_num_rts(dr),
                                       dr->rt_off ? rsx_surface_dxgi(dr->rt_fmt)
                                                  : DXGI_FORMAT_R8G8B8A8_UNORM,
                                       dr->fp_ctrl, dr_cmask(dr), dr->cull, (dr_cube_mask(dr) | (dr_vol_mask(dr) << 16)),
                                       unnorm_mask, unnorm_dim, dr->zs_key, dr);
        dr->pso_gen = s_pso_gen; dr->pso_pending = s_pso_pending; any_pending |= s_pso_pending;
        s_pso_nowait = s_pso_pending = 0;
        s_fp_ucode_override = NULL;
        if (perf_on()) s_perf_pso += perf_now() - _ps0;
    }
    int post_slot; const u32 post_at = gx_post_at(&post_slot);
    if (gx_hud_keys(post_at)) any_pending = 1;
    /* Everything the batch misses is being built by now, on several threads. Wait for it. */
    for (u32 d = 0; any_pending && d < s_d3d.draw_count && d < MAX_DRAWS; d++) {
        D3D12DrawRecord* dr = &s_d3d.draws[d];
        if (!dr->pso_pending) continue;
        u32 unnorm_dim[16][3]; const u32 unnorm_mask = dr_unnorm_units(dr, unnorm_dim);
        s_fp_ucode_override = (dr->fp_snap && s_fps_arena) ? s_fps_arena + dr->fp_snap - 1u : NULL;
        dr->pso = vp_get_fp_pso(dr->vs_idx, dr->fp_addr, dr->blend_key, dr_num_rts(dr),
                                dr->rt_off ? rsx_surface_dxgi(dr->rt_fmt) : DXGI_FORMAT_R8G8B8A8_UNORM,
                                dr->fp_ctrl, dr_cmask(dr), dr->cull, (dr_cube_mask(dr) | (dr_vol_mask(dr) << 16)),
                                unnorm_mask, unnorm_dim, dr->zs_key, dr);
        dr->pso_gen = s_pso_gen; dr->pso_pending = 0;
        s_fp_ucode_override = NULL;
    }

    /* Transition render target to RENDER_TARGET state */
    D3D12_RESOURCE_BARRIER barrier = {0};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = s_d3d.render_targets[fi];
    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    s_d3d.cmd_list->lpVtbl->ResourceBarrier(s_d3d.cmd_list, 1, &barrier);

    /* Get RTV handle for current frame */
    D3D12_CPU_DESCRIPTOR_HANDLE rtv_handle;
    s_d3d.rtv_heap->lpVtbl->GetCPUDescriptorHandleForHeapStart(s_d3d.rtv_heap, &rtv_handle);
    rtv_handle.ptr += fi * s_d3d.rtv_descriptor_size;

    /* Get DSV handle (single depth buffer shared across frames) */
    D3D12_CPU_DESCRIPTOR_HANDLE dsv_handle;
    s_d3d.dsv_heap->lpVtbl->GetCPUDescriptorHandleForHeapStart(s_d3d.dsv_heap, &dsv_handle);

    if (perf_on()) s_perf_pre += perf_now() - _pre0;
    /* Set render target + depth */
    s_d3d.cmd_list->lpVtbl->OMSetRenderTargets(s_d3d.cmd_list, 1, &rtv_handle, FALSE, &dsv_handle);

    /* Clear color and depth -- but only at the start of a displayed frame. A
     * batch executed WITHOUT a present (frame-clock tick before the flip, or a
     * mid-frame flush) leaves the swapchain on the same back buffer, and the
     * next batch continues that frame: clearing here wiped whatever display
     * draws (NCAA 14's HUD/composite) the earlier batch had already drawn, and
     * the flip then presented a black frame. */
    static int s_prev_presented = 1;
    if (s_prev_presented) {
        s_d3d.cmd_list->lpVtbl->ClearRenderTargetView(
            s_d3d.cmd_list, rtv_handle, s_d3d.clear_color, 0, NULL);
        s_d3d.cmd_list->lpVtbl->ClearDepthStencilView(
            s_d3d.cmd_list, dsv_handle,
            D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL,
            1.0f, 0, 0, NULL);
    }
    s_prev_presented = s_present_this_frame;

    /* Set viewport and scissor */
    D3D12_VIEWPORT viewport = {0, 0, (float)s_d3d.hw, (float)s_d3d.hh, 0.0f, 1.0f};
    D3D12_RECT scissor = {0, 0, (LONG)s_d3d.hw, (LONG)s_d3d.hh};
    s_d3d.cmd_list->lpVtbl->RSSetViewports(s_d3d.cmd_list, 1, &viewport);
    s_d3d.cmd_list->lpVtbl->RSSetScissorRects(s_d3d.cmd_list, 1, &scissor);

    /* Bind pipeline state and push MVP if anything to draw */
    if (s_d3d.pipeline_ready && s_d3d.draw_count > 0) {
        s_d3d.cmd_list->lpVtbl->SetGraphicsRootSignature(s_d3d.cmd_list, s_d3d.root_signature);
        s_d3d.cmd_list->lpVtbl->IASetVertexBuffers(s_d3d.cmd_list, 0, 1, &s_d3d.vb_view);

        /* Make the atlas SRV heap current and bind its table (t0) for textured
         * draws. Safe to set even if no draw is textured. */
        if (s_d3d.tex_ready && s_d3d.srv_heap) {
            ID3D12DescriptorHeap* heaps[] = { s_d3d.srv_heap };
            s_d3d.cmd_list->lpVtbl->SetDescriptorHeaps(s_d3d.cmd_list, 1, heaps);
            D3D12_GPU_DESCRIPTOR_HANDLE gh;
            s_d3d.srv_heap->lpVtbl->GetGPUDescriptorHandleForHeapStart(s_d3d.srv_heap, &gh);
            s_d3d.cmd_list->lpVtbl->SetGraphicsRootDescriptorTable(s_d3d.cmd_list, 1, gh);
        }

        /* Push the MVP matrix from RSX vertex constants slots 0..3.
         * If the game hasn't written any constants (e.g. placeholder data
         * already in clip space), fall back to identity. */
        float mvp[16];
        const rsx_state* st = s_d3d.current_rsx_state;
        int have_mvp = 0;
        if (st) {
            for (u32 r = 0; r < 4; r++) {
                for (u32 c = 0; c < 4; c++) {
                    float v = st->vertex_constants[r][c];
                    mvp[r * 4 + c] = v;
                    if (v != 0.0f) have_mvp = 1;
                }
            }
        }
        if (!have_mvp) {
            memset(mvp, 0, sizeof(mvp));
            mvp[0] = mvp[5] = mvp[10] = mvp[15] = 1.0f; /* identity */
        }
        s_d3d.cmd_list->lpVtbl->SetGraphicsRoot32BitConstants(
            s_d3d.cmd_list, 0 /*root param 0*/, 16, mvp, 0);

        /* D3D12_IQ=1: dump exactly what the GPU is about to see -- the MVP root
         * constants and the first uploaded host vertices. The legacy path draws
         * with no validation errors yet produces zero pixels, so the geometry
         * must be degenerate/off-screen post-VS. */
        { static int _vd = -1;
          if (_vd < 0) { const char* e = getenv("D3D12_IQ"); _vd = e ? 1 : 0; }
          static int _n = 0;
          if (_vd && _n < 3) {
            _n++;
            fprintf(stderr, "[D3D12-DBG] have_mvp=%d draw_count=%u vb_offset=%u\n",
                    have_mvp, s_d3d.draw_count, s_d3d.vb_offset);
            fprintf(stderr, "[D3D12-DBG] mvp rows: [%.2f %.2f %.2f %.2f][%.2f %.2f %.2f %.2f]"
                            "[%.2f %.2f %.2f %.2f][%.2f %.2f %.2f %.2f]\n",
                    mvp[0],mvp[1],mvp[2],mvp[3], mvp[4],mvp[5],mvp[6],mvp[7],
                    mvp[8],mvp[9],mvp[10],mvp[11], mvp[12],mvp[13],mvp[14],mvp[15]);
            if (s_d3d.vb_mapped) {
                /* host vertex = 9 floats (pos3 + col4 + uv2), VERTEX_STRIDE=36 */
                const float* bv = (const float*)s_d3d.vb_mapped;
                for (int k = 0; k < 3; k++) {
                    const float* v = bv + k * 9;
                    fprintf(stderr, "[D3D12-DBG]  hostvert[%d] pos=(%.3f,%.3f,%.3f) col=(%.2f,%.2f,%.2f,%.2f)\n",
                            k, v[0], v[1], v[2], v[3], v[4], v[5], v[6]);
                }
            }
            for (u32 d = 0; d < s_d3d.draw_count && d < 3; d++) {
                const D3D12DrawRecord* dr = &s_d3d.draws[d];
                fprintf(stderr, "[D3D12-DBG]  draw[%u] is_vp=%d is_clear=%d topo=%u cnt=%u vbofs=%u startv=%u rt=%u\n",
                        d, dr->is_vp, dr->is_clear, dr->topology, dr->vertex_count,
                        dr->vb_byte_offset, dr->vb_byte_offset / VERTEX_STRIDE, dr->rt_off);
            }
            fflush(stderr);
          } }

        /* Replay each recorded draw with its own primitive topology and
         * the matching PSO class (triangle / line / point). The PSO class
         * must match the topology or D3D12 rejects the draw. */
        u32 last_topo = 0xFFFFFFFFu;
        ID3D12PipelineState* last_pso = NULL;
        u32 draws = s_d3d.draw_count;
        if (draws > MAX_DRAWS) draws = MAX_DRAWS;
        for (u32 d = 0; d < draws; d++) {
            const D3D12DrawRecord* dr = &s_d3d.draws[d];
            if (dr->is_vp) continue; /* drawn by the VP pass below */

            /* Select PSO: textured triangles (dbgfont) use the atlas PSO;
             * otherwise pick by topology class. */
            ID3D12PipelineState* target_pso = s_d3d.pipeline_state; /* default triangle */
            if (dr->textured && s_d3d.tex_ready && s_d3d.pipeline_state_tex) {
                target_pso = s_d3d.pipeline_state_tex;
            } else if (dr->topology == RSX_TOPOLOGY_POINTS) {
                target_pso = s_d3d.pipeline_state_points
                             ? s_d3d.pipeline_state_points : s_d3d.pipeline_state;
            } else if (dr->topology == RSX_TOPOLOGY_LINES ||
                       dr->topology == RSX_TOPOLOGY_LINE_STRIP) {
                target_pso = s_d3d.pipeline_state_lines
                             ? s_d3d.pipeline_state_lines : s_d3d.pipeline_state;
            }
            if (target_pso != last_pso) {
                s_d3d.cmd_list->lpVtbl->SetPipelineState(s_d3d.cmd_list, target_pso);
                last_pso = target_pso;
            }
            if (dr->topology != last_topo) {
                s_d3d.cmd_list->lpVtbl->IASetPrimitiveTopology(s_d3d.cmd_list, topo_to_d3d(dr->topology));
                last_topo = dr->topology;
            }
            u32 start_vert = dr->vb_byte_offset / VERTEX_STRIDE;
            s_d3d.cmd_list->lpVtbl->DrawInstanced(
                s_d3d.cmd_list, dr->vertex_count, 1, start_vert, 0);
        }
    }

    /* VP pass: real decompiled vertex program + atlas alpha-test PS. Feeds raw
     * float4 attrib0 from vp_vb and the vp_c[] constant bank. */
    if (s_d3d.vp_ready && s_d3d.draw_count > 0) {
        int any = 0;
        for (u32 d = 0; d < s_d3d.draw_count && d < MAX_DRAWS; d++)
            if (s_d3d.draws[d].is_vp) { any = 1; break; }
        /* Textured geometry (dbgfont atlas) uses the sampling PS; untextured 3D
         * (vkcube) uses the colour-only PS. Fall back to whichever exists. */
        ID3D12PipelineState* vpso =
            (s_d3d.tex_ready && s_d3d.pipeline_state_vp) ? s_d3d.pipeline_state_vp
                                                         : s_d3d.pipeline_state_vp_color;
        if (!vpso) vpso = s_d3d.pipeline_state_vp;
        { static int cap = -1, n = 0;
          if (cap < 0) { const char* e = getenv("VP_SUBMIT"); cap = e ? atoi(e) : 0; }
          if (cap && n < cap) { n++;
            u32 nvp = 0, nclr = 0;
            for (u32 d2 = 0; d2 < s_d3d.draw_count && d2 < MAX_DRAWS; d2++) {
                if (s_d3d.draws[d2].is_vp)    nvp++;
                if (s_d3d.draws[d2].is_clear) nclr++;
            }
            fprintf(stderr, "[VPPASS] records=%u is_vp=%u clears=%u any=%d vpso=%p rootsig=%p\n",
                    s_d3d.draw_count, nvp, nclr, any,
                    (void*)vpso, (void*)s_d3d.vp_root_sig); } }
        if (any && vpso) {
            s_d3d.cmd_list->lpVtbl->SetGraphicsRootSignature(s_d3d.cmd_list, s_d3d.vp_root_sig);
            s_d3d.cmd_list->lpVtbl->SetPipelineState(s_d3d.cmd_list, vpso);
            s_d3d.cmd_list->lpVtbl->IASetPrimitiveTopology(s_d3d.cmd_list, D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            s_d3d.cmd_list->lpVtbl->SetGraphicsRootConstantBufferView(s_d3d.cmd_list, 0,
                s_d3d.vp_cb->lpVtbl->GetGPUVirtualAddress(s_d3d.vp_cb));
            ID3D12DescriptorHeap* heaps[] = { s_d3d.srv_heap, s_d3d.samp_heap };
            s_d3d.cmd_list->lpVtbl->SetDescriptorHeaps(s_d3d.cmd_list, s_d3d.samp_heap ? 2 : 1, heaps);
            D3D12_GPU_DESCRIPTOR_HANDLE gh;
            s_d3d.srv_heap->lpVtbl->GetGPUDescriptorHandleForHeapStart(s_d3d.srv_heap, &gh);
            s_d3d.cmd_list->lpVtbl->SetGraphicsRootDescriptorTable(s_d3d.cmd_list, 1, gh);
            int samp_bound[16];
            u64 srv20_bound = 0;                   /* GPU_VTX: root SRV 20 as it stands, 0 = not set under this root signature */
            for (int _s = 0; _s < 16; _s++) samp_bound[_s] = -1;
            D3D12_VERTEX_BUFFER_VIEW vbv;
            vbv.BufferLocation = s_d3d.vp_vb->lpVtbl->GetGPUVirtualAddress(s_d3d.vp_vb)
                               + (u64)s_d3d.vp_parity * MAX_VERTICES * 256;
            vbv.SizeInBytes    = MAX_VERTICES * 256;
            vbv.StrideInBytes  = 256;   /* 16 float4 attrib slots */
            s_d3d.cmd_list->lpVtbl->IASetVertexBuffers(s_d3d.cmd_list, 0, 1, &vbv);
            D3D12_GPU_DESCRIPTOR_HANDLE gh_base;
            s_d3d.srv_heap->lpVtbl->GetGPUDescriptorHandleForHeapStart(s_d3d.srv_heap, &gh_base);
            int cur_rt = -1;                       /* target A: -1 = backbuffer */
            int ib_bound = 0;                      /* the index buffer: 0 none, 1 vp_ib, 2 the mesh cache's buffer */
            int mesh_bound = 0;                    /* the mesh cache's buffer bound as the vertex buffer instead of vp_vb */
            float vp_last_w = 0, vp_last_h = 0;    /* for DRAWARGS */
            float dvp_x = 0, dvp_y = 0, dvp_w = 0, dvp_h = 0;  /* per-draw, for DRAWARGS */
            int cur_m[3] = {-1, -1, -1};           /* MRT B/C/D: -1 = unbound   */
            int cur_z = -1, cur_nc = 0, force_rebind = 0;   /* OffDS bound (-1 = shared buffer) */
            u32 cur_s4 = gx_shown();               /* the bound target's scale (OffRT.s4) */
            D3D12_CPU_DESCRIPTOR_HANDLE cur_dsv = dsv_handle;
            double _rec0 = perf_on() ? perf_now() : 0.0;
            int seen_small_vp = 0, captured = 0;
            u32 next_blit = 0;
            const int fx = gx_fx_on();
            const D3D12DrawRecord* fx_last = NULL; u32 fx_sampled = 0;     /* the draw before this one */
            for (u32 d = 0; d < s_d3d.draw_count && d < MAX_DRAWS; d++) {
                if (fx_last) { gx_after(fx_last, fx_sampled); fx_last = NULL; }
                while (next_blit < blit_count && pending_blits[next_blit].at <= d)
                    record_blit(&pending_blits[next_blit++]);
                const D3D12DrawRecord* dr = &s_d3d.draws[d];
                if (d == post_at) { gp_pass_begin(0xAAu, s_d3d.hw, s_d3d.hh, 0); gx_post(post_slot); }
                if (!dr->is_vp) continue;
                const u32 sampled = dr->is_clear ? 0 : dr_sampled_units(dr);
                if (gx_shown() != 4u && !dr->is_clear)
                    FOR_TEX(dr, _u)
                        if (dr->tex_rt[_u] >= 0 && (sampled & (1u << _u)) && dr_reads_low(dr, _u)) rt_low_refresh(s_d3d.cmd_list, dr->tex_rt[_u]);
                FOR_TEX(dr, _u) {
                    const int ds = dr->tex_ds[_u];
                    if (ds < 0 || dr->tex_rt[_u] < 0 || s_d3d.off_ds[ds].conv_gen == s_d3d.off_ds[ds].gen)
                        continue;
                    /* The surface the last pass had bound changes with nearly every draw, and most draws only have it left
                     * on a unit. One that does read it needs it as it is now: NCAA 14's focus blur runs right after the
                     * scene and took a copy made after an earlier clear, so everything was far away and out of focus. */
                    if (ds == cur_z && !(sampled & (1u << _u))) continue;
                    ds_convert(ds, dr->tex_rt[_u]);
                    s_d3d.cmd_list->lpVtbl->SetGraphicsRootSignature(s_d3d.cmd_list, s_d3d.vp_root_sig);
                    { ID3D12DescriptorHeap* hp2[] = { s_d3d.srv_heap, s_d3d.samp_heap };
                      s_d3d.cmd_list->lpVtbl->SetDescriptorHeaps(s_d3d.cmd_list, s_d3d.samp_heap ? 2 : 1, hp2); }
                    for (int _s = 0; _s < 16; _s++) samp_bound[_s] = -1;
                    srv20_bound = 0;
                    force_rebind = 1;
                }
                if (fx && !dr->is_clear) { gx_before(dr, sampled); fx_last = dr; fx_sampled = sampled; }
                if (s_gx.dirty) {           /* a pass of ours ran since the last draw: bind everything again */
                    ID3D12DescriptorHeap* hp2[] = { s_d3d.srv_heap, s_d3d.samp_heap };
                    s_d3d.cmd_list->lpVtbl->SetGraphicsRootSignature(s_d3d.cmd_list, s_d3d.vp_root_sig);
                    s_d3d.cmd_list->lpVtbl->SetDescriptorHeaps(s_d3d.cmd_list, s_d3d.samp_heap ? 2 : 1, hp2);
                    for (int _s = 0; _s < 16; _s++) samp_bound[_s] = -1;
                    srv20_bound = 0;
                    force_rebind = 1; s_gx.dirty = 0;
                }
                /* The reduced-viewport passes (this title's reflection, drawn
                 * into a region of the same target) finish here -- snapshot
                 * before the full-screen scene overwrites them. */
                if (!dr->is_clear) {
                    if (dr->vp_w && dr->vp_w < s_d3d.width) {
                        seen_small_vp = 1;
                        subvp_note(dr->vp_x, dr->vp_y, dr->vp_w, dr->vp_h);
                    }
                    else if (seen_small_vp && !captured &&
                             dr->vp_w == s_d3d.width && dr->rt_off == 0) {
                        captured = 1;
                        screen_copy_capture(fi);
                        subvp_capture(fi);
                        s_d3d.cmd_list->lpVtbl->OMSetRenderTargets(
                            s_d3d.cmd_list, 1, &rtv_handle, FALSE, &dsv_handle);
                    }
                }
                /* Render-to-texture: retarget when this op's surfaces differ.
                 * A pass with a depth surface binds its OffDS; one without
                 * shares a single depth buffer, cleared per switch. */
                int want  = (dr->rt_off && !dr->no_color) ? off_rt_find(dr->rt_off) : -1;
                /* RT_WANTDBG=<skip>: after <skip> executed draws, log 60 draws'
                 * target resolution (offset -> offscreen slot, no_color, composite). */
                { static long wd = -2, wn = 0;
                  if (wd == -2) { const char* e = getenv("RT_WANTDBG"); wd = e ? atol(e) : -1; }
                  if (wd >= 0 && wn++ >= wd && wn <= wd + 60)
                      fprintf(stderr, "[WANT] d=%u clr=%d rt_off=0x%X no_color=%d want=%d fp=0x%X n=%u composite_src=0x%X vs=%d vshash=%08X\n",
                              d, dr->is_clear, dr->rt_off, dr->no_color, want, dr->fp_addr, dr->vertex_count, s_composite_src,
                              dr->vs_idx, (dr->vs_idx >= 0 && dr->vs_idx < s_d3d.vp_vs_n) ? s_d3d.vp_vs[dr->vs_idx].hash : 0); }
                /* Remember where geometry actually went: off_rt_find() matches
                 * on offset alone and slots share offsets at different sizes,
                 * so the composite cannot just look the source up by address. */
                if (want >= 0) { s_last_drawn_slot = want; s_last_drawn_off = dr->rt_off; }
                int wantm[3];
                for (int _m = 0; _m < 3; _m++)
                    wantm[_m] = (dr->rt_mrt[_m] && !dr->no_color) ? off_rt_find(dr->rt_mrt[_m]) : -1;
                /* The draw's own depth surface, or the shared buffer for a pass
                 * without one (and for display targets, as before). */
                const int wantz = (dr->zeta_off && (want >= 0 || dr->no_color))
                                ? off_ds_find_at(dr->zeta_off, dr_scale(dr)) : -1;
                if (want != cur_rt || wantm[0] != cur_m[0] ||
                    wantm[1] != cur_m[1] || wantm[2] != cur_m[2] ||
                    wantz != cur_z || dr->no_color != cur_nc || force_rebind) {
                    D3D12_CPU_DESCRIPTOR_HANDLE rh[4];
                    UINT nrt = 1;
                    rh[0] = rtv_handle;
                    D3D12_VIEWPORT vp = {0, 0, (float)s_d3d.width, (float)s_d3d.height, 0.0f, 1.0f};
                    if (want >= 0) {
                        off_rt_transition(want, D3D12_RESOURCE_STATE_RENDER_TARGET);
                        rh[0] = off_rt_rtv(want);
                        vp.Width  = (float)s_d3d.off_rt[want].w;
                        vp.Height = (float)s_d3d.off_rt[want].h;
                    }
                    for (int _m = 0; _m < 3 && wantm[_m] >= 0; _m++) {
                        off_rt_transition(wantm[_m], D3D12_RESOURCE_STATE_RENDER_TARGET);
                        rh[nrt++] = off_rt_rtv(wantm[_m]);
                    }
                    cur_dsv = dsv_handle;
                    if (wantz >= 0) {
                        off_ds_transition(wantz, D3D12_RESOURCE_STATE_DEPTH_WRITE);
                        cur_dsv = off_ds_dsv(wantz);
                        if (dr->no_color) {
                            vp.Width  = (float)s_d3d.off_ds[wantz].w;
                            vp.Height = (float)s_d3d.off_ds[wantz].h;
                        }
                    }
                    vp_last_w = vp.Width; vp_last_h = vp.Height;
                    gp_pass_begin(dr->no_color ? dr->zeta_off : dr->rt_off, (u32)vp.Width, (u32)vp.Height, dr->no_color);
                    /* Sizes above are the title's; from here on they are the host surface's. */
                    cur_s4 = want >= 0 ? s_d3d.off_rt[want].s4 : dr->no_color && wantz >= 0 ? s_d3d.off_ds[wantz].s4 : gx_shown();
                    if (cur_s4 & GX_WIDE) { const u32 across = gx_len_x((u32)vp.Width, cur_s4); vp.Width = (float)across; }
                    else vp.Width *= (float)cur_s4 / 4.0f;
                    vp.Height *= gx_up(cur_s4);
                    D3D12_RECT sc = {0, 0, (LONG)vp.Width, (LONG)vp.Height};
                    s_d3d.cmd_list->lpVtbl->OMSetRenderTargets(s_d3d.cmd_list, dr->no_color ? 0 : nrt,
                                                               dr->no_color ? NULL : rh, FALSE, &cur_dsv);
                    s_d3d.cmd_list->lpVtbl->RSSetViewports(s_d3d.cmd_list, 1, &vp);
                    s_d3d.cmd_list->lpVtbl->RSSetScissorRects(s_d3d.cmd_list, 1, &sc);
                    if (wantz >= 0) {
                        /* A depth surface keeps its contents across passes; the
                         * guest clears it when it wants it cleared. */
                        if (!s_d3d.off_ds[wantz].cleared) {
                            s_d3d.cmd_list->lpVtbl->ClearDepthStencilView(s_d3d.cmd_list, cur_dsv,
                                D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL, 1.0f, 0, 0, NULL);
                            s_d3d.off_ds[wantz].cleared = 1; BT_USE(MAX_OFF_RTS + wantz, BT_WHOLE);
                            s_d3d.off_ds[wantz].gen++;
                        }
                    } else if (!force_rebind) {
                        s_d3d.cmd_list->lpVtbl->ClearDepthStencilView(s_d3d.cmd_list, dsv_handle,
                            D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL, 1.0f, 0, 0, NULL);
                    }
                    cur_z = wantz; cur_nc = dr->no_color; force_rebind = 0;
                    /* RT_CLEARDBG=2: magenta-clear the surface the DRAWS bind,
                     * at the moment they bind it. The guest's own clears may go
                     * to a different surface entirely (they do here: clears to
                     * 0xAB0000, draws to 0x1BE0000), so clearing on the clear
                     * path tests the wrong target. Anything not magenta
                     * afterwards was rasterised. */
                    { static int cd2 = -1;
                      if (cd2 < 0) { const char* e = getenv("RT_CLEARDBG"); cd2 = e ? atoi(e) : 0; }
                      if (cd2 >= 2 && want >= 0) {
                          const float mag[4] = {1.0f, 0.0f, 1.0f, 1.0f};
                          s_d3d.cmd_list->lpVtbl->ClearRenderTargetView(
                              s_d3d.cmd_list, off_rt_rtv(want), mag, 0, NULL);
                      } }
                    /* VP_TESTTRI=1: our own triangle, through the game's exact
                     * pipeline -- same vpso, same root signature, same vertex
                     * buffer, same RTV just bound. Written at vertex 1000 so it
                     * cannot collide with the guest's data. Pair with
                     * VP_BYPASS=1 so the shader is a trivial passthrough.
                     *
                     * If this renders, the GPU does read vp_vb and the fault is
                     * in the guest draws' own state. If it does not, nothing
                     * this backend draws reaches a render target at all. */
                    { static int tt = -1;
                      if (tt < 0) { const char* e = getenv("VP_TESTTRI"); tt = e ? atoi(e) : 0; }
                      if (tt && want >= 0 && s_d3d.vp_vb_mapped) {
                          float* vtx = (float*)((char*)s_d3d.vp_vb_mapped
                              + (u64)s_d3d.vp_parity * MAX_VERTICES * 256u
                              + (u64)1000 * 256u);
                          static const float tri[3][4] = {
                              {-2.0f, -2.0f, 0.0f, 1.0f},
                              { 2.0f, -2.0f, 0.0f, 1.0f},
                              { 0.0f,  2.0f, 0.0f, 1.0f} };
                          for (int _v = 0; _v < 3; _v++) {
                              float* dstv = vtx + (size_t)_v * (256u / 4u);
                              dstv[0] = tri[_v][0]; dstv[1] = tri[_v][1];
                              dstv[2] = tri[_v][2]; dstv[3] = tri[_v][3];
                          }
                          s_d3d.cmd_list->lpVtbl->DrawInstanced(s_d3d.cmd_list, 3, 1, 1000, 0);
                          { static int _n = 0;
                            if (PS3_LOG_FIRST(_n, 3)) fprintf(stderr, "[TESTTRI] issued on rt=%d off=0x%08X%c",
                                                  want, s_d3d.off_rt[want].off, 10); }
                      } }
                    cur_rt = want;
                    for (int _m = 0; _m < 3; _m++) cur_m[_m] = wantm[_m];
                }
                gp_draw();
                if (dr->is_clear) {
                    D3D12_CPU_DESCRIPTOR_HANDLE rh =
                        (cur_rt >= 0) ? off_rt_rtv(cur_rt) : rtv_handle;
                    /* RT_CLEARDBG=1: clear offscreen targets to magenta rather
                     * than the guest colour. "0.000% nonzero" cannot tell an
                     * untouched surface from one written black, and that
                     * ambiguity invalidates every read of an offscreen target.
                     * If the surface comes back magenta the clears land and the
                     * draws are writing black; if it stays black, nothing
                     * reaches it at all. */
                    /* Depth/stencil part: one depth buffer serves every
                     * target, and it is reset whenever the pass switches
                     * targets; a clear inside a pass has to land here. */
                    /* A hardware clear covers only the scissor rectangle. NCAA clears one 128x256 tile of a
                     * 2048x256 atlas at a time; clearing the whole target each round wiped the tiles drawn
                     * before it, so the atlas the lit geometry samples came back empty.
                     * RT_CLEAR_SCISSOR=0 restores the whole-target clear for an A/B comparison. */
                    D3D12_RECT clr_rc; UINT clr_n = 0; const D3D12_RECT* clr_p = NULL;
                    { static int cs = -1; if (cs < 0) { const char* e = getenv("RT_CLEAR_SCISSOR"); cs = e ? atoi(e) : 1; }
                      float tw = (cur_rt >= 0) ? (float)s_d3d.off_rt[cur_rt].w : (float)s_d3d.width;
                      float th = (cur_rt >= 0) ? (float)s_d3d.off_rt[cur_rt].h : (float)s_d3d.height;
                      if (cur_nc && cur_z >= 0) { tw = (float)s_d3d.off_ds[cur_z].w; th = (float)s_d3d.off_ds[cur_z].h; }
                      if (cs && dr->clr_sw && dr->clr_sh) {
                          LONG x0 = (LONG)dr->clr_sx, y0 = (LONG)dr->clr_sy;
                          LONG x1 = (LONG)(dr->clr_sx + dr->clr_sw), y1 = (LONG)(dr->clr_sy + dr->clr_sh);
                          if (x1 > (LONG)tw) x1 = (LONG)tw;
                          if (y1 > (LONG)th) y1 = (LONG)th;
                          if (x1 > x0 && y1 > y0 && (x0 > 0 || y0 > 0 || x1 < (LONG)tw || y1 < (LONG)th)) {
                              clr_rc.left = (LONG)gx_len_x((u32)x0, cur_s4); clr_rc.top = (LONG)gx_len((u32)y0, cur_s4);
                              clr_rc.right = (LONG)gx_len_x((u32)x1, cur_s4); clr_rc.bottom = (LONG)gx_len((u32)y1, cur_s4);
                              clr_n = 1; clr_p = &clr_rc;
                              static int cdb = -1, cn = 0; if (cdb < 0) cdb = getenv("RT_CLEAR_RECT_DBG") ? 1 : 0;
                              if (cdb && cn < 200) { cn++; fprintf(stderr, "[CLEARRECT] rt=0x%X %ux%u rect=%ld,%ld-%ld,%ld mask=0x%X\n",
                                      dr->rt_off, (unsigned)tw, (unsigned)th, x0, y0, x1, y1, dr->clear_mask); } } } }
                    if (dr->clear_mask & 0x3u) {
                        D3D12_CLEAR_FLAGS zf = (D3D12_CLEAR_FLAGS)
                            (((dr->clear_mask & 0x1u) ? D3D12_CLEAR_FLAG_DEPTH : 0) |
                             ((dr->clear_mask & 0x2u) ? D3D12_CLEAR_FLAG_STENCIL : 0));
                        s_d3d.cmd_list->lpVtbl->ClearDepthStencilView(s_d3d.cmd_list, cur_dsv,
                            zf, dr->clear_z, dr->clear_s, clr_n, clr_p);
                        if (cur_z >= 0) { BT_USE(MAX_OFF_RTS + cur_z, !clr_n && (dr->clear_mask & 3u) == 3u ? BT_WHOLE : BT_OLD); s_d3d.off_ds[cur_z].cleared = 1; s_d3d.off_ds[cur_z].gen++; }
                    }
                    if (!(dr->clear_mask & 0xF0u) || dr->no_color)
                        continue;
                    { static int cd = -1;
                      if (cd < 0) { const char* e = getenv("RT_CLEARDBG"); cd = e ? atoi(e) : 0; }
                      if (cd && cur_rt >= 0) {
                          const float mag[4] = {1.0f, 0.0f, 1.0f, 1.0f};
                          s_d3d.cmd_list->lpVtbl->ClearRenderTargetView(s_d3d.cmd_list, rh, mag, 0, NULL);
                      } else
                          s_d3d.cmd_list->lpVtbl->ClearRenderTargetView(s_d3d.cmd_list, rh, dr->cc, clr_n, clr_p); }
                    for (int _m = 0; _m < 3; _m++)
                        if (cur_m[_m] >= 0) {
                            D3D12_CPU_DESCRIPTOR_HANDLE rhm = off_rt_rtv(cur_m[_m]);
                            s_d3d.cmd_list->lpVtbl->ClearRenderTargetView(s_d3d.cmd_list, rhm, dr->cc, clr_n, clr_p);
                        }
                    BT_USE(cur_rt, clr_n ? BT_OLD : BT_WHOLE); for (int _m = 0; _m < 3; _m++) BT_USE(cur_m[_m], clr_n ? BT_OLD : BT_WHOLE);
                    rt_note_write(cur_rt);
                    for (int _m = 0; _m < 3; _m++) rt_note_write(cur_m[_m]);
                    continue;
                }
                /* Per-draw pipeline: prefer the guest's own compiled FP; fall
                 * back to the hardcoded atlas/colour PS pair. */
                ID3D12PipelineState* dpso = dr->pso_gen == s_pso_gen ? dr->pso : NULL;
                if (!dpso && dr->fp_addr) {
                    u32 unnorm_dim[16][3];
                    const u32 unnorm_mask = dr_unnorm_units(dr, unnorm_dim);
                    s_fp_ucode_override = (dr->fp_snap && s_fps_arena) ? s_fps_arena + dr->fp_snap - 1u : NULL;
                    { int _tr = off_rt_find(dr->rt_off); s_fp_dump_tiny = (_tr >= 0 && s_d3d.off_rt[_tr].w == 1 && s_d3d.off_rt[_tr].h == 1); }
                    dpso = vp_get_fp_pso(dr->vs_idx, dr->fp_addr, dr->blend_key, dr_num_rts(dr),
                                         dr->rt_off ? rsx_surface_dxgi(dr->rt_fmt) : DXGI_FORMAT_R8G8B8A8_UNORM,
                                         dr->fp_ctrl, dr_cmask(dr), dr->cull,
                                         (dr_cube_mask(dr) | (dr_vol_mask(dr) << 16)),
                                         unnorm_mask, unnorm_dim, dr->zs_key, dr);
                    s_fp_ucode_override = NULL;
                }
                /* PSO_NULL_DBG=<n>: report draws whose guest FP pipeline is missing
                 * (they fall back to the atlas PS, which discards most pixels). */
                { static long pn = -2; if (pn == -2) { const char* e = getenv("PSO_NULL_DBG"); pn = e ? atol(e) : 0; }
                  if (pn > 0 && !dpso) { pn--;
                      fprintf(stderr, "[PSONULL] d=%u fp=0x%X vs=%d rt=0x%X n=%u blend=%u zs=0x%llX\n", d, dr->fp_addr,
                              dr->vs_idx, dr->rt_off, dr->vertex_count, (unsigned)dr->blend_key, (unsigned long long)dr->zs_key); } }
                /* GPU_VTX: such a record has no converted vertices for the fallback pipeline to read, only vertex numbers. */
                if (!dpso && dr->gpufetch) {
                    static int told; if (!told++) fprintf(stderr, "[GPU_VTX] a draw without its pipeline is left out (fp=0x%X)%c", dr->fp_addr, 10);
                    continue;
                }
                s_d3d.cmd_list->lpVtbl->SetPipelineState(s_d3d.cmd_list,
                                                         dpso ? dpso : vpso);
                s_d3d.cmd_list->lpVtbl->OMSetStencilRef(s_d3d.cmd_list, dr->stencil_ref & 0xFFu);
                if (cur_z >= 0 && (dr->zs_key & (2u | (1u << 5)))) s_d3d.off_ds[cur_z].gen++;
                /* Per-draw viewport: the guest rect when sane, else the
                 * full target. Scissor tracks the same rect. */
                {
                    float tw = (cur_rt >= 0) ? (float)s_d3d.off_rt[cur_rt].w : (float)s_d3d.width;
                    float th = (cur_rt >= 0) ? (float)s_d3d.off_rt[cur_rt].h : (float)s_d3d.height;
                    if (cur_nc && cur_z >= 0) {
                        tw = (float)s_d3d.off_ds[cur_z].w;
                        th = (float)s_d3d.off_ds[cur_z].h;
                    }
                    D3D12_VIEWPORT dvp = {0, 0, tw, th, 0.0f, 1.0f};
                    if (dr->vp_w >= 2 && dr->vp_h >= 2 &&
                        (float)(dr->vp_x + dr->vp_w) <= tw + 0.5f &&
                        (float)(dr->vp_y + dr->vp_h) <= th + 0.5f) {
                        dvp.TopLeftX = (float)dr->vp_x;
                        dvp.TopLeftY = (float)dr->vp_y;
                        dvp.Width    = (float)dr->vp_w;
                        dvp.Height   = (float)dr->vp_h;
                    }
                    dvp_x = dvp.TopLeftX; dvp_y = dvp.TopLeftY;
                    dvp_w = dvp.Width;    dvp_h = dvp.Height;
                    const float up = gx_up(cur_s4);
                    if (cur_s4 & GX_WIDE) {     /* its edges, each to the nearest host pixel: viewports that touch still do */
                        const u32 x0 = gx_len_x((u32)dvp.TopLeftX, cur_s4), x1 = gx_len_x((u32)(dvp.TopLeftX + dvp.Width), cur_s4);
                        dvp.TopLeftX = (float)x0; dvp.Width = (float)(x1 - x0); dvp.TopLeftY *= up; dvp.Height *= up;
                    } else { dvp.TopLeftX *= up; dvp.TopLeftY *= up; dvp.Width *= up; dvp.Height *= up; }
                    D3D12_RECT dsc = {(LONG)dvp.TopLeftX, (LONG)dvp.TopLeftY,
                                      (LONG)(dvp.TopLeftX + dvp.Width),
                                      (LONG)(dvp.TopLeftY + dvp.Height)};
                    s_d3d.cmd_list->lpVtbl->RSSetViewports(s_d3d.cmd_list, 1, &dvp);
                    s_d3d.cmd_list->lpVtbl->RSSetScissorRects(s_d3d.cmd_list, 1, &dsc);
                }
                /* Mipmapped textures built from render targets: refresh the
                 * copy if a level was drawn since, then count this draw's writes. */
                FOR_TEX(dr, _u)
                    if (dr->tex_chain[_u] >= 0) mip_chain_refresh(dr->tex_chain[_u]);
                BT_USE(cur_rt, BT_OLD); for (int _m = 0; _m < 3; _m++) BT_USE(cur_m[_m], BT_OLD);
                if (cur_z >= 0) BT_USE(MAX_OFF_RTS + cur_z, BT_OLD);
                rt_note_write(cur_rt);
                for (int _m = 0; _m < 3; _m++) rt_note_write(cur_m[_m]);
                /* Per-draw textures: bind this draw's t0-t3 SRV window.
                 * Any sampled offscreen RT transitions to PSR first (never
                 * one of the currently-bound colour targets). */
                FOR_TEX(dr, _u) {
                    int rt = dr->tex_rt[_u];
                    int ds = dr->tex_ds[_u];
                    if (ds >= 0 && rt < 0 && ds != cur_z)
                        off_ds_transition(ds, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
                    if (rt >= 0 && rt != cur_rt &&
                        rt != cur_m[0] && rt != cur_m[1] && rt != cur_m[2])
                        off_rt_transition(rt, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
                }
                /* A unit sampling a target this draw writes: sample a copy. One set but not sampled gets nothing: a copy
                 * of the whole target for each such draw took 7 ms of a frame at 720p and 60 ms at 2160p. */
                FOR_TEX(dr, _u) {
                    int rt = dr->tex_rt[_u];
                    if (rt >= 0 && (rt == cur_rt || rt == cur_m[0] || rt == cur_m[1] || rt == cur_m[2])) {
                        const int read = (sampled >> _u) & 1u;
                        { static int told; if (dr->tex_same && !told++) fprintf(stderr, "[D3D12] draw %u writes a surface it reads and shares its textures%c", d, 10); }     /* never: tex_own */
                        ID3D12Resource* fc = read ? rt_feedback_copy(rt) : NULL;
                        if (fc || !read) srv_write(DRAW_SRV_WINDOW(d) + (u32)_u, fc,
                                          (DXGI_FORMAT)s_d3d.off_rt[rt].dxgi,
                                          rt_srv_mapping(s_d3d.off_rt[rt].dxgi, dr->tex[_u].fmt, dr->tex[_u].ctrl1));
                    }
                }
                D3D12_GPU_DESCRIPTOR_HANDLE gh = gh_base;
                gh.ptr += (u64)DRAW_SRV_WINDOW(dr->tex_same ? dr->tex_same - 1u : d) * s_d3d.srv_inc;
                s_d3d.cmd_list->lpVtbl->SetGraphicsRootDescriptorTable(s_d3d.cmd_list, 1, gh);
                if (s_d3d.samp_heap) {
                    D3D12_GPU_DESCRIPTOR_HANDLE sb;
                    s_d3d.samp_heap->lpVtbl->GetGPUDescriptorHandleForHeapStart(s_d3d.samp_heap, &sb);
                    for (int _u = 0; _u < 16; _u++) {
                        const int si = vp_sampler(dr, _u);
                        if (si == samp_bound[_u]) continue;
                        samp_bound[_u] = si;
                        D3D12_GPU_DESCRIPTOR_HANDLE sh = sb;
                        sh.ptr += (u64)si * s_d3d.samp_inc;
                        s_d3d.cmd_list->lpVtbl->SetGraphicsRootDescriptorTable(s_d3d.cmd_list, 3 + _u, sh);
                    }
                }
                /* Per-draw constants: this draw's vp_cb + FP texscale slots. */
                { static long cx = -2, cn = 0;   /* CB_EXEC_DBG=<skip>: what the GPU will read */
                  if (cx == -2) { const char* e = getenv("CB_EXEC_DBG"); cx = e ? atol(e) : -1; }
                  if (cx >= 0 && cn++ >= cx && cn <= cx + 40) {
                      const float* g = (const float*)((char*)s_d3d.vp_cb_mapped
                          + ((u64)s_d3d.vp_parity * MAX_DRAWS + vc_slot(dr)) * VP_CB_STRIDE);
                      fprintf(stderr, "[CBEXEC] d=%u cb_slot=%u parity=%d vs=%d c466=(%g %g) c467=(%g %g) posscale=(%g %g %g)\n",
                              d, dr->cb_slot, s_d3d.vp_parity, dr->vs_idx, g[466*4], g[466*4+1], g[467*4], g[467*4+1],
                              g[512*4], g[512*4+1], g[512*4+2]); } }
                s_d3d.cmd_list->lpVtbl->SetGraphicsRootConstantBufferView(s_d3d.cmd_list, 0,
                    s_d3d.vp_cb->lpVtbl->GetGPUVirtualAddress(s_d3d.vp_cb)
                    + ((u64)s_d3d.vp_parity * MAX_DRAWS + vc_slot(dr)) * VP_CB_STRIDE);
                if (s_d3d.vp_fpcb)
                    s_d3d.cmd_list->lpVtbl->SetGraphicsRootConstantBufferView(s_d3d.cmd_list, 2,
                        s_d3d.vp_fpcb->lpVtbl->GetGPUVirtualAddress(s_d3d.vp_fpcb)
                        + ((u64)s_d3d.vp_parity * MAX_DRAWS + dr->cb_slot) * VP_FPCB_STRIDE);
                if (dr->gpufetch && s_gf_raw && s_gf_cb) {
                    /* A kept mesh has its attribute lines and its bytes in the mesh cache's buffer, any other draw in this
                     * batch's half of the ring. */
                    s_d3d.cmd_list->lpVtbl->SetGraphicsRootConstantBufferView(s_d3d.cmd_list, 19,
                        dr->gf_desc1 && s_mc_buf ? s_mc_buf->lpVtbl->GetGPUVirtualAddress(s_mc_buf) + (dr->gf_desc1 - 1u)
                        : s_gf_cb->lpVtbl->GetGPUVirtualAddress(s_gf_cb)
                        + ((u64)s_d3d.vp_parity * MAX_DRAWS + dr->cb_slot) * GF_CB_STRIDE);
                    const u64 a20 = dr->mesh && s_mc_buf ? s_mc_buf->lpVtbl->GetGPUVirtualAddress(s_mc_buf)
                                                         : s_gf_raw->lpVtbl->GetGPUVirtualAddress(s_gf_raw) + (u64)s_d3d.vp_parity * GF_RAW_SIZE;
                    if (a20 != srv20_bound) { s_d3d.cmd_list->lpVtbl->SetGraphicsRootShaderResourceView(s_d3d.cmd_list, 20, a20); srv20_bound = a20; }
                }
                /* DRAWARGS=<N>: the arguments actually handed to the GPU, plus
                 * the target they are aimed at. A zero vertex count, or a start
                 * vertex past the buffer, rasterises nothing while every other
                 * check upstream still says the draw is fine. */
                { static int dcap = -1, dn = 0; static u32 dsw = 0, dsh = 0, dsz = 0;
                  if (dcap < 0) { const char* e = getenv("DRAWARGS"); dcap = e ? atoi(e) : 0; }
                  if (!dsz) { dsz = 1; const char* z = getenv("DRAWARGS_SIZE"); if (z) sscanf(z, "%ux%u", &dsw, &dsh); }
                  const int dsz_ok = !dsw || (cur_rt >= 0 && s_d3d.off_rt[cur_rt].w == dsw && s_d3d.off_rt[cur_rt].h == dsh);
                  if (dcap && dn < dcap && dsz_ok) { dn++;
                      D3D12_CPU_DESCRIPTOR_HANDLE _rh =
                          (cur_rt >= 0) ? off_rt_rtv(cur_rt) : rtv_handle;
                      fprintf(stderr, "[DRAWARGS] verts=%u start=%u rt=%d rec=0x%08X bound=0x%08X"
                              " tex0=0x%08X texrt=%d dvp=%.0f,%.0f %.0fx%.0f idx=%d ni=%u pso=%s%c",
                              dr->vertex_count, dr->vb_byte_offset / 256, cur_rt,
                              dr->rt_off,
                              (cur_rt >= 0) ? s_d3d.off_rt[cur_rt].off : 0u,
                              dr->tex[0].raw, dr->tex_rt[0],
                              (double)dvp_x, (double)dvp_y,
                              (double)dvp_w, (double)dvp_h, dr->indexed, dr->index_count,
                              dpso ? "guest-fp" : "fallback", 10); } }
                /* RT_REBIND=1: re-issue OMSetRenderTargets immediately before
                 * every draw instead of only when the target changes. A clear
                 * proves the RTV descriptor is good but not that the binding is
                 * still live at draw time -- ClearRenderTargetView writes
                 * through the descriptor and never consults the OM. If anything
                 * between the retarget and here drops the binding, this restores
                 * it. */
                { static int rb = -1;
                  if (rb < 0) { const char* e = getenv("RT_REBIND"); rb = e ? atoi(e) : 0; }
                  if (rb) {
                      D3D12_CPU_DESCRIPTOR_HANDLE brh[4];
                      UINT bn = 1;
                      brh[0] = (cur_rt >= 0) ? off_rt_rtv(cur_rt) : rtv_handle;
                      for (int _m = 0; _m < 3; _m++)
                          if (cur_m[_m] >= 0) brh[bn++] = off_rt_rtv(cur_m[_m]);
                      s_d3d.cmd_list->lpVtbl->OMSetRenderTargets(
                          s_d3d.cmd_list, bn, brh, FALSE, &cur_dsv);
                  } }
                /* A GPU_VTX record reads no vertex buffer: the one bound stays. Its indices are in the mesh cache's buffer
                 * when it draws a kept mesh, like those of a converted one. */
                if (!dr->gpufetch && (dr->mesh ? 1 : 0) != mesh_bound) {
                    mesh_bound = dr->mesh ? 1 : 0; ib_bound = 0;
                    D3D12_VERTEX_BUFFER_VIEW mv = vbv;
                    if (mesh_bound) { mv.BufferLocation = s_mc_buf->lpVtbl->GetGPUVirtualAddress(s_mc_buf); mv.SizeInBytes = s_mc_size; }
                    s_d3d.cmd_list->lpVtbl->IASetVertexBuffers(s_d3d.cmd_list, 0, 1, &mv);
                }
                if (dr->indexed) {
                    if (dr->mesh) {
                        if (ib_bound != 2) {
                            D3D12_INDEX_BUFFER_VIEW mi = { s_mc_buf->lpVtbl->GetGPUVirtualAddress(s_mc_buf), s_mc_size, DXGI_FORMAT_R32_UINT };
                            s_d3d.cmd_list->lpVtbl->IASetIndexBuffer(s_d3d.cmd_list, &mi);
                            ib_bound = 2;
                        }
                    } else if (ib_bound != 1) {
                        D3D12_INDEX_BUFFER_VIEW ibv;
                        ibv.BufferLocation = s_d3d.vp_ib->lpVtbl->GetGPUVirtualAddress(s_d3d.vp_ib)
                                           + (u64)s_d3d.vp_parity * VP_MAX_INDICES * 4;
                        ibv.SizeInBytes = VP_MAX_INDICES * 4;
                        ibv.Format = DXGI_FORMAT_R32_UINT;
                        s_d3d.cmd_list->lpVtbl->IASetIndexBuffer(s_d3d.cmd_list, &ibv);
                        ib_bound = 1;
                    }
                    s_d3d.cmd_list->lpVtbl->DrawIndexedInstanced(s_d3d.cmd_list,
                        dr->index_count, 1, dr->ib_first, (INT)(dr->vb_byte_offset / 256), 0);
                } else
                s_d3d.cmd_list->lpVtbl->DrawInstanced(s_d3d.cmd_list,
                    dr->vertex_count, 1, dr->vb_byte_offset / 256, 0);
                /* VP_SUBMIT=<N>: prove the VP pass actually reaches the GPU.
                 * "records exist" and "draws were submitted" are different
                 * claims, and every blank-output investigation conflates them. */
                { static int cap = -1, n = 0;
                  if (cap < 0) { const char* e = getenv("VP_SUBMIT"); cap = e ? atoi(e) : 0; }
                  if (cap && n < cap) { n++;
                    fprintf(stderr, "[VPSUBMIT] draw[%u] verts=%u pso=%s vp=%ux%u tex0=0x%X(set=%d) tex1=0x%X slot=%d fp=0x%X%c",
                            d, dr->vertex_count, dpso ? "guest-fp" : "fallback",
                            dr->vp_w, dr->vp_h, dr->tex[0].raw, (int)TEX_ON(dr, 0),
                            dr->tex[1].raw, dr->tex_slot, dr->fp_addr, 10);
                    fprintf(stderr, "            vs_idx=%d cb_slot=%u vbofs=%u cull=%u blend=%d%c",
                            dr->vs_idx, dr->cb_slot, dr->vb_byte_offset / 256,
                            dr->cull, dr->blend, 10); } }
            }
            if (fx_last) gx_after(fx_last, fx_sampled);
            if (perf_on()) s_perf_gpu += perf_now() - _rec0;   /* reuse: record time */
            while (next_blit < blit_count) record_blit(&pending_blits[next_blit++]);
            /* Leave the backbuffer bound for the dump/present epilogue. */
            if (cur_rt >= 0 || s_gx.dirty) {
                s_d3d.cmd_list->lpVtbl->OMSetRenderTargets(s_d3d.cmd_list, 1, &rtv_handle, FALSE, &dsv_handle);
                D3D12_VIEWPORT vp = {0, 0, (float)s_d3d.hw, (float)s_d3d.hh, 0.0f, 1.0f};
                D3D12_RECT sc = {0, 0, (LONG)s_d3d.hw, (LONG)s_d3d.hh};
                s_d3d.cmd_list->lpVtbl->RSSetViewports(s_d3d.cmd_list, 1, &vp);
                s_d3d.cmd_list->lpVtbl->RSSetScissorRects(s_d3d.cmd_list, 1, &sc);
            }
        }
    }

    if (perf_on()) s_perf_rf += perf_now() - _rf0;
    /* MEMPEEK=<hex addr>:<n>: n big-endian floats at a guest address each frame,
     * with a min/max so a buffer of constants is distinguishable from real data. */
    { const char* mp = env_str("MEMPEEK", &s_env_mempeek);
      if (mp) { extern uint8_t* vm_base; static int _n = 0;
        u32 addr = 0; int cnt = 8; sscanf(mp, "%x:%d", &addr, &cnt);
        if (vm_base && addr && PS3_LOG_FIRST(_n, 6)) {
            float lo = 1e30f, hi = -1e30f; u32 nz = 0;
            for (int i = 0; i < cnt; i++) {
                const u8* q = vm_base + addr + i * 4;
                u32 bits = ((u32)q[0]<<24)|((u32)q[1]<<16)|((u32)q[2]<<8)|q[3];
                float f; memcpy(&f, &bits, 4);
                if (f == f && f < 1e30f && f > -1e30f) { if (f < lo) lo = f; if (f > hi) hi = f; }
                if (bits) nz++;
            }
            fprintf(stderr, "[MEMPEEK] 0x%08X n=%d nonzero=%u range[%g..%g]%c",
                    addr, cnt, nz, lo, hi, 10);
        } } }
    /* VRAMSCAN=1: which 64 KB blocks of guest memory change between frames.
     * "nothing writes the buffer we read" is only half an answer -- this says
     * where the producer IS writing, so the two can be matched up. */
    { static int vs = -1; if (vs < 0) vs = getenv("VRAMSCAN") ? 1 : 0;
      if (vs) { extern uint8_t* vm_base;
        static u32 prev[512]; static int have = 0; static int reported = 0;
        u32 base = 0xC6000000u; u32 nblk = 512;          /* 32 MB window */
        const char* bs = getenv("VRAMSCAN_BASE");
        if (bs) base = (u32)strtoul(bs, NULL, 0);
        if (vm_base && reported < 6) {
            u32 changed = 0; char list[512]; int ln = 0;
            for (u32 b = 0; b < nblk; b++) {
                const u8* p = vm_base + base + b * 0x10000u;
                u32 h = 2166136261u;
                for (u32 i = 0; i < 0x10000u; i += 61) h = (h ^ p[i]) * 16777619u;
                if (have && h != prev[b]) { changed++;
                    if (ln < 400) ln += snprintf(list + ln, sizeof(list) - ln,
                                                 " +0x%X", b * 0x10000u); }
                prev[b] = h;
            }
            if (have && changed) { reported++;
                fprintf(stderr, "[VRAMSCAN] base=0x%08X %u/512 blocks changed:%s%c",
                        base, changed, list, 10); }
            have = 1;
        } } }
    /* FRAME_BUDGET=1: geometry a frame asked for vs what the batch can hold.
     * Reported from render_frame so it works under RSX_ACCUM_FRAME too -- it
     * used to live in the clear-boundary present path, which accum bypasses, so
     * it silently produced nothing in exactly the configuration being used. */
    { static int fb = -1;
      if (fb < 0) { const char* e = getenv("FRAME_BUDGET"); fb = e ? atoi(e) : 0; }
      if (fb && s_req_draws) { static int n = 0; if (PS3_LOG_FIRST(n, 40))
        fprintf(stderr, "[BUDGET] frame: requested %llu verts / %llu draws, "
                        "buffer holds %u verts, %llu draws truncated%c",
                (unsigned long long)s_req_verts, (unsigned long long)s_req_draws,
                MAX_VERTICES, (unsigned long long)s_drop_draws, 10); }
      s_req_verts = 0; s_req_draws = 0; s_drop_draws = 0; }
    if (perf_on()) {
        static double s_t_prev = 0.0; static int s_n = 0;
        double now = perf_now();
        if (s_t_prev > 0.0) s_perf_frame += now - s_t_prev;
        s_t_prev = now;
        if (++s_n % 20 == 0) {
            double fr = s_perf_frame > 0 ? s_perf_frame : 1;
            fprintf(stderr, "[PERF] %.2f batches/s | tex %.2fs (%.0f%%, %d calls) | vtx %.2fs"
                            " (%.0f%%, %.0fk verts) | render_frame %.2fs (%.0f%%)"
                            " | prepass %.2fs (%.0f%%) [srv %.2fs %.0f%% | pso %.2fs %.0f%% %d calls %d MISS %dKB hashed] | guest %.2fs (%.0f%%)%c",
                    20.0 / fr,
                    s_perf_tex, 100.0 * s_perf_tex / fr, s_perf_ntex,
                    s_perf_vtx, 100.0 * s_perf_vtx / fr,
                    (double)s_perf_nverts / 1000.0,
                    s_perf_rf, 100.0 * s_perf_rf / fr,
                    s_perf_pre, 100.0 * s_perf_pre / fr,
                    s_perf_srv, 100.0 * s_perf_srv / fr,
                    s_perf_pso, 100.0 * s_perf_pso / fr,
                    s_perf_pso_calls, s_perf_pso_miss, s_perf_pso_hashbytes / 1024,
                    fr - s_perf_rf, 100.0 * (fr - s_perf_rf) / fr, 10);
            s_perf_frame = 0.0; s_perf_tex = 0.0; s_perf_vtx = 0.0; s_perf_rf = 0.0;
            s_perf_gpu = 0.0; s_perf_pre = 0.0; s_perf_srv = 0.0; s_perf_pso = 0.0;
            s_perf_pso_calls = 0; s_perf_pso_miss = 0; s_perf_pso_hashbytes = 0;
            s_perf_ntex = 0; s_perf_texbytes = 0; s_perf_nverts = 0;
        }
    }
    { static int dt = -1;
      if (dt < 0) { const char* e = getenv("RSX_DBG_TRACK"); dt = e ? atoi(e) : 0; }
      if (dt) { static int fr = 0; fr++;
        if (s_lock_n)
            fprintf(stderr, "[RSX_DBG_TRACK] frame %d: %u duck draws, ndc=(%.3f,%.3f)%c",
                    fr, s_lock_n, (float)(s_lock_sx/s_lock_n), (float)(s_lock_sy/s_lock_n), 10);
        else if (fr % 20 == 0)
            fprintf(stderr, "[RSX_DBG_TRACK] frame %d: NO duck draws%c", fr, 10);
      } }
    if (s_lock_n) {                       /* publish this frame's centroid */
        s_lock_x = (float)(s_lock_sx / s_lock_n);
        s_lock_y = (float)(s_lock_sy / s_lock_n);
        s_lock_valid = 1;
        s_lock_sx = s_lock_sy = 0.0; s_lock_n = 0;
    }
    s_dbg_last_draws = s_d3d.draw_count;
    for (u32 _i = 0; _i < s_d3d.draw_count && _i < MAX_DRAWS; _i++) s_cap_fpsnap[_i] = s_d3d.draws[_i].fp_snap;
    s_d3d.vb_offset  = 0; /* reset for next frame */
    s_d3d.vp_vb_offset = 0; s_gf_raw_off = 0; s_gf_rawgen++; s_fps_off = 0; s_fps_last = 0;
    s_d3d.vp_ib_offset = 0;
    for (u32 _i = 0; _i < s_d3d.draw_count && _i < MAX_DRAWS; _i++) { s_d3d.draws[_i].indexed = 0; s_d3d.draws[_i].mesh = 0; s_d3d.draws[_i].gpufetch = 0; s_d3d.draws[_i].fp_snap = 0; }
    mesh_batch_end();
    s_ix_run_valid = 0;
    blit_count = 0;
    s_d3d.draw_count = 0; te_batch_end();
    s_d3d.vp_parity ^= 1;  /* next frame's records go to the other half */

    /* Debug: RTT_SAVERT=<hex raw offset>[:frame] copies that offscreen RT
     * into a readback buffer this frame and writes rt_save.bmp (half-float
     * RTs are tonemapped |v| -> byte). */
    static ID3D12Resource* s_rtsave_buf = NULL;
    static u32 s_rtsave_state = 0;   /* 1 = copy queued this frame */
    static u32 s_rtsave_w, s_rtsave_h, s_rtsave_pitch, s_rtsave_dxgi;
    { const char* sv = env_str("RTT_SAVERT", &s_env_rtt_savert);
      static int _done = 0;
      static u32 _skip = 0xFFFFFFFFu;
      if (_skip == 0xFFFFFFFFu) { const char* sk = getenv("RTT_SAVERT_SKIP");
          _skip = sk ? (u32)strtoul(sk, NULL, 0) : 0; }   /* frame 60 is far too
          early for a title that takes a minute to reach its menu */
      /* RTT_SAVERT_AFTER=<seconds> triggers on wall time instead of a frame
       * count. This title runs its menu at a few frames a second, so a frame
       * number is not a usable way to say "once it has settled". */
      static u32 _after = 0xFFFFFFFFu;
      if (_after == 0xFFFFFFFFu) { const char* sa = getenv("RTT_SAVERT_AFTER");
          _after = sa ? (u32)strtoul(sa, NULL, 0) : 0; }
      static clock_t _t0 = 0;
      if (!_t0) _t0 = clock();
      const int _due = _after
          ? ((u32)((clock() - _t0) / CLOCKS_PER_SEC) >= _after)
          : (s_d3d.frame_count > 60 + _skip);
      { static int _p1 = 0;
        if (sv && _due && !_p1) { _p1 = 1;
            printf("[RTT_SAVERT] due: want=0x%lX found_rt=%d frame=%u\n",
                   strtoul(sv, NULL, 16), off_rt_find((u32)strtoul(sv, NULL, 16)),
                   (unsigned)s_d3d.frame_count); fflush(stdout); } }
      if (sv && !_done && _due) {
        int rt = off_rt_find((u32)strtoul(sv, NULL, 16));
        fprintf(stderr, "[RTT_SAVERT] rt=%d res=%p\n", rt, rt >= 0 ? (void*)s_d3d.off_rt[rt].res : NULL);
        if (rt >= 0 && s_d3d.off_rt[rt].res) {
            OffRT* r = &s_d3d.off_rt[rt];
            u32 bpp = (r->dxgi == DXGI_FORMAT_R16G16B16A16_FLOAT) ? 8 :
                      (r->dxgi == DXGI_FORMAT_R32G32B32A32_FLOAT) ? 16 : 4;
            const u32 rw = rt_hw(r), rh = rt_hh(r), pitch = (rw * bpp + 255) & ~255u;
            fprintf(stderr, "[RTT_SAVERT] rt=%d w=%u h=%u bpp=%u pitch=%u dxgi=%d bytes=%llu\n",
                    rt, rw, rh, bpp, pitch, (int)r->dxgi,
                    (unsigned long long)((u64)pitch * rh));
            if (!s_rtsave_buf) {
                D3D12_HEAP_PROPERTIES hp = {0}; hp.Type = D3D12_HEAP_TYPE_READBACK;
                D3D12_RESOURCE_DESC rd = {0};
                rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
                rd.Width = (u64)pitch * rh; rd.Height = 1; rd.DepthOrArraySize = 1;
                rd.MipLevels = 1; rd.SampleDesc.Count = 1;
                rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
                s_d3d.device->lpVtbl->CreateCommittedResource(
                    s_d3d.device, &hp, D3D12_HEAP_FLAG_NONE, &rd,
                    D3D12_RESOURCE_STATE_COPY_DEST, NULL,
                    &IID_ID3D12Resource, (void**)&s_rtsave_buf);
            }
            if (!s_rtsave_buf) fprintf(stderr, "[RTT_SAVERT] readback buffer alloc FAILED\n");
            if (s_rtsave_buf) {
                off_rt_transition(rt, D3D12_RESOURCE_STATE_COPY_SOURCE);
                D3D12_TEXTURE_COPY_LOCATION cdst = {0}, csrc = {0};
                cdst.pResource = s_rtsave_buf;
                cdst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                cdst.PlacedFootprint.Footprint.Format   = (DXGI_FORMAT)r->dxgi;
                cdst.PlacedFootprint.Footprint.Width    = rw;
                cdst.PlacedFootprint.Footprint.Height   = rh;
                cdst.PlacedFootprint.Footprint.Depth    = 1;
                cdst.PlacedFootprint.Footprint.RowPitch = pitch;
                csrc.pResource = r->res;
                csrc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                s_d3d.cmd_list->lpVtbl->CopyTextureRegion(s_d3d.cmd_list, &cdst, 0, 0, 0, &csrc, NULL);
                off_rt_transition(rt, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
                s_rtsave_state = 1;
                s_rtsave_w = rw; s_rtsave_h = rh;
                s_rtsave_pitch = pitch; s_rtsave_dxgi = r->dxgi;
                fprintf(stderr, "[RTT_SAVERT] copy queued: rt=%d %ux%u pitch=%u\n",
                        rt, rw, rh, pitch);
                _done = 1;
            }
        }
      } }

    /* CELLMARK_DUMP_MINDRAWS=<N>: only consider frames carrying at least N draw
     * records. Most render_frame calls come from the guest flip with a batch the
     * clear boundary already drained, so they present an empty backbuffer -- and
     * sampling those wastes every dump on a black image while the frames that do
     * hold the scene go uncaptured. */
    { static int mind = -1;
      if (mind < 0) { const char* e = getenv("CELLMARK_DUMP_MINDRAWS");
                      mind = e ? atoi(e) : 0; }
      /* draw_count is already reset by here; s_dbg_last_draws holds the
       * count this frame actually rendered. */
      if (mind > 0 && s_dbg_last_draws < (u32)mind) goto skip_dump_consider; }
    if (s_d3d.dump_skip_left > 0 && s_d3d.dump_frames_left > 0) s_d3d.dump_skip_left--;
skip_dump_consider: ;
    guest_fb_present(fi);
    scanout_auto_present(fi);
    composite_present(fi);
    int dumping = (s_d3d.dump_frames_left > 0 && s_d3d.readback_buf
                   && s_d3d.dump_skip_left == 0);
    { static int mind2 = -1;
      if (mind2 < 0) { const char* e = getenv("CELLMARK_DUMP_MINDRAWS");
                       mind2 = e ? atoi(e) : 0; }
      if (mind2 > 0 && s_dbg_last_draws < (u32)mind2) dumping = 0; }
    /* CELLMARK_DUMP_LATE=1: save every third picture, and only once the batch
     * after it has been built and submitted, with no other wait. A picture saved
     * at once cannot show what GPU_OVERLAP would break: data of a batch written
     * over while the GPU still draws it. Replay several captures in turn. */
    static int s_late; static int late_on = -1;
    if (late_on < 0) late_on = getenv("CELLMARK_DUMP_LATE") ? 1 : 0;
    if (s_late) dumping = 0;
    /* CELLMARK_DUMP_EVERY_MS=N: at most one dump per N ms of wall time, and only
     * of a PRESENTED batch. Present rate differs ~50x between menus and
     * in-game, so a frame-count stride samples one phase or the other. */
    { static int ems = -1; static ULONGLONG last = 0;
      if (ems < 0) { const char* e = getenv("CELLMARK_DUMP_EVERY_MS"); ems = e ? atoi(e) : 0; }
      if (ems > 0 && dumping) {
          const ULONGLONG now = GetTickCount64();
          if (!s_present_this_frame || (last && now - last < (ULONGLONG)ems)) dumping = 0;
          else last = now;
      } }
    /* CELLMARK_DUMP_EVERY=N: after each dump, skip N-1 frames -- samples the whole
     * run instead of one contiguous window, so a short burst of real content
     * can't fall between the dumped frames. */
    if (dumping) {
        static int s_every = -1;
        if (s_every < 0) { const char* e = getenv("CELLMARK_DUMP_EVERY");
                           s_every = e ? atoi(e) : 0; }
        if (s_every > 1) s_d3d.dump_skip_left = s_every - 1;
        rdoc_request();
    }
    ID3D12Resource* saved = NULL;       /* with s_out.on: what the picture is saved from */
    if (s_out.on) {
        /* The display target is ours: snapshot it, filter it into the swap chain's buffer, and save that one. */
        if (!dumping) screen_copy_capture(fi);
        gx_barrier(s_d3d.cmd_list, s_d3d.render_targets[fi], D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        if (s_present_this_frame || dumping) {
            gp_pass_begin(0xBBu, s_out.w, s_out.h, 0);
            saved = gx_out_draw(fi, dumping);
        }
        gx_barrier(s_d3d.cmd_list, s_d3d.render_targets[fi], D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_PRESENT);
        if (dumping && !saved) dumping = 0;
        if (dumping) barrier.Transition.pResource = s_out.bb[fi];
    }
    if (dumping) {
        /* RT -> COPY_SOURCE, copy into the readback buffer, then -> PRESENT. */
        barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
        barrier.Transition.StateAfter  = D3D12_RESOURCE_STATE_COPY_SOURCE;
        if (!s_out.on) s_d3d.cmd_list->lpVtbl->ResourceBarrier(s_d3d.cmd_list, 1, &barrier);

        D3D12_TEXTURE_COPY_LOCATION dst = {0}, src = {0};
        dst.pResource = s_d3d.readback_buf;
        dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        dst.PlacedFootprint.Offset = 0;
        dst.PlacedFootprint.Footprint.Format   = DXGI_FORMAT_R8G8B8A8_UNORM;
        dst.PlacedFootprint.Footprint.Width    = s_dump_w;
        dst.PlacedFootprint.Footprint.Height   = s_dump_h;
        dst.PlacedFootprint.Footprint.Depth    = 1;
        dst.PlacedFootprint.Footprint.RowPitch = s_d3d.readback_pitch;
        src.pResource = s_out.on ? saved : s_d3d.render_targets[fi];
        src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        src.SubresourceIndex = 0;
        s_d3d.cmd_list->lpVtbl->CopyTextureRegion(s_d3d.cmd_list, &dst, 0, 0, 0, &src, NULL);

        barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
        barrier.Transition.StateAfter  = D3D12_RESOURCE_STATE_PRESENT;
        if (!s_out.on || saved == s_out.bb[fi]) s_d3d.cmd_list->lpVtbl->ResourceBarrier(s_d3d.cmd_list, 1, &barrier);
    } else if (!s_out.on) {
        /* End-of-frame fallback snapshot: used when the frame never contained a
         * reduced-viewport pass to capture mid-frame. */
        screen_copy_capture(fi);
        /* Transition render target to PRESENT state */
        barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
        barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_PRESENT;
        s_d3d.cmd_list->lpVtbl->ResourceBarrier(s_d3d.cmd_list, 1, &barrier);
    }

    /* Close and execute */
    gp_end(); gpu_time_end();
    s_d3d.cmd_list->lpVtbl->Close(s_d3d.cmd_list);
    if (s_bt_on) bt_submit(); else rec_execute();
    s_part_fence[s_batch_part] = gpu_signal();
    if (s_bt_on) bt_publish(s_part_fence[s_batch_part]);
    if (s_bt_on && !dumping) bt_test();
    /* VP_CB_WAIT=1: let the GPU finish this frame before any further records
     * touch the per-draw upload slots (diagnostic for a constant-buffer race). */
    { static int cw = -1; if (cw < 0) cw = getenv("VP_CB_WAIT") ? 1 : 0;
      if (cw) wait_for_gpu(); }

    /* D3D12_IQ=1: drain the debug layer's message queue after submitting the
     * frame. The legacy (is_vp=0) DrawInstanced path silently produced ZERO
     * pixels in flOw's render injection while ClearRenderTargetView worked, and
     * every input (verts, offsets, layout, MVP, PSO, root sig, depth, cull) was
     * verified correct -- so the only remaining explanation is a validation
     * error the debug layer is swallowing. Off unless the env var is set. */
    { static int _iq = -1;
      if (_iq < 0) { const char* e = getenv("D3D12_IQ"); _iq = e ? 1 : 0; }
      if (_iq && s_d3d.device) {
        ID3D12InfoQueue* iq = NULL;
        if (SUCCEEDED(s_d3d.device->lpVtbl->QueryInterface(
                s_d3d.device, &IID_ID3D12InfoQueue, (void**)&iq)) && iq) {
            UINT64 n = iq->lpVtbl->GetNumStoredMessages(iq);
            static int _printed = 0; static int _idn[512];   /* per-ID cap: one repeated warning must not eat the budget */
            for (UINT64 mi = 0; mi < n && _printed < 400; mi++) {
                SIZE_T len = 0;
                iq->lpVtbl->GetMessage(iq, mi, NULL, &len);
                D3D12_MESSAGE* m = (D3D12_MESSAGE*)malloc(len);
                if (m && SUCCEEDED(iq->lpVtbl->GetMessage(iq, mi, m, &len)) && _idn[(int)m->ID & 511]++ < 3) {
                    fprintf(stderr, "[D3D12-IQ][sev=%d id=%d] %s\n",
                            (int)m->Severity, (int)m->ID, m->pDescription);
                    _printed++;
                }
                free(m);
            }
            if (n) iq->lpVtbl->ClearStoredMessages(iq);
            iq->lpVtbl->Release(iq);
            fflush(stderr);
        }
      } }

    if (s_sc_dump_pending) {
        s_sc_dump_pending = 0;
        wait_for_gpu();
        s_dump_name = "screencopy";
        dump_backbuffer_bmp();
        s_dump_name = NULL;
    }
    if (dumping && late_on) { s_late = 3; dumping = 0; }
    if (dumping) {
        wait_for_gpu();            /* ensure the copy finished before mapping */
        dump_backbuffer_bmp();
        s_d3d.dump_frames_left--;
    }

    if (s_rtsave_state) {
        fprintf(stderr, "[RTT_SAVERT] writing rt_save.bmp %ux%u\n", s_rtsave_w, s_rtsave_h);
        if (!dumping) { double _g = perf_on() ? perf_now() : 0.0;
                        wait_for_gpu();
                        if (perf_on()) s_perf_gpu += perf_now() - _g; }
        void* mp = NULL; D3D12_RANGE rr = {0, (SIZE_T)s_rtsave_pitch * s_rtsave_h};
        if (SUCCEEDED(s_rtsave_buf->lpVtbl->Map(s_rtsave_buf, 0, &rr, &mp)) && mp) {
            FILE* f = fopen("rt_save.bmp", "wb");
            if (f) {
                u32 w = s_rtsave_w, h = s_rtsave_h;
                u32 rowb = (w * 3 + 3) & ~3u;
                u32 datasz = rowb * h;
                u8 hdr[54] = {0};
                hdr[0]='B'; hdr[1]='M';
                *(u32*)(hdr+2) = 54 + datasz; *(u32*)(hdr+10) = 54;
                *(u32*)(hdr+14) = 40; *(int*)(hdr+18) = (int)w; *(int*)(hdr+22) = (int)h;
                *(u16*)(hdr+26) = 1; *(u16*)(hdr+28) = 24; *(u32*)(hdr+34) = datasz;
                fwrite(hdr, 1, 54, f);
                u8* line = (u8*)malloc(rowb);
                for (int y = (int)h - 1; y >= 0; y--) {
                    const u8* srow = (const u8*)mp + (u64)y * s_rtsave_pitch;
                    memset(line, 0, rowb);
                    for (u32 x = 0; x < w; x++) {
                        float rv, gv, bv;
                        if (s_rtsave_dxgi == DXGI_FORMAT_R16G16B16A16_FLOAT) {
                            const u16* hp16 = (const u16*)(srow + (u64)x * 8);
                            /* crude half->float: sign|exp|mant */
                            float v[3];
                            for (int c2 = 0; c2 < 3; c2++) {
                                u16 hv = hp16[c2];
                                u32 sign = (hv >> 15) & 1, exp = (hv >> 10) & 0x1F, man = hv & 0x3FF;
                                float fv;
                                if (exp == 0) fv = (float)man / 16777216.0f;
                                else { u32 fb = (sign << 31) | ((exp - 15 + 127) << 23) | (man << 13);
                                       memcpy(&fv, &fb, 4); }
                                v[c2] = fv;
                            }
                            rv = v[0]; gv = v[1]; bv = v[2];
                        } else if (s_rtsave_dxgi == DXGI_FORMAT_R32G32B32A32_FLOAT) {
                            const float* fp32 = (const float*)(srow + (u64)x * 16);
                            rv = fp32[0]; gv = fp32[1]; bv = fp32[2];
                        } else {
                            const u8* p8 = srow + (u64)x * 4;
                            rv = p8[0] / 255.0f; gv = p8[1] / 255.0f; bv = p8[2] / 255.0f;
                        }
                        /* RTT_SAVEA=1: show the alpha lane in RED (gates
                         * like wave's mask.w live there). */
                        if (getenv("RTT_SAVEA")) {
                            float av;
                            if (s_rtsave_dxgi == DXGI_FORMAT_R16G16B16A16_FLOAT) {
                                const u16* hp16 = (const u16*)(srow + (u64)x * 8);
                                u16 hv = hp16[3];
                                u32 sign = (hv >> 15) & 1, exp = (hv >> 10) & 0x1F, man = hv & 0x3FF;
                                if (exp == 0) av = (float)man / 16777216.0f;
                                else { u32 fb = (sign << 31) | ((exp - 15 + 127) << 23) | (man << 13);
                                       memcpy(&av, &fb, 4); }
                            } else if (s_rtsave_dxgi == DXGI_FORMAT_R32G32B32A32_FLOAT) {
                                av = ((const float*)(srow + (u64)x * 16))[3];
                            } else {
                                av = (srow + (u64)x * 4)[3] / 255.0f;
                            }
                            rv = av;
                        }
                        /* |v| tonemap so signed heights are visible */
                        float ar = rv < 0 ? -rv : rv, ag = gv < 0 ? -gv : gv, ab = bv < 0 ? -bv : bv;
                        if (ar > 1) ar = 1; if (ag > 1) ag = 1; if (ab > 1) ab = 1;
                        line[x*3+0] = (u8)(ab * 255.0f);
                        line[x*3+1] = (u8)(ag * 255.0f);
                        line[x*3+2] = (u8)(ar * 255.0f);
                    }
                    fwrite(line, 1, rowb, f);
                }
                free(line);
                fclose(f);
                printf("[D3D12] wrote rt_save.bmp (%ux%u dxgi=%u)\n", w, h, s_rtsave_dxgi);
            }
            s_rtsave_buf->lpVtbl->Unmap(s_rtsave_buf, 0, NULL);
        }
        s_rtsave_state = 0;
    }

    /* rsxcap: snapshot whole frames (backbuffer + every offscreen RT + a draw
     * manifest) at RSX_CAP=start[:count[:stride]] frame_counts. Runs before the
     * present transition would matter -- the backbuffer is in PRESENT here and
     * is restored to PRESENT after each readback. */
    { const char* cap = env_str("RSX_CAP", &s_env_rsx_cap);
      if (cap) {
        static int s_cap_parsed = 0;
        static u32 s_cap_start = 0, s_cap_count = 1, s_cap_stride = 1, s_cap_done = 0;
        if (!s_cap_parsed) {
            s_cap_parsed = 1;
            u32 a = 0, b = 1, c = 1;
            int n = sscanf(cap, "%u:%u:%u", &a, &b, &c);
            s_cap_start  = (n >= 1 && a) ? a : 200;
            s_cap_count  = (n >= 2 && b) ? b : 1;
            s_cap_stride = (n >= 3 && c) ? c : 1;
        }
        if (s_cap_done < s_cap_count) {
            u32 target = s_cap_start + s_cap_done * s_cap_stride;
            /* RSX_CAP_FP=<hex>: only a batch with a draw using this fragment
             * program counts (an in-game frame is several batches; this picks
             * the one with the pass under study). */
            int fp_ok = 1;
            { static int parsed = 0; static u32 want = 0;
              if (!parsed) { parsed = 1; const char* e = getenv("RSX_CAP_FP"); want = e ? (u32)strtoul(e, 0, 16) : 0; }
              if (want) { fp_ok = 0;
                  for (u32 _i = 0; _i < s_dbg_last_draws && _i < MAX_DRAWS; _i++)
                      if (!s_d3d.draws[_i].is_clear && s_d3d.draws[_i].fp_addr == want) { fp_ok = 1; break; } } }
            /* RSX_CAP_MIN_DRAWS=<n>: only a batch of at least n records that
             * also draws to the display (an in-game frame's final batch, with
             * the post chain in it). */
            { static int parsed = 0; static u32 mind = 0;
              if (!parsed) { parsed = 1; const char* e = getenv("RSX_CAP_MIN_DRAWS"); mind = e ? (u32)atoi(e) : 0; }
              if (mind) {
                  int disp = 0;
                  for (u32 _i = 0; _i < s_dbg_last_draws && _i < MAX_DRAWS; _i++)
                      if (!s_d3d.draws[_i].is_clear && s_d3d.draws[_i].rt_off == 0) { disp = 1; break; }
                  if (!disp || s_dbg_last_draws < mind) fp_ok = 0;
              } }
            if (fp_ok && s_d3d.frame_count >= target && s_dbg_last_draws > 0) {
                rsx_capture_frame(fi, s_dbg_last_draws, s_cap_done);
                s_cap_done++;
            }
        }
      } }
    /* F12 (game window focused): capture one whole frame. An in-game frame is
     * several batches (shadow/reflection/scene/post/UI) and only the last one
     * draws to the display, so a single batch misses most of the scene. After
     * the key, wait for the current frame to end (a display batch), then save
     * every batch up to and including the next display batch as
     * <RSX_CAP_DIR>/frame_NNN/frame_KK, one per batch (same RSX_CAP_TEX / RSX_CAP_HLSL extras;
     * the last batch holds the backbuffer). NNN continues after the highest
     * frame_NNN already there, from 100. RSX_CAP_KEY=0 disables. */
    /* Under RenderDoc (renderdoc.dll injected), F12 also has RenderDoc capture
     * the same frame, into <frame_NNN>/ours_*.rdc: per-draw state and images
     * to compare with RPCS3's replay of capture.rrc (tools/rpcs3ref). In-app
     * API 1.0.0: [11] SetCaptureFilePathTemplate, [15] TriggerCapture. */
    static void** rdoc_api = NULL; static int rdoc_tried = 0;
    if (!rdoc_tried) {
        rdoc_tried = 1;
        HMODULE m = GetModuleHandleA("renderdoc.dll");
        typedef int (__cdecl *get_api_fn)(int, void**);
        get_api_fn get = m ? (get_api_fn)(void*)GetProcAddress(m, "RENDERDOC_GetAPI") : NULL;
        if (get && get(10000, (void**)&rdoc_api) != 1) rdoc_api = NULL;
        if (rdoc_api) fprintf(stderr, "[RSXCAP] RenderDoc present: F12 also captures an .rdc%c", 10);
    }
    { static int on = -1, state = 0; static u32 kidx = 0, kb = 0;
      static char saved_dir[300];
      if (on < 0) { const char* e = getenv("RSX_CAP_KEY"); on = !(e && e[0] == '0'); }
      if (on && s_dbg_last_draws > 0) {
          /* RenderDoc captures Present-to-Present. A mid-frame flush can
           * contain display draws too, so ending the RRC there drops the
           * rest of the scene and the final composite from the replay. */
          const int disp = s_present_this_frame;
          /* Edge-detect the key-down bit: the "pressed since last call" bit is
           * per process, and RenderDoc's own F12 hotkey polling consumes it. */
          { static int was_down = 0;
            int down = (GetAsyncKeyState(VK_F12) & 0x8000) != 0;
            if (state == 0 && down && !was_down && GetForegroundWindow() == s_d3d.hwnd)
                state = 1;
            was_down = down; }
          /* RSX_CAP_FILE=<path>: press it when that file appears (it is deleted). A run
           * driven through PAD_FILE can capture the scene on screen, unfocused. */
          { static const char* cf = NULL; static int pf = 0;
            if (!pf) { pf = 1; cf = getenv("RSX_CAP_FILE"); }
            if (cf && *cf && state == 0 && DeleteFileA(cf)) state = 1; }
          /* RSX_CAP_KEY_AT=<frame_count>: press it once from a script. */
          { static int parsed = 0; static u32 at = 0;
            /* RSX_CAP_KEY_AT=<a>,<b>,...: a list presses it at each (ascending), so one
             * scripted run captures several scenes of the same route. */
            static u32 at_list[32]; static int n_at = 0, i_at = 0;
            if (!parsed) { parsed = 1; const char* e = getenv("RSX_CAP_KEY_AT");
                for (const char* q = e; q && *q && n_at < 32; ) { at_list[n_at++] = (u32)strtoul(q, (char**)&q, 10); while (*q == ',' || *q == ' ') q++; }
                at = n_at ? at_list[i_at++] : 0; }
            /* RSX_CAP_KEY_EVERY=<n>: and again every n frames after that. */
            static int pe = 0; static u32 every = 0;
            if (!pe) { pe = 1; const char* e = getenv("RSX_CAP_KEY_EVERY"); every = e ? (u32)atoi(e) : 0; }
            /* RSX_CAP_KEY_CLOCK=flips: at/every count guest flip requests, the clock
             * PAD_CLOCK=flips uses, so a scripted route and its captures stay in
             * step. Under RenderDoc only ~70% of rendered frames are flipped and
             * the two counters drift apart by thousands within a few minutes. */
            static int fclk = -1;
            if (fclk < 0) { const char* e = getenv("RSX_CAP_KEY_CLOCK"); fclk = e && !strcmp(e, "flips"); }
            u32 now = fclk ? cellGcm_flip_request_count() : s_d3d.frame_count;
            if (at && state == 0 && now >= at) { state = 1; at = i_at < n_at ? at_list[i_at++] : every ? now + every : 0; }
            /* RSX_CAP_KEY_AFTER=<min_draws>:<a>,<b>,...: press it at a, b, ... (same clock)
             * after the first presented frame with at least min_draws draws. Load time
             * varies run to run, so a fixed schedule missed NCAA 14's stadium flyover;
             * its menus draw a few dozen times a frame, the stadium ~2000 (the stadium is
             * drawn, unseen, from the moment the team-ratings screen can be left). */
            { static int pa = 0, n_af = 0, i_af = 0; static u32 amin = 0, alist[32], fdraws = 0, abase = 0;
              if (!pa) { pa = 1; const char* e = getenv("RSX_CAP_KEY_AFTER");
                  if (e) { amin = (u32)strtoul(e, (char**)&e, 10); if (*e == ':') e++;
                      for (const char* q = e; *q && n_af < 32; ) { alist[n_af++] = (u32)strtoul(q, (char**)&q, 10); while (*q == ',' || *q == ' ') q++; } } }
              if (amin) {
                  fdraws += (u32)s_dbg_last_draws;
                  if (disp) {
                      if (!abase && fdraws >= amin) {
                          abase = now ? now : 1;
                          fprintf(stderr, "[RSXCAP] KEY_AFTER: frame with %u draws at %u; captures follow%c", fdraws, now, 10);
                          /* PAD_SCRIPT "+t:mask" events count from here too (cellPad.c). */
                          { char v[16]; snprintf(v, sizeof v, "%u", abase); _putenv_s("RSX_CAP_ANCHOR_FLIP", v); }
                      }
                      fdraws = 0;
                  }
                  if (abase && i_af < n_af && state == 0 && now >= abase + alist[i_af]) { state = 1; i_af++; }
              } } }
          if (state == 1 && disp) {            /* current frame ends here */
              const char* base = getenv("RSX_CAP_DIR");
              if (!base || !*base) base = "rsxcap";
              snprintf(saved_dir, sizeof saved_dir, "%s", base);
              if (!kidx) {
                  kidx = 100;
                  for (u32 _n = 100; _n < 1000; _n++) {
                      char pth[340]; snprintf(pth, sizeof pth, "%s/frame_%u", base, _n);
                      if (GetFileAttributesA(pth) != INVALID_FILE_ATTRIBUTES) kidx = _n + 1;
                  }
              }
              CreateDirectoryA(saved_dir, NULL);
              char fd[340]; snprintf(fd, sizeof fd, "%s/frame_%u", saved_dir, kidx);
              CreateDirectoryA(fd, NULL);
              _putenv_s("RSX_CAP_DIR", fd);  /* rsx_capture_frame -> <fd>/frame_KK */
              kb = 0; state = 2;
              if (rdoc_api) {
                  typedef void (__cdecl *path_fn)(const char*);
                  typedef void (__cdecl *trig_fn)(void);
                  char tp[360]; snprintf(tp, sizeof tp, "%s/ours", fd);
                  ((path_fn)rdoc_api[11])(tp);
                  ((trig_fn)rdoc_api[15])();   /* the next Present-to-Present: this frame */
              }
              /* RSX_CAP_RRC=1: record the same frame for RPCS3 (capture.rrc). */
              if (s_d3d.current_rsx_state) rsx_rrc_start(s_d3d.current_rsx_state);
          } else if (state == 2) {
              rsx_capture_frame(fi, s_dbg_last_draws, kb);
              fprintf(stderr, "[RSXCAP] F12 frame_%u batch %u (%u draws%s)%c", kidx, kb,
                      s_dbg_last_draws, disp ? ", display" : "", 10);
              kb++;
              if (disp || kb >= 64) {
                  _putenv_s("RSX_CAP_DIR", saved_dir);
                  if (rsx_rrc_active()) {
                      char rp[360]; snprintf(rp, sizeof rp, "%s/frame_%u/capture.rrc", saved_dir, kidx);
                      rsx_rrc_finish(rp);
                  }
                  fprintf(stderr, "[RSXCAP] F12 capture -> frame_%u (%u batches)%c", kidx, kb, 10);
                  kidx++; state = 0;
              }
          }
      } }

    /* Present, on the vblank unless D3D12_VSYNC=0: that one is for measuring a
     * title past the display's rate. Skipped for an offscreen-only batch. */
    double _wp0 = perf_now();
    int did_present = 0;
    if (s_present_this_frame) {
        HRESULT hr;
        if (s_bt_on) hr = S_OK;                 /* rsx_d3d12_between.h shows it */
        else if (s_rec.list && gpu_overlap() && !dumping && !s_late) {        /* the recorder shows it; this thread goes on */
            rec_present(d3d12_vsync_off() ? 0 : 1, d3d12_vsync_off() && s_d3d.tearing ? DXGI_PRESENT_ALLOW_TEARING : 0);
            s_unsettled = 1; hr = S_OK;
        } else if (rec_sync(), !d3d12_vsync_off())
            hr = s_d3d.swap_chain->lpVtbl->Present(s_d3d.swap_chain, 1, 0);
        else
            hr = s_d3d.swap_chain->lpVtbl->Present(s_d3d.swap_chain, 0,
                                              s_d3d.tearing ? DXGI_PRESENT_ALLOW_TEARING : 0);
        did_present = SUCCEEDED(hr);
        if (!did_present) device_lost_check("Present");
        if (!s_unsettled) { gx_out_resize(); gx_options_take(); }
    }
    { static unsigned long long rf = 0, pr = 0; rf++; pr += did_present;
      if (rf % 200 == 0) fprintf(stderr, "[PRESENTS] render_frames=%llu presented=%llu last_draws=%u%c",
                                 rf, pr, s_dbg_last_draws, 10); }
    rdoc_frame_end();
    if (s_present_this_frame) s_had_midflush = 0;

    const double _wpp = perf_now(); s_wt_present += _wpp - _wp0;
    if (gpu_overlap()) wait_for_fence(s_part_fence[s_batch_part ^ 1u]);      /* the half the next batch is written to */
    s_half_owed = s_bt_on;
    double _wp1 = perf_now(); _wstart += _wp1 - _wpp; s_wt_start += _wp1 - _wpp;
    if (s_late && --s_late == 1) { dump_backbuffer_bmp(); s_d3d.dump_frames_left--; }
    move_to_next_frame();
    { double _wp2 = perf_now(); s_wt_mtnf += _wp2 - _wp1; s_wt_total += _wp2 - s_wt_rf0; s_wt_n++;
      /* WAIT_STATS=1: every 2 s, where render_frame blocks (the drain thread
       * cannot advance the FIFO while it does). */
      static int ws = -1; if (ws < 0) ws = getenv("WAIT_STATS") ? 1 : 0;
      static double s_wt_t0 = 0; if (s_wt_t0 == 0) s_wt_t0 = _wp2;
      if (ws && _wp2 - s_wt_t0 >= 2.0) {
          fprintf(stderr, "[WAITS] %.1fs: %u render_frames, total %.0f ms | start-wait %.0f | present %.0f | next-frame-wait %.0f | midflush %u%c",
                  _wp2 - s_wt_t0, s_wt_n, s_wt_total * 1e3, s_wt_start * 1e3, s_wt_present * 1e3, s_wt_mtnf * 1e3, s_wt_mf, 10);
          fprintf(stderr, "[TEXSTAT] binds %llu | used %llu | epoch %llu | csum-ok %llu | stale %llu | new %llu (evict %llu)%c",
                  s_tex_ctr[0], s_tex_ctr[1], s_tex_ctr[2], s_tex_ctr[3], s_tex_ctr[4], s_tex_ctr[5], s_tex_ctr[6], 10);
          memset(s_tex_ctr, 0, sizeof s_tex_ctr);
          s_wt_t0 = _wp2; s_wt_n = 0; s_wt_total = s_wt_start = s_wt_present = s_wt_mtnf = 0; s_wt_mf = 0; } }

    /* FRAME_LOG=<csv>: one line per presented frame, for frame-time percentiles
     * (the title bar and [WAITS] are averages). Times in ms: end of the present,
     * time inside render_frame and its three blocking waits, time spent waiting for
     * pipelines that were not ready (compiles: how many),
     * time the game held the GPU at a semaphore acquire (its
     * frame limit), GPU time (a batch is read when the next one starts, so a frame's last
     * batch counts towards the next line), time in the draw callbacks and, of
     * that, converting indexed vertices. */
    { static int pl = 0; static FILE* lf = NULL; static unsigned dr, bt; static double w[4], c0; static unsigned n0; static u64 tsc0; static double qpc0;
      if (!pl) { pl = 1; const char* e = getenv("FRAME_LOG"); const double wp2_now = perf_now();
          if (e && *e && (lf = fopen(e, "w")) != NULL) {
              setvbuf(lf, NULL, _IOFBF, 1 << 16);
              fputs("t,flips,draws,batches,render,gpuwait,present,nextwait,compiles,compile_ms,gpu,draw,vtx,hold\n", lf); tsc0 = __rdtsc(); qpc0 = wp2_now; } }
      if (lf || g_rsx_frame_hook) {
          extern unsigned cellGcm_flip_request_count(void);
          extern double cellGcm_acquire_wait_ms(void);
          const double wp2 = perf_now();
          dr += s_dbg_last_draws; bt++;
          w[0] += wp2 - s_wt_rf0 + s_half_waited; w[1] += _wstart + s_half_waited; s_half_waited = 0; w[2] += _wpp - _wp0; w[3] += wp2 - _wp1;
          if (did_present) {
              double c; unsigned n; rsx_pipe_waited(&n, &c);
              const double hold = cellGcm_acquire_wait_ms();   /* reading it clears it */
              if (g_rsx_frame_hook) {
                  const rsx_frame_stats f = { wp2 * 1e3, w[0] * 1e3, w[1] * 1e3, w[2] * 1e3, w[3] * 1e3, (c - c0) * 1e3,
                      s_fl_gpu, hold, cellGcm_flip_request_count(), dr, bt, n - n0, s_d3d.device };
                  g_rsx_frame_hook(&f);
              }
              const double tk = lf ? (perf_now() - qpc0) * 1e3 / (double)(__rdtsc() - tsc0) : 0;   /* ms per tick */
              if (lf) fprintf(lf, "%.3f,%u,%u,%u,%.3f,%.3f,%.3f,%.3f,%u,%.3f,%.3f,%.3f,%.3f,%.3f\n", wp2 * 1e3, cellGcm_flip_request_count(), dr, bt,
                      w[0] * 1e3, w[1] * 1e3, w[2] * 1e3, w[3] * 1e3, n - n0, (c - c0) * 1e3,
                      s_fl_gpu, (double)s_fl_draw * tk, (double)s_fl_vtx * tk, hold);
              s_fl_gpu = 0; s_fl_draw = s_fl_vtx = 0;
              c0 = c; n0 = n; dr = bt = 0; w[0] = w[1] = w[2] = w[3] = 0;
          } } }

    s_d3d.frame_count++;

    /* RPCS3-style titlebar stats, refreshed once a second: presented FPS,
     * draw count of the last frame, and the backbuffer size. */
    {
        static ULONGLONG s_tt0 = 0;
        static u64 s_tframes = 0;
        s_tframes += did_present;
        ULONGLONG tnow = GetTickCount64();
        if (s_tt0 == 0) s_tt0 = tnow;
        if (tnow - s_tt0 >= 1000 && s_d3d.hwnd) {
            extern char g_rsx_title_base[128];
            char tb[256];
            const int prep = edat_progress();
            if (prep >= 0) snprintf(tb, sizeof(tb), "%s | Preparing files, %d%% done. Keep this window open.", g_rsx_title_base, prep);
            char shown[32] = "";
            if (s_bt_on) {                      /* with the pictures in between */
                static LONG was; const LONG n = s_bt.flips;
                snprintf(shown, sizeof shown, " (%.0f shown)", (double)(n - was) * 1000.0 / (double)(tnow - s_tt0)); was = n;
            }
            if (prep < 0) snprintf(tb, sizeof(tb), "%s | FPS: %.2f%s | draws: %u | %ux%u",
                     g_rsx_title_base,
                     s_tframes * 1000.0 / (double)(tnow - s_tt0), shown,
                     s_dbg_last_draws, s_d3d.hw, s_d3d.hh);
            SetWindowTextA(s_d3d.hwnd, tb);
            if (perf_on()) fprintf(stderr, "[FPS] %.2f presented/s over %.3fs, draws=%u\n",
                                  s_tframes * 1000.0 / (double)(tnow - s_tt0),
                                  (tnow - s_tt0) / 1000.0, s_dbg_last_draws);
            s_tframes = 0;
            s_tt0 = tnow;
        }
    }
}

/* ---------------------------------------------------------------------------
 * RSX backend callbacks
 * -----------------------------------------------------------------------*/

static int d3d12_init(void* ud, u32 width, u32 height)
{
    (void)ud;
    printf("[D3D12] Backend init(%ux%u)\n", width, height);
    return 0;
}

static void d3d12_shutdown(void* ud)
{
    (void)ud;
    printf("[D3D12] Backend shutdown\n");
}

static void d3d12_begin_frame(void* ud)
{
    (void)ud;
}

static void d3d12_end_frame(void* ud)
{
    (void)ud;
}

static u32 s_dbg_clears_since_present = 0;   /* CELLMARK_BLINKDBG */
static u32 s_clear_presents = 0;   /* presents issued at clear (frame boundary) */
static unsigned s_last_clear_boundary_flip = 0;
static unsigned s_last_clear_presented_flip = 0;

/* FRAME_BUDGET=1: how much geometry a guest frame actually asks for, versus
 * what the per-frame vertex buffer can hold. A frame that overflows is silently
 * truncated -- the tail of the scene never renders -- which reads as "the object
 * is missing" rather than "the batch is too small". */

static int blink_dbg(void)
{
    static int v = -1;
    if (v < 0) v = getenv("CELLMARK_BLINKDBG") ? 1 : 0;
    return v;
}

static void d3d12_present(void* ud, u32 buffer_id)
{
    (void)ud;
    half_ready();
    s_d3d.present_buffer_id = buffer_id & 7u;

    if (blink_dbg())
        printf("[PRESENT] draws=%u clears_since_last=%u\n",
               s_d3d.draw_count, s_dbg_clears_since_present);
    s_dbg_clears_since_present = 0;

    /* An accumulated batch with draws but NONE targeting a display buffer is
     * offscreen pass work only (demosaic flips once per effect pass): showing
     * it would strobe the bare backbuffer clear. Keep accumulating -- the
     * composite draw that targets the display presents the whole chain, in
     * order, in one command list. Empty batches still present (boot/idle). */
    int flip_has_display = (s_d3d.draw_count == 0);
    for (u32 _i = 0; _i < s_d3d.draw_count && _i < MAX_DRAWS; _i++)
        if (!s_d3d.draws[_i].is_clear && s_d3d.draws[_i].rt_off == 0) {
            flip_has_display = 1;
            break;
        }

    if (s_d3d.initialized && flip_has_display)
        render_frame();
    else if (s_d3d.draw_count >= MAX_DRAWS * 3u / 4u ||
             (u64)s_d3d.vp_vb_offset >= (u64)MAX_VERTICES * 256u / 2u) {   /* 256 = VP_VERT_STRIDE (defined below) */
        /* A flip with no display draw keeps accumulating (so a render-to-texture
         * pass is not presented on its own). But once the batch is this large it
         * is not one frame's offscreen work: the frame's display composite was
         * lost (NCAA 14 in-game: the VP vertex buffer filled mid-frame, the
         * composite draws were dropped, no later flip ever had a display draw,
         * and every frame piled onto the same full batch -- the screen stayed
         * black for good). Drop the stale batch so the next frame starts clean
         * and gets its composite. */
        static int _n = 0;
        if (PS3_LOG_FIRST(_n, 8))
            fprintf(stderr, "[PRESENT] flip with no display draw and a %u-draw / %u KB batch: discarding it%c",
                    s_d3d.draw_count, (unsigned)(s_d3d.vp_vb_offset >> 10), 10);
        for (u32 _i = 0; _i < s_d3d.draw_count && _i < MAX_DRAWS; _i++) { s_d3d.draws[_i].indexed = 0; s_d3d.draws[_i].mesh = 0; s_d3d.draws[_i].gpufetch = 0; s_d3d.draws[_i].fp_snap = 0; }
        mesh_batch_end();
        s_ix_run_valid = 0;
        blit_count = 0;
        s_d3d.draw_count = 0; te_batch_end();
        s_d3d.vb_offset    = 0;
        s_d3d.vp_vb_offset = 0; s_gf_raw_off = 0; s_gf_rawgen++; s_fps_off = 0; s_fps_last = 0;
        s_d3d.vp_ib_offset = 0;
    }

    /* FPS tracking */
    ULONGLONG now = GetTickCount64();
    if (now - s_d3d.last_fps_time >= 1000) {
        static u64 s_last_fps_frame = 0;
        s_d3d.fps = (u32)(s_d3d.frame_count - s_last_fps_frame);
        s_last_fps_frame = s_d3d.frame_count;
        s_d3d.last_fps_time = now;
    }
}

static void d3d12_clear(void* ud, u32 flags, u32 color, float depth, u8 stencil)
{
    (void)ud;
    half_ready();

    /* Convert RSX ARGB u32 to float[4] RGBA */
    float cc[4];
    cc[0] = ((color >> 16) & 0xFF) / 255.0f; /* R */
    cc[1] = ((color >> 8) & 0xFF) / 255.0f;  /* G */
    cc[2] = (color & 0xFF) / 255.0f;          /* B */
    cc[3] = ((color >> 24) & 0xFF) / 255.0f;  /* A */
    /* CLEAR_RGB=r,g,b: override the guest clear colour. Black holes (geometry
     * that never rasterized) and black pixels a shader really wrote look
     * identical against a black clear; this separates them in one run. */
    { static int _cinit = 0; static float _co[3]; static int _con = 0;
      if (!_cinit) { _cinit = 1; const char* e = getenv("CLEAR_RGB");
          if (e && sscanf(e, "%f,%f,%f", &_co[0], &_co[1], &_co[2]) == 3) _con = 1; }
      if (_con) { cc[0] = _co[0]; cc[1] = _co[1]; cc[2] = _co[2]; } }

    u32 rt_w = 0, rt_h = 0, mrt[3] = {0, 0, 0};
    u32 rt = current_rt_off(&rt_w, &rt_h, mrt);

    /* An OFFSCREEN clear is just an ordered op in the current frame's pass
     * chain (demosaic clears each effect pass's surface) -- record it, don't
     * touch the frame boundary. So is a clear with no colour bits, wherever
     * it lands: God of War HD clears depth (mask 0x1/0x3) between compositing
     * its scene into the final surface and drawing the HUD over it, and
     * clearing colour there wiped the scene -- the menu came out black. It is
     * not a frame boundary either. */
    if (rt != 0 || !(flags & 0xF0u)) {
        if (s_d3d.draw_count < MAX_DRAWS) {
            D3D12DrawRecord* dr = &s_d3d.draws[s_d3d.draw_count++];
            memset(dr, 0, sizeof(*dr));
            dr->is_vp = 1; dr->is_clear = 1; dr->tex_slot = -1;
            dr->rt_off = rt; memcpy(dr->rt_mrt, mrt, sizeof(mrt));
            rec_zeta(dr); rec_rt_pitch(dr);
            dr->rt_w = rt_w; dr->rt_h = rt_h;
            dr->rt_fmt = s_d3d.current_rsx_state ? s_d3d.current_rsx_state->surface_format : 0;
            memcpy(dr->cc, cc, sizeof(cc));
            dr->clear_mask = flags;
            dr->clear_z = depth;
            dr->clear_s = stencil;
            if (s_d3d.current_rsx_state) { const rsx_state* _cs = s_d3d.current_rsx_state;
                dr->clr_sx = _cs->scissor_x; dr->clr_sy = _cs->scissor_y;
                dr->clr_sw = _cs->scissor_w; dr->clr_sh = _cs->scissor_h; }
        }
        return;
    }

    memcpy(s_d3d.clear_color, cc, sizeof(cc));

    /* A DISPLAY clear marks the start of a new visible frame. If a completed
     * frame is still accumulated (the drain gulped across a frame boundary --
     * guaranteed at the FIFO ring wrap, where rest-of-frame-N + clear-N+1
     * arrive in one batch), PRESENT it now instead of discarding it. Only a
     * batch that actually contains DISPLAY draws is a completed frame: a
     * batch of offscreen pass work (render-to-texture) must keep accumulating
     * until its composite draw arrives, or the screen strobes intermediates. */
    int have_display_draws = 0;
    for (u32 i = 0; i < s_d3d.draw_count && i < MAX_DRAWS; i++)
        if (!s_d3d.draws[i].is_clear && s_d3d.draws[i].rt_off == 0) {
            have_display_draws = 1;
            break;
        }
    if (!have_display_draws)
        return;   /* keep accumulating the in-progress frame */

    /* A title that DOUBLE-BUFFERS the display (DeferredShading clears both
     * 0x0 and 0x440000 per frame, plus a HUD pass) issues several display
     * clears per real frame -- treating each as a boundary presented the
     * 1-2-draw intermediates, strobing black between the full 146-draw
     * frames. Anchor the boundary to the FLIP instead: only present once a
     * cellGcmSetFlip has landed since the last present. Titles that flip once
     * per frame (wave/cellmark/gcmcube) are unaffected -- their single
     * display clear still follows their single flip. Fall back to the old
     * clear-only heuristic for titles that never flip (fc stays 0). */
    static u32 s_frame_draws_max = 0;   /* running max frame size (typical full frame) */
    if (s_d3d.draw_count > s_frame_draws_max) s_frame_draws_max = s_d3d.draw_count;
    {
        extern unsigned cellGcm_flip_request_count(void);
        unsigned fc = cellGcm_flip_request_count();
        if (fc != 0) {
            if (fc == s_last_clear_boundary_flip)
                return;   /* no flip since last present -> not a real boundary */
            /* A double-buffered title issues several display clears per flip
             * (DeferredShading: clear back-buffer, HUD pass, ...). They can
             * arrive in either order, so a small batch here may be an
             * intermediate that precedes the full frame's clear. Don't present
             * (or consume the flip) until the batch is a substantial fraction
             * of a full frame -- keep accumulating so the complete frame lands
             * in one present. Gauged against the running MAX frame size (not
             * the last, which a leaked tiny batch would poison), so it
             * self-scales per title with no fixed threshold. */
            if (s_frame_draws_max > 16 && s_d3d.draw_count < s_frame_draws_max / 4) {
                /* A second flip with the batch still small, though, is not an
                 * intermediate: the title's frames have become small. God of
                 * War HD plays a movie inside the game as one quad a frame
                 * after hundreds of draws of game, and holding those back until
                 * a quarter of the game's size had piled up presented one frame
                 * every four seconds or so while the movie's sound played on.
                 * Take the new size as the title's frame size. */
                if (fc - s_last_clear_boundary_flip < 2u)
                    return;   /* intermediate: keep accumulating, flip stays pending */
                s_frame_draws_max = s_d3d.draw_count;
            }
            s_last_clear_boundary_flip = fc;
        }
    }

    /* RSX_ACCUM_FRAME=1: never present at a clear boundary, so every draw in a
     * guest frame accumulates into one image. A title that clears several times
     * per frame (render-to-texture passes) otherwise gets presented mid-scene,
     * and each captured frame holds only a slice of the geometry -- the floor in
     * one, a wall in the next -- which makes a single model impossible to see. */
    { static int accum = -1;
      if (accum < 0) { const char* e = getenv("RSX_ACCUM_FRAME"); accum = e ? atoi(e) : 0; }
      if (accum) return; }
    if (s_d3d.initialized) {
        if (blink_dbg())
            printf("[CLEAR] presenting %u accumulated draws at frame boundary\n",
                   s_d3d.draw_count);
        render_frame();
        s_clear_presents++;
        s_last_clear_presented_flip = s_last_clear_boundary_flip;
    }
    s_dbg_clears_since_present++;
    for (u32 _i = 0; _i < s_d3d.draw_count && _i < MAX_DRAWS; _i++) { s_d3d.draws[_i].indexed = 0; s_d3d.draws[_i].mesh = 0; s_d3d.draws[_i].gpufetch = 0; s_d3d.draws[_i].fp_snap = 0; }
    mesh_batch_end();
    s_ix_run_valid = 0;
    blit_count = 0;
    s_d3d.draw_count = 0; te_batch_end();
    s_d3d.vb_offset    = 0;
    s_d3d.vp_vb_offset = 0; s_gf_raw_off = 0; s_gf_rawgen++; s_fps_off = 0; s_fps_last = 0;
    s_d3d.vp_ib_offset = 0;
}

static void d3d12_set_render_target(void* ud, const rsx_state* state)
{
    (void)ud;
    s_d3d.current_rsx_state = state;
    /* Log only the first few; set_render_target is called every frame and
     * floods the log otherwise. */
    static int s_count = 0;
    if (s_count < 5) {
        printf("[D3D12] set_render_target(%ux%u)\n",
               state->surface_clip_w, state->surface_clip_h);
        s_count++;
    }
}

static void d3d12_set_viewport(void* ud, const rsx_state* state)
{
    (void)ud;
    /* TODO: update D3D12 viewport from RSX state */
    (void)state;
}

/* Our host vertex layout for the fallback path: position (xyz) + color (rgba)
 * + texcoord (uv), 36 bytes. (The real VP path feeds raw float4 attrib0.) */
typedef struct { float x, y, z; float r, g, b, a; float u, v; } BasicVertex;


/* Read one RSX vertex (by absolute vertex index) from guest memory into our
 * host layout. Position is attrib 0 (float3+), color is attrib 3 (ubyte4 or
 * float4); missing attribs default to opaque white. RSX stores each 32-bit
 * component big-endian, so every lane is byte-swapped. */
static void read_rsx_vertex(const rsx_state* state, u32 vindex, BasicVertex* out)
{
    extern uint8_t* vm_base;
    extern u32 cellGcmResolveOffset(u32);

    out->x = out->y = out->z = 0.0f;
    out->r = out->g = out->b = out->a = 1.0f;
    out->u = out->v = 0.0f;
    if (!state || !vm_base) return;

    const rsx_vertex_attrib* pos = &state->vertex_attribs[0];
    if (pos->enabled && pos->type == 2 /* float */ && pos->size >= 2) {
        u8* src = vm_base + cellGcmResolveOffset(pos->offset + vindex * pos->stride);
        out->x = rsx_rd_bef(src);
        out->y = rsx_rd_bef(src + 4);
        if (pos->size >= 3) out->z = rsx_rd_bef(src + 8);

        /* dbgfont (and similar 2D overlays) store screen positions biased far
         * outside clip space; their vertex program folds them back to clip
         * space using transform constants we don't execute. When a position is
         * well outside NDC, recover the fractional part as a normalized [0,1]
         * screen coord and map it to NDC (screen Y-down -> clip Y-up). In this
         * layout the attribute is [posX, posY, U, V] (size 4), so the last two
         * components are the atlas texcoords, not depth.
         * TODO: execute the real vertex-program / RSX viewport transform so
         * this is not needed. */
        if (out->x > 2.0f || out->x < -2.0f || out->y > 2.0f || out->y < -2.0f) {
            float sx = out->x - floorf(out->x);
            float sy = out->y - floorf(out->y);
            out->x = sx * 2.0f - 1.0f;
            out->y = 1.0f - sy * 2.0f;
            out->z = 0.0f;
            if (pos->size >= 4) {
                out->u = rsx_rd_bef(src + 8);   /* U */
                out->v = rsx_rd_bef(src + 12);  /* V */
            }
        }
    }

    const rsx_vertex_attrib* col = &state->vertex_attribs[3];
    if (col->enabled && col->size >= 3) {
        u8* src = vm_base + cellGcmResolveOffset(col->offset + vindex * col->stride);
        if (col->type == 4 /* ubyte */) {
            out->r = src[0] / 255.0f;
            out->g = src[1] / 255.0f;
            out->b = src[2] / 255.0f;
            out->a = (col->size >= 4) ? src[3] / 255.0f : 1.0f;
        } else if (col->type == 2 /* float */) {
            u32 fr, fg, fb, fa;
            memcpy(&fr, src,     4); fr = ((fr>>24)&0xFF)|((fr>>8)&0xFF00)|((fr<<8)&0xFF0000)|((fr<<24)&0xFF000000);
            memcpy(&fg, src + 4, 4); fg = ((fg>>24)&0xFF)|((fg>>8)&0xFF00)|((fg<<8)&0xFF0000)|((fg<<24)&0xFF000000);
            memcpy(&fb, src + 8, 4); fb = ((fb>>24)&0xFF)|((fb>>8)&0xFF00)|((fb<<8)&0xFF0000)|((fb<<24)&0xFF000000);
            memcpy(&out->r, &fr, 4); memcpy(&out->g, &fg, 4); memcpy(&out->b, &fb, 4);
            if (col->size >= 4) {
                memcpy(&fa, src + 12, 4); fa = ((fa>>24)&0xFF)|((fa>>8)&0xFF00)|((fa<<8)&0xFF0000)|((fa<<24)&0xFF000000);
                memcpy(&out->a, &fa, 4);
            }
        }
    }
}

/* Upload `count` sequential vertices [first, first+count). Returns the count
 * actually written (clamped to the remaining per-frame buffer). */
static u32 upload_vertices_from_rsx(u32 first, u32 count)
{
    BasicVertex* verts = (BasicVertex*)((u8*)s_d3d.vb_mapped + s_d3d.vb_offset);
    u32 max_verts = (MAX_VERTICES * VERTEX_STRIDE - s_d3d.vb_offset) / sizeof(BasicVertex);
    if (count > max_verts) count = max_verts;
    const rsx_state* state = s_d3d.current_rsx_state;
    for (u32 i = 0; i < count; i++)
        read_rsx_vertex(state, first + i, &verts[i]);
    s_d3d.vb_offset += count * sizeof(BasicVertex);
    return count;
}

/* Upload RSX QUADS (prim 8) as a triangle list: each 4-vertex quad v0..v3
 * (perimeter winding) splits into triangles (v0,v1,v2) and (v0,v2,v3).
 * D3D12 has no quad topology, so this expansion is how quads render at all.
 * Returns the number of triangle-list vertices emitted (6 per quad). */
static u32 upload_quads_from_rsx(u32 first, u32 count)
{
    const rsx_state* state = s_d3d.current_rsx_state;
    u32 quads = count / 4;
    u32 max_verts = (MAX_VERTICES * VERTEX_STRIDE - s_d3d.vb_offset) / sizeof(BasicVertex);
    if (quads * 6 > max_verts) quads = max_verts / 6;
    BasicVertex* verts = (BasicVertex*)((u8*)s_d3d.vb_mapped + s_d3d.vb_offset);
    u32 o = 0;
    for (u32 q = 0; q < quads; q++) {
        BasicVertex c[4];
        for (u32 k = 0; k < 4; k++)
            read_rsx_vertex(state, first + q * 4 + k, &c[k]);
        verts[o++] = c[0]; verts[o++] = c[1]; verts[o++] = c[2];
        verts[o++] = c[0]; verts[o++] = c[2]; verts[o++] = c[3];
    }
    s_d3d.vb_offset += o * sizeof(BasicVertex);
    return o;
}

/* Upload RSX QUADS as raw float4 attrib0 (byte-swapped) into vp_vb, expanded
 * to a triangle list (6 verts/quad). The decompiled vertex shader does the
 * transform. Returns emitted vertex count. */
/* Generic VP vertex: all 16 RSX vertex attributes, each converted to a float4
 * slot -- 256 bytes/vertex, input layout ATTRi @ i*16. Apps place attributes at
 * arbitrary indices (tiny3d: pos=a0 colour=a3 tex=a8; SDK gcm samples: pos=a0
 * colour=a1 tex=a2; dbgfont: a0..a2), so a hardcoded pos+colour pair can't
 * cover them: every enabled attrib is fetched from guest memory and converted
 * by its RSX type; disabled slots read (0,0,0,1). */
typedef struct { float v[4]; } VPSlot;



void rsx_vtx_pos_dbg(const rsx_state* state, const float* v, u32 n);

/* Fill all 16 attribute slots for one vertex. The per-attribute work lives in
 * rsx_vertex_fetch.c so the Metal and null backends read guest vertices the
 * same way this one does, rather than each porting the logic again. */
/* VTX_STATS=1: every 5 s, what the vertex path is given and what it does with
 * it -- draws by primitive, index references against distinct vertices, the
 * conversions actually run, vertices written, attribute formats, and the time
 * the indexed uploads take. */
static int s_vs_on = -1;
static struct {
    unsigned long long draws_idx[11], draws_arr[11], refs_idx, refs_arr, uniq, range, conv, out;
    unsigned long long attr[8][5], nattr[17], freq, wide;
    long long t_up, t0;
} s_vs;
static u32* s_vs_stamp;
static u32 s_vs_gen;
static int vs_on(void) { if (s_vs_on < 0) s_vs_on = getenv("VTX_STATS") ? 1 : 0; return s_vs_on; }
static long long vs_now(void) { LARGE_INTEGER t; QueryPerformanceCounter(&t); return t.QuadPart; }
static u32 read_guest_index(const rsx_state* st, u32 k);
static void vs_attrs(const rsx_state* st)
{
    int n = 0;
    for (int i = 0; i < 16; i++) {
        const rsx_vertex_attrib* a = &st->vertex_attribs[i];
        if (!a->enabled || !a->stride) continue;
        n++;
        u32 sz = a->size ? a->size : 4; if (sz > 4) sz = 4;
        s_vs.attr[a->type & 7][sz]++;
        if (a->frequency > 1) s_vs.freq++;
    }
    s_vs.nattr[n]++;
}
static void vs_report(void)
{
    LARGE_INTEGER f; QueryPerformanceFrequency(&f);
    const long long now = vs_now();
    if (!s_vs.t0) { s_vs.t0 = now; return; }
    if (now - s_vs.t0 < 5 * f.QuadPart) return;
    const double sec = (double)(now - s_vs.t0) / (double)f.QuadPart;
    fprintf(stderr, "[vtx-stats] %.1f s; indexed draws/s:", sec);
    for (int p = 0; p < 11; p++) if (s_vs.draws_idx[p]) fprintf(stderr, " prim%d=%.0f", p, s_vs.draws_idx[p] / sec);
    fprintf(stderr, "; array draws/s:");
    for (int p = 0; p < 11; p++) if (s_vs.draws_arr[p]) fprintf(stderr, " prim%d=%.0f", p, s_vs.draws_arr[p] / sec);
    fprintf(stderr, "%c", 10);
    fprintf(stderr, "[vtx-stats]   per s: index refs %.0f, distinct %.0f, index range %.0f, array verts %.0f,"
                    " conversions %.0f, vertices written %.0f; indexed upload %.1f ms/s%c",
            s_vs.refs_idx / sec, s_vs.uniq / sec, s_vs.range / sec, s_vs.refs_arr / sec,
            s_vs.conv / sec, s_vs.out / sec, 1000.0 * (double)s_vs.t_up / (double)f.QuadPart / sec, 10);
    fprintf(stderr, "[vtx-stats]   attributes (type x size, per s):");
    for (int t = 0; t < 8; t++) for (int z = 0; z < 5; z++)
        if (s_vs.attr[t][z]) fprintf(stderr, " t%dx%d=%.0f", t, z, s_vs.attr[t][z] / sec);
    fprintf(stderr, "; draws by enabled count:");
    for (int k = 0; k < 17; k++) if (s_vs.nattr[k]) fprintf(stderr, " %d:%.0f", k, s_vs.nattr[k] / sec);
    fprintf(stderr, "; freq-divided %.0f, indices >= 2^20 %.0f%c", s_vs.freq / sec, s_vs.wide / sec, 10);
    memset(&s_vs, 0, sizeof s_vs);
    s_vs.t0 = now;
}
static long long vs_begin_indexed(const rsx_state* st, u32 prim, u32 first, u32 count)
{
    if (!vs_on() || !st) return 0;
    vs_report();
    if (prim < 11) s_vs.draws_idx[prim]++;
    s_vs.refs_idx += count;
    vs_attrs(st);
    if (!s_vs_stamp) s_vs_stamp = (u32*)calloc(1u << 20, sizeof(u32));
    if (!s_vs_stamp) return 0;
    if (++s_vs_gen == 0) { memset(s_vs_stamp, 0, (1u << 20) * sizeof(u32)); s_vs_gen = 1; }
    u32 lo = 0xFFFFFFFFu, hi = 0, uq = 0;
    for (u32 k = 0; k < count; k++) {
        const u32 ix = read_guest_index(st, first + k);
        if (ix < lo) lo = ix;
        if (ix > hi) hi = ix;
        if (ix < (1u << 20)) { if (s_vs_stamp[ix] != s_vs_gen) { s_vs_stamp[ix] = s_vs_gen; uq++; } }
        else s_vs.wide++;
    }
    s_vs.uniq += uq;
    if (count) s_vs.range += hi - lo + 1;
    return vs_now();
}
static void vs_end(long long t0, u32 emitted)
{
    if (!t0) return;
    s_vs.t_up += vs_now() - t0;
    s_vs.out += emitted;
}
static void vs_arrays(const rsx_state* st, u32 prim, u32 count)
{
    if (!vs_on() || !st) return;
    vs_report();
    if (prim < 11) s_vs.draws_arr[prim]++;
    s_vs.refs_arr += count;
    vs_attrs(st);
}

/* Attributes the current draw's vertex program reads. The expansion fetched
 * and wrote all 16 float4 slots of every vertex -- NCAA 14 in-game expands
 * ~400k vertices a frame, ~100 MB of write-combined stores, and a mid-frame
 * flush per frame. Unread slots are left as they are: the VS never loads
 * them. VTX_FULL=1 fills all 16 again. */
static u32 s_vtx_mask = 0xFFFFu;
static int vp_get_vs(const rsx_state* st);
/* The current draw's arrays, resolved once (rsx_fetch_plan). VTX_PLAN=0 goes
 * back to resolving every attribute of every vertex; VTX_PLAN=check runs both
 * and counts slots that differ. */
static rsx_fetch_plan s_vplan;
static int s_vplan_mode = -1;      /* 0 off, 1 on, 2 check */
static int s_vtx_pos_on;           /* VTX_POS wants every fetched position */
static void vtx_mask_update(void)
{
    static int full = -1; if (full < 0) full = getenv("VTX_FULL") ? 1 : 0;
    if (s_vplan_mode < 0) {
        const char* e = getenv("VTX_PLAN");
        s_vplan_mode = !e ? 1 : !strcmp(e, "check") ? 2 : atoi(e) != 0;
        s_vtx_pos_on = getenv("VTX_POS") != NULL;
    }
    s_vtx_mask = 0xFFFFu;
    s_vplan.st = NULL;
    if (!s_d3d.current_rsx_state) return;
    if (!full && !s_vs_gpu) {
        /* With the GPU decoding vertices it is that form of the program that is needed, and it knows what it reads. */
        if (gpu_vtx_on()) s_vs_gpu = 1;
        const int vi = vp_get_vs(s_d3d.current_rsx_state);
        s_vs_gpu = 0;
        if (vi >= 0 && s_d3d.vp_vs[vi].in_mask) s_vtx_mask = s_d3d.vp_vs[vi].in_mask | 1u;
    }
    if (s_vplan_mode) rsx_fetch_plan_prepare(&s_vplan, s_d3d.current_rsx_state, s_vtx_mask);
}
static void vplan_check(const rsx_state* state, u32 vi, VPSlot* out16)
{
    static unsigned long long slots, bad, races;
    VPSlot a[16], b[16];
    rsx_fetch_plan_vertex(&s_vplan, vi, (float (*)[4])a);
    for (u32 m = s_vtx_mask; m; m &= m - 1) {
        const u32 i = (u32)__builtin_ctz(m);
        rsx_fetch_attrib(state, (int)i, vi, b[i].v);
        slots++;
        if (memcmp(&a[i], &b[i], sizeof a[i])) {
            /* The guest may have written the array between the two reads: only
             * a difference that stays is a wrong conversion. */
            int same = 0;
            for (int t = 0; t < 4 && !same; t++) {
                rsx_fetch_plan_vertex(&s_vplan, vi, (float (*)[4])a);
                rsx_fetch_attrib(state, (int)i, vi, b[i].v);
                same = !memcmp(&a[i], &b[i], sizeof a[i]);
            }
            if (same) races++;
            else if (bad++ < 16) {
                const rsx_vertex_attrib* q = &state->vertex_attribs[i];
                fprintf(stderr, "[vtx-plan-check] attr %u vertex %u type %u size %u stride %u off 0x%X:"
                                " (%g %g %g %g) want (%g %g %g %g)\n", i, vi, q->type, q->size, q->stride, q->offset,
                        a[i].v[0], a[i].v[1], a[i].v[2], a[i].v[3], b[i].v[0], b[i].v[1], b[i].v[2], b[i].v[3]);
            }
        }
        out16[i] = b[i];
        if ((slots & 0x3FFFFFF) == 0)
            fprintf(stderr, "[vtx-plan-check] %llu slots, %llu differ, %llu changed by the guest meanwhile\n",
                    slots, bad, races);
    }
}
static void read_vp_vertex(const rsx_state* state, u32 vi, VPSlot* out16)
{
    if (s_vs_on > 0) s_vs.conv++;
    if (s_vplan.st == state && state && !s_vtx_pos_on) {
        if (s_vplan_mode == 2) vplan_check(state, vi, out16);
        else rsx_fetch_plan_vertex(&s_vplan, vi, (float (*)[4])out16);
        return;
    }
    for (u32 m = s_vtx_mask; m; m &= m - 1) {
        const int i = (int)(u32)__builtin_ctz(m);
        rsx_fetch_attrib(state, i, vi, out16[i].v);
        if (i == 0) {
            const rsx_vertex_attrib* a = &state->vertex_attribs[0];
            u32 n = a->size ? a->size : 4; if (n > 4) n = 4;
            rsx_vtx_pos_dbg(state, out16[0].v, n);
        }
    }
}

/* VTX_PLAN=check: vertices converted in a block against rsx_fetch_attrib. */
static void vtx_run_check(const rsx_state* state, u32 first, u32 n, const VPSlot* got, const char* what)
{
    static unsigned long long slots, bad;
    for (u32 v = 0; v < n; v++) for (u32 m = s_vtx_mask; m; m &= m - 1) {
        const u32 i = (u32)__builtin_ctz(m); VPSlot r; rsx_fetch_attrib(state, (int)i, first + v, r.v);
        if (memcmp(&r, &got[v * 16 + i], sizeof r) && bad++ < 16)
            fprintf(stderr, "[vtx-run-check] %s attr %u vertex %u type %u size %u differs%c", what, i, first + v, state->vertex_attribs[i].type, state->vertex_attribs[i].size, 10);
        if ((++slots & 0x3FFFFF) == 0) fprintf(stderr, "[vtx-run-check] %llu values, %llu differ%c", slots, bad, 10);
    }
}
/* Vertices in a row, an attribute at a time (VTX_RUN=0: a vertex at a time). */
static void read_vp_vertices(const rsx_state* state, u32 first, u32 count, VPSlot* out)
{
    static int on = -1; if (on < 0) { const char* e = getenv("VTX_RUN"); on = !(e && *e == '0'); }
    const int can = on && count > 3 && state && s_vplan.st == state && !s_vtx_pos_on;
    if (can && s_vplan_mode == 1 && rsx_fetch_plan_run(&s_vplan, first, count, (float (*)[4])out)) {
        if (s_vs_on > 0) s_vs.conv += count;
        s_vtx_run += count;
        return;
    }
    if (can && s_vplan_mode == 2) {
        static VPSlot t[64 * 16]; const u32 n = count < 64u ? count : 64u;
        if (rsx_fetch_plan_run(&s_vplan, first, n, (float (*)[4])t)) vtx_run_check(state, first, n, t, state->inline_active ? "inline" : "array");
    }
    s_vtx_one += count;
    for (u32 k = 0; k < count; k++) read_vp_vertex(state, first + k, &out[(u64)k * 16]);
}

/* Per-draw vertex cache for the paths that expand one guest vertex into
 * several output vertices: indexed lists (shared vertices), strips and fans
 * (each vertex in up to three triangles) and indexed quads. Fetching all 16
 * attributes of a vertex costs far more than copying its 256 converted bytes,
 * and God of War HD's gameplay frames expand ~370k vertices through these
 * paths; converting each one every time it was referenced was a third of the
 * frame. Direct-mapped on the low index bits (meshes reference nearby
 * indices), and dropped at every draw because attribute state and the guest
 * arrays may change between draws. VTX_NOCACHE=1 disables it. */
#define VC_BITS 13
#define VC_N (1u << VC_BITS)
static VPSlot (*s_vc)[16];
static u32 s_vc_tag[VC_N], s_vc_gen[VC_N], s_vc_cur;

/* A vertex that is not in the cache brings its neighbours: up to 16 converted in one go, between the lowest and the highest
 * index of the draw, and only for draws that use most of that range. VTX_BLOCK=0: each one alone. */
static u32 s_vc_lo = 1, s_vc_hi;                        /* lo > hi: no blocks */

static void vc_begin_draw(void)
{
    static int on = -1;
    if (on < 0) on = getenv("VTX_NOCACHE") ? 0 : 1;
    if (!on) return;
    if (!s_vc) s_vc = malloc(sizeof(*s_vc) * VC_N);
    if (++s_vc_cur == 0) { memset(s_vc_gen, 0, sizeof s_vc_gen); s_vc_cur = 1; }
    s_vc_lo = 1; s_vc_hi = 0;
}
/* After vc_begin_draw. Returns 1 when the draw is one for blocks. */
static int vc_blocks(const rsx_state* state, u32 first, u32 count, int indexed)
{
    static int on = -1; if (on < 0) { const char* e = getenv("VTX_BLOCK"); on = !(e && *e == '0'); }
    s_vc_lo = 1; s_vc_hi = 0;
    if (!on || !s_vc || !s_vc_cur || count < 6 || !state || s_vplan.st != state || s_vtx_pos_on || !s_vplan_mode) return 0;
    u32 lo = first, hi = first + count - 1;
    if (indexed) {
        extern uint8_t* vm_base; extern u32 cellGcmResolveLocated(int local, u32 offset);
        const u8* ib = vm_base + cellGcmResolveLocated((state->index_array_dma & 0xF) == 0, state->index_array_offset);
        lo = 0xFFFFFFFFu; hi = 0;
        if (((state->index_array_dma >> 4) & 0xF) == 1) {
            const u8* q = ib + (u64)first * 2;
            for (u32 k = 0; k < count; k++) { u16 v; memcpy(&v, q + k * 2, 2); const u32 x = (u16)(v << 8 | v >> 8); lo = x < lo ? x : lo; hi = x > hi ? x : hi; }
        } else {
            const u8* q = ib + (u64)first * 4;
            for (u32 k = 0; k < count; k++) { u32 v; memcpy(&v, q + k * 4, 4); const u32 x = __builtin_bswap32(v); lo = x < lo ? x : lo; hi = x > hi ? x : hi; }
        }
    }
    if (hi - lo >= count) return 0;
    s_vc_lo = lo; s_vc_hi = hi;
    return 1;
}
static int vc_fill(u32 vi)
{
    if (vi < s_vc_lo || vi > s_vc_hi) return 0;
    const u32 a = (vi & ~15u) > s_vc_lo ? (vi & ~15u) : s_vc_lo, b = (vi | 15u) < s_vc_hi ? (vi | 15u) : s_vc_hi;
    const u32 h = a & (VC_N - 1), n = b - a + 1;        /* 16 in a row never wrap around in the cache */
    if (!rsx_fetch_plan_run(&s_vplan, a, n, (float (*)[4])s_vc[h])) { s_vc_lo = 1; s_vc_hi = 0; return 0; }
    for (u32 i = 0; i < n; i++) { s_vc_gen[h + i] = s_vc_cur; s_vc_tag[h + i] = a + i; }
    if (s_vs_on > 0) s_vs.conv += n;
    s_vtx_run += n;
    if (s_vplan_mode == 2) vtx_run_check(s_vplan.st, a, n, s_vc[h], "block");
    return 1;
}

static void read_vp_vertex_cached(const rsx_state* state, u32 vi, VPSlot* out16)
{
    if (!s_vc || !s_vc_cur) { read_vp_vertex(state, vi, out16); return; }
    u32 h = vi & (VC_N - 1);
    if ((s_vc_gen[h] != s_vc_cur || s_vc_tag[h] != vi) && !vc_fill(vi)) {
        read_vp_vertex(state, vi, s_vc[h]); s_vtx_one++;
        s_vc_gen[h] = s_vc_cur;
        s_vc_tag[h] = vi;
    }
    if (s_vtx_mask == 0xFFFFu) memcpy(out16, s_vc[h], sizeof(VPSlot) * 16);
    else for (u32 m = s_vtx_mask; m; m &= m - 1) { const u32 i = (u32)__builtin_ctz(m); out16[i] = s_vc[h][i]; }
    /* VTX_CACHE_CHECK=1: also refetch on every lookup and count differences
     * (validation for a new title; the refetch costs what the cache saves). */
    { static int chk = -1; if (chk < 0) chk = getenv("VTX_CACHE_CHECK") ? 1 : 0;
      if (chk) { static unsigned long long hits, bad; VPSlot fresh[16];
        read_vp_vertex(state, vi, fresh); hits++;
        if (memcmp(fresh, s_vc[h], sizeof fresh)) bad++;
        if ((hits & 0xFFFFF) == 0)
            fprintf(stderr, "[vtx-cache-check] %llu lookups, %llu mismatches\n", hits, bad); } }
}

/* VTX_POS=<N>: print the first fetched position of the first N draws. A guest
 * vertex array that resolves to the wrong memory reads as garbage/denormals, and
 * that is indistinguishable from "the shader is wrong" without seeing the input. */
void rsx_vtx_pos_dbg(const rsx_state* state, const float* v, u32 n)
{
    static int cap = -1, seen = 0;
    if (cap < 0) { const char* e = getenv("VTX_POS"); cap = e ? atoi(e) : 0; }
    if (!cap || seen >= cap) return;
    seen++;
    const rsx_vertex_attrib* a = &state->vertex_attribs[0];
    fprintf(stderr, "[VTXPOS] a0 off=0x%X stride=%u size=%u type=%u -> (%g, %g, %g, %g)\n",
            a->offset, a->stride, a->size, a->type,
            v[0], v[1], v[2], v[3]);   /* all four: masking by `size` hid whether w survived */
}

static void vp_attrs_dbg(const rsx_state* state)
{
    if (!env_on("VP_ATTRS", &s_env_vp_attrs)) return;
    /* VP_ATTRS_FP=<hex shader_program>: dump only the draws that use one
     * fragment program. Without it the first six draws are whatever the frame
     * happens to start with, which is never the mesh being investigated. */
    { static const char* e = (const char*)1; static u32 want = 0;
      if (e == (const char*)1) { e = getenv("VP_ATTRS_FP");
          want = e ? (u32)strtoul(e, NULL, 0) : 0; }
      if (want && (!state || state->shader_program != want)) return; }
    /* Dedupe by the set of enabled attributes rather than printing the first
     * few draws: one fragment program can be used by meshes with different
     * vertex layouts, and a mesh missing an attribute takes the constant
     * register instead -- which is exactly the case worth seeing. */
    { u32 mask = 0;
      for (int i = 0; i < 16; i++) if (state->vertex_attribs[i].enabled) mask |= 1u << i;
      static u32 seen[16]; static int ns = 0;
      for (int i = 0; i < ns; i++) if (seen[i] == mask) return;
      if (ns >= 16) return;
      seen[ns++] = mask; }
    fprintf(stderr, "[VPATTR] --- fp=0x%X ---%c", state->shader_program, 10);
    fprintf(stderr, "[VPATTR] divider_op=0x%08X\n", state->frequency_divider_op);
    for (int i = 0; i < 16; i++) {
        const rsx_vertex_attrib* a = &state->vertex_attribs[i];
        if (a->enabled) fprintf(stderr, "[VPATTR] a%d off=0x%X stride=%u size=%u type=%u freq=%u fmt=0x%08X\n",
                                i, a->offset, a->stride, a->size, a->type, a->frequency, a->format);
    }
    /* VP_ATTRS_DUMP=<attr>:<n>: read n entries of that attribute straight out of
     * guest memory. Answers "did the guest write these values, or did our fetch
     * mangle them" without inferring it from the rendered image. */
    { const char* e = getenv("VP_ATTRS_DUMP"); if (!e) return;
      int ai = 0, cnt = 8; sscanf(e, "%d:%d", &ai, &cnt);
      const rsx_vertex_attrib* a = &state->vertex_attribs[ai];
      if (!a->enabled || !a->stride) return;
      extern uint8_t* vm_base;
      extern u32 cellGcmResolveLocated(int, u32);
      u32 nbad = 0, nzero = 0;
      for (int v = 0; v < cnt; v++) {
          u32 aoff = (a->offset & 0x7FFFFFFFu) + (u32)v * a->stride;
          const u8* q = vm_base + ((a->offset & 0x80000000u)
                        ? cellGcmResolveLocated(0, aoff) : cellGcmResolveLocated(1, aoff));
          /* Also read the same offset through the OTHER context-DMA. An array
           * the guest put in main memory but whose offset we resolve as LOCAL
           * reads as untouched VRAM, i.e. all zeros -- indistinguishable from
           * "the producer never ran". */
          if (v == 0) {
              u32 la = cellGcmResolveLocated(1, aoff), ma = cellGcmResolveLocated(0, aoff);
              const u8* lp = vm_base + la; const u8* mp = vm_base + ma;
              const u8* rp = vm_base + (a->offset & 0x7FFFFFFFu);   /* raw, unresolved */
              fprintf(stderr, "[VPDUMP] a%d off=0x%X  LOCAL@0x%X=(%g,%g,%g)  MAIN@0x%X=(%g,%g,%g)"
                              "  RAW@0x%X=(%g,%g,%g)%c",
                      ai, aoff, la, rsx_rd_bef(lp), rsx_rd_bef(lp+4), rsx_rd_bef(lp+8),
                      ma, rsx_rd_bef(mp), rsx_rd_bef(mp+4), rsx_rd_bef(mp+8),
                      (a->offset & 0x7FFFFFFFu), rsx_rd_bef(rp), rsx_rd_bef(rp+4), rsx_rd_bef(rp+8), 10);
          }
          u32 nc = a->size ? a->size : 3; if (nc > 3) nc = 3;
          float f[3] = {0,0,0};
          for (u32 k = 0; k < nc; k++) f[k] = rsx_rd_bef(q + k * 4);
          if (v < 12)
              fprintf(stderr, "[VPDUMP] a%d[%d] = (%g, %g, %g)%c", ai, v, f[0], f[1], f[2], 10);
          int allz = 1; for (u32 k = 0; k < nc; k++) if (f[k] != 0.f) allz = 0;
          if (allz) nzero++;
          else if (f[2] < -0.9f && f[0] > -0.1f && f[0] < 0.1f) nbad++;
      }
      fprintf(stderr, "[VPDUMP] a%d over %d verts: %u zero, %u near (0,0,-1)%c",
              ai, cnt, nzero, nbad, 10);
      /* How many entries differ from the first? An all-identical position array
       * is a degenerate mesh: it rasterizes nothing, which looks the same as
       * "the draw never happened". */
      { float f0[3]; u32 o0 = (a->offset & 0x7FFFFFFFu);
        const u8* q0 = vm_base + ((a->offset & 0x80000000u)
                       ? cellGcmResolveLocated(0, o0) : cellGcmResolveLocated(1, o0));
        for (int k = 0; k < 3; k++) f0[k] = rsx_rd_bef(q0 + k * 4);
        u32 diff = 0;
        for (int v = 1; v < cnt; v++) {
            u32 ao = o0 + (u32)v * a->stride;
            const u8* q = vm_base + ((a->offset & 0x80000000u)
                          ? cellGcmResolveLocated(0, ao) : cellGcmResolveLocated(1, ao));
            for (int k = 0; k < 3; k++)
                if (rsx_rd_bef(q + k * 4) != f0[k]) { diff++; break; }
        }
        fprintf(stderr, "[VPDUMP] a%d: %u/%d entries differ from entry 0 (%g,%g,%g)%c",
                ai, diff, cnt, f0[0], f0[1], f0[2], 10);
        /* Extent: an isosurface with little fluid is a speck, and a speck that
         * rasterizes nothing is correct, not a bug. */
        { float lo[3] = {1e30f,1e30f,1e30f}, hi[3] = {-1e30f,-1e30f,-1e30f};
          for (int v = 0; v < cnt; v++) {
              u32 ao = o0 + (u32)v * a->stride;
              const u8* q = vm_base + ((a->offset & 0x80000000u)
                            ? cellGcmResolveLocated(0, ao) : cellGcmResolveLocated(1, ao));
              for (int k = 0; k < 3; k++) { float f = rsx_rd_bef(q + k * 4);
                  if (f < lo[k]) lo[k] = f; if (f > hi[k]) hi[k] = f; } }
          u32 nnan = 0, nfin = 0;
          for (int v = 0; v < cnt; v++) {
              u32 ao = o0 + (u32)v * a->stride;
              const u8* q = vm_base + ((a->offset & 0x80000000u)
                            ? cellGcmResolveLocated(0, ao) : cellGcmResolveLocated(1, ao));
              int bad = 0;
              for (int k = 0; k < 3; k++) { float f = rsx_rd_bef(q + k * 4);
                  if (!(f == f) || f > 1e30f || f < -1e30f) bad = 1; }
              if (bad) nnan++; else nfin++;
          }
          fprintf(stderr, "[VPDUMP] a%d extent x[%g..%g] y[%g..%g] z[%g..%g]"
                          "  finite=%u nan/inf=%u%c",
                  ai, lo[0], hi[0], lo[1], hi[1], lo[2], hi[2], nfin, nnan, 10); } } }
}

/* Quads with their four corners shared: 4 vertices and 6 indices each, where the list below writes 6 vertices. */
static u32 upload_quads_vp_ix(const rsx_state* state, u32 first, u32 count)
{
    extern uint8_t* vm_base;
    if (!state || !vm_base || !s_d3d.vp_vb_mapped || !s_d3d.vp_ib_mapped || !state->vertex_attribs[0].enabled) return 0;
    const u32 quads = count / 4u, base = s_d3d.vp_vb_offset / VP_VERT_STRIDE;
    if (!quads || base + quads * 4u > MAX_VERTICES || s_d3d.vp_ib_offset + quads * 6u > VP_MAX_INDICES) return 0;
    vp_attrs_dbg(state);
    VPSlot* out = (VPSlot*)((u8*)s_d3d.vp_vb_mapped + (u64)s_d3d.vp_parity * MAX_VERTICES * VP_VERT_STRIDE + s_d3d.vp_vb_offset);
    u32* ib = (u32*)s_d3d.vp_ib_mapped + (u64)s_d3d.vp_parity * VP_MAX_INDICES + s_d3d.vp_ib_offset;
    read_vp_vertices(state, first, quads * 4u, out);
    for (u32 q = 0; q < quads; q++) {
        const u32 v = q * 4u; u32* i = &ib[q * 6u];
        i[0] = v; i[1] = v + 1u; i[2] = v + 2u; i[3] = v; i[4] = v + 2u; i[5] = v + 3u;
    }
    s_d3d.vp_vb_offset += quads * 4u * VP_VERT_STRIDE;
    s_d3d.vp_ib_offset += quads * 6u;
    return quads * 6u;
}

static u32 upload_quads_vp(const rsx_state* state, u32 first, u32 count)
{
    extern uint8_t* vm_base;
    if (!state || !vm_base || !s_d3d.vp_vb_mapped) return 0;
    if (!state->vertex_attribs[0].enabled) return 0;
    vp_attrs_dbg(state);
    u32 quads = count / 4;
    u32 maxv = (MAX_VERTICES * VP_VERT_STRIDE - s_d3d.vp_vb_offset) / VP_VERT_STRIDE;
    if (quads * 6 > maxv) quads = maxv / 6;
    VPSlot* out = (VPSlot*)((u8*)s_d3d.vp_vb_mapped
        + (u64)s_d3d.vp_parity * MAX_VERTICES * VP_VERT_STRIDE + s_d3d.vp_vb_offset);
    u32 o = 0;
    for (u32 q = 0; q < quads; q++) {
        VPSlot c[4][16];
        for (u32 k = 0; k < 4; k++)
            read_vp_vertex(state, first + q*4 + k, c[k]);
        /* quad -> two triangles (perimeter winding) */
        static const int idx[6] = {0,1,2, 0,2,3};
        for (int t = 0; t < 6; t++) { memcpy(&out[o*16], c[idx[t]], sizeof(c[0])); o++; }
        if (env_on("VTX_DUMP", &s_env_vtx_dump)) { static int _n=0; if (PS3_LOG_FIRST(_n, 4)) {
            FILE* f = fopen("vtx_dump.txt", _n==1 ? "w" : "a");
            if (f) { for (u32 k = 0; k < 4; k++)
                fprintf(f, "q%02d v%u a0=(%.3f,%.3f,%.3f,%.3f) a8=(%.3f,%.3f)\n", _n, k,
                    c[k][0].v[0],c[k][0].v[1],c[k][0].v[2],c[k][0].v[3],
                    c[k][8].v[0],c[k][8].v[1]);
              fclose(f); } } }
    }
    s_d3d.vp_vb_offset += o * VP_VERT_STRIDE;
    return o;
}

/* Straight triangle-list upload through the VP path (gcm/cube's cube draws
 * TRIANGLES, prim 5 -- no expansion needed). */
static u32 upload_tris_vp(const rsx_state* state, u32 first, u32 count)
{
    extern uint8_t* vm_base;
    s_req_verts += count; s_req_draws++;
    if (!state || !vm_base || !s_d3d.vp_vb_mapped) return 0;
    if (!state->vertex_attribs[0].enabled) return 0;
    vp_attrs_dbg(state);
    u32 maxv = (MAX_VERTICES * VP_VERT_STRIDE - s_d3d.vp_vb_offset) / VP_VERT_STRIDE;
    if (count > maxv) { s_drop_draws++;
        { static int _n = 0; if (getenv("VBFULL") && PS3_LOG_FIRST(_n, 12))
            fprintf(stderr, "[VBFULL] fp=0x%X wanted %u verts, room for %u%c",
                    state->shader_program, count, maxv, 10); }
        count = maxv - (maxv % 3); }
    VPSlot* out = (VPSlot*)((u8*)s_d3d.vp_vb_mapped
        + (u64)s_d3d.vp_parity * MAX_VERTICES * VP_VERT_STRIDE + s_d3d.vp_vb_offset);
    { double _tv = perf_on() ? perf_now() : 0.0;
      read_vp_vertices(state, first, count, out);
      if (perf_on()) { s_perf_vtx += perf_now() - _tv; s_perf_nverts += count; } }
    /* IDXDBG=<hex shader_program>: vertex range for that program's draws. */
    { static const char* ie = (const char*)1; static u32 iw = 0;
      if (ie == (const char*)1) { ie = getenv("IDXDBG");
          iw = ie ? (u32)strtoul(ie, NULL, 16) : 0; }
      if (iw && state->shader_program == iw) { static int _n = 0; if (PS3_LOG_FIRST(_n, 12))
          fprintf(stderr, "[IDXDBG] tris first=%u count=%u a0off=0x%X stride=%u%c",
                  first, count, state->vertex_attribs[0].offset,
                  state->vertex_attribs[0].stride, 10); } }
    /* RSX_DBG_VTX=<hex tex0 offset>: dump attribute-0 positions for the draws that
     * bind that texture. The duck's texture resolves and its 9960 draws all
     * target the backbuffer, yet none of its texels reach the screen -- so the
     * question is whether its vertices are where they should be. */
    { static const char* dv = (const char*)1; static u32 want = 0; static int n = 0;
      if (dv == (const char*)1) { dv = getenv("RSX_DBG_VTX");
                                  want = dv ? (u32)strtoul(dv, NULL, 16) : 0; }
      if (want && s_d3d.cur_texs[0].raw == want && n < 6) { n++;
        fprintf(stderr, "[DUCKVTX] first=%u count=%u", first, count);
        for (u32 k = 0; k < count && k < 4; k++)
            fprintf(stderr, "  v%u=(%.2f,%.2f,%.2f)", k,
                    out[k*16].v[0], out[k*16].v[1], out[k*16].v[2]);
        { int lo = -1, hi = -1, nz = 0;
          for (int r = 0; r < RSX_MAX_VERTEX_CONSTANTS; r++) {
              const float* m = state->vertex_constants[r];
              if (m[0] || m[1] || m[2] || m[3]) { if (lo < 0) lo = r; hi = r; nz++; }
          }
          fprintf(stderr, "  | constants: %d non-zero, slots %d..%d", nz, lo, hi); }
        fprintf(stderr, "%c", 10);
      } }
    if (env_on("VTX_DUMP", &s_env_vtx_dump) && state->surface_color_offset[0] == 0xCC0000) {
        static int _n=0; if (PS3_LOG_FIRST(_n, 1)) {
        FILE* f = fopen("vtx_dump.txt", "w");
        if (f) { fprintf(f, "G-buffer draw surf0=0x%X count=%u first=%u\n",
                         state->surface_color_offset[0], count, first);
          for (u32 k = 0; k < count && k < 30; k++)
            fprintf(f, "v%02u a0=(%.3f,%.3f,%.3f) a2=(%.3f,%.3f,%.3f) a9=(%.4f,%.4f,%.4f,%.4f)\n", k,
                out[k*16].v[0],out[k*16].v[1],out[k*16].v[2],
                out[k*16+2].v[0],out[k*16+2].v[1],out[k*16+2].v[2],
                out[k*16+9].v[0],out[k*16+9].v[1],out[k*16+9].v[2],out[k*16+9].v[3]);
          fclose(f); } } }
    s_d3d.vp_vb_offset += count * VP_VERT_STRIDE;
    return count;
}

/* Non-indexed TRIANGLE_STRIP (fan=0) / TRIANGLE_FAN (fan=1) through the VP
 * path, expanded to a triangle list. LBP's Bink movie draws its YUV quad as a
 * non-indexed 4-vertex strip (prim 6); without this it fell to the fixed-
 * function fallback with is_vp=0 (no vertex-program transform -> the quad
 * collapsed to a line) and textured=0 (the Y/U/V planes never sampled). */
static u32 upload_strip_vp(const rsx_state* state, u32 first, u32 count, int fan)
{
    extern uint8_t* vm_base;
    if (!state || !vm_base || !s_d3d.vp_vb_mapped) return 0;
    if (!state->vertex_attribs[0].enabled) return 0;
    if (count < 3) return 0;
    u32 tris = count - 2;
    u32 maxv = (MAX_VERTICES * VP_VERT_STRIDE - s_d3d.vp_vb_offset) / VP_VERT_STRIDE;
    if (tris * 3 > maxv) tris = maxv / 3;
    VPSlot* out = (VPSlot*)((u8*)s_d3d.vp_vb_mapped
        + (u64)s_d3d.vp_parity * MAX_VERTICES * VP_VERT_STRIDE + s_d3d.vp_vb_offset);
    u32 o = 0;
    vc_begin_draw(); vc_blocks(state, first, tris + 2, 0);
    for (u32 t = 0; t < tris; t++) {
        u32 i0 = fan ? 0 : t;
        /* strip winding alternates per triangle to keep facing consistent */
        u32 i1 = t + 1, i2 = t + 2;
        if (!fan && (t & 1)) { u32 tmp = i1; i1 = i2; i2 = tmp; }
        read_vp_vertex_cached(state, first + i0, &out[o*16]); o++;
        read_vp_vertex_cached(state, first + i1, &out[o*16]); o++;
        read_vp_vertex_cached(state, first + i2, &out[o*16]); o++;
    }
    s_d3d.vp_vb_offset += o * VP_VERT_STRIDE;
    return o;
}

static u32 upload_quad_strip_vp(const rsx_state* state, u32 first, u32 count)
{
    extern uint8_t* vm_base;
    if (!state || !vm_base || !s_d3d.vp_vb_mapped) return 0;
    if (!state->vertex_attribs[0].enabled) return 0;
    if (count < 4) return 0;
    u32 quads = (count - 2) / 2;
    u32 maxv = (MAX_VERTICES * VP_VERT_STRIDE - s_d3d.vp_vb_offset) / VP_VERT_STRIDE;
    if (quads * 6 > maxv) quads = maxv / 6;
    VPSlot* out = (VPSlot*)((u8*)s_d3d.vp_vb_mapped
        + (u64)s_d3d.vp_parity * MAX_VERTICES * VP_VERT_STRIDE + s_d3d.vp_vb_offset);
    u32 o = 0;
    for (u32 q = 0; q < quads; q++) {
        u32 b = first + q * 2;
        VPSlot v0[16], v1[16], v2[16], v3[16];
        read_vp_vertex(state, b + 0, v0);
        read_vp_vertex(state, b + 1, v1);
        read_vp_vertex(state, b + 2, v2);
        read_vp_vertex(state, b + 3, v3);
        memcpy(&out[(o + 0)*16], v0, sizeof(v0));
        memcpy(&out[(o + 1)*16], v1, sizeof(v1));
        memcpy(&out[(o + 2)*16], v3, sizeof(v3));
        memcpy(&out[(o + 3)*16], v0, sizeof(v0));
        memcpy(&out[(o + 4)*16], v3, sizeof(v3));
        memcpy(&out[(o + 5)*16], v2, sizeof(v2));
        o += 6;
    }
    s_d3d.vp_vb_offset += o * VP_VERT_STRIDE;
    return o;
}

/* Fetch index k from the guest index array (SET_INDEX_ARRAY_ADDRESS/_DMA:
 * dma [3:0] = location (0 local, 1 main), [7:4] = type (0 u32, 1 u16)).
 * Indices are big-endian in guest memory. */
static u32 read_guest_index(const rsx_state* st, u32 k)
{
    extern uint8_t* vm_base;
    extern u32 cellGcmResolveLocated(int local, u32 offset);
    int local = ((st->index_array_dma & 0xF) == 0);
    u32 base = cellGcmResolveLocated(local, st->index_array_offset);
    const u8* p = vm_base + base;
    if (((st->index_array_dma >> 4) & 0xF) == 1) {
        p += (u64)k * 2;
        return ((u32)p[0] << 8) | p[1];
    }
    p += (u64)k * 4;
    return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3];
}

/* Indexed variants of the VP-path uploads. */
static u32 upload_quads_vp_indexed(const rsx_state* state, u32 first, u32 count)
{
    extern uint8_t* vm_base;
    if (!state || !vm_base || !s_d3d.vp_vb_mapped) return 0;
    if (!state->vertex_attribs[0].enabled) return 0;
    u32 quads = count / 4;
    u32 maxv = (MAX_VERTICES * VP_VERT_STRIDE - s_d3d.vp_vb_offset) / VP_VERT_STRIDE;
    if (quads * 6 > maxv) quads = maxv / 6;
    VPSlot* out = (VPSlot*)((u8*)s_d3d.vp_vb_mapped
        + (u64)s_d3d.vp_parity * MAX_VERTICES * VP_VERT_STRIDE + s_d3d.vp_vb_offset);
    u32 o = 0;
    vc_begin_draw(); vc_blocks(state, first, quads * 4, 1);
    for (u32 q = 0; q < quads; q++) {
        VPSlot c[4][16];
        for (u32 k = 0; k < 4; k++)
            read_vp_vertex_cached(state, read_guest_index(state, first + q*4 + k), c[k]);
        static const int idx[6] = {0,1,2, 0,2,3};
        for (int t = 0; t < 6; t++) { memcpy(&out[o*16], c[idx[t]], sizeof(c[0])); o++; }
        if (env_on("VTX_DUMP", &s_env_vtx_dump)) { static int _n=0; if (PS3_LOG_FIRST(_n, 6)) {
            FILE* f = fopen("vtx_dump.txt", _n==1 ? "w" : "a");
            if (f) {
                const float* vs_ = state->viewport_scale;
                const float* vo_ = state->viewport_offset;
                fprintf(f, "iq%02d vp_scale=(%.1f,%.1f,%.3f) vp_off=(%.1f,%.1f,%.3f)\n", _n,
                        vs_[0], vs_[1], vs_[2], vo_[0], vo_[1], vo_[2]);
                for (int _c = 464; _c <= 467; _c++)
                    fprintf(f, "  c[%d]=(%.3f,%.3f,%.3f,%.3f)\n", _c,
                            state->vertex_constants[_c][0], state->vertex_constants[_c][1],
                            state->vertex_constants[_c][2], state->vertex_constants[_c][3]);
                for (u32 k = 0; k < 4; k++)
                    fprintf(f, "  v%u i%u a0=(%.3f,%.3f,%.3f,%.3f) a8=(%.3f,%.3f)\n", k,
                        read_guest_index(state, first + q*4 + k),
                        c[k][0].v[0],c[k][0].v[1],c[k][0].v[2],c[k][0].v[3],
                        c[k][8].v[0],c[k][8].v[1]);
                fclose(f);
            } } }
    }
    s_d3d.vp_vb_offset += o * VP_VERT_STRIDE;
    return o;
}

/* Indexed TRIANGLES without the list expansion: each distinct vertex of the
 * draw is converted once, straight into the vertex buffer, and the draw keeps
 * its indices (DrawIndexedInstanced). The expansion wrote 256 bytes per index
 * reference; God of War HD gameplay makes 6.4M references a second to 2.0M
 * distinct vertices, and that copy was most of the drain. A run continues
 * across the BEGIN/END batches the list path merges (count need not be a
 * multiple of 3): the batches share the run's vertices and append indices.
 * VTX_LIST=1 goes back to the expansion. */
static u32* s_ix_stamp;   /* guest index -> generation that converted it */
static u32* s_ix_slot;    /* guest index -> vertex within the run        */
static u32  s_ix_gen, s_ix_vbase, s_ix_nverts;

static int ix_on(void)
{
    static int on = -1;
    if (on < 0) on = getenv("VTX_LIST") ? 0 : 1;
    return on;
}

/* May this batch extend the indexed run of the previous record? Mirrors the
 * list path's merge test, plus the run's own buffers lining up. */
static int ix_can_continue(u32 first)
{
    if (!s_ix_run_valid || !s_d3d.merge_prev_draw || s_d3d.draw_count == 0) return 0;
    const D3D12DrawRecord* pv = &s_d3d.draws[s_d3d.draw_count - 1];
    const rsx_state* st = s_d3d.current_rsx_state;
    return pv->indexed && s_d3d.merge_first_end == first &&
           pv->fp_addr == (st ? st->shader_program : 0) &&
           pv->begin_epoch == (st ? st->begin_epoch : 0) &&
           pv->ib_first + pv->index_count == s_d3d.vp_ib_offset &&
           pv->vb_byte_offset == s_ix_vbase * VP_VERT_STRIDE &&
           s_d3d.vp_vb_offset == (s_ix_vbase + s_ix_nverts) * VP_VERT_STRIDE;
}

/* Returns the number of indices written; 0 means "use the list path". */
static u32 upload_tris_vp_ix(const rsx_state* state, u32 first, u32 count, int cont)
{
    extern uint8_t* vm_base;
    extern u32 cellGcmResolveLocated(int local, u32 offset);
    if (!state || !vm_base || !s_d3d.vp_vb_mapped || !s_d3d.vp_ib_mapped) return 0;
    if (!state->vertex_attribs[0].enabled || !count) return 0;
    if (s_d3d.vp_ib_offset + count > VP_MAX_INDICES) return 0;
    if (!s_ix_stamp) {
        s_ix_stamp = (u32*)calloc(1u << 20, sizeof(u32));
        s_ix_slot  = (u32*)malloc((1u << 20) * sizeof(u32));
        if (!s_ix_stamp || !s_ix_slot) return 0;
    }
    if (!cont) {
        if (++s_ix_gen == 0) { memset(s_ix_stamp, 0, (1u << 20) * sizeof(u32)); s_ix_gen = 1; }
        s_ix_vbase  = s_d3d.vp_vb_offset / VP_VERT_STRIDE;
        s_ix_nverts = 0;
    }
    VPSlot* vb = (VPSlot*)((u8*)s_d3d.vp_vb_mapped + (u64)s_d3d.vp_parity * MAX_VERTICES * VP_VERT_STRIDE);
    u32* ib = (u32*)s_d3d.vp_ib_mapped + (u64)s_d3d.vp_parity * VP_MAX_INDICES + s_d3d.vp_ib_offset;
    const int local = ((state->index_array_dma & 0xF) == 0);
    const u8* ip = vm_base + cellGcmResolveLocated(local, state->index_array_offset);
    const int sixteen = (((state->index_array_dma >> 4) & 0xF) == 1);
    u32 n = s_ix_nverts;
    vc_begin_draw(); const int blocks = vc_blocks(state, first, count, 1);
    for (u32 k = 0; k < count; k++) {
        const u32 kk = first + k;
        const u32 ix = sixteen ? (((u32)ip[kk * 2] << 8) | ip[kk * 2 + 1])
                               : (((u32)ip[kk * 4] << 24) | ((u32)ip[kk * 4 + 1] << 16) |
                                  ((u32)ip[kk * 4 + 2] << 8) | ip[kk * 4 + 3]);
        if (ix >= (1u << 20) || s_ix_vbase + n >= MAX_VERTICES) {
            /* Out of range for the tables, or the buffer is full: abandon the
             * run; nothing of it is published, the list path takes the draw. */
            s_ix_run_valid = 0;
            if (++s_ix_gen == 0) { memset(s_ix_stamp, 0, (1u << 20) * sizeof(u32)); s_ix_gen = 1; }
            return 0;
        }
        if (s_ix_stamp[ix] != s_ix_gen) {
            s_ix_stamp[ix] = s_ix_gen;
            s_ix_slot[ix] = n;
            if (blocks) read_vp_vertex_cached(state, ix, &vb[(u64)(s_ix_vbase + n) * 16]);
            else { read_vp_vertex(state, ix, &vb[(u64)(s_ix_vbase + n) * 16]); s_vtx_one++; }
            n++;
        }
        ib[k] = s_ix_slot[ix];
    }
    s_d3d.vp_vb_offset += (n - s_ix_nverts) * VP_VERT_STRIDE;
    s_ix_nverts = n;
    s_d3d.vp_ib_offset += count;
    s_ix_run_valid = 1;
    return count;
}

static u32 upload_tris_vp_indexed(const rsx_state* state, u32 first, u32 count)
{
    extern uint8_t* vm_base;
    s_req_verts += count; s_req_draws++;
    if (!state || !vm_base || !s_d3d.vp_vb_mapped) return 0;
    if (!state->vertex_attribs[0].enabled) return 0;
    vp_attrs_dbg(state);
    u32 maxv = (MAX_VERTICES * VP_VERT_STRIDE - s_d3d.vp_vb_offset) / VP_VERT_STRIDE;
    if (count > maxv) { s_drop_draws++;
        { static int _n = 0; if (getenv("VBFULL") && PS3_LOG_FIRST(_n, 12))
            fprintf(stderr, "[VBFULL] fp=0x%X wanted %u verts, room for %u%c",
                    state->shader_program, count, maxv, 10); }
        count = maxv - (maxv % 3); }
    VPSlot* out = (VPSlot*)((u8*)s_d3d.vp_vb_mapped
        + (u64)s_d3d.vp_parity * MAX_VERTICES * VP_VERT_STRIDE + s_d3d.vp_vb_offset);
    { double _tv = perf_on() ? perf_now() : 0.0;
      vc_begin_draw(); vc_blocks(state, first, count, 1);
      for (u32 k = 0; k < count; k++)
          read_vp_vertex_cached(state, read_guest_index(state, first + k), &out[k*16]);
      if (perf_on()) { s_perf_vtx += perf_now() - _tv; s_perf_nverts += count; } }
    /* IDXDBG=<hex shader_program>: index range for that program's draws. An
     * index past the vertex array reads unmapped guest memory as zero, which
     * shows up as a spike triangle with a zero texcoord, not as a missing draw. */
    { static const char* ie = (const char*)1; static u32 iw = 0;
      if (ie == (const char*)1) { ie = getenv("IDXDBG");
          iw = ie ? (u32)strtoul(ie, NULL, 16) : 0; }
      if (iw && state->shader_program == iw) { static int _n = 0; if (PS3_LOG_FIRST(_n, 12)) {
          u32 lo = 0xFFFFFFFFu, hi = 0;
          for (u32 k = 0; k < count; k++) { u32 ix = read_guest_index(state, first + k);
              if (ix < lo) lo = ix; if (ix > hi) hi = ix; }
          fprintf(stderr, "[IDXDBG] first=%u count=%u idx=[%u..%u] dma=0x%X a0off=0x%X stride=%u%c",
                  first, count, lo, hi, state->index_array_dma,
                  state->vertex_attribs[0].offset, state->vertex_attribs[0].stride, 10); } } }
    /* DBG_LOCK tracking: projected centroid of this mesh, updated every draw. */
    { static const char* dl = (const char*)1; static u32 wantl = 0; static int mvpb = 256;
      if (dl == (const char*)1) { dl = getenv("RSX_DBG_VTX");
                                  wantl = dl ? (u32)strtoul(dl, NULL, 16) : 0;
                                  const char* mb = getenv("MVP_BASE");
                                  if (mb) mvpb = atoi(mb); }
      /* RSX_DBG_TRACK=1 tracks the content-identified duck without needing its
       * offset passed in (VRAM offsets move between runs). Re-read every call:
       * s_duck_raw is filled by the texture upload, which happens AFTER the
       * first draws, so caching it once left the tracker watching offset 0. */
      { static int dtrk = -1;
        if (dtrk < 0) { const char* e = getenv("RSX_DBG_TRACK"); dtrk = e ? atoi(e) : 0; }
        if (dtrk && s_duck_raw) wantl = s_duck_raw; }
      /* RSX_DBG_PICK=<first>: track ONLY the draw with that starting index. The
       * mesh is one big vertex buffer sliced into 256-index chunks, so averaging
       * across all of them converges on the centre of the whole field -- which is
       * where there is nothing in particular. A single slice is a stable target
       * and can be magnified without drifting off it. */
      static int pick = -1, pick_read = 0;
      if (!pick_read) { const char* e = getenv("RSX_DBG_PICK"); pick = e ? atoi(e) : -2; pick_read = 1; }
      if (wantl && s_d3d.cur_texs[0].raw == wantl && count
          && (pick == -2 || (int)first == pick)) {
          double sx = 0, sy = 0, sz = 0;
          for (u32 k = 0; k < count; k++) {
              sx += out[k*16].v[0]; sy += out[k*16].v[1]; sz += out[k*16].v[2];
          }
          float v[4] = { (float)(sx/count), (float)(sy/count), (float)(sz/count), 1.0f };
          float clip[4];
          for (int r = 0; r < 4; r++) {
              const float* m = state->vertex_constants[mvpb + r];
              clip[r] = m[0]*v[0] + m[1]*v[1] + m[2]*v[2] + m[3]*v[3];
          }
          if (clip[3] > 1e-6f) {
              float nx = clip[0]/clip[3], ny = clip[1]/clip[3];
              if (nx > -2.0f && nx < 2.0f && ny > -2.0f && ny < 2.0f) {
                  s_lock_sx += nx; s_lock_sy += ny; s_lock_n++;
                  if (!s_lock_valid) {        /* seed so frame 1 is usable */
                      s_lock_x = nx; s_lock_y = ny; s_lock_valid = 1;
                  }
              }
          }
      } }
    /* RSX_DBG_SCALE=<f>: multiply attribute-0 positions for the draws binding
     * RSX_DBG_VTX's texture. The duck's object-space bbox is ~0.2 units and its
     * draws rasterize only a few dozen pixels per frame -- sub-pixel. Growing it
     * about its own origin tests the rest of the chain (index buffer, texture,
     * per-draw transform): if a duck-shaped, duck-coloured object appears, only
     * the scale is wrong. Diagnostic. */
    { static const char* ds = (const char*)1; static float sc = 0.0f;
      if (ds == (const char*)1) { ds = getenv("RSX_DBG_SCALE");
                                  sc = ds ? (float)atof(ds) : 0.0f; }
      static const char* dv2 = (const char*)1; static u32 want2 = 0;
      if (dv2 == (const char*)1) { dv2 = getenv("RSX_DBG_VTX");
                                   want2 = dv2 ? (u32)strtoul(dv2, NULL, 16) : 0; }
      if (sc > 0.0f && want2 && s_d3d.cur_texs[0].raw == want2 && count) {
        /* Magnify about a FIXED point captured from the first tracked draw, not
         * about each chunk's own centre -- recentring per chunk would stack every
         * chunk of the mesh on top of the others. Combined with VP_BYPASS (which
         * maps attribute 0 straight to clip space) this renders the mesh's real
         * geometry and texture at a readable size. */
        /* RSX_DBG_RECENTER=1: recentre EVERY chunk on its own centroid, overlaying
         * them. If each chunk is one instance of the same mesh they align into a
         * single silhouette; if they are arbitrary slices of one big mesh they
         * smear. Either way the answer is visible at a glance. */
        static int recen = -1;
        if (recen < 0) { const char* e = getenv("RSX_DBG_RECENTER"); recen = e ? atoi(e) : 0; }
        static int have_c = 0; static float ox = 0, oy = 0, oz = 0;
        if (!have_c || recen) {
            double sx = 0, sy = 0, sz = 0;
            for (u32 k = 0; k < count; k++) {
                sx += out[k*16].v[0]; sy += out[k*16].v[1]; sz += out[k*16].v[2];
            }
            ox = (float)(sx/count); oy = (float)(sy/count); oz = (float)(sz/count);
            have_c = 1;
        }
        for (u32 k = 0; k < count; k++) {
            /* RSX_DBG_SHIFT="dx,dy": nudge after scaling. VP_BYPASS applies the
             * guest's posoffset, so a recentred mesh does not land at screen
             * centre -- without this the magnified geometry sits clipped against
             * the top edge. */
            static int shf = -1; static float dx = 0.0f, dy = 0.0f;
            if (shf < 0) { const char* e = getenv("RSX_DBG_SHIFT");
                           if (e) { double a=0,b=0; sscanf(e, "%lf,%lf", &a, &b);
                                    dx = (float)a; dy = (float)b; }
                           shf = 1; }
            out[k*16].v[0] = (out[k*16].v[0] - ox) * sc + dx;
            out[k*16].v[1] = (out[k*16].v[1] - oy) * sc + dy;
            /* Leave z alone: under VP_BYPASS the object z maps straight to clip
             * z, so scaling it walks the geometry out of the depth range and
             * everything clips away. */
            (void)oz;
        }
      } }
    /* RSX_DBG_VTX=<hex tex0 offset>: attribute-0 positions for the draws binding
     * that texture (see upload_tris_vp). The duck's meshes are indexed, so this
     * is the copy that actually fires for it. */
    { static const char* dv = (const char*)1; static u32 want = 0; static int n = 0;
      if (dv == (const char*)1) { dv = getenv("RSX_DBG_VTX");
                                  want = dv ? (u32)strtoul(dv, NULL, 16) : 0; }
      if (want && s_d3d.cur_texs[0].raw == want && n < 8) { n++;
        float mnx=1e30f,mny=1e30f,mnz=1e30f,mxx=-1e30f,mxy=-1e30f,mxz=-1e30f;
        for (u32 k = 0; k < count; k++) {
            float x=out[k*16].v[0], y=out[k*16].v[1], z=out[k*16].v[2];
            if (x<mnx)mnx=x; if (y<mny)mny=y; if (z<mnz)mnz=z;
            if (x>mxx)mxx=x; if (y>mxy)mxy=y; if (z>mxz)mxz=z;
        }
        const rsx_vertex_attrib* _a3 = &state->vertex_attribs[3];
        fprintf(stderr, "[DUCKVTX] a3(en=%d type=%u size=%u stride=%u off=0x%08X freq=%u)"
                        " -> col0 v0=(%.3f %.3f %.3f %.3f)%c",
                _a3->enabled, _a3->type, _a3->size, _a3->stride, _a3->offset,
                _a3->frequency,
                out[3].v[0], out[3].v[1], out[3].v[2], out[3].v[3], 10);
        const rsx_vertex_attrib* _a0 = &state->vertex_attribs[0];
        fprintf(stderr, "[DUCKVTX] first=%u count=%u a0(type=%u size=%u stride=%u off=0x%08X)"
                        " obj-bbox x[%.3f,%.3f] y[%.3f,%.3f] z[%.3f,%.3f]%c",
                first, count, _a0->type, _a0->size, _a0->stride, _a0->offset,
                mnx,mxx, mny,mxy, mnz,mxz, 10);
        /* Project the object-space bbox corners through the first four transform
         * constants (the conventional MVP rows) and report NDC. Sub-pixel output
         * with correct vertices means the placement transform is the problem, and
         * the NDC extent says by how much. */
        { float cx=(mnx+mxx)*0.5f, cy=(mny+mxy)*0.5f, cz=(mnz+mxz)*0.5f;
          /* This title's Cg programs keep their MVP at c[256..259], not c[0..3]
           * (see the vp_uses_c03 note); projecting through c0 reported zeros. */
          static int MVP = -1;
          if (MVP < 0) { const char* e = getenv("MVP_BASE"); MVP = e ? atoi(e) : 256; }
          float v[4] = { cx, cy, cz, 1.0f };
          float clip[4];
          for (int r = 0; r < 4; r++) {
              const float* m = state->vertex_constants[MVP + r];
              clip[r] = m[0]*v[0] + m[1]*v[1] + m[2]*v[2] + m[3]*v[3];
          }
          float ex[4];
          { float e[4] = { mxx-cx, mxy-cy, mxz-cz, 0.0f };
            for (int r = 0; r < 4; r++) {
                const float* m = state->vertex_constants[MVP + r];
                ex[r] = m[0]*e[0] + m[1]*e[1] + m[2]*e[2];
            } }
          { int lo = -1, hi = -1, nz = 0;
            for (int r = 0; r < RSX_MAX_VERTEX_CONSTANTS; r++) {
                const float* m = state->vertex_constants[r];
                if (m[0] || m[1] || m[2] || m[3]) { if (lo < 0) lo = r; hi = r; nz++; }
            }
            fprintf(stderr, "[DUCKVTX]   constants: %d non-zero, slots %d..%d;", nz, lo, hi);
            for (int r = (lo < 0 ? 0 : lo); r < (lo < 0 ? 0 : lo) + 4 && r < RSX_MAX_VERTEX_CONSTANTS; r++)
                fprintf(stderr, " c%d=(%.3f %.3f %.3f %.3f)", r,
                        state->vertex_constants[r][0], state->vertex_constants[r][1],
                        state->vertex_constants[r][2], state->vertex_constants[r][3]);
            fprintf(stderr, "%c", 10); }
          fprintf(stderr, "[DUCKVTX]   mvp0=(%.3f %.3f %.3f %.3f) clip=(%.3f %.3f %.3f w=%.3f)",
                  state->vertex_constants[MVP][0], state->vertex_constants[MVP][1],
                  state->vertex_constants[MVP][2], state->vertex_constants[MVP][3],
                  clip[0], clip[1], clip[2], clip[3]);
          if (clip[3] > 1e-6f)
              fprintf(stderr, " ndc=(%.4f %.4f) half-extent-px=(%.2f %.2f)",
                      clip[0]/clip[3], clip[1]/clip[3],
                      ex[0]/clip[3]*640.0f, ex[1]/clip[3]*360.0f);
          fprintf(stderr, "%c", 10); }
      } }
    /* IDX_DBG=<N>: the first indices and the position they resolve to. An index
     * buffer read with the wrong element size or base yields huge indices and
     * degenerate triangles -- an INDEXED mesh vanishes while non-indexed
     * geometry in the same scene renders fine. */
    { static int cap = -1, n = 0;
      if (cap < 0) { const char* e = getenv("IDX_DBG"); cap = e ? atoi(e) : 0; }
      if (cap && n < cap && count >= 3) { n++;
        extern u32 cellGcmResolveOffset(u32);
        const rsx_vertex_attrib* a0 = &state->vertex_attribs[0];
        u32 vbase = cellGcmResolveOffset(a0->offset & 0x7FFFFFFFu);
        u32 nz = 0; for (u32 q = 0; q < 0x1000u; q += 29) if (vm_base[vbase + q]) nz++;
        fprintf(stderr, "[IDX] idxoff=0x%X idx: %u %u %u | a0 off=0x%08X(->0x%08X nz=%u/142)"
                        " stride=%u size=%u type=%u  pos0=(%g %g %g)%c",
                state->index_array_offset,
                read_guest_index(state, first), read_guest_index(state, first+1),
                read_guest_index(state, first+2),
                a0->offset, vbase, nz, a0->stride, a0->size, a0->type,
                out[0].v[0], out[0].v[1], out[0].v[2], 10); } }
    s_d3d.vp_vb_offset += count * VP_VERT_STRIDE;
    return count;
}

/* Indexed TRIANGLE_STRIP / TRIANGLE_FAN, expanded CPU-side into a triangle
 * list (the whole VP path draws lists). DeferredShading's spline tube meshes
 * -- the octopus tentacles -- are indexed strips. Odd strip triangles swap
 * two vertices, as in upload_strip_vp: guest culling is honoured now, and
 * without the swap every second triangle comes out back-facing (God of War
 * HD's fullscreen 4-index quads lost their lower-right half). */
static u32 upload_strip_vp_indexed(const rsx_state* state, u32 first, u32 count, int fan)
{
    extern uint8_t* vm_base;
    if (!state || !vm_base || !s_d3d.vp_vb_mapped) return 0;
    if (!state->vertex_attribs[0].enabled) return 0;
    if (count < 3) return 0;
    u32 tris = count - 2;
    u32 maxv = (MAX_VERTICES * VP_VERT_STRIDE - s_d3d.vp_vb_offset) / VP_VERT_STRIDE;
    if (tris * 3 > maxv) tris = maxv / 3;
    VPSlot* out = (VPSlot*)((u8*)s_d3d.vp_vb_mapped
        + (u64)s_d3d.vp_parity * MAX_VERTICES * VP_VERT_STRIDE + s_d3d.vp_vb_offset);
    u32 o = 0;
    vc_begin_draw(); vc_blocks(state, first, tris + 2, 1);
    for (u32 t = 0; t < tris; t++) {
        u32 i0 = fan ? 0 : t;
        u32 i1 = t + 1, i2 = t + 2;
        if (!fan && (t & 1)) { u32 tmp = i1; i1 = i2; i2 = tmp; }
        read_vp_vertex_cached(state, read_guest_index(state, first + i0), &out[o*16]); o++;
        read_vp_vertex_cached(state, read_guest_index(state, first + i1), &out[o*16]); o++;
        read_vp_vertex_cached(state, read_guest_index(state, first + i2), &out[o*16]); o++;
    }
    s_d3d.vp_vb_offset += o * VP_VERT_STRIDE;
    return o;
}

static u32 upload_quad_strip_vp_indexed(const rsx_state* state, u32 first, u32 count)
{
    extern uint8_t* vm_base;
    if (!state || !vm_base || !s_d3d.vp_vb_mapped) return 0;
    if (!state->vertex_attribs[0].enabled) return 0;
    if (count < 4) return 0;
    u32 quads = (count - 2) / 2;
    u32 maxv = (MAX_VERTICES * VP_VERT_STRIDE - s_d3d.vp_vb_offset) / VP_VERT_STRIDE;
    if (quads * 6 > maxv) quads = maxv / 6;
    VPSlot* out = (VPSlot*)((u8*)s_d3d.vp_vb_mapped
        + (u64)s_d3d.vp_parity * MAX_VERTICES * VP_VERT_STRIDE + s_d3d.vp_vb_offset);
    u32 o = 0;
    for (u32 q = 0; q < quads; q++) {
        u32 b = first + q * 2;
        VPSlot v0[16], v1[16], v2[16], v3[16];
        read_vp_vertex(state, read_guest_index(state, b + 0), v0);
        read_vp_vertex(state, read_guest_index(state, b + 1), v1);
        read_vp_vertex(state, read_guest_index(state, b + 2), v2);
        read_vp_vertex(state, read_guest_index(state, b + 3), v3);
        memcpy(&out[(o + 0)*16], v0, sizeof(v0));
        memcpy(&out[(o + 1)*16], v1, sizeof(v1));
        memcpy(&out[(o + 2)*16], v3, sizeof(v3));
        memcpy(&out[(o + 3)*16], v0, sizeof(v0));
        memcpy(&out[(o + 4)*16], v3, sizeof(v3));
        memcpy(&out[(o + 5)*16], v2, sizeof(v2));
        o += 6;
    }
    s_d3d.vp_vb_offset += o * VP_VERT_STRIDE;
    return o;
}

/* ---- GPU_VTX: record a draw whose VS fetches its own attributes (gvf_record, after the mesh cache) ---------- */
static ID3D12Resource* gf_make_upload(u64 size, u8** mapped)
{
    D3D12_HEAP_PROPERTIES hp = {0}; hp.Type = D3D12_HEAP_TYPE_UPLOAD;
    D3D12_RESOURCE_DESC bd = {0};
    bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; bd.Width = size; bd.Height = 1;
    bd.DepthOrArraySize = 1; bd.MipLevels = 1; bd.SampleDesc.Count = 1;
    bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ID3D12Resource* r = NULL;
    if (FAILED(s_d3d.device->lpVtbl->CreateCommittedResource(s_d3d.device, &hp, D3D12_HEAP_FLAG_NONE, &bd,
            D3D12_RESOURCE_STATE_GENERIC_READ, NULL, &IID_ID3D12Resource, (void**)&r)) || !r) return NULL;
    D3D12_RANGE rr = {0, 0};
    if (FAILED(r->lpVtbl->Map(r, 0, &rr, (void**)mapped))) { r->lpVtbl->Release(r); return NULL; }
    return r;
}

/* Index assembly state of the current BEGIN/END: RSX splits one primitive
 * stream into batches of <=256 vertices, and triangles/strips/fans continue
 * across them. Leftover ids are carried to the next batch's record. */
static struct { u32 epoch, prim, n, np; u32 p[4]; u32 first_id, a, b; int valid; } s_gfs;

/* ---- Mesh cache ------------------------------------------------------------
 * Most indexed meshes never change: in NCAA 14's stadium 1,229 of 1,241 a frame were the same bytes ten seconds
 * later, and converting them again was the largest cost of a frame. A mesh is an index range together with the
 * arrays, constants and attributes it is read through. The first draw notes a hash of its guest bytes. A draw that
 * finds them unchanged goes the normal way once more and has the GPU copy the result into a buffer in video memory;
 * from then on a draw only hashes the guest bytes and uses that copy. A mesh that keeps changing is left alone for
 * a while.
 *
 * The buffer is filled in a ring: a new mesh takes the place of the oldest ones. Copies run at the start of the
 * batch that recorded them, before its draws, so a mesh that batch already uses is never replaced.
 *
 * MESH_CACHE=0 turns it off, =check converts every reused mesh again and counts differences. MESH_CACHE_MB sets
 * the size (512). MESH_STATS=1 prints what it does every 200 batches. */
#define MC_SETS 4096u
#define MC_WAYS 4u
#define MC_COPIES 2048u
#define MC_BATCH_BYTES (64ull << 20)     /* copied per batch at most */
typedef struct {
    u64 key, ihash, vhash, conv;         /* conv: hash of the converted vertices (check mode) */
    u32 lo, hi, nverts, nidx, vb, ib;    /* vb, ib: byte offsets in the buffer */
    u32 used, skip_until, gen, seq;      /* seq: its place in s_mc_ring */
    u8  state, changes;                  /* 0 empty, 1 seen, 2 in the buffer */
    u8  watched, stable;                 /* its guest pages are read-only (vm_watch.h); reuses in a row */
    u8  raw;                             /* GPU_VTX: kept as the guest's bytes; its attribute lines lie at vb, the bytes after them */
    vm_watch_mark mark;
} MeshEnt;
static MeshEnt* s_mc;
static struct { u32 off, size, ent, gen, used; } *s_mc_ring; /* what lies in the buffer, oldest first; used: last batch that draws it */
#define MC_RING_N 65536u
static u32 s_mc_rh, s_mc_rn, s_mc_head, s_mc_gen, s_mc_batch = 1;
static struct { u64 vsrc, isrc; u32 vdst, idst, vbytes, ibytes, ent, gen; int raw; } s_mc_copy[MC_COPIES];      /* raw: vsrc is in the GPU_VTX ring */
static u32 s_mc_ncopy; static u64 s_mc_bytes;
static ID3D12Resource* s_mc_buf; static u32 s_mc_size;
static int s_mc_mode = -1;               /* 0 off, 1 on, 2 check */
static struct { unsigned long long hit, first, copy, changed, skipped, plain, full, bytes, hashed, bad; } s_mc_st;

static int mesh_on(void)
{
    if (s_mc_mode >= 0) return s_mc_mode;
    const char* e = getenv("MESH_CACHE");
    s_mc_mode = !e ? 1 : !strcmp(e, "check") ? 2 : atoi(e) ? 1 : 0;
    if (!s_mc_mode) return 0;
    const char* z = getenv("MESH_CACHE_MB");
    u32 mb = z ? (u32)atoi(z) : 512u;
    if (mb < 16u) mb = 16u; if (mb > 2048u) mb = 2048u;
    D3D12_HEAP_PROPERTIES hp = {0}; hp.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC bd = {0};
    bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; bd.Height = 1; bd.DepthOrArraySize = 1; bd.MipLevels = 1;
    bd.SampleDesc.Count = 1; bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    for (; mb >= 16u && !s_mc_buf; mb /= 2) {
        bd.Width = (u64)mb << 20;
        if (FAILED(s_d3d.device->lpVtbl->CreateCommittedResource(s_d3d.device, &hp, D3D12_HEAP_FLAG_NONE, &bd,
                D3D12_RESOURCE_STATE_COMMON, NULL, &IID_ID3D12Resource, (void**)&s_mc_buf))) s_mc_buf = NULL;
        else s_mc_size = mb << 20;
    }
    s_mc = (MeshEnt*)calloc(MC_SETS * MC_WAYS, sizeof *s_mc);
    s_mc_ring = calloc(MC_RING_N, sizeof *s_mc_ring);
    if (!s_mc_buf || !s_mc || !s_mc_ring) s_mc_mode = 0;
    fprintf(stderr, "[MESH] cache %s, %u MB%c", s_mc_mode ? "on" : "off: no memory", s_mc_size >> 20, 10);
    return s_mc_mode;
}

/* The converted form of a run's vertices, in the order the upload writes them. */
static u64 mesh_conv_hash(const rsx_state* st, u32 first, u32 count, int indexed)
{
    extern uint8_t* vm_base;
    extern u32 cellGcmResolveLocated(int local, u32 offset);
    const int wide = ((st->index_array_dma >> 4) & 0xF) != 1;
    const u8* ip = !indexed ? NULL : vm_base + cellGcmResolveLocated((st->index_array_dma & 0xF) == 0, st->index_array_offset) +
                                     (u64)first * (wide ? 4u : 2u);
    static u32 *stamp, gen;
    if (!stamp) stamp = (u32*)calloc(1u << 20, sizeof(u32));
    if (!stamp) return 0;
    if (++gen == 0) { memset(stamp, 0, (1u << 20) * sizeof(u32)); gen = 1; }
    u64 h = 1;
    for (u32 k = 0; k < count; k++) {
        const u32 ix = !indexed ? first + k
                     : wide ? ((u32)ip[k * 4] << 24 | (u32)ip[k * 4 + 1] << 16 | (u32)ip[k * 4 + 2] << 8 | ip[k * 4 + 3])
                            : ((u32)ip[k * 2] << 8 | ip[k * 2 + 1]);
        if (ix >= (1u << 20) || stamp[ix] == gen) continue;
        stamp[ix] = gen;
        VPSlot v[16]; memset(v, 0, sizeof v);
        read_vp_vertex(st, ix, v);
        h = rsx_bytes_hash((const u8*)v, sizeof v, h);
    }
    return h;
}

/* The guest bytes a mesh is read from: vertices lo..hi of each array, and its indices. */
static int mesh_spans(const rsx_fetch_range* rg, int nr, u32 lo, u32 hi, u32 iea, u32 ibytes, vm_watch_span out[17])
{
    int n = 0;
    for (int r = 0; r < nr; r++) {
        u32 more; const u32 at = rsx_fetch_range_first(&rg[r], lo, hi, &more);
        const u64 first = (u64)rg[r].ea + (u64)at * rg[r].stride;
        out[n] = first >> 32 ? watch_span(0, 0) : watch_span((u32)first, (u64)more * rg[r].stride + rg[r].bytes);
        if (out[n].first > out[n].last) return 0;
        n++;
    }
    if (ibytes) { out[n] = watch_span(iea, ibytes); if (out[n].first > out[n].last) return 0; n++; }
    return n;
}
static u64 mesh_vhash(const rsx_fetch_range* rg, int nr, u32 lo, u32 hi)
{
    extern uint8_t* vm_base;
    u64 vh = 13;
    for (int r = 0; r < nr; r++) {
        u32 more; const u32 at = rsx_fetch_range_first(&rg[r], lo, hi, &more);
        const u64 n = (u64)more * rg[r].stride + rg[r].bytes;
        vh = rsx_bytes_hash(vm_base + rg[r].ea + (u64)at * rg[r].stride, n, vh);
        s_mc_st.hashed += n;
    }
    return vh;
}

/* The cache's entry for this draw, or NULL when it is to be drawn the normal way and forgotten. *hit: use the copy. */
/* indexed: 0 quads in a row, 1 a list of triangles by index, 4 a list of quads by index (MESH_QUADS; only ever kept raw). */
static MeshEnt* mesh_find(const rsx_state* st, u32 first, u32 count, int indexed, int* hit)
{
    extern uint8_t* vm_base;
    extern u32 cellGcmResolveLocated(int local, u32 offset);
    *hit = 0;
    if (!mesh_on() || !st || !vm_base || s_vplan.st != st || s_vtx_pos_on || s_vplan_mode == 2 || s_vs_gpu) return NULL;
    if (st->inline_active || !st->vertex_attribs[0].enabled || !count || count % (indexed == 1 ? 3u : 4u)) return NULL;
    rsx_fetch_range rg[16]; u64 k2[2];
    const int nr = rsx_fetch_plan_ranges(&s_vplan, k2, rg);
    if (nr <= 0) { s_mc_st.plain++; return NULL; }
    const int wide = ((st->index_array_dma >> 4) & 0xF) != 1;
    const u32 isz = wide ? 4u : 2u;
    const u32 iea = indexed ? cellGcmResolveLocated((st->index_array_dma & 0xF) == 0, st->index_array_offset) : 0u;
    const u8* ip = vm_base + iea + (u64)first * isz;
    u64 kk[4]; kk[0] = k2[0]; kk[1] = k2[1]; kk[2] = (u64)iea << 32 | first;
    kk[3] = (u64)count << 2 | (u64)(indexed == 4 ? 3 : indexed ? wide : 2) | (indexed == 4 ? (u64)wide << 63 : 0u);
    const u64 key = rsx_bytes_hash((const u8*)kk, sizeof kk, 7) | 1u;
    MeshEnt* const set = &s_mc[(u32)(key >> 40) % MC_SETS * MC_WAYS];
    MeshEnt* e = NULL; MeshEnt* old = &set[0];
    for (u32 w = 0; w < MC_WAYS; w++) {
        if (set[w].state && set[w].key == key) { e = &set[w]; break; }
        if (!set[w].state) { if (old->state) old = &set[w]; }
        else if (old->state && set[w].used < old->used) old = &set[w];
    }
    if (e && e->skip_until > s_mc_batch) { s_mc_st.skipped++; e->used = s_mc_batch; return NULL; }
    /* A mesh an earlier draw of this batch hashed keeps those hashes, as a texture that was checked earlier in the batch does.
     * MESH_MEMO=0 hashes it for every draw, MESH_MEMO=check too, and reports meshes that changed within a batch. */
    static int memo = -1; if (memo < 0) { const char* q = getenv("MESH_MEMO"); memo = !q ? 1 : !strcmp(q, "check") ? 2 : atoi(q) != 0; }
    const int again = memo == 1 && e && e->used == s_mc_batch;
    s_mesh_again += again;
    vm_watch_span sp[17]; int nsp = 0; const u32 isp = iea + first * isz, bsp = indexed ? count * isz : 0u;
    if (e && e->watched && !again) {
        int same = e->state == 2 && vm_watch_epoch_same(&e->mark);
        if (!same && e->state == 2) { nsp = mesh_spans(rg, nr, e->lo, e->hi, isp, bsp, sp); same = nsp && vm_watch_unwritten(sp, nsp, &e->mark); }
        if (same && s_watch_mesh == 2) {
            const int differ = (indexed && rsx_bytes_hash(ip, (u64)count * isz, 11) != e->ihash) || mesh_vhash(rg, nr, e->lo, e->hi) != e->vhash;
            if (!nsp) nsp = mesh_spans(rg, nr, e->lo, e->hi, isp, bsp, sp);
            s_watch_n.checked[0]++;
            if (differ && vm_watch_unwritten(sp, nsp, &e->mark) && s_watch_n.missed[0]++ < 16)
                fprintf(stderr, "[WATCH] MISSED: mesh fp=0x%X first=%u count=%u changed unseen%c", st->shader_program, first, count, 10);
        }
        if (same) {
            e->used = s_mc_batch; e->changes = 0; s_mc_st.hit++; s_watch_n.skip[0]++;
            s_mc_ring[e->seq % MC_RING_N].used = s_mc_batch;
            *hit = 1;
            return e;
        }
        e->watched = 0; e->stable = 0; s_watch_n.stop[0]++;
    }
    const u64 ih = again ? e->ihash : indexed ? rsx_bytes_hash(ip, (u64)count * isz, 11) : 1u;
    u32 lo, hi;
    if (!indexed) { lo = first; hi = first + count - 1u; }
    else if (e && e->ihash == ih) { lo = e->lo; hi = e->hi; }
    else {
        lo = 0xFFFFFFFFu; hi = 0;
        for (u32 k = 0; k < count; k++) {
            const u32 ix = wide ? ((u32)ip[k * 4] << 24 | (u32)ip[k * 4 + 1] << 16 | (u32)ip[k * 4 + 2] << 8 | ip[k * 4 + 3])
                                : ((u32)ip[k * 2] << 8 | ip[k * 2 + 1]);
            if (ix < lo) lo = ix; if (ix > hi) hi = ix;
        }
    }
    const int dense = hi < (1u << 20) && hi - lo <= count * 2u + 64u;       /* else the hash reads too much */
    u64 vh = 13;
    if (again) vh = e->vhash;
    else if (dense) vh = mesh_vhash(rg, nr, lo, hi);
    if (memo == 2 && e && e->used == s_mc_batch) {
        static unsigned long long n, bad; n++;
        if ((e->ihash != ih || e->vhash != vh) && bad++ < 16) fprintf(stderr, "[MESH] changed within a batch: fp=0x%X first=%u count=%u%c", st->shader_program, first, count, 10);
        if (n % 100000u == 0) fprintf(stderr, "[MESH] seen again in a batch: %llu, %llu of them changed%c", n, bad, 10);
    }
    if (!e) {
        if (old->state && old->used == s_mc_batch) return NULL;
        memset(old, 0, sizeof *old);
        old->key = key; old->ihash = ih; old->vhash = vh; old->lo = lo; old->hi = hi; old->used = s_mc_batch; old->state = 1;
        if (!dense) old->skip_until = s_mc_batch + 100000u;
        s_mc_st.first++;
        return NULL;
    }
    e->used = s_mc_batch;
    if (e->ihash != ih || e->vhash != vh || !dense) {
        e->ihash = ih; e->vhash = vh; e->lo = lo; e->hi = hi; e->state = 1; e->gen = 0; e->watched = 0; e->stable = 0;
        if (!dense || ++e->changes >= 3) { e->skip_until = s_mc_batch + (dense ? 120u : 100000u); e->changes = 2; }
        s_mc_st.changed++;
        return NULL;
    }
    if (e->state != 2) return e;
    e->changes = 0;
    if (s_watch_mesh > 0 && !again && !e->watched && ++e->stable >= WATCH_MESH_AFTER && s_watch_mesh_left) {
        e->stable = 0;
        nsp = mesh_spans(rg, nr, lo, hi, isp, bsp, sp);
        if (nsp && vm_watch_protect(sp, nsp)) {
            s_watch_mesh_left--;
            /* Once more, now that nobody can write them unseen. */
            if ((!indexed || rsx_bytes_hash(ip, (u64)count * isz, 11) == e->ihash) && mesh_vhash(rg, nr, lo, hi) == e->vhash &&
                vm_watch_mark_now(sp, nsp, &e->mark)) { e->watched = 1; s_watch_n.start[0]++; }
            else s_watch_n.late[0]++;           /* the next draw of it finds the change */
        }
    }
    if (s_mc_mode == 2 && !e->raw && mesh_conv_hash(st, first, count, indexed) != e->conv && s_mc_st.bad++ < 16)
        fprintf(stderr, "[MESH] CHECK: a reused mesh differs (fp=0x%X first=%u count=%u)%c", st->shader_program, first, count, 10);
    s_mc_st.hit++;
    s_mc_ring[e->seq % MC_RING_N].used = s_mc_batch;
    *hit = 1;
    return e;
}

/* A place for `size` bytes, or 0xFFFFFFFF. Meshes in the way are dropped, never one this batch draws. */
static u32 mesh_place(u32 size)
{
    if (size > s_mc_size / 4u || s_mc_rn >= MC_RING_N) return 0xFFFFFFFFu;
    u32 at = s_mc_head; const int wrap = at + size > s_mc_size;
    while (s_mc_rn) {
        const u32 q = s_mc_rh % MC_RING_N, off = s_mc_ring[q].off;
        const int in_way = wrap ? (off >= s_mc_head || off < size) : (off >= at && off < at + size);
        if (!in_way) break;
        if (s_mc_ring[q].used == s_mc_batch) return 0xFFFFFFFFu;    /* even if its mesh has changed since */
        MeshEnt* e = &s_mc[s_mc_ring[q].ent];
        if (e->state == 2 && e->gen == s_mc_ring[q].gen) { e->state = 1; e->gen = 0; }
        s_mc_rh++; s_mc_rn--;
    }
    if (wrap) at = 0;
    s_mc_head = at + size;
    return at;
}

/* Keep what the normal way just wrote for this draw: nverts vertices from vertex v0 of the batch's vp_vb and count
 * indices from index i0 of its vp_ib. */
static void mesh_keep(MeshEnt* e, const rsx_state* st, u32 first, u32 refs, int indexed, u32 v0, u32 nverts, u32 i0, u32 count)
{
    const u64 vsrc = ((u64)s_d3d.vp_parity * MAX_VERTICES + v0) * VP_VERT_STRIDE;
    const u64 isrc = ((u64)s_d3d.vp_parity * VP_MAX_INDICES + i0) * 4u;
    const u32 vbytes = nverts * VP_VERT_STRIDE, size = vbytes + ((count * 4u + 255u) & ~255u);
    if (s_mc_ncopy >= MC_COPIES || s_mc_bytes + size > MC_BATCH_BYTES) { s_mc_st.full++; return; }
    const u32 at = mesh_place(size);
    if (at == 0xFFFFFFFFu) { s_mc_st.full++; return; }
    if (!++s_mc_gen) s_mc_gen = 1;
    e->vb = at; e->ib = at + vbytes; e->nverts = nverts; e->nidx = count; e->gen = s_mc_gen; e->state = 2;
    e->seq = s_mc_rh + s_mc_rn;
    const u32 ent = (u32)(e - s_mc), q = (s_mc_rh + s_mc_rn++) % MC_RING_N;
    s_mc_ring[q].off = at; s_mc_ring[q].size = size; s_mc_ring[q].ent = ent; s_mc_ring[q].gen = s_mc_gen; s_mc_ring[q].used = s_mc_batch;
    s_mc_copy[s_mc_ncopy].vsrc = vsrc; s_mc_copy[s_mc_ncopy].vdst = e->vb; s_mc_copy[s_mc_ncopy].vbytes = vbytes;
    s_mc_copy[s_mc_ncopy].isrc = isrc; s_mc_copy[s_mc_ncopy].idst = e->ib; s_mc_copy[s_mc_ncopy].ibytes = count * 4u;
    s_mc_copy[s_mc_ncopy].raw = 0; e->raw = 0;
    s_mc_copy[s_mc_ncopy].ent = ent; s_mc_copy[s_mc_ncopy++].gen = s_mc_gen;
    s_mc_bytes += size; s_mc_st.copy++; s_mc_st.bytes += size;
    if (s_mc_mode == 2) e->conv = mesh_conv_hash(st, first, refs, indexed);
}

/* Start of a batch's command list: the copies its draws may already use. */
static void mesh_copies(void)
{
    if (!s_mc_ncopy) return;
    ID3D12GraphicsCommandList* cl = s_d3d.cmd_list;               /* the buffer is in COMMON: promoted by the copy */
    for (u32 i = 0; i < s_mc_ncopy; i++) {
        /* All of them, also a mesh that changed later in the batch: draws before the change use its copy. */
        /* A mesh kept as the guest's bytes (GPU_VTX) comes in pieces: its attribute lines and each group of bytes from the
         * ring, its indices from vp_ib. A piece has one of the two. */
        if (s_mc_copy[i].vbytes)
            cl->lpVtbl->CopyBufferRegion(cl, s_mc_buf, s_mc_copy[i].vdst, s_mc_copy[i].raw ? s_gf_raw : s_d3d.vp_vb, s_mc_copy[i].vsrc, s_mc_copy[i].vbytes);
        if (s_mc_copy[i].ibytes)
            cl->lpVtbl->CopyBufferRegion(cl, s_mc_buf, s_mc_copy[i].idst, s_d3d.vp_ib, s_mc_copy[i].isrc, s_mc_copy[i].ibytes);
    }
    D3D12_RESOURCE_BARRIER b = {0}; b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = s_mc_buf; b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
    b.Transition.StateAfter = D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER | D3D12_RESOURCE_STATE_INDEX_BUFFER;
    if (gpu_vtx_on()) b.Transition.StateAfter |= D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;     /* the vertex shader reads kept bytes there */
    cl->lpVtbl->ResourceBarrier(cl, 1, &b);
    s_mc_ncopy = 0;
}

/* The batch's records are gone. Copies that never ran (the batch was not drawn) leave nothing to use. */
static void mesh_batch_end(void)
{
    if (s_mc_mode <= 0) return;
    for (u32 i = 0; i < s_mc_ncopy; i++) {
        MeshEnt* e = &s_mc[s_mc_copy[i].ent];
        if (e->state == 2 && e->gen == s_mc_copy[i].gen) { e->state = 1; e->gen = 0; }
    }
    s_mc_ncopy = 0; s_mc_bytes = 0; s_mc_batch++;
    static int on = -1; if (on < 0) on = getenv("MESH_STATS") ? 1 : 0;
    if (on && s_mc_batch % 200u == 0) {
        fprintf(stderr, "[MESH] 200 batches: %llu reused, %llu new, %llu copied (%llu MB), %llu changed, %llu left alone, %llu not plain, "
                "%llu no room; %llu MB hashed, %u meshes held, %llu wrong%c", s_mc_st.hit, s_mc_st.first, s_mc_st.copy, s_mc_st.bytes >> 20,
                s_mc_st.changed, s_mc_st.skipped, s_mc_st.plain, s_mc_st.full, s_mc_st.hashed >> 20, s_mc_rn, s_mc_st.bad, 10);
        const unsigned long long bad = s_mc_st.bad; memset(&s_mc_st, 0, sizeof s_mc_st); s_mc_st.bad = bad;
    }
}

/* ---- GPU_VTX: vertices decoded by the GPU (on unless GPU_VTX=0; =check also compares) ---------------------------
 * After the work of another port of this title (its patches 0123 and 0124). A draw no longer has its vertices converted
 * here. The guest's bytes for the vertices it uses are copied as they are into this batch's half of a ring, and the form
 * of its vertex shader that fetches its own vertices reads them there (rsx_gpu_fetch.h): one line per attribute
 * says where element 0 lies, its stride and its type. Interleaved attributes share one copy. Indices go to vp_ib as guest
 * vertex numbers.
 *   MESH_RAW=0     meshes that do not change are kept converted, as before; only the other draws go this way
 *   GVF_MERGE=0    a draw is never added to the record before it
 *   GVF_STATS=1    counts in the log
 *   GVF_RING_MB=n  the ring's size per half (96)
 *   MESH_DUMP, MESH_PACK   kept meshes as files, see mp_mode
 * A draw is converted here as before when its program has no such form or the form does not compile, when an array has
 * a type the fetch plan does not know, with VTX_PLAN=0 or VTX_POS, for points and lines, and when the ring is full.
 * Two rules for what comes after: a pass known by its shape asks DR_NVERTS, and a record without a pipeline is left out
 * (render_frame), as the fallback pipeline reads converted vertices. */
static u32 s_gvf_epoch; static int s_gvf_epoch_valid;
static struct { unsigned long long draws, verts, bytes, declined, checked, bad, merged, kept, mesh, mesh_tris; } s_gvf_st;

static int gvf_buffers(void)
{
    if (s_gf_raw) return 1;
    if (s_gvf_broken) return 0;
    const char* e = getenv("GVF_RING_MB");
    u32 mb = e && *e ? (u32)atoi(e) : 96u;
    mb = mb < 16u ? 16u : mb > 256u ? 256u : mb;
    for (; mb >= 16u && !s_gf_raw; mb /= 2u) {
        s_gf_raw_size = mb << 20;
        s_gf_raw = gf_make_upload((u64)s_gf_raw_size * 2u, &s_gf_raw_mapped);
    }
    if (s_gf_raw) s_gf_cb = gf_make_upload((u64)GF_CB_STRIDE * MAX_DRAWS * 2u, &s_gf_cb_mapped);
    if (!s_gf_raw || !s_gf_cb) {
        if (s_gf_raw) { s_gf_raw->lpVtbl->Release(s_gf_raw); s_gf_raw = NULL; }
        s_gvf_broken = 1;
        fprintf(stderr, "[GPU_VTX] no memory for its buffers: the processor converts the vertices, as with GPU_VTX=0%c", 10);
        return 0;
    }
    fprintf(stderr, "[GPU_VTX] vertices are decoded by the GPU%s, from a ring of 2 x %u MB (GPU_VTX=0: off)%c",
            gpu_vtx_on() == 2 ? " (and checked here)" : "", s_gf_raw_size >> 20, 10);
    return 1;
}

/* 2: this BEGIN's earlier batches went to the GPU path, so must this one. 0: they went the other way. 1: free. */
static int gvf_may(const rsx_state* st)
{
    if (!gpu_vtx_on() || !st) return 0;
    if (s_gvf_epoch_valid && st->begin_epoch == s_gvf_epoch) return 2;
    if (s_d3d.draw_count && s_d3d.draw_count <= MAX_DRAWS) {
        const D3D12DrawRecord* pv = &s_d3d.draws[s_d3d.draw_count - 1];
        if (pv->is_vp && !pv->is_clear && !pv->gpufetch && pv->begin_epoch == st->begin_epoch) return 0;
    }
    return 1;
}
/* MESH_CHUNKS=0: off. A list longer than the command reader's limit (INDEX_RUN_MAX) comes in pieces, and only the first
 * could be a kept mesh: the others of the same BEGIN followed it "from the ring", which copies their vertices for every
 * batch. A piece of whole triangles that starts with nothing carried over stands on its own. In every recorded frame of
 * this title one list has such a second piece, of 11,808 vertex numbers.
 * MESH_QUADS=0: off. Lists of quads by index are kept as well: 14 to 310 draws of a recorded frame, up to 33,824 vertex
 * numbers. Both from another contributor's patch 0131 (their step 0014). */
static int mesh_quads_on(void) { static int on = -1; if (on < 0) { const char* e = getenv("MESH_QUADS"); on = !(e && *e == '0'); } return on; }
static int gvf_own_chunk(const rsx_state* st, u32 primitive, u32 count)
{
    static int on = -1; if (on < 0) { const char* e = getenv("MESH_CHUNKS"); on = !(e && *e == '0'); }
    const u32 per = primitive == RSX_PRIMITIVE_TRIANGLES ? 3u : primitive == RSX_PRIMITIVE_QUADS && mesh_quads_on() ? 4u : 0u;
    if (!on || !per || count <= 256u || count % per || !ix_on() || !s_d3d.vp_ib_mapped) return 0;
    return !s_gfs.valid || s_gfs.epoch != st->begin_epoch || (s_gfs.prim == primitive && s_gfs.np == 0);
}
/* The program in the form that fetches its own vertices: its slot, or -1 when there is none or its shader does not
 * compile. A worker compiles it (rsx_pipe_vs); until that is known the draws go ahead. */
static int gvf_vs(const rsx_state* st)
{
    s_vs_gpu = 1;
    const int vs_idx = vp_get_vs(st);
    s_vs_gpu = 0;
    if (vs_idx < 0) return -1;
    VPVSEntry* const e = &s_d3d.vp_vs[vs_idx];
    if (!e->gf_state && e->gf_asked != (u32)s_batch_no) {
        e->gf_asked = (u32)s_batch_no;
        e->gf_state = rsx_pipe_vs_state(e->hash);
        if (e->gf_state < 0)
            fprintf(stderr, "[GPU_VTX] vertex program %08X does not compile in the form that fetches its vertices: its draws are converted here%c", e->hash ^ GF_VS_XOR, 10);
    }
    return e->gf_state < 0 ? -1 : vs_idx;
}
/* GPU_VTX=check: the first, the last and the middle vertex of a draw, as the shader will decode them and as the converter here does. */
static void gvf_check(const u8* raw, u32 (*fa)[4], float (*fd)[4], u32 lo, u32 hi, u32 dv)
{
    const u32 vv[3] = { lo, hi, lo + (hi - lo) / 2u };
    for (int t = 0; t < 3; t++) {
        if (t && (vv[t] == vv[0] || (t == 2 && vv[2] == vv[1]))) continue;
        VPSlot ref[16]; memset(ref, 0, sizeof ref);
        rsx_fetch_plan_vertex(&s_vplan, vv[t], (float (*)[4])ref);
        for (u32 j = 0; j < s_vplan.count; j++) {
            const u32 k = s_vplan.a[j].index; float o[4];
            rsx_gvf_emul(raw, GF_RAW_SIZE, fa[k], fd[k], vv[t] + dv, o);
            for (int c = 0; c < 4; c++) {
                const float x = o[c], y = ref[k].v[c];
                float df = x - y, m = y < 0.0f ? -y : y;
                if (df < 0.0f) df = -df;
                if (m < 1.0f) m = 1.0f;
                s_gvf_st.checked++;
                if (!(df <= m * 1e-5f) && memcmp(&x, &y, 4) && s_gvf_st.bad++ < 16u)
                    fprintf(stderr, "[gvf-check] attr %u vertex %u part %d line %08X %u %06X %u: %g want %g%c", k, vv[t], c,
                            fa[k][0], fa[k][1], fa[k][2], fa[k][3], (double)x, (double)y, 10);
            }
        }
    }
}
static int gvf_copy_main(u8* dst, u32 off, u32 n)      /* main memory is mapped a megabyte at a time */
{
    extern uint8_t* vm_base;
    while (n) {
        const u32 ea = cellGcmResolveLocated(0, off & 0xFFF00000u);
        if (ea == 0xFFFFFFFFu) return 0;
        u32 run = 0x100000u - (off & 0xFFFFFu); if (run > n) run = n;
        memcpy(dst, vm_base + ea + (off & 0xFFFFFu), run);
        dst += run; off += run; n -= run;
    }
    return 1;
}

/* The last record made here, for the next draw to continue: where element 0 of its one array lies in the ring. */
static struct { int valid; u32 gen, slot, stride, used; long long base; u32 rel[16]; u32 fa[16][4]; float fd[16][4]; } s_gvf_last;
/* May b's triangles be drawn by a's record? Everything a pipeline, a target, a texture or a constant comes from. With
 * pictures in between (RSX_FPS) and wherever RSX_ASPECT gives two draws different rules their constants are in slots of
 * their own (vc_store), so they never are. */
static int gvf_same_state(const D3D12DrawRecord* a, const D3D12DrawRecord* b)
{
    if (a->vs_idx != b->vs_idx || a->fp_addr != b->fp_addr || a->fp_ctrl != b->fp_ctrl || a->alpha_ctl != b->alpha_ctl ||
        a->zb_scale != b->zb_scale || a->zb_bias != b->zb_bias || a->cull != b->cull || a->zs_key != b->zs_key ||
        a->stencil_ref != b->stencil_ref || a->cmask != b->cmask || a->blend != b->blend || a->blend_key != b->blend_key ||
        a->rt_off != b->rt_off || a->rt_w != b->rt_w || a->rt_h != b->rt_h || a->rt_fmt != b->rt_fmt ||
        a->zeta_off != b->zeta_off || a->no_color != b->no_color || a->textured != b->textured ||
        a->vp_x != b->vp_x || a->vp_y != b->vp_y || a->vp_w != b->vp_w || a->vp_h != b->vp_h ||
        a->fp_snap != b->fp_snap || a->tex_mask != b->tex_mask || a->light != b->light ||
        memcmp(a->rt_mrt, b->rt_mrt, sizeof a->rt_mrt) || memcmp(a->rt_pitch, b->rt_pitch, sizeof a->rt_pitch)) return 0;
    if (vc_slot(a) != vc_slot(b)) return 0;
    FOR_TEX(a, u) if (memcmp(&a->tex[u], &b->tex[u], sizeof a->tex[u])) return 0;
    return 1;
}

/* MESH_DUMP=<dir>: each mesh kept as the guest's bytes is written there once, as <key>.cfm (the key is made of its bytes
 * and layout, not of addresses, so it is the same in every run). MESH_PACK=<dir>: a file of that name there takes the
 * mesh's place in video memory, with its own vertices (any number, any layout the fetch shader reads) and triangles.
 * The file: MpHead, vbytes of vertex bytes, nidx u32 vertex numbers (triangles). fa[k][0] counts from the first vertex
 * byte of the file; the other fields are those of the fetch shader's attribute lines. Written files are the title's
 * models: not for publishing. Files are read on this thread at first use. */
typedef struct { char magic[4]; u32 version; u64 key; u32 nverts, nidx, vbytes, lo; u32 fa[16][4]; float fd[16][4]; u32 used, fp, resv[2]; } MpHead;
typedef char mp_head_is_560_bytes[sizeof(MpHead) == 560 ? 1 : -1];
typedef struct { u64 key; u8* data; u32 size; u8 state; } MpEnt;            /* state 1 listed, 2 loaded, 3 unusable */
static MpEnt* s_mp; static u32 s_mp_cap; static int s_mp_mode = -1; static char s_mp_dump[200], s_mp_pack[200];
static u64* s_mp_seen; static const u32 s_mp_seen_cap = 1u << 16;
static struct { unsigned long long dumped, swapped, tris_in, tris_out, failed; } s_mp_st;
static int mp_mode(void)
{
    if (s_mp_mode >= 0) return s_mp_mode;
    s_mp_mode = 0;
    const char* d = getenv("MESH_DUMP"); const char* p = getenv("MESH_PACK");
    if (d && *d && strlen(d) < sizeof s_mp_dump - 40u) {
        strcpy(s_mp_dump, d); CreateDirectoryA(d, NULL);
        s_mp_seen = (u64*)calloc(s_mp_seen_cap, 8);
        if (s_mp_seen) s_mp_mode |= 1;
        fprintf(stderr, "[MESHPACK] meshes are written to %s%c", d, 10);
    }
    if (p && *p && strlen(p) < sizeof s_mp_pack - 40u) {
        strcpy(s_mp_pack, p);
        char pat[260]; snprintf(pat, sizeof pat, "%s/*.cfm", p);
        WIN32_FIND_DATAA fd; u32 n = 0;
        HANDLE h = FindFirstFileA(pat, &fd);
        if (h != INVALID_HANDLE_VALUE) { do n++; while (FindNextFileA(h, &fd)); FindClose(h); }
        for (s_mp_cap = 64u; s_mp_cap < n * 2u + 2u; s_mp_cap *= 2u) {}
        s_mp = (MpEnt*)calloc(s_mp_cap, sizeof *s_mp);
        h = s_mp ? FindFirstFileA(pat, &fd) : INVALID_HANDLE_VALUE; n = 0;
        if (h != INVALID_HANDLE_VALUE) {
            do {
                const u64 k = strtoull(fd.cFileName, NULL, 16);
                if (k) {
                    u32 i = (u32)(k >> 20) & (s_mp_cap - 1u);
                    while (s_mp[i].state && s_mp[i].key != k) i = (i + 1u) & (s_mp_cap - 1u);
                    if (!s_mp[i].state) n++;
                    s_mp[i].key = k; s_mp[i].state = 1;
                }
            } while (FindNextFileA(h, &fd));
            FindClose(h);
        }
        if (n) s_mp_mode |= 2;
        fprintf(stderr, "[MESHPACK] %u replacement meshes in %s%c", n, p, 10);
    }
    return s_mp_mode;
}
/* The replacement for `key`, loaded on first use, or NULL. */
static MpEnt* mp_find(u64 key)
{
    u32 i = (u32)(key >> 20) & (s_mp_cap - 1u);
    while (s_mp[i].state && s_mp[i].key != key) i = (i + 1u) & (s_mp_cap - 1u);
    MpEnt* m = &s_mp[i];
    if (!m->state || m->state == 3) return NULL;
    if (m->state == 2) return m;
    m->state = 3;
    char fn[260]; snprintf(fn, sizeof fn, "%s/%016llX.cfm", s_mp_pack, (unsigned long long)key);
    FILE* f = fopen(fn, "rb");
    if (f) {
        fseek(f, 0, SEEK_END); const long sz = ftell(f); fseek(f, 0, SEEK_SET);
        if (sz >= (long)sizeof(MpHead) && sz < (120l << 20) && (m->data = (u8*)malloc((size_t)sz + 64u)) != NULL) {
            const MpHead* hd = (const MpHead*)m->data;
            if (fread(m->data, 1, (size_t)sz, f) == (size_t)sz && !memcmp(hd->magic, "CFBM", 4) && hd->version == 1u &&
                hd->nidx && hd->nidx % 3u == 0 && hd->nverts && !(hd->vbytes & 3u) &&
                (u64)sizeof(MpHead) + hd->vbytes + (u64)hd->nidx * 4u == (u64)sz) { m->size = (u32)sz; m->state = 2; }
            else { free(m->data); m->data = NULL; }
        }
        fclose(f);
    }
    if (m->state != 2) { s_mp_st.failed++; fprintf(stderr, "[MESHPACK] %s is not usable%c", fn, 10); return NULL; }
    return m;
}
static u64 mp_key(const MeshEnt* e, u32 (*fa)[4], u32 used, const u32* rel, u32 nidx, u32 span)
{
    u64 w[40]; u32 n = 0;
    w[n++] = e->vhash; w[n++] = e->ihash;
    for (u32 m = used; m; m &= m - 1) {
        const u32 k = (u32)__builtin_ctz(m);
        w[n++] = (u64)k << 56 | (u64)fa[k][1] << 32 | fa[k][2]; w[n++] = (u64)fa[k][3] << 32 | rel[k];
    }
    w[n++] = (u64)nidx << 32 | span;
    return rsx_bytes_hash((const u8*)w, (u64)n * 8u, 0x4346425232303236ull) | 1u;
}
static void mp_dump(const MpHead* hd, const u8* blob, const u32* idx)
{
    u32 i = (u32)(hd->key >> 20) & (s_mp_seen_cap - 1u), n = 0;
    while (s_mp_seen[i] && s_mp_seen[i] != hd->key && ++n < 256u) i = (i + 1u) & (s_mp_seen_cap - 1u);
    if (s_mp_seen[i] == hd->key || n >= 256u) return;
    s_mp_seen[i] = hd->key;
    char fn[260]; snprintf(fn, sizeof fn, "%s/%016llX.cfm", s_mp_dump, (unsigned long long)hd->key);
    FILE* f = fopen(fn, "rb");
    if (f) { fclose(f); return; }                                   /* from an earlier run */
    f = fopen(fn, "wb");
    if (!f) return;
    fwrite(hd, sizeof *hd, 1, f); fwrite(blob, 1, hd->vbytes, f); fwrite(idx, 4, hd->nidx, f); fclose(f);
    s_mp_st.dumped++;
}
/* `keep` takes the replacement: one copy from the ring (its lines, vertex bytes and triangles) into the mesh buffer.
 * 1 done, 0 it can never fit (the game's own mesh is kept), -1 no room in this batch (nothing is kept; the next draw asks again). */
static int mp_swap(MeshEnt* keep, MpEnt* m, u32 tris_game)
{
    const MpHead* h = (const MpHead*)m->data;
    const u32 vb = (h->vbytes + 255u) & ~255u, ibz = (h->nidx * 4u + 255u) & ~255u, size = 768u + vb + ibz;
    u8* raw = s_gf_raw_mapped + (u64)s_d3d.vp_parity * GF_RAW_SIZE;
    const u32 src = (s_gf_raw_off + 255u) & ~255u;
    if ((u64)768u + h->vbytes + (u64)h->nidx * 4u + 512u > MC_BATCH_BYTES || size > s_mc_size / 4u || (u64)size + 16u > GF_RAW_SIZE) {
        m->state = 3; s_mp_st.failed++;
        fprintf(stderr, "[MESHPACK] %016llX is too large (%u MB)%c", (unsigned long long)m->key, size >> 20, 10);
        return 0;
    }
    if (s_mc_ncopy + 1u > MC_COPIES || s_mc_bytes + size > MC_BATCH_BYTES || (u64)src + size + 16u > GF_RAW_SIZE) return -1;
    const u32 at = mesh_place(size);
    if (at == 0xFFFFFFFFu) return -1;
    u32 rfa[16][4]; memcpy(rfa, h->fa, sizeof rfa);
    for (int k = 0; k < 16; k++) rfa[k][0] += at + 768u;
    const u32 lim[4] = { s_mc_size - 24u, 0, 0, 0 };
    memcpy(raw + src, rfa, 256); memcpy(raw + src + 256u, h->fd, 256); memcpy(raw + src + 512u, lim, 16);
    memcpy(raw + src + 768u, m->data + sizeof(MpHead), h->vbytes);
    memcpy(raw + src + 768u + vb, m->data + sizeof(MpHead) + h->vbytes, (size_t)h->nidx * 4u);
    s_gf_raw_off = src + size;
    if (!++s_mc_gen) s_mc_gen = 1;
    keep->vb = at; keep->ib = at + 768u + vb; keep->nverts = h->nverts; keep->nidx = h->nidx; keep->gen = s_mc_gen; keep->state = 2;
    keep->raw = 1; keep->seq = s_mc_rh + s_mc_rn;
    const u32 ent = (u32)(keep - s_mc), rq = (s_mc_rh + s_mc_rn++) % MC_RING_N;
    s_mc_ring[rq].off = at; s_mc_ring[rq].size = size; s_mc_ring[rq].ent = ent; s_mc_ring[rq].gen = s_mc_gen; s_mc_ring[rq].used = s_mc_batch;
    s_mc_copy[s_mc_ncopy].vsrc = (u64)s_d3d.vp_parity * GF_RAW_SIZE + src; s_mc_copy[s_mc_ncopy].vdst = at;
    s_mc_copy[s_mc_ncopy].vbytes = size; s_mc_copy[s_mc_ncopy].isrc = 0; s_mc_copy[s_mc_ncopy].idst = 0;
    s_mc_copy[s_mc_ncopy].ibytes = 0; s_mc_copy[s_mc_ncopy].raw = 1;
    s_mc_copy[s_mc_ncopy].ent = ent; s_mc_copy[s_mc_ncopy++].gen = s_mc_gen;
    s_mc_bytes += size; s_mc_st.copy++; s_mc_st.bytes += size;
    s_mp_st.swapped++; s_mp_st.tris_in += tris_game; s_mp_st.tris_out += h->nidx / 3u;
    return 1;
}

/* MESH_RAW=0 off: a mesh that does not change is kept in video memory as the guest's own bytes and decoded there by
 * the GPU as well; nothing converts it here, not even once. Whether it has changed is asked as before (mesh_find: its
 * hashes, or the write watch on its pages): a mesh whose bytes were written is not a hit, in either form. */
static int mesh_raw_on(void)
{
    static int on = -1; if (on < 0) { const char* e = getenv("MESH_RAW"); on = gpu_vtx_on() && !(e && *e == '0'); }
    return on;
}
/* What a record made here has in common with one of the indexed path: the state of the draw. */
static void gvf_state(D3D12DrawRecord* dr, const rsx_state* st, int vs_idx, u32 slot)
{
    dr->vb_byte_offset = 0;
    dr->indexed        = 1;
    dr->gpufetch       = 1;
    dr->topology       = RSX_TOPOLOGY_TRIANGLES;
    dr->textured       = s_d3d.tex_bound;
    dr->is_vp          = 1;
    dr->fp_addr = st->shader_program;
    dr->fp_ctrl = rec_fp_ctrl();
    dr->cull = rsx_cull_key(st); dr_set_zbias(&dr->zb_scale, &dr->zb_bias, st); dr->zs_key = rsx_zs_key(st); dr->stencil_ref = st->stencil_ref;
    dr->begin_epoch = st->begin_epoch;
    { const u32 _cm = st->color_mask;
      dr->cmask = ((_cm & 0x00010000) ? 1u : 0u) | ((_cm & 0x00000100) ? 2u : 0u)
                | ((_cm & 0x00000001) ? 4u : 0u) | ((_cm & 0x01000000) ? 8u : 0u); }
    dr->alpha_ctl = ((st->alpha_test_enable ? 1u : 0u) << 16) | ((st->alpha_func & 0xFFu) << 8) | (st->alpha_ref & 0xFFu);
    rec_textures(dr);
    dr->tex_slot = -1;
    dr->vs_idx = vs_idx;
    dr->is_clear = 0;
    dr->blend = st->blend_enable;
    dr->blend_key = rsx_blend_key(st, dr->blend);
    dr->rt_off = current_rt_off(&dr->rt_w, &dr->rt_h, dr->rt_mrt); rec_zeta(dr); rec_rt_pitch(dr);
    dr->rt_fmt = st->surface_format;
    dr->vp_x = st->viewport_x; dr->vp_y = st->viewport_y; dr->vp_w = st->viewport_w; dr->vp_h = st->viewport_h;
    dr->cb_slot = slot;
    dr->mesh = 0; dr->gf_desc1 = 0;
    vp_record_cb(slot, vs_idx, dr);
}
/* `keep`: the mesh cache's entry for this draw, to be kept from the ring's copy. 0: not recorded, draw it the other way. */
static int gvf_record(u32 primitive, u32 first, u32 count, int indexed, MeshEnt* keep)
{
    extern uint8_t* vm_base;
    const rsx_state* st = s_d3d.current_rsx_state;
    if (!st || !vm_base || !s_d3d.vp_root_sig || st->vp_ucode_bytes < 16 || !s_d3d.vp_ib_mapped || !st->shader_program) return 0;
    if (s_vplan.st != st || s_vtx_pos_on || !count) return 0;
    if (primitive != RSX_PRIMITIVE_TRIANGLES && primitive != RSX_PRIMITIVE_QUADS &&
        primitive != RSX_PRIMITIVE_TRIANGLE_STRIP && primitive != RSX_PRIMITIVE_TRIANGLE_FAN &&
        primitive != RSX_PRIMITIVE_POLYGON && primitive != RSX_PRIMITIVE_QUAD_STRIP) return 0;
    if (s_d3d.draw_count >= MAX_DRAWS) return 0;
    if (!gvf_buffers()) return 0;
    if (s_d3d.vp_ib_offset + count * 3u + 8u > VP_MAX_INDICES) return 0;
    for (u32 j = 0; j < s_vplan.count; j++) if (s_vplan.a[j].kind == RSX_FETCH_KIND_SLOW) { s_gvf_st.declined++; return 0; }

    /* The shader first: no record without one. */
    const int vs_idx = gvf_vs(st);
    if (vs_idx < 0) return 0;

    /* 1. vertex ids -> triangle list, straight into vp_ib. */
    const u32 epoch = st->begin_epoch;
    if (!s_gfs.valid || s_gfs.epoch != epoch || s_gfs.prim != primitive) {
        memset(&s_gfs, 0, sizeof s_gfs);
        s_gfs.valid = 1; s_gfs.epoch = epoch; s_gfs.prim = primitive;
    }
    const __typeof__(s_gfs) saved = s_gfs;
    /* GVF_WHO=1: which draws still have their vertices copied for every batch, every 600 batches: by program, primitive,
     * whether by index, inline, or about to be kept. From the other contributor's patch 0131. */
    { static int wd = -1; if (wd < 0) wd = getenv("GVF_WHO") ? 1 : 0;
      if (wd) {
          static struct { u32 vs, prim, keep, ix, n; u64 idx; u32 minc, maxc; } wt[64]; static u32 wn, wb0; static int wi;
          if (!wi) { wi = 1; wb0 = s_mc_batch; }
          if (s_mc_batch - wb0 >= 600u) {
              for (u32 r = 0; r < 14u; r++) {
                  int bi = -1; for (u32 i = 0; i < wn; i++) if (wt[i].n && (bi < 0 || wt[i].idx > wt[bi].idx)) bi = (int)i;
                  if (bi < 0) break;
                  fprintf(stderr, "[GVFW] program %u primitive %u %s%s: %.2f draws a batch, %.0f vertex numbers a batch, %u to %u a draw%c", wt[bi].vs, wt[bi].prim,
                          wt[bi].ix == 2u ? "inline" : wt[bi].ix ? "by index" : "in a row", wt[bi].keep ? ", to be kept" : "", wt[bi].n / 600.0, (double)wt[bi].idx / 600.0, wt[bi].minc, wt[bi].maxc, 10);
                  wt[bi].n = 0;
              }
              wn = 0; wb0 = s_mc_batch;
          }
          u32 i = 0; const u32 kp = keep != NULL, ix = st->inline_active ? 2u : (u32)indexed;
          while (i < wn && !(wt[i].vs == (u32)vs_idx && wt[i].prim == primitive && wt[i].keep == kp && wt[i].ix == ix)) i++;
          if (i < 64u) {
              if (i == wn) { wn++; memset(&wt[i], 0, sizeof wt[i]); wt[i].vs = (u32)vs_idx; wt[i].prim = primitive; wt[i].keep = kp; wt[i].ix = ix; wt[i].minc = count; }
              wt[i].n++; wt[i].idx += count; if (count < wt[i].minc) wt[i].minc = count; if (count > wt[i].maxc) wt[i].maxc = count;
          }
      } }
    u32* const ibw = (u32*)s_d3d.vp_ib_mapped + (u64)s_d3d.vp_parity * VP_MAX_INDICES + s_d3d.vp_ib_offset;
    u32 ibt[776]; u32* const ib = count <= 256u ? ibt : ibw;   /* a small draw is held back: the record before may take it */
    u32 ni = 0, lo = 0xFFFFFFFFu, hi = 0;
#define GF_EMIT(x) do { u32 _v = (x); ib[ni++] = _v; if (_v < lo) lo = _v; if (_v > hi) hi = _v; } while (0)
    for (u32 k = 0; k < count; k++) {
        const u32 id = indexed ? read_guest_index(st, first + k) : first + k;
        switch (primitive) {
        case RSX_PRIMITIVE_TRIANGLES:
            s_gfs.p[s_gfs.np++] = id;
            if (s_gfs.np == 3) { GF_EMIT(s_gfs.p[0]); GF_EMIT(s_gfs.p[1]); GF_EMIT(s_gfs.p[2]); s_gfs.np = 0; }
            break;
        case RSX_PRIMITIVE_QUADS:
            s_gfs.p[s_gfs.np++] = id;
            if (s_gfs.np == 4) {
                GF_EMIT(s_gfs.p[0]); GF_EMIT(s_gfs.p[1]); GF_EMIT(s_gfs.p[2]);
                GF_EMIT(s_gfs.p[0]); GF_EMIT(s_gfs.p[2]); GF_EMIT(s_gfs.p[3]);
                s_gfs.np = 0; }
            break;
        case RSX_PRIMITIVE_TRIANGLE_STRIP:
            if (s_gfs.n >= 2) {
                if (((s_gfs.n - 2) & 1u) == 0) { GF_EMIT(s_gfs.a); GF_EMIT(s_gfs.b); GF_EMIT(id); }
                else                           { GF_EMIT(s_gfs.b); GF_EMIT(s_gfs.a); GF_EMIT(id); }
            }
            s_gfs.a = s_gfs.b; s_gfs.b = id; s_gfs.n++;
            break;
        case RSX_PRIMITIVE_QUAD_STRIP:
            /* quad k = v[2k], v[2k+1], v[2k+3], v[2k+2] */
            if (s_gfs.n >= 2) {
                if ((s_gfs.n & 1u) == 0) s_gfs.p[0] = id;          /* c = v[2k+2] */
                else { GF_EMIT(s_gfs.a); GF_EMIT(s_gfs.b); GF_EMIT(id);
                       GF_EMIT(s_gfs.a); GF_EMIT(id); GF_EMIT(s_gfs.p[0]);
                       s_gfs.a = s_gfs.p[0]; s_gfs.b = id; }
            } else if (s_gfs.n == 0) s_gfs.a = id; else s_gfs.b = id;
            s_gfs.n++;
            break;
        default:   /* TRIANGLE_FAN, POLYGON */
            if (s_gfs.n == 0) s_gfs.first_id = id;
            else if (s_gfs.n >= 2) { GF_EMIT(s_gfs.first_id); GF_EMIT(s_gfs.b); GF_EMIT(id); }
            s_gfs.b = id; s_gfs.n++;
            break;
        }
    }
#undef GF_EMIT
    if (ni == 0) { s_gvf_epoch = epoch; s_gvf_epoch_valid = 1; return 1; }   /* a partial primitive, carried on */
    if (hi - lo > (1u << 20)) { s_gfs = saved; s_gvf_st.declined++; return 0; }

    /* 2. the bytes behind vertices lo..hi, one copy for each group of interleaved attributes (rsx_gpu_fetch.h). */
    rsx_gvf_lines L;
    if (!rsx_gvf_plan(&L, &s_vplan, st)) { s_gfs = saved; s_gvf_st.declined++; return 0; }
    rsx_gvf_group* const g = L.g; const int ng = L.ng; const u32 used = L.used;
    u32 (* const fa)[4] = L.fa; float (* const fd)[4] = L.fd; const u8* const ag = L.ag; const u32* const ab = L.ab;
    u8* raw = s_gf_raw_mapped + (u64)s_d3d.vp_parity * GF_RAW_SIZE;
    const u32 raw_off0 = s_gf_raw_off;
    const u32 slot = s_d3d.draw_count;
    static int merge_on = -1; if (merge_on < 0) { const char* e = getenv("GVF_MERGE"); merge_on = !(e && *e == '0'); }
    int cand = 0; long long mD = 0;
    if (merge_on && !keep && ib == ibt && ng == 1 && !g[0].div && !g[0].mod && slot && s_gvf_last.valid && s_gvf_last.slot == slot - 1u &&
        s_gvf_last.gen == s_gf_rawgen * 2u + (u32)s_d3d.vp_parity && s_gvf_last.stride == g[0].stride && s_gvf_last.used == used &&
        !memcmp(s_gvf_last.fd, fd, sizeof L.fd)) {
        cand = 1;
        for (u32 m = used; m && cand; m &= m - 1) {
            const u32 k = (u32)__builtin_ctz(m);
            cand = s_gvf_last.rel[k] == ab[k] - g[0].minb && s_gvf_last.fa[k][1] == fa[k][1] && s_gvf_last.fa[k][2] == fa[k][2] &&
                   s_gvf_last.fa[k][3] == fa[k][3];
        }
    }
    for (int q = 0; q < ng; q++) {
        u32 more; const u32 ef = rsx_gvf_span(&g[q], lo, hi, &more);
        const u64 bytes = (u64)more * g[q].stride + (g[q].maxe - g[q].minb);
        const u32 src0 = g[q].minb + ef * g[q].stride;
        u32 at = ((s_gf_raw_off + 3u) & ~3u) + (src0 & 3u);
        if (cand) {          /* where the array of the record before would have this element */
            at = rsx_gvf_continue(s_gvf_last.base, s_gf_raw_off, g[q].stride, ef, &mD);
            if ((long long)lo + mD < 0 || (long long)hi + mD > 0x3FFFFFFF) cand = 0;
        }
        int ok = bytes <= (32u << 20) && (u64)at + bytes + 16u <= GF_RAW_SIZE;
        if (ok) {
            if (g[q].space == 2u) memcpy(raw + at, st->inline_buf + src0, (size_t)bytes);
            else if (g[q].space == 0u) memcpy(raw + at, vm_base + src0, (size_t)bytes);
            else ok = gvf_copy_main(raw + at, src0, (u32)bytes);
        }
        if (!ok) { s_gf_raw_off = raw_off0; s_gfs = saved; s_gvf_st.declined++; return 0; }
        s_gf_raw_off = at + (u32)bytes;
        g[q].at = at; g[q].ef = ef;
        g[q].bytes = (u32)bytes;
        s_gvf_st.bytes += bytes;
    }
    rsx_gvf_place(&L, NULL, fa);

    /* 3. the attribute lines for this draw's slot. */
    { u8* cb = s_gf_cb_mapped + ((u64)s_d3d.vp_parity * MAX_DRAWS + slot) * GF_CB_STRIDE;
      const u32 lim[4] = { GF_RAW_SIZE - 24u, 0, 0, 0 };
      memcpy(cb, fa, 256); memcpy(cb + 256, fd, 256); memcpy(cb + 512, lim, 16); }

    /* 4. the record. */
    D3D12DrawRecord* dr = &s_d3d.draws[slot];
    dr->vertex_count   = hi + 1u;
    dr->ib_first       = s_d3d.vp_ib_offset;
    dr->index_count    = ni;
    s_d3d.vp_ib_offset += ni;
    gvf_state(dr, st, vs_idx, slot);
    /* Fewer draws (GVF_MERGE=0 off): the state of the record before, and vertices that continue its array: its draw takes
     * these triangles as well, with their vertex numbers moved by mD. */
    int merged = 0;
    if (cand) {
        D3D12DrawRecord* pv = &s_d3d.draws[slot - 1u];
        if (pv->ib_first + pv->index_count == dr->ib_first && gvf_same_state(pv, dr)) {
            pv->index_count += ni;
            if (hi + (u32)mD + 1u > pv->vertex_count) pv->vertex_count = hi + (u32)mD + 1u;
            merged = 1; s_gvf_st.merged++;
        }
    }
    if (!merged) s_d3d.draw_count++;
    if (ib == ibt) { const u32 add = merged ? (u32)mD : 0u; for (u32 i = 0; i < ni; i++) ibw[i] = ibt[i] + add; }
    s_d3d.merge_prev_draw = 0;
    s_ix_run_valid = 0;
    s_gvf_epoch = epoch; s_gvf_epoch_valid = 1;
    s_gvf_st.draws++; s_gvf_st.verts += hi - lo + 1u;
    if (gpu_vtx_on() == 2) gvf_check(raw, merged ? s_gvf_last.fa : fa, fd, lo, hi, merged ? (u32)mD : 0u);
    const int whole = keep && !merged && saved.np == 0 && s_gfs.np == 0 && (primitive == RSX_PRIMITIVE_TRIANGLES || primitive == RSX_PRIMITIVE_QUADS);
    int swapped = 0;
    if (whole && mp_mode()) {              /* model files */
        u32 rel[16];
        for (u32 m = used; m; m &= m - 1) { const u32 k = (u32)__builtin_ctz(m); rel[k] = ab[k] - g[ag[k]].minb; }
        const u64 mkey = mp_key(keep, fa, used, rel, ni, hi - lo);
        if (s_mp_mode & 2) { MpEnt* rp = mp_find(mkey); if (rp) swapped = mp_swap(keep, rp, ni / 3u); }
        if ((s_mp_mode & 1) && !swapped) {
            u32 vbytes = 0, goff = 0, grel[16];
            for (int q = 0; q < ng; q++) vbytes += (g[q].bytes + 31u) & ~3u;
            u8* blob = (u8*)calloc(1, vbytes + 16u);
            if (blob) {
                MpHead hd; memset(&hd, 0, sizeof hd);
                memcpy(hd.magic, "CFBM", 4); hd.version = 1; hd.key = mkey; hd.nverts = hi + 1u; hd.nidx = ni; hd.vbytes = vbytes; hd.lo = lo;
                for (int q = 0; q < ng; q++) {
                    grel[q] = goff + (g[q].at & 3u);
                    memcpy(blob + grel[q], raw + g[q].at, g[q].bytes);
                    goff += (g[q].bytes + 31u) & ~3u;
                }
                memcpy(hd.fa, fa, sizeof L.fa); memcpy(hd.fd, fd, sizeof L.fd); hd.used = used; hd.fp = st->shader_program;
                rsx_gvf_place(&L, grel, hd.fa);
                mp_dump(&hd, blob, ib == ibt ? ibt : ibw);
                free(blob);
            }
        }
    }
    if (whole && !swapped) {               /* keep it: its lines and bytes from the ring, its indices from vp_ib */
        u32 total = 0;
        for (int q = 0; q < ng; q++) total += (g[q].bytes + 31u) & ~3u;         /* the shader reads whole words past an element */
        total = 768u + ((total + 255u) & ~255u);                              /* first the attribute lines */
        const u32 size = total + ((ni * 4u + 255u) & ~255u);
        const u32 dsrc = (s_gf_raw_off + 3u) & ~3u;
        u32 at = 0xFFFFFFFFu;
        if (s_mc_ncopy + (u32)ng + 2u <= MC_COPIES && s_mc_bytes + size <= MC_BATCH_BYTES && (u64)dsrc + 768u + 16u <= GF_RAW_SIZE)
            at = mesh_place(size);
        if (at == 0xFFFFFFFFu) s_mc_st.full++;
        else {
            if (!++s_mc_gen) s_mc_gen = 1;
            keep->vb = at; keep->ib = at + total; keep->nverts = hi + 1u; keep->nidx = ni; keep->gen = s_mc_gen; keep->state = 2;
            keep->raw = 1; keep->seq = s_mc_rh + s_mc_rn;
            const u32 ent = (u32)(keep - s_mc), rq = (s_mc_rh + s_mc_rn++) % MC_RING_N;
            s_mc_ring[rq].off = at; s_mc_ring[rq].size = size; s_mc_ring[rq].ent = ent; s_mc_ring[rq].gen = s_mc_gen; s_mc_ring[rq].used = s_mc_batch;
            u32 rfa[16][4]; memcpy(rfa, fa, sizeof L.fa);
            u32 goff = at + 768u, gdst[16];
            for (int q = 0; q < ng; q++) {
                gdst[q] = goff + (g[q].at & 3u);
                s_mc_copy[s_mc_ncopy].vsrc = (u64)s_d3d.vp_parity * GF_RAW_SIZE + g[q].at; s_mc_copy[s_mc_ncopy].vdst = gdst[q];
                s_mc_copy[s_mc_ncopy].vbytes = g[q].bytes; s_mc_copy[s_mc_ncopy].isrc = 0; s_mc_copy[s_mc_ncopy].idst = 0;
                s_mc_copy[s_mc_ncopy].ibytes = 0; s_mc_copy[s_mc_ncopy].raw = 1;
                s_mc_copy[s_mc_ncopy].ent = ent; s_mc_copy[s_mc_ncopy++].gen = s_mc_gen;
                goff += (g[q].bytes + 31u) & ~3u;
            }
            rsx_gvf_place(&L, gdst, rfa);
            { const u32 lim[4] = { s_mc_size - 24u, 0, 0, 0 };       /* staged in the ring, copied with the rest */
              memcpy(raw + dsrc, rfa, 256); memcpy(raw + dsrc + 256u, fd, 256); memcpy(raw + dsrc + 512u, lim, 16);
              s_gf_raw_off = dsrc + 768u; }
            s_mc_copy[s_mc_ncopy].vsrc = (u64)s_d3d.vp_parity * GF_RAW_SIZE + dsrc; s_mc_copy[s_mc_ncopy].vdst = at;
            s_mc_copy[s_mc_ncopy].vbytes = 528u; s_mc_copy[s_mc_ncopy].isrc = 0; s_mc_copy[s_mc_ncopy].idst = 0;
            s_mc_copy[s_mc_ncopy].ibytes = 0; s_mc_copy[s_mc_ncopy].raw = 1;
            s_mc_copy[s_mc_ncopy].ent = ent; s_mc_copy[s_mc_ncopy++].gen = s_mc_gen;
            s_mc_copy[s_mc_ncopy].vsrc = 0; s_mc_copy[s_mc_ncopy].vdst = 0; s_mc_copy[s_mc_ncopy].vbytes = 0; s_mc_copy[s_mc_ncopy].raw = 1;
            s_mc_copy[s_mc_ncopy].isrc = ((u64)s_d3d.vp_parity * VP_MAX_INDICES + dr->ib_first) * 4u; s_mc_copy[s_mc_ncopy].idst = keep->ib;
            s_mc_copy[s_mc_ncopy].ibytes = ni * 4u; s_mc_copy[s_mc_ncopy].ent = ent; s_mc_copy[s_mc_ncopy++].gen = s_mc_gen;
            s_mc_bytes += size; s_mc_st.copy++; s_mc_st.bytes += size; s_gvf_st.kept++;
        }
    }
    if (!merged) {
        s_gvf_last.valid = ng == 1 && !g[0].div && !g[0].mod;
        if (s_gvf_last.valid) {
            s_gvf_last.gen = s_gf_rawgen * 2u + (u32)s_d3d.vp_parity; s_gvf_last.slot = slot; s_gvf_last.stride = g[0].stride;
            s_gvf_last.used = used; s_gvf_last.base = (long long)g[0].at - (long long)g[0].ef * g[0].stride;
            for (u32 m = used; m; m &= m - 1) { const u32 k = (u32)__builtin_ctz(m); s_gvf_last.rel[k] = ab[k] - g[0].minb; }
            memcpy(s_gvf_last.fa, fa, sizeof L.fa); memcpy(s_gvf_last.fd, fd, sizeof L.fd);
        }
    }
    { static int stats = -1; if (stats < 0) stats = getenv("GVF_STATS") || gpu_vtx_on() == 2;
      if (stats && !(s_gvf_st.draws & 0xFFFFu))
          fprintf(stderr, "[gvf] %llu draws from the ring, %llu joined to the one before, %llu vertices, %llu KB copied, %llu declined | %llu meshes kept raw, %llu draws of them | checked %llu values, %llu differ%c",
                  s_gvf_st.draws, s_gvf_st.merged, s_gvf_st.verts, s_gvf_st.bytes >> 10, s_gvf_st.declined, s_gvf_st.kept, s_gvf_st.mesh, s_gvf_st.checked, s_gvf_st.bad, 10);
      if (stats && s_mp_mode > 0 && !(s_gvf_st.draws & 0xFFFFu))
          fprintf(stderr, "[MESHPACK] %llu meshes written, %llu replaced (%llu triangles became %llu), %llu files unusable | %llu triangles in %llu draws of kept meshes%c",
                  s_mp_st.dumped, s_mp_st.swapped, s_mp_st.tris_in, s_mp_st.tris_out, s_mp_st.failed, s_gvf_st.mesh_tris, s_gvf_st.mesh, 10); }
    return 1;
}

/* A draw of a mesh kept as the guest's bytes: its attribute lines and its indices are in the mesh buffer. 0: draw it the other way. */
static int gvf_mesh_draw(const rsx_state* st, MeshEnt* me)
{
    if (!st || s_d3d.draw_count >= MAX_DRAWS || !s_gf_cb || !me->nidx || !st->shader_program) return 0;
    const int vs_idx = gvf_vs(st);
    if (vs_idx < 0) return 0;
    const u32 slot = s_d3d.draw_count;
    D3D12DrawRecord* dr = &s_d3d.draws[slot];
    dr->vertex_count = me->nverts;
    dr->index_count  = me->nidx;
    gvf_state(dr, st, vs_idx, slot);
    dr->ib_first = me->ib / 4u; dr->mesh = 1; dr->gf_desc1 = me->vb + 1u;
    s_d3d.draw_count++;
    s_d3d.merge_prev_draw = 0;
    s_ix_run_valid = 0;
    s_gvf_epoch = st->begin_epoch; s_gvf_epoch_valid = 1; s_gvf_last.valid = 0;
    s_gvf_st.mesh++; s_gvf_st.mesh_tris += me->nidx / 3u;
    return 1;
}

static void d3d12_draw_arrays_impl(void* ud, u32 primitive, u32 first, u32 count)
{
    /* RSX_LIVE_FEED_DBG=1: pair with the [feed] method counts so "the FIFO
     * carries no draw batches" can be checked against "the backend is told
     * to draw" in the same run. */
    { static int dbg = -1; if (dbg < 0) dbg = getenv("RSX_LIVE_FEED_DBG") ? 1 : 0;
      if (dbg) { static long long n = 0;
          if (((++n) % 20000) == 0)
              printf("[backend] arrays callbacks=%lld (prim=%u count=%u)\n", n, primitive, count), fflush(stdout); } }
    (void)ud;
    /* Log the first 20 calls in detail, then every 1000th to show liveness
     * without flooding. */
    static u64 s_total = 0;
    if (s_total < 20 || (s_total % 1000) == 0) {
        printf("[D3D12] draw_arrays #%llu prim=%u first=%u count=%u\n",
               (unsigned long long)s_total, primitive, first, count);
    }
    s_total++;

    if (!s_d3d.pipeline_ready || !s_d3d.vb_mapped) return;
    if (count == 0 || count > MAX_VERTICES) return;
    if (s_wide.on) { s_wd_req.prim = primitive; s_wd_req.first = first; s_wd_req.count = count; s_wd_req.indexed = 0; }       /* for wide_2d */
    /* GPU_VTX. Long runs of quads first ask the mesh cache below, like indexed triangles. */
    const int gvf_m = gvf_may(s_d3d.current_rsx_state);
    if (gvf_m == 2 || (gvf_m == 1 && !(primitive == RSX_PRIMITIVE_QUADS && count >= 64u && s_d3d.vp_ib_mapped && ix_on())))
        if (gvf_record(primitive, first, count, 0, NULL)) return;
    vs_arrays(s_d3d.current_rsx_state, primitive, count);

    /* QUADS (prim 8) have no D3D12 topology; expand to a triangle list.
     * dbgfont draws all text as quads. Prefer the real vertex-program path
     * (exact position + texcoord): upload raw float4 attrib0 into vp_vb and
     * mark the draw is_vp; render_frame compiles the VP and draws it. Fall
     * back to the frac-approximation textured path if VP resources are absent. */
    if (primitive == RSX_PRIMITIVE_QUADS) {
        /* Prefer the real vertex-program path whenever VP resources exist --
         * NOT only when a texture is bound. Requiring tex_bound routed vkcube's
         * UNtextured cube to the fixed-function fallback, which never applies the
         * VP's MVP transform, so the cube was drawn in object space and clipped
         * off-screen. Untextured VP draws now render via the colour PSO. */
        if (s_d3d.vp_vb_mapped && s_d3d.vp_root_sig) {
            u32 rec = s_d3d.vp_vb_offset;
            const u32 ib0 = s_d3d.vp_ib_offset;
            MeshEnt* mesh = NULL; int mesh_hit = 0, quad_ix = 0;
            u32 emitted = 0;
            if (count >= 64u && s_d3d.vp_ib_mapped && ix_on()) {      /* text and single quads stay lists */
                mesh = mesh_find(s_d3d.current_rsx_state, first, count & ~3u, 0, &mesh_hit);
                if (mesh_hit && mesh->raw) {                   /* kept as the guest's bytes: only the GPU can read that */
                    if (gvf_m == 1 && gvf_mesh_draw(s_d3d.current_rsx_state, mesh)) return;
                    mesh = NULL; mesh_hit = 0;                 /* converted here, this once */
                } else if (gvf_m == 1 && (!mesh || (!mesh_hit && mesh_raw_on())) &&
                           gvf_record(primitive, first, mesh ? count & ~3u : count, 0, mesh)) return;
                emitted = mesh_hit ? mesh->nidx : upload_quads_vp_ix(s_d3d.current_rsx_state, first, count & ~3u);
                quad_ix = emitted != 0;
            }
            if (!emitted) emitted = upload_quads_vp(s_d3d.current_rsx_state, first, count);
            if (emitted && s_d3d.draw_count < MAX_DRAWS) {
                D3D12DrawRecord* dr = &s_d3d.draws[s_d3d.draw_count];
                dr->vb_byte_offset = rec;
                dr->vertex_count   = emitted;
                dr->indexed = quad_ix; dr->mesh = mesh_hit;
                if (quad_ix) {
                    s_ix_run_valid = 0;
                    dr->index_count = emitted; dr->ib_first = ib0; dr->vertex_count = count & ~3u;
                    if (mesh_hit) { dr->vb_byte_offset = mesh->vb; dr->ib_first = mesh->ib / 4u; }
                    else if (mesh)
                        mesh_keep(mesh, s_d3d.current_rsx_state, first, count & ~3u, 0, rec / VP_VERT_STRIDE, count & ~3u, ib0, emitted);
                }
                dr->topology       = RSX_TOPOLOGY_TRIANGLES;
                dr->textured       = s_d3d.tex_bound;
                dr->is_vp          = 1;
                dr->fp_addr = s_d3d.current_rsx_state ? s_d3d.current_rsx_state->shader_program : 0;
                dr->fp_ctrl = rec_fp_ctrl();
                dr->cull = rsx_cull_key(s_d3d.current_rsx_state); dr_set_zbias(&dr->zb_scale, &dr->zb_bias, s_d3d.current_rsx_state); dr->zs_key = rsx_zs_key(s_d3d.current_rsx_state); dr->stencil_ref = s_d3d.current_rsx_state ? s_d3d.current_rsx_state->stencil_ref : 0;
        dr->begin_epoch = s_d3d.current_rsx_state ? s_d3d.current_rsx_state->begin_epoch : 0;
            dr->begin_epoch = s_d3d.current_rsx_state ? s_d3d.current_rsx_state->begin_epoch : 0;
                dr->cmask = 0xF;
                if (s_d3d.current_rsx_state) {
                    u32 _cm = s_d3d.current_rsx_state->color_mask;
                    dr->cmask = ((_cm & 0x00010000) ? 1u : 0u)   /* R */
                              | ((_cm & 0x00000100) ? 2u : 0u)   /* G */
                              | ((_cm & 0x00000001) ? 4u : 0u)   /* B */
                              | ((_cm & 0x01000000) ? 8u : 0u);  /* A */
                }
                dr->alpha_ctl = 0;
                if (s_d3d.current_rsx_state)
                    dr->alpha_ctl = ((s_d3d.current_rsx_state->alpha_test_enable ? 1u : 0u) << 16)
                                  | ((s_d3d.current_rsx_state->alpha_func & 0xFFu) << 8)
                                  | (s_d3d.current_rsx_state->alpha_ref & 0xFFu);
                rec_textures(dr);
                dr->tex_slot = -1;
                dr->vs_idx = vp_get_vs(s_d3d.current_rsx_state);
                dr->is_clear = 0;
                dr->blend = s_d3d.current_rsx_state ? s_d3d.current_rsx_state->blend_enable : 1;
                dr->blend_key = rsx_blend_key(s_d3d.current_rsx_state, dr->blend);
                if (env_on("BLENDDBG", &s_env_blenddbg)) { static u32 seen[32]; static int ns=0;
                    u32 k = (dr->blend ? 0x80000000u : 0u) | dr->blend_key;
                    int f=0; for (int i=0;i<ns;i++) if (seen[i]==k) f=1;
                    if (!f && ns<32) { seen[ns++]=k;
                        fprintf(stderr, "[BLEND] enable=%d key=0x%X%c",
                                dr->blend, dr->blend_key, 10); } }
                dr->rt_off = current_rt_off(&dr->rt_w, &dr->rt_h, dr->rt_mrt); rec_zeta(dr); rec_rt_pitch(dr);
                dr->rt_fmt = s_d3d.current_rsx_state ? s_d3d.current_rsx_state->surface_format : 0;
                if (s_d3d.current_rsx_state) {
                    dr->vp_x = s_d3d.current_rsx_state->viewport_x;
                    dr->vp_y = s_d3d.current_rsx_state->viewport_y;
                    dr->vp_w = s_d3d.current_rsx_state->viewport_w;
                    dr->vp_h = s_d3d.current_rsx_state->viewport_h;
                } else { dr->vp_x = dr->vp_y = dr->vp_w = dr->vp_h = 0; }
                dr->cb_slot = s_d3d.draw_count;
                vp_record_cb(s_d3d.draw_count, dr->vs_idx, dr);
                s_d3d.draw_count++;
            }
            return;
        }
        u32 record_offset = s_d3d.vb_offset;
        u32 emitted = upload_quads_from_rsx(first, count);
        if (emitted == 0) return;
        if (s_d3d.draw_count < MAX_DRAWS) {
            s_d3d.draws[s_d3d.draw_count].vb_byte_offset = record_offset;
            s_d3d.draws[s_d3d.draw_count].vertex_count   = emitted;
            s_d3d.draws[s_d3d.draw_count].topology       = RSX_TOPOLOGY_TRIANGLES;
            s_d3d.draws[s_d3d.draw_count].textured       = s_d3d.tex_bound;
            s_d3d.draws[s_d3d.draw_count].is_vp          = 0;
            s_d3d.draws[s_d3d.draw_count].is_clear       = 0;
            s_d3d.draws[s_d3d.draw_count].rt_off         = 0;
            s_d3d.draw_count++;
        }
        return;
    }

    /* TRIANGLES (prim 5): same VP-path preference as quads -- the guest's
     * vertex program does the MVP transform (gcm/cube draws its cube this way);
     * the fixed-function fallback below applies no transform, so 3D geometry
     * ends up in object space (invisible/garbage). */
    /* Route TRIANGLES/STRIP/FAN through the VP path (sagemono: LBP draws
     * non-indexed strips/fans), but ONLY when the guest ACTUALLY HAS a vertex
     * program (flOw). The VP path transforms via the guest's VP microcode; with
     * no microcode loaded it transforms nothing and the draw silently produces
     * zero pixels (it also uploads to vp_vb, leaving the fixed-function vb empty).
     * Geometry already in clip space with no VP -- flOw's injected scene -- must
     * go down the fixed-function passthrough below instead. */
    if ((primitive == RSX_PRIMITIVE_TRIANGLES || primitive == RSX_PRIMITIVE_TRIANGLE_STRIP
         || primitive == RSX_PRIMITIVE_TRIANGLE_FAN || primitive == RSX_PRIMITIVE_POLYGON
         || primitive == RSX_PRIMITIVE_QUAD_STRIP) &&
        s_d3d.vp_vb_mapped && s_d3d.vp_root_sig &&
        s_d3d.current_rsx_state && s_d3d.current_rsx_state->vp_ucode_bytes >= 16) {
        u32 rec = s_d3d.vp_vb_offset;
        u32 emitted = 0;
        if (primitive == RSX_PRIMITIVE_TRIANGLES)
            emitted = upload_tris_vp(s_d3d.current_rsx_state, first, count);
        else if (primitive == RSX_PRIMITIVE_QUAD_STRIP)
            emitted = upload_quad_strip_vp(s_d3d.current_rsx_state, first, count);
        else
            emitted = upload_strip_vp(s_d3d.current_rsx_state, first, count,
                                      primitive == RSX_PRIMITIVE_TRIANGLE_FAN || primitive == RSX_PRIMITIVE_POLYGON);
        /* RSX splits one primitive stream across several DRAW_ARRAYS entries
         * inside a single BEGIN/END (each carries at most 256 vertices), and the
         * hardware concatenates them before assembling primitives. Recording a
         * draw per batch instead regroups the triangles: this title's tub mesh
         * arrives as 128 then 256,256,..., neither a multiple of 3, so every
         * batch after the first was assembled one vertex out of phase -- which
         * rendered as spike triangles with a zero texcoord along the tub rim.
         * The batches land contiguously in the vertex buffer, so extending the
         * previous record is all that is needed to restore the stream. */
        if (emitted && s_d3d.merge_prev_draw && s_d3d.draw_count > 0 &&
            s_d3d.merge_first_end == first) {
            D3D12DrawRecord* pv = &s_d3d.draws[s_d3d.draw_count - 1];
            u32 fpnow = s_d3d.current_rsx_state
                        ? s_d3d.current_rsx_state->shader_program : 0;
            if (pv->is_vp && !pv->indexed && pv->topology == RSX_TOPOLOGY_TRIANGLES &&
                pv->fp_addr == fpnow && primitive == RSX_PRIMITIVE_TRIANGLES &&
                pv->begin_epoch == (s_d3d.current_rsx_state
                                    ? s_d3d.current_rsx_state->begin_epoch : 0) &&
                pv->vb_byte_offset + pv->vertex_count * VP_VERT_STRIDE == rec) {
                pv->vertex_count += emitted;
                s_d3d.merge_first_end = first + count;
                return;
            }
        }
        if (emitted && s_d3d.draw_count < MAX_DRAWS) {
            D3D12DrawRecord* dr = &s_d3d.draws[s_d3d.draw_count];
            dr->vb_byte_offset = rec;
            dr->vertex_count   = emitted;
            dr->topology       = RSX_TOPOLOGY_TRIANGLES;
            dr->textured       = s_d3d.tex_bound;
            dr->is_vp          = 1;
            dr->fp_addr = s_d3d.current_rsx_state ? s_d3d.current_rsx_state->shader_program : 0;
            dr->fp_ctrl = rec_fp_ctrl();
            dr->cull = rsx_cull_key(s_d3d.current_rsx_state); dr_set_zbias(&dr->zb_scale, &dr->zb_bias, s_d3d.current_rsx_state); dr->zs_key = rsx_zs_key(s_d3d.current_rsx_state); dr->stencil_ref = s_d3d.current_rsx_state ? s_d3d.current_rsx_state->stencil_ref : 0;
        dr->begin_epoch = s_d3d.current_rsx_state ? s_d3d.current_rsx_state->begin_epoch : 0;
            dr->begin_epoch = s_d3d.current_rsx_state ? s_d3d.current_rsx_state->begin_epoch : 0;
            dr->cmask = 0xF;
            if (s_d3d.current_rsx_state) {
                u32 _cm = s_d3d.current_rsx_state->color_mask;
                dr->cmask = ((_cm & 0x00010000) ? 1u : 0u)   /* R */
                          | ((_cm & 0x00000100) ? 2u : 0u)   /* G */
                          | ((_cm & 0x00000001) ? 4u : 0u)   /* B */
                          | ((_cm & 0x01000000) ? 8u : 0u);  /* A */
            }
            dr->alpha_ctl = 0;
            if (s_d3d.current_rsx_state)
                dr->alpha_ctl = ((s_d3d.current_rsx_state->alpha_test_enable ? 1u : 0u) << 16)
                              | ((s_d3d.current_rsx_state->alpha_func & 0xFFu) << 8)
                              | (s_d3d.current_rsx_state->alpha_ref & 0xFFu);
            rec_textures(dr);
            dr->tex_slot = -1;
            dr->vs_idx = vp_get_vs(s_d3d.current_rsx_state);
            dr->is_clear = 0;
            dr->blend = s_d3d.current_rsx_state ? s_d3d.current_rsx_state->blend_enable : 1;
            dr->blend_key = rsx_blend_key(s_d3d.current_rsx_state, dr->blend);
            dr->rt_off = current_rt_off(&dr->rt_w, &dr->rt_h, dr->rt_mrt); rec_zeta(dr); rec_rt_pitch(dr);
            dr->rt_fmt = s_d3d.current_rsx_state ? s_d3d.current_rsx_state->surface_format : 0;
            if (s_d3d.current_rsx_state) {
                dr->vp_x = s_d3d.current_rsx_state->viewport_x;
                dr->vp_y = s_d3d.current_rsx_state->viewport_y;
                dr->vp_w = s_d3d.current_rsx_state->viewport_w;
                dr->vp_h = s_d3d.current_rsx_state->viewport_h;
            } else { dr->vp_x = dr->vp_y = dr->vp_w = dr->vp_h = 0; }
            dr->cb_slot = s_d3d.draw_count;
                vp_record_cb(s_d3d.draw_count, dr->vs_idx, dr);
            s_d3d.draw_count++;
            /* Anchor for merging the next DRAW_ARRAYS batch of this stream. */
            s_d3d.merge_prev_draw  = (primitive == RSX_PRIMITIVE_TRIANGLES);
            s_d3d.merge_first_end  = first + count;
        }
        return;
    }
    s_d3d.merge_prev_draw = 0;   /* any other primitive breaks the stream */

    u32 topo = (u32)rsx_primitive_topology(primitive);
    if (topo == RSX_TOPOLOGY_UNSUPPORTED) {
        /* Other primitives still needing index-buffer conversion
         * (line loops, triangle fans) — skip rather than draw wrong. */
        static int s_skipped_nontri = 0;
        if (s_skipped_nontri < 3) {
            printf("[D3D12] draw_arrays: skipping prim=%u (needs index conversion)\n",
                   primitive);
            s_skipped_nontri++;
        }
        return;
    }

    u32 record_offset = s_d3d.vb_offset;
    u32 actual_count  = upload_vertices_from_rsx(first, count);
    if (actual_count == 0) return;

    if (s_d3d.draw_count < MAX_DRAWS) {
        s_d3d.draws[s_d3d.draw_count].vb_byte_offset = record_offset;
        s_d3d.draws[s_d3d.draw_count].vertex_count   = actual_count;
        s_d3d.draws[s_d3d.draw_count].topology       = topo;
        s_d3d.draws[s_d3d.draw_count].textured       = 0;
        s_d3d.draws[s_d3d.draw_count].is_vp          = 0;
        s_d3d.draws[s_d3d.draw_count].is_clear       = 0;
        s_d3d.draws[s_d3d.draw_count].rt_off         = 0;
        s_d3d.draw_count++;
    }
}

static void d3d12_draw_indexed_impl(void* ud, u32 primitive, u32 first, u32 count)
{
    /* RSX_LIVE_FEED_DBG=1: pair with the [feed] method counts so "the FIFO
     * carries no draw batches" can be checked against "the backend is told
     * to draw" in the same run. */
    { static int dbg = -1; if (dbg < 0) dbg = getenv("RSX_LIVE_FEED_DBG") ? 1 : 0;
      if (dbg) { static long long n = 0;
          if (((++n) % 20000) == 0)
              printf("[backend] indexed callbacks=%lld (prim=%u count=%u)\n", n, primitive, count), fflush(stdout); } }
    (void)ud;
    static int log_count = 0;
    if (log_count < 8) {
        printf("[D3D12] draw_indexed(prim=%u, first=%u, count=%u)\n",
               primitive, first, count);
        log_count++;
    }
    if (!s_d3d.pipeline_ready) return;
    if (count == 0 || count > MAX_VERTICES) return;
    if (s_wide.on) { s_wd_req.prim = primitive; s_wd_req.first = first; s_wd_req.count = count; s_wd_req.indexed = 1; }       /* for wide_2d */
    const int gvf_m = gvf_may(s_d3d.current_rsx_state);       /* GPU_VTX */
    if (gvf_m == 2 && gvf_own_chunk(s_d3d.current_rsx_state, primitive, count)) {         /* MESH_CHUNKS */
        int hit = 0; MeshEnt* m = mesh_find(s_d3d.current_rsx_state, first, count, primitive == RSX_PRIMITIVE_QUADS ? 4 : 1, &hit);
        if (hit && m->raw && gvf_mesh_draw(s_d3d.current_rsx_state, m)) return;
        if (hit || !mesh_raw_on()) m = NULL;                   /* kept converted, or not to be kept raw: from the ring */
        if (gvf_record(primitive, first, count, 1, m)) return;
    }
    if (gvf_m == 2 && gvf_record(primitive, first, count, 1, NULL)) return;
    if (!s_d3d.vp_vb_mapped || !s_d3d.vp_root_sig) return;

    /* Expand through the VP path (indices resolved CPU-side): QUADS -> two
     * triangles per quad, TRIANGLES straight through, STRIP/FAN -> triangle
     * list. Other primitives are skipped rather than drawn wrong. */
    u32 emitted = 0;
    u32 rec = s_d3d.vp_vb_offset;
    const long long vs_t0 = vs_begin_indexed(s_d3d.current_rsx_state, primitive, first, count);
    int ix_used = 0, ix_cont = 0;
    const u32 ib0 = s_d3d.vp_ib_offset;
    const u64 fl_t0 = fl_tsc();
    MeshEnt* mesh = NULL; int mesh_hit = 0;
    if (primitive == RSX_PRIMITIVE_TRIANGLES && ix_on() && s_d3d.vp_ib_mapped && !ix_can_continue(first))
        mesh = mesh_find(s_d3d.current_rsx_state, first, count, 1, &mesh_hit);
    else if (primitive == RSX_PRIMITIVE_QUADS && gvf_m == 1 && count >= 16u && ix_on() && s_d3d.vp_ib_mapped && mesh_raw_on() && mesh_quads_on()) {     /* MESH_QUADS */
        MeshEnt* q = mesh_find(s_d3d.current_rsx_state, first, count, 4, &mesh_hit);
        if (mesh_hit && q->raw && gvf_mesh_draw(s_d3d.current_rsx_state, q)) { vs_end(vs_t0, 0); return; }
        if (mesh_hit) q = NULL;
        mesh_hit = 0;
        if (gvf_record(primitive, first, count, 1, q)) { vs_end(vs_t0, 0); return; }
    }
    if (mesh_hit && mesh->raw) {                               /* kept as the guest's bytes: only the GPU can read that */
        if (gvf_m == 1 && gvf_mesh_draw(s_d3d.current_rsx_state, mesh)) { vs_end(vs_t0, 0); return; }
        mesh = NULL; mesh_hit = 0;                             /* converted here, this once */
    } else if (gvf_m == 1 && (!mesh || (!mesh_hit && mesh_raw_on())) && gvf_record(primitive, first, count, 1, mesh)) { vs_end(vs_t0, 0); return; }
    if (mesh_hit) { emitted = mesh->nidx; ix_used = 1; s_ix_run_valid = 0; }
    else if (primitive == RSX_PRIMITIVE_TRIANGLES && ix_on()) {
        ix_cont = ix_can_continue(first);
        emitted = upload_tris_vp_ix(s_d3d.current_rsx_state, first, count, ix_cont);
        ix_used = emitted != 0;
    }
    if (ix_used) { /* the indexed run took it */ }
    else if (primitive == RSX_PRIMITIVE_QUADS)        emitted = upload_quads_vp_indexed(s_d3d.current_rsx_state, first, count);
    else if (primitive == RSX_PRIMITIVE_TRIANGLES)    emitted = upload_tris_vp_indexed(s_d3d.current_rsx_state, first, count);
    else if (primitive == RSX_PRIMITIVE_TRIANGLE_STRIP) emitted = upload_strip_vp_indexed(s_d3d.current_rsx_state, first, count, 0);
    else if (primitive == RSX_PRIMITIVE_TRIANGLE_FAN ||
             primitive == RSX_PRIMITIVE_POLYGON)        emitted = upload_strip_vp_indexed(s_d3d.current_rsx_state, first, count, 1);
    else if (primitive == RSX_PRIMITIVE_QUAD_STRIP)     emitted = upload_quad_strip_vp_indexed(s_d3d.current_rsx_state, first, count);
    else {
        static int _skip = 0;
        if (PS3_LOG_FIRST(_skip, 3))
            printf("[D3D12] draw_indexed: skipping prim=%u (not wired)\n", primitive);
        return;
    }
    s_fl_vtx += fl_tsc() - fl_t0;
    vs_end(vs_t0, emitted);
    if (ix_used && ix_cont) {          /* a batch of the previous record's run */
        D3D12DrawRecord* pv = &s_d3d.draws[s_d3d.draw_count - 1];
        pv->index_count += emitted;
        pv->vertex_count = s_ix_nverts;
        s_d3d.merge_first_end = first + count;
        return;
    }
    /* Same BEGIN/END batch concatenation as the non-indexed path: this title's
     * fluid arrives as ~3000 DRAW_INDEX_ARRAY batches of 256, and 256 is not a
     * multiple of 3, so every batch after the first assembled out of phase. */
    if (emitted && !ix_used && s_d3d.merge_prev_draw && s_d3d.draw_count > 0 &&
        s_d3d.merge_first_end == first && primitive == RSX_PRIMITIVE_TRIANGLES &&
        !s_d3d.draws[s_d3d.draw_count - 1].indexed) {
        D3D12DrawRecord* pv = &s_d3d.draws[s_d3d.draw_count - 1];
        u32 fpnow = s_d3d.current_rsx_state
                    ? s_d3d.current_rsx_state->shader_program : 0;
        if (pv->is_vp && pv->topology == RSX_TOPOLOGY_TRIANGLES &&
            pv->fp_addr == fpnow &&
            pv->begin_epoch == (s_d3d.current_rsx_state
                                ? s_d3d.current_rsx_state->begin_epoch : 0) &&
            pv->vb_byte_offset + pv->vertex_count * VP_VERT_STRIDE == rec) {
            pv->vertex_count += emitted;
            s_d3d.merge_first_end = first + count;
            return;
        }
    }
    if (emitted && s_d3d.draw_count < MAX_DRAWS) {
        D3D12DrawRecord* dr = &s_d3d.draws[s_d3d.draw_count];
        dr->vb_byte_offset = rec;
        dr->vertex_count   = emitted;
        dr->indexed        = ix_used;
        if (ix_used) {
            dr->vb_byte_offset = s_ix_vbase * VP_VERT_STRIDE;
            dr->vertex_count   = s_ix_nverts;
            dr->ib_first       = ib0;
            dr->index_count    = emitted;
            if (mesh_hit) { dr->vb_byte_offset = mesh->vb; dr->vertex_count = mesh->nverts; dr->ib_first = mesh->ib / 4u; }
            else if (mesh)
                mesh_keep(mesh, s_d3d.current_rsx_state, first, count, 1, s_ix_vbase, s_ix_nverts, ib0, emitted);
        }
        dr->mesh = mesh_hit;
        dr->topology       = RSX_TOPOLOGY_TRIANGLES;
        dr->textured       = s_d3d.tex_bound;
        dr->is_vp          = 1;
        dr->fp_addr = s_d3d.current_rsx_state ? s_d3d.current_rsx_state->shader_program : 0;
        dr->fp_ctrl = rec_fp_ctrl();
        dr->cull = rsx_cull_key(s_d3d.current_rsx_state); dr_set_zbias(&dr->zb_scale, &dr->zb_bias, s_d3d.current_rsx_state); dr->zs_key = rsx_zs_key(s_d3d.current_rsx_state); dr->stencil_ref = s_d3d.current_rsx_state ? s_d3d.current_rsx_state->stencil_ref : 0;
        dr->begin_epoch = s_d3d.current_rsx_state ? s_d3d.current_rsx_state->begin_epoch : 0;
        dr->cmask = 0xF;
        if (s_d3d.current_rsx_state) {
            u32 _cm = s_d3d.current_rsx_state->color_mask;
            dr->cmask = ((_cm & 0x00010000) ? 1u : 0u)   /* R */
                      | ((_cm & 0x00000100) ? 2u : 0u)   /* G */
                      | ((_cm & 0x00000001) ? 4u : 0u)   /* B */
                      | ((_cm & 0x01000000) ? 8u : 0u);  /* A */
        }
        dr->alpha_ctl = 0;
        if (s_d3d.current_rsx_state)
            dr->alpha_ctl = ((s_d3d.current_rsx_state->alpha_test_enable ? 1u : 0u) << 16)
                          | ((s_d3d.current_rsx_state->alpha_func & 0xFFu) << 8)
                          | (s_d3d.current_rsx_state->alpha_ref & 0xFFu);
        rec_textures(dr);
        dr->tex_slot = -1;
        dr->vs_idx = vp_get_vs(s_d3d.current_rsx_state);
        dr->is_clear = 0;
        dr->blend = s_d3d.current_rsx_state ? s_d3d.current_rsx_state->blend_enable : 1;
        dr->blend_key = rsx_blend_key(s_d3d.current_rsx_state, dr->blend);
        dr->rt_off = current_rt_off(&dr->rt_w, &dr->rt_h, dr->rt_mrt); rec_zeta(dr); rec_rt_pitch(dr);
        dr->rt_fmt = s_d3d.current_rsx_state ? s_d3d.current_rsx_state->surface_format : 0;
        if (s_d3d.current_rsx_state) {
            dr->vp_x = s_d3d.current_rsx_state->viewport_x;
            dr->vp_y = s_d3d.current_rsx_state->viewport_y;
            dr->vp_w = s_d3d.current_rsx_state->viewport_w;
            dr->vp_h = s_d3d.current_rsx_state->viewport_h;
        } else { dr->vp_x = dr->vp_y = dr->vp_w = dr->vp_h = 0; }
        dr->cb_slot = s_d3d.draw_count;
                vp_record_cb(s_d3d.draw_count, dr->vs_idx, dr);
        s_d3d.draw_count++;
        /* Anchor for merging the next batch of this indexed stream. */
        s_d3d.merge_prev_draw = (primitive == RSX_PRIMITIVE_TRIANGLES);
        s_d3d.merge_first_end = first + count;
    }
}

/* Draw-drop accounting (DRAWDROP=1): a draw call that leaves no new record and
 * extends no merged one was dropped by an early return in the paths above. Every
 * 20000 drops, print totals and the colour targets they were aimed at -- NCAA 14
 * in-game sends ~2,240 draws a frame and ~1,400 arrive, and the missing ones are
 * the post-process/HUD/composite passes, so the screen stays black. */
static void dd_note(int indexed, u32 prim, u32 n0, u32 vc0)
{
    static int on = -1; if (on < 0) on = getenv("DRAWDROP") ? 1 : 0;
    if (!on) return;
    static unsigned long long calls, drops, inl_calls, inl_drops, by_prim[16];
    static u32 rts[32], rtn[32]; static int nrt;
    const rsx_state* st = s_d3d.current_rsx_state;
    const int inl = st && st->inline_active;
    calls++; inl_calls += inl;
    const int rec = s_d3d.draw_count > n0 || (n0 && n0 <= MAX_DRAWS && s_d3d.draws[n0 - 1].vertex_count != vc0);
    if (!rec) {
        drops++; inl_drops += inl; by_prim[(prim & 15u)]++;
        if (inl && st) { static int ni = 0; if (ni < 20) { ni++;
            const rsx_vertex_attrib* a0 = &st->vertex_attribs[0];
            fprintf(stderr, "[DRAWDROP-INL] prim=%u a0 en=%d size=%u type=%u | stride=%u buf=%p | vp_ucode=%u pipe=%d vb=%d vpvb=%d rs=%d draws=%u%c",
                    prim, a0->enabled, a0->size, a0->type, st->inline_stride, (const void*)st->inline_buf,
                    st->vp_ucode_bytes, s_d3d.pipeline_ready, s_d3d.vb_mapped != NULL,
                    s_d3d.vp_vb_mapped != NULL, s_d3d.vp_root_sig != NULL, s_d3d.draw_count, 10); } }
        u32 w = 0, h = 0, mrt[4] = {0}; u32 rt = current_rt_off(&w, &h, mrt);
        int k = 0; for (; k < nrt && rts[k] != rt; k++) ;
        if (k == nrt && nrt < 32) { rts[nrt] = rt; rtn[nrt] = 0; nrt++; }
        if (k < 32) rtn[k]++;
        if (drops % 20000 == 0) {
            char line[700]; int p = snprintf(line, sizeof line,
                "[DRAWDROP] calls %llu drops %llu (inline %llu/%llu) idx=%d prim:", calls, drops, inl_drops, inl_calls, indexed);
            for (int q = 0; q < 16; q++) if (by_prim[q]) p += snprintf(line + p, sizeof line - p, " %d=%llu", q, by_prim[q]);
            p += snprintf(line + p, sizeof line - p, " | rt:");
            for (int q = 0; q < nrt && p < (int)sizeof line - 24; q++) p += snprintf(line + p, sizeof line - p, " %08X=%u", rts[q], rtn[q]);
            fprintf(stderr, "%s%c", line, 10);
        }
    }
}
/* Mid-frame flush: when the next draw may not fit the per-frame VP vertex buffer
 * (or the draw records are nearly used up), execute what is recorded so far
 * WITHOUT presenting and start an empty batch. Render targets are persistent, so
 * nothing is lost; before this, the overflow silently dropped every later draw in
 * the frame -- in NCAA 14 that was the post-process, HUD and display composite,
 * and the screen stayed black. NO_MIDFLUSH=1 disables it. */
static void d3d12_flush_if_full(u32 count)
{
    static int off = -1; if (off < 0) off = getenv("NO_MIDFLUSH") ? 1 : 0;
    if (off || !s_d3d.initialized || s_d3d.draw_count == 0) return;
    const u64 need = (u64)count * 3u * 256u;
    if ((u64)s_d3d.vp_vb_offset + need <= (u64)MAX_VERTICES * 256u && s_d3d.draw_count + 8u < MAX_DRAWS &&
        (u64)s_gf_raw_off + (u64)count * 128u + (1u << 20) <= GF_RAW_SIZE &&
        s_d3d.vp_ib_offset + count * 3u + 64u <= VP_MAX_INDICES)
        return;
    { static unsigned long long nf = 0; nf++;
      if (nf <= 4 || nf % 1000 == 0)
          fprintf(stderr, "[MIDFLUSH] #%llu: %u draws, %u KB of VP vertices executed without present%c",
                  nf, s_d3d.draw_count, (unsigned)(s_d3d.vp_vb_offset >> 10), 10); }
    s_present_this_frame = 0;
    render_frame();
    s_present_this_frame = 1;
    s_had_midflush = 1; s_midflush_total++; s_wt_mf++;
    for (u32 _i = 0; _i < s_d3d.draw_count && _i < MAX_DRAWS; _i++) { s_d3d.draws[_i].indexed = 0; s_d3d.draws[_i].mesh = 0; s_d3d.draws[_i].gpufetch = 0; s_d3d.draws[_i].fp_snap = 0; }
    mesh_batch_end();
    s_ix_run_valid = 0;
    s_d3d.merge_prev_draw = 0;
    blit_count = 0;
    s_d3d.draw_count = 0; te_batch_end();
    s_d3d.vb_offset    = 0;
    s_d3d.vp_vb_offset = 0; s_gf_raw_off = 0; s_gf_rawgen++; s_fps_off = 0; s_fps_last = 0;
    s_d3d.vp_ib_offset = 0;
}
/* NV3089 local-to-main transfers feed EA's SPU texture encoder. Host-rendered
 * pixels must reach guest RAM before the FIFO publishes its completion label.
 *
 * A title reads a mip chain back one level at a time and waits for each: NCAA 14
 * renders its stadium reflections anew after every cutscene, one cube face per
 * frame, and read 5 to 7 levels of it back every frame. Each read made a buffer
 * and waited for the GPU twice. Now the read that has to flush pending draws (the
 * leader) also copies every rectangle that followed it the last time, so the
 * whole chain costs one wait. A copy made ahead is used only while its target has
 * not been written since. RSX_GUEST_READ_AHEAD=0 copies one rectangle at a time;
 * RSX_GUEST_READ_DBG=1 logs every read. */
#define GR_MAX 32
typedef struct { u32 raw, pitch, w, h; } GRKey;
typedef struct { GRKey k; ID3D12Resource* res; u64 seq; u64 at; u32 row; } GRCopy;
typedef struct { GRKey k[GR_MAX]; u32 n, asked; } GRChain;   /* k[0] is the leader; asked: bit per k */
static struct {
    ID3D12CommandAllocator* alloc; ID3D12GraphicsCommandList* list;
    ID3D12Resource* buf; u64 size; const u8* map;
    GRCopy copy[GR_MAX]; u32 n;
    GRChain chain[8]; u32 next, flip; GRChain* cur;
} s_gr;

static int gr_same(const GRKey* a, const GRKey* b) { return memcmp(a, b, sizeof *a) == 0; }

/* Copies every listed rectangle in one submission and waits for it. */
static int gr_fetch(const GRKey* k, u32 n)
{
    u64 need = 0;
    s_gr.n = 0;
    for (u32 i = 0; i < n; i++) {
        u32 x, y;
        const int slot = rt_holding(k[i].raw, k[i].pitch, k[i].w, k[i].h, &x, &y);
        if (slot < 0) { if (!i) return 0; continue; }
        GRCopy* c = &s_gr.copy[s_gr.n++];
        c->k = k[i]; c->res = s_d3d.off_rt[slot].res; c->seq = s_rt_wseq[slot];
        c->row = (k[i].w * 4u + 255u) & ~255u;
        c->at = need;
        need = (need + (u64)c->row * k[i].h + 511u) & ~511ull;
    }
    if (!s_gr.list) {
        if (FAILED(s_d3d.device->lpVtbl->CreateCommandAllocator(s_d3d.device, D3D12_COMMAND_LIST_TYPE_DIRECT,
                &IID_ID3D12CommandAllocator, (void**)&s_gr.alloc))) { s_gr.n = 0; return 0; }
        if (FAILED(s_d3d.device->lpVtbl->CreateCommandList(s_d3d.device, 0, D3D12_COMMAND_LIST_TYPE_DIRECT,
                s_gr.alloc, NULL, &IID_ID3D12GraphicsCommandList, (void**)&s_gr.list))) {
            s_gr.alloc->lpVtbl->Release(s_gr.alloc); s_gr.alloc = NULL; s_gr.n = 0; return 0;
        }
        s_gr.list->lpVtbl->Close(s_gr.list);
    }
    if (need > s_gr.size) {          /* never in flight here: every fetch waits */
        if (s_gr.buf) s_gr.buf->lpVtbl->Release(s_gr.buf);
        s_gr.buf = NULL; s_gr.map = NULL; s_gr.size = 0;
        D3D12_HEAP_PROPERTIES hp = {0}; hp.Type = D3D12_HEAP_TYPE_READBACK;
        D3D12_RESOURCE_DESC rd = {0}; rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        rd.Width = need; rd.Height = 1; rd.DepthOrArraySize = 1;
        rd.MipLevels = 1; rd.SampleDesc.Count = 1; rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if (FAILED(s_d3d.device->lpVtbl->CreateCommittedResource(s_d3d.device, &hp,
            D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_COPY_DEST, NULL,
            &IID_ID3D12Resource, (void**)&s_gr.buf))) { s_gr.buf = NULL; s_gr.n = 0; return 0; }
        if (FAILED(s_gr.buf->lpVtbl->Map(s_gr.buf, 0, NULL, (void**)&s_gr.map)) || !s_gr.map) {
            s_gr.buf->lpVtbl->Release(s_gr.buf); s_gr.buf = NULL; s_gr.map = NULL; s_gr.n = 0; return 0;
        }
        s_gr.size = need;
    }
    s_gr.alloc->lpVtbl->Reset(s_gr.alloc);
    s_gr.list->lpVtbl->Reset(s_gr.list, s_gr.alloc, NULL);
    s_gx.part = GX_PARTS - 1; s_gx.used[GX_PARTS - 1] = 0;      /* done by the wait below */
    for (u32 i = 0; i < s_gr.n; i++) {
        const GRCopy* c = &s_gr.copy[i];
        u32 x, y;
        const int slot = rt_holding(c->k.raw, c->k.pitch, c->k.w, c->k.h, &x, &y);
        OffRT* r = &s_d3d.off_rt[slot];
        const int low = r->s4 != 4u && rt_low(slot) == r->low;      /* enlarged: read the reduced copy */
        if (low) { rt_low_refresh(s_gr.list, slot); rt_low_to(s_gr.list, r, D3D12_RESOURCE_STATE_COPY_SOURCE); }
        D3D12_RESOURCE_BARRIER b = {0}; b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition.pResource = r->res; b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        b.Transition.StateBefore = r->st; b.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
        if (!low && r->st != D3D12_RESOURCE_STATE_COPY_SOURCE) s_gr.list->lpVtbl->ResourceBarrier(s_gr.list, 1, &b);
        D3D12_TEXTURE_COPY_LOCATION dst = {0}, src = {0};
        dst.pResource = s_gr.buf; dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        dst.PlacedFootprint.Offset = c->at;
        dst.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        dst.PlacedFootprint.Footprint.Width = c->k.w; dst.PlacedFootprint.Footprint.Height = c->k.h;
        dst.PlacedFootprint.Footprint.Depth = 1; dst.PlacedFootprint.Footprint.RowPitch = c->row;
        src.pResource = low ? r->low : r->res; src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        D3D12_BOX box = {x, y, 0, x + c->k.w, y + c->k.h, 1};
        s_gr.list->lpVtbl->CopyTextureRegion(s_gr.list, &dst, 0, 0, 0, &src, &box);
        if (low) rt_low_to(s_gr.list, r, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        else if (r->st != D3D12_RESOURCE_STATE_COPY_SOURCE) {
            b.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE; b.Transition.StateAfter = r->st;
            s_gr.list->lpVtbl->ResourceBarrier(s_gr.list, 1, &b);
        }
    }
    s_gr.list->lpVtbl->Close(s_gr.list);
    ID3D12CommandList* lists[] = {(ID3D12CommandList*)s_gr.list};
    rec_sync();       /* this one goes to the queue from here */
    if (s_bt_on) bt_cancel();       /* the surfaces as the title's picture left them */
    s_d3d.cmd_queue->lpVtbl->ExecuteCommandLists(s_d3d.cmd_queue, 1, lists);
    wait_for_gpu();
    return 1;
}

void rsx_d3d12_guest_read(u32 raw, u32 guest_pitch, u32 w, u32 h)
{
    static int enabled = -1, ahead, dbg;
    if (enabled < 0) {
        const char* e = getenv("RSX_GUEST_READ_AHEAD"); ahead = !(e && e[0] == '0');
        dbg = getenv("RSX_GUEST_READ_DBG") != NULL;
        e = getenv("RSX_GUEST_READBACK"); enabled = e ? atoi(e) : 1;
    }
    if (!enabled || !s_d3d.initialized || !guest_pitch || !w || !h) return;
    const double t0 = dbg ? perf_now() : 0;
    const GRKey key = {raw, guest_pitch, w, h};
    int pending = 0;
    for (u32 i = 0; i < s_d3d.draw_count; i++) {
        const D3D12DrawRecord* dr = &s_d3d.draws[i];
        if (dr->rt_off && raw >= dr->rt_off &&
            (u64)(raw - dr->rt_off) + (u64)(h - 1) * guest_pitch + w * 4u <=
            (u64)guest_pitch * dr->rt_h) { pending = 1; break; }
    }
    /* Force the existing unpresented-batch path, retaining the display and
     * resetting all record/upload cursors exactly as a vertex-ring flush does. */
    if (pending) d3d12_flush_if_full(MAX_VERTICES);
    u32 x = 0, y = 0;
    const int slot = rt_holding(raw, guest_pitch, w, h, &x, &y);
    if (slot < 0) { static int misses;
        if (PS3_LOG_FIRST(misses, 64)) fprintf(stderr, "[GUESTREAD] no RT off=%08X %ux%u pitch=%u pending=%d\n", raw,w,h,guest_pitch,pending);
        return;
    }
    OffRT* r = &s_d3d.off_rt[slot];
    const GRCopy* c = NULL;
    if (!pending)
        for (u32 i = 0; i < s_gr.n && !c; i++)
            if (gr_same(&s_gr.copy[i].k, &key) && s_gr.copy[i].res == r->res && s_gr.copy[i].seq == s_rt_wseq[slot])
                c = &s_gr.copy[i];
    const int had = c != NULL;
    if (pending && ahead) {
        GRChain* t = NULL;
        for (int i = 0; i < 8 && !t; i++) if (s_gr.chain[i].n && gr_same(&s_gr.chain[i].k[0], &key)) t = &s_gr.chain[i];
        if (!t) { t = &s_gr.chain[s_gr.next++ & 7u]; t->k[0] = key; t->n = 1; }
        u32 n = 1;                    /* keep what was asked for the last time */
        for (u32 i = 1; i < t->n; i++) if (t->asked >> i & 1u) t->k[n++] = t->k[i];
        t->n = n; t->asked = 0;
        s_gr.cur = t; s_gr.flip = cellGcm_flip_request_count();
        if (!gr_fetch(t->k, t->n)) return;
        c = &s_gr.copy[0];
    } else {
        if (s_gr.cur && s_gr.flip == cellGcm_flip_request_count()) {
            GRChain* t = s_gr.cur; u32 i = 1;
            while (i < t->n && !gr_same(&t->k[i], &key)) i++;
            if (i == t->n && i < GR_MAX) t->k[t->n++] = key;
            if (i < t->n) t->asked |= 1u << i;
        }
        if (!c) { if (!gr_fetch(&key, 1)) return; c = &s_gr.copy[0]; }
    }
    extern u8* vm_base;
    u32 nonzero = 0;
    for (u32 yy = 0; yy < h; yy++) {
        const u8* source = s_gr.map + c->at + (u64)yy * c->row;
        u8* target = vm_base + 0xC0000000u + raw + (u64)yy * guest_pitch;
        for (u32 xx = 0; xx < w; xx++) {
            u32 v; memcpy(&v, source + xx * 4u, 4);
            nonzero += (v & 0xFFFFFFu) != 0;
            v = (v << 8) | (v >> 24);                        /* RGBA to guest ARGB */
            memcpy(target + xx * 4u, &v, 4);
        }
    }
    r->gsnap_ok = 0;   /* our own write: not a texture upload (rt_alias_reject) */
    static int logs; if (PS3_LOG_FIRST(logs, 128))
        fprintf(stderr, "[GUESTREAD] RT=%08X off=%08X %ux%u pitch=%u rgb_nonzero=%u/%u\n", r->off,raw,w,h,guest_pitch,nonzero,w*h);
    if (dbg) { const double t1 = perf_now();
        fprintf(stderr, "[GUESTREAD-DBG] t=%.3f flip=%u off=%08X %ux%u pending=%d ahead=%d of %u total=%.3f ms\n",
                t1 * 1e3, cellGcm_flip_request_count(), raw, w, h, pending, had, s_gr.n, (t1 - t0) * 1e3); }
}

/* RSX_CAP_RRC: guest bytes of a render target an earlier frame drew, for the
 * .rrc. Guest memory never receives GPU-rendered pixels, so RPCS3's replay of
 * a captured frame read stale memory wherever the frame sampled such a target:
 * the crowd seat map, the previous frame's 1x1 exposure, and similar history.
 * Writes the surface at `off` (linear, `pitch`) into dst[0..size) when a target
 * of exactly w x h and a matching format is cached there and the guest has not
 * rewritten its memory since the title last drew into it. Returns 1 if filled. */
int rsx_d3d12_rrc_rt_bytes(u32 off, u32 base_fmt, u32 w, u32 h, u32 pitch, u8* dst, u32 size)
{
    if (!s_d3d.initialized || !w || !h || !pitch) return 0;
    const int slot = off_rt_find(off);
    if (slot < 0) return 0;
    OffRT* r = &s_d3d.off_rt[slot];
    u32 bpp;
    if (base_fmt == 0x85u && r->dxgi == DXGI_FORMAT_R8G8B8A8_UNORM) bpp = 4;
    else if (base_fmt == 0x9Au && r->dxgi == DXGI_FORMAT_R16G16B16A16_FLOAT) bpp = 8;
    else return 0;
    if (!r->res || r->w != w || r->h != h || pitch < w * bpp ||
        (u64)pitch * (h - 1) + (u64)w * bpp > size) return 0;
    if (r->gsnap_ok) { u32 n; if (rt_guest_csum(r, &n) != r->gsnap) return 0; }
    const u32 row_pitch = (w * bpp + 255u) & ~255u;
    D3D12_HEAP_PROPERTIES hp = {0}; hp.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC rd = {0}; rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    rd.Width = (u64)row_pitch * h; rd.Height = 1; rd.DepthOrArraySize = 1;
    rd.MipLevels = 1; rd.SampleDesc.Count = 1; rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ID3D12Resource* rb = NULL;
    if (FAILED(s_d3d.device->lpVtbl->CreateCommittedResource(s_d3d.device, &hp,
        D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_COPY_DEST, NULL,
        &IID_ID3D12Resource, (void**)&rb))) return 0;
    wait_for_gpu();
    const u32 fi = s_d3d.frame_index;
    s_d3d.cmd_allocators[fi]->lpVtbl->Reset(s_d3d.cmd_allocators[fi]);
    s_d3d.cmd_list->lpVtbl->Reset(s_d3d.cmd_list, s_d3d.cmd_allocators[fi], NULL);
    D3D12_RESOURCE_BARRIER b = {0}; b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = r->res; b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = r->st; b.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
    s_gx.part = GX_PARTS - 1; s_gx.used[GX_PARTS - 1] = 0;
    const int low = r->s4 != 4u && rt_low(slot) == r->low;          /* enlarged: the reduced copy */
    if (low) { rt_low_refresh(s_d3d.cmd_list, slot); rt_low_to(s_d3d.cmd_list, r, D3D12_RESOURCE_STATE_COPY_SOURCE); }
    if (r->st != D3D12_RESOURCE_STATE_COPY_SOURCE) s_d3d.cmd_list->lpVtbl->ResourceBarrier(s_d3d.cmd_list, 1, &b);
    D3D12_TEXTURE_COPY_LOCATION dl = {0}, sl = {0};
    dl.pResource = rb; dl.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    dl.PlacedFootprint.Footprint.Format = (DXGI_FORMAT)r->dxgi;
    dl.PlacedFootprint.Footprint.Width = w; dl.PlacedFootprint.Footprint.Height = h;
    dl.PlacedFootprint.Footprint.Depth = 1; dl.PlacedFootprint.Footprint.RowPitch = row_pitch;
    sl.pResource = low ? r->low : r->res; sl.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    s_d3d.cmd_list->lpVtbl->CopyTextureRegion(s_d3d.cmd_list, &dl, 0, 0, 0, &sl, NULL);
    if (low) rt_low_to(s_d3d.cmd_list, r, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    if (r->st != D3D12_RESOURCE_STATE_COPY_SOURCE) {
        b.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE; b.Transition.StateAfter = r->st;
        s_d3d.cmd_list->lpVtbl->ResourceBarrier(s_d3d.cmd_list, 1, &b);
    }
    s_d3d.cmd_list->lpVtbl->Close(s_d3d.cmd_list);
    rec_execute();
    wait_for_gpu();
    int ok = 0;
    void* mapped = NULL; D3D12_RANGE read_range = {0, (SIZE_T)row_pitch * h};
    if (SUCCEEDED(rb->lpVtbl->Map(rb, 0, &read_range, &mapped)) && mapped) {
        for (u32 y = 0; y < h; y++) {
            const u8* q = (const u8*)mapped + (u64)y * row_pitch;
            u8* d = dst + (u64)y * pitch;
            if (bpp == 4)   /* RGBA8 target -> guest A8R8G8B8 bytes */
                for (u32 x = 0; x < w; x++, q += 4, d += 4) { d[0] = q[3]; d[1] = q[0]; d[2] = q[1]; d[3] = q[2]; }
            else            /* RGBA16F -> big-endian halves, R first */
                for (u32 x = 0; x < w * 4u; x++, q += 2, d += 2) { d[0] = q[1]; d[1] = q[0]; }
        }
        D3D12_RANGE written = {0, 0}; rb->lpVtbl->Unmap(rb, 0, &written);
        ok = 1;
    }
    rb->lpVtbl->Release(rb);
    return ok;
}

static u32 ui_guest_hash(u32 ea, u32 bytes)
{
    extern u8* vm_base;
    u32 h = 2166136261u;
    for (u32 i = 0; i + 4 <= bytes; i += 4) { u32 v; memcpy(&v, vm_base + ea + i, 4); h = (h ^ v) * 16777619u; }
    return h;
}
static void ui_trace_record(u32 begin)
{
    static u32 traced;
    static int enabled = -1;
    if (enabled < 0) enabled = getenv("RSX_UI_TRACE") ? 1 : 0;
    for (u32 i = begin; i < s_d3d.draw_count; i++) {
        D3D12DrawRecord* r = &s_d3d.draws[i]; r->ui_trace_bytes = 0;
        if (enabled && traced < 200 && s_d3d.frame_count >= 4000 && TEX_ON(r, 0) &&
            r->tex[0].w == 256 && r->tex[0].h == 256 &&
            (r->tex[0].fmt & 0x9Fu) == 0x85u && r->tex[0].pitch <= 4096) {
            traced++;
            r->ui_trace_bytes = (r->tex[0].pitch ? r->tex[0].pitch : 1024u) * 256u;
            r->ui_trace_hash = ui_guest_hash(r->tex[0].off, r->ui_trace_bytes);
        }
    }
}

static void d3d12_draw_arrays(void* ud, u32 primitive, u32 first, u32 count)
{
    half_ready();
    d3d12_flush_if_full(primitive == RSX_PRIMITIVE_QUADS && !gpu_vtx_on() ? count / 2u + 1u : count);   /* six per quad at most */
    const u64 fl_t0 = fl_tsc();
    vtx_mask_update();
    if (primitive == RSX_PRIMITIVE_QUADS && gx_light_on() && s_d3d.current_rsx_state) gx_lamp_quads(s_d3d.current_rsx_state, first, count);
    const u32 n0 = s_d3d.draw_count, vc0 = (n0 && n0 <= MAX_DRAWS) ? s_d3d.draws[n0 - 1].vertex_count : 0;
    d3d12_draw_arrays_impl(ud, primitive, first, count);
    s_fl_draw += fl_tsc() - fl_t0;
    ui_trace_record(n0);
    dd_note(0, primitive, n0, vc0);
}
static void d3d12_draw_indexed(void* ud, u32 primitive, u32 first, u32 count)
{
    half_ready();
    /* DRAW_INDEX_ARRAY packets can split a triangle. D3D discards the
     * trailing one or two indices at submission, so if a capacity flush
     * interrupts a contiguous list, fetch those indices again in the next
     * batch. ix_can_continue checks BEGIN epoch and consecutive ranges.
     * The adjusted range still ends at first + count for the next packet. */
    u32 tail = 0;
    if (count && primitive == RSX_PRIMITIVE_TRIANGLES && ix_can_continue(first))
        tail = s_d3d.draws[s_d3d.draw_count - 1].index_count % 3u;
    /* The check allows three vertices for each one asked for (strips); a triangle list needs one an index at most. */
    d3d12_flush_if_full(primitive == RSX_PRIMITIVE_TRIANGLES && !gpu_vtx_on() ? count / 3u + 1u : count);
    if (tail && !s_d3d.draw_count && first >= tail) {
        static unsigned logged = 0;
        if (logged++ < 8)
            fprintf(stderr, "[MIDFLUSH] replay %u triangle indices before %u\n", tail, first);
        first -= tail;
        count += tail;
    }
    const u64 fl_t0 = fl_tsc();
    vtx_mask_update();
    const u32 n0 = s_d3d.draw_count, vc0 = (n0 && n0 <= MAX_DRAWS) ? s_d3d.draws[n0 - 1].vertex_count : 0;
    d3d12_draw_indexed_impl(ud, primitive, first, count);
    s_fl_draw += fl_tsc() - fl_t0;
    ui_trace_record(n0);
    dd_note(1, primitive, n0, vc0);
}

static void d3d12_bind_texture(void* ud, u32 unit, const rsx_texture_state* tex)
{
    (void)ud;
    extern uint8_t* vm_base;
    extern u32 cellGcmResolveOffset(u32);

    u32 width  = (tex->image_rect >> 16) & 0xFFFF;
    u32 height = tex->image_rect & 0xFFFF;
    u32 format = (tex->format >> 8) & 0xFF;
    u32 offset = tex->offset;
    /* TEXFMT_ALL=1: every distinct texture a draw binds, whatever its format.
     * TEXFMTDBG logs only the formats this backend binds; a format it drops
     * (the draw then samples nothing) never shows up there. */
    { static int ta = -1;
      if (ta < 0) ta = getenv("TEXFMT_ALL") ? 1 : 0;
      if (ta) {
          static u32 seen[256]; static int ns = 0; int known = 0;
          const u32 key = offset ^ (format << 24) ^ unit;
          for (int k = 0; k < ns; k++) if (seen[k] == key) known = 1;
          if (!known && ns < 256) { seen[ns++] = key;
              fprintf(stderr, "[TEXFMT_ALL] unit=%u fmt=0x%02X %ux%u pitch=%u off=0x%08X "
                              "remap=0x%08X ctrl0=0x%08X filter=0x%08X%c",
                      unit, format, (tex->image_rect >> 16) & 0xFFFF, tex->image_rect & 0xFFFF,
                      tex->control3 & 0xFFFFF, offset, tex->control1, tex->control0, tex->filter, 10); }
      } }
    /* CUBEDBG=1: NV4097_SET_TEXTURE_FORMAT bit 2 is the cubemap flag, and the
     * line above throws it away with the rest of the low byte. Nothing in this
     * backend handles cube textures, so a cubemap bound for an environment
     * reflection is sampled as a plain 2D image -- which is what the chrome
     * faucet's black patches and banded escutcheons look like. */
    { static int cd = -1;
      if (cd < 0) { const char* e = getenv("CUBEDBG"); cd = e ? atoi(e) : 0; }
      if (cd && (tex->format & 4)) {
          static u32 seen[8]; static int ns = 0; int known = 0;
          for (int k = 0; k < ns; k++) if (seen[k] == offset) known = 1;
          if (!known && ns < 8) { seen[ns++] = offset;
              fprintf(stderr, "[CUBE] unit=%u offset=0x%08X %ux%u fmt=0x%02X"
                              " raw_format=0x%08X (cubemap bit SET)%c",
                      unit, offset, width, height, format, tex->format, 10); }
      } }

    static int log_count = 0;
    if (log_count < 10) {
        printf("[D3D12] bind_texture(unit=%u, offset=0x%X, fmt=0x%02X, %ux%u)\n",
               unit, offset, format, width, height);
        log_count++;
    }
    /* MOVIE_BIND=1: trace movie-plane binds (640x360 Y / 320x180 U/V) with the
     * resolved EA + a content probe -- used to diagnose the Bink frame-buffer
     * ring mismatch (the draw binds a cleared buffer 0x4D80 before the one the
     * decoder actually fills). */
    if (env_on("MOVIE_BIND", &s_env_movie_bind) &&
        ((width == 640 && height == 360) || (width == 320 && height == 180))) {
        extern u32 cellGcmResolveLocated(int local, u32 offset);
        static int _mv = 0; if (PS3_LOG_FIRST(_mv, 24)) {
            /* Resolve the SAME raw offset both ways -- as LOCAL (VRAM) and as MAIN
             * (IO-mapped) -- and count nonzero bytes over the whole plane for each.
             * If the plane the game declares (loc bits fmt&3) is zero but the OTHER
             * pool has content, the decoder wrote to a different memory space than
             * our texture resolve picked (the local-vs-main mismatch). */
            u32 loc = tex->format & 3;               /* 1=LOCAL, 2=MAIN */
            u32 ea_loc  = cellGcmResolveLocated(1, offset);
            u32 ea_main = cellGcmResolveLocated(0, offset);
            u32 plane = width * height;
            u32 nz_loc = 0, nz_main = 0;
            if (vm_base) for (u32 i = 0; i < plane; i += 137) {
                if (vm_base[ea_loc  + i]) nz_loc++;
                if (vm_base[ea_main + i]) nz_main++;
            }
            fprintf(stderr, "[mv-bind] unit=%u fmt=0x%02X loc=%u %ux%u off=0x%X | LOCAL ea=0x%08X nz=%u | MAIN ea=0x%08X nz=%u\n",
                    unit, format, loc, width, height, offset,
                    ea_loc, nz_loc, ea_main, nz_main);
        }
    }

    /* A null texture (NCAA 14 leaves units enabled with offset 0xFFFFFFFF,
     * format byte 0, 0x0 image): the unit samples nothing. Returning early
     * left the previous draw's texture bound, and shaders that read the unit
     * (the LED ribbon's glow term) sampled that instead: a bright yellow band.
     * Unset, the unit gets the null SRV and samples zero, as in RPCS3. */
    /* The same for a unit that is switched off (bit 31 of TEXTURE_CONTROL0). NCAA 14
     * lays a sheet over the whole field whose program reads unit 0 while it is off:
     * black, so the sheet does not show. The texture of the draw before it painted
     * the field blue, or with colored rings. */
    if (unit < 16 && (width == 0 || height == 0 || offset == 0xFFFFFFFFu || !(tex->control0 & 0x80000000u))) {
        s_d3d.cur_texs[unit].set = 0;
        return;
    }
    if (!vm_base || width == 0 || height == 0) return;

    /* Record the currently-bound atlas so subsequent quad draws sample it. The
     * actual GPU upload happens in render_frame (we have no open command list
     * here). Only the 8-bit single-channel font atlas (B8, RSX fmt base 0x81 /
     * as-seen 0xA1 with the LN flag) is wired up so far; other formats fall
     * back to untextured. */
    u32 base_fmt = format & 0x9F;   /* strip LN(0x20)/UN(0x40) flags */
    /* VP path: record the latest bound texture (any supported format) so draws
     * can carry it per-draw. Location bits (format[1:0]): 1 = LOCAL, 2 = MAIN. */
    extern u32 cellGcmResolveLocated(int local, u32 offset);
    if (unit < 16 &&
        (base_fmt == 0x81 /* B8 */ || base_fmt == 0x85 /* A8R8G8B8 */ ||
         base_fmt == 0x93 /* DEPTH16_FLOAT shadow view */ ||
         base_fmt == 0x8B /* G8B8: LBP's font atlas */ ||
         (base_fmt >= 0x86 && base_fmt <= 0x88) /* DXT1/23/45 */ ||
         base_fmt == 0x9A /* W16Z16Y16X16 half-float: RTT intermediates */ ||
         /* One- and two-channel 16/32-bit formats rsx_texture_layout already
          * decodes: X16 (God of War: Ascension's 256x256 font atlas -- without
          * it every glyph drew as a solid quad), Y16_X16, X32_FLOAT and
          * Y16_X16_FLOAT (its post-process intermediates). */
         base_fmt == 0x94 || base_fmt == 0x95 || base_fmt == 0x9C || base_fmt == 0x9F)) {
        /* TEX_RESOLVE_AUTO=1: resolve through the page tables (local-page map
         * then IO table) instead of trusting the format's location bits. A
         * texture the guest built in main memory but tagged local resolves to
         * untouched VRAM and samples as all-zero -- geometry renders, flat. */
        { static int _ra = -1; if (_ra < 0) _ra = getenv("TEX_RESOLVE_AUTO") ? 1 : 0;
          extern u32 cellGcmResolveIO(u32);
          u32 _r = 0;
          if (_ra) _r = cellGcmResolveIO(offset);          /* IO table first */
          if (!_r) _r = cellGcmResolveLocated((tex->format & 3) == 1, offset);
          /* TEX_PROBE=1: the location bits are not always right. This title
           * binds its menu textures with a location that resolves into main
           * memory, where the bytes are all zero, while the same raw offset
           * resolved as LOCAL lands on real data -- so 100k menu draws sample
           * black and the menu never appears. When the chosen resolution is
           * empty over a sample and the other one is not, take the other. */
          { static int _tp = -1;
            if (_tp < 0) _tp = getenv("TEX_PROBE") ? 1 : 0;
            if (_tp && vm_base && _r) {
                u32 alt = cellGcmResolveLocated((tex->format & 3) != 1, offset);
                if (alt && alt != _r && alt < 0xE0000000u && _r < 0xE0000000u) {
                    u32 span = width * height / 2;
                    if (span > 4096) span = 4096;
                    u32 nz_r = 0, nz_a = 0;
                    for (u32 i = 0; i < span; i += 7) {
                        if (vm_base[_r  + i]) nz_r++;
                        if (vm_base[alt + i]) nz_a++;
                    }
                    if (nz_r == 0 && nz_a > 0) {
                        static u32 seen[32]; static int ns = 0; int known = 0;
                        for (int k = 0; k < ns; k++) if (seen[k] == offset) known = 1;
                        if (!known && ns < 32) { seen[ns++] = offset;
                            fprintf(stderr, "[TEX_PROBE] 0x%08X: %s empty, using %s"
                                            " (%u non-zero)%c", offset,
                                    ((tex->format & 3) == 1) ? "local" : "main",
                                    ((tex->format & 3) == 1) ? "main" : "local",
                                    nz_a, 10); }
                        _r = alt;
                    }
                }
            } }
          s_d3d.cur_texs[unit].off = _r; }
        s_d3d.cur_texs[unit].raw = offset;
        s_d3d.cur_texs[unit].w = width; s_d3d.cur_texs[unit].h = height;
        s_d3d.cur_texs[unit].fmt = format;   /* full byte: LN(0x20)/UN(0x40) kept */
        s_d3d.cur_texs[unit].ctrl1 = tex->control1;
        s_d3d.cur_texs[unit].cube  = (tex->format & 4) ? 1 : 0;
        s_d3d.cur_texs[unit].vol   = (((tex->format >> 4) & 0xFu) == 3u) ? (tex->control3 >> 20) : 0u;
        s_d3d.cur_texs[unit].mips  = (tex->format >> 16) & 0xFFFFu;
        s_d3d.cur_texs[unit].pitch = tex->control3 & 0xFFFFFu;
        s_d3d.cur_texs[unit].addr   = tex->address;
        s_d3d.cur_texs[unit].filter = tex->filter;
        s_d3d.cur_texs[unit].ctrl0  = tex->control0;
        s_d3d.cur_texs[unit].border = tex->border_color;
        if (env_str("TEXFMTDBG", &s_env_texfmtdbg)) { static u32 seen[64]; static int ns=0;
            u32 k = (unit<<24) | (((tex->format>>8) & 0xFFu)<<16) | (width & 0xFFFFu);
            int f=0; for (int i=0;i<ns;i++) if (seen[i]==k) f=1;
            if (!f && ns < 64) { seen[ns++]=k;
                fprintf(stderr, "[TEXFMT] unit=%u fmt=0x%02X %ux%u mips=%u cube=%d off=0x%X%c",
                        unit, (tex->format >> 8) & 0xFFu, width, height,
                        (tex->format>>16)&0xFFFFu, (tex->format&4)?1:0, offset, 10); } }
        s_d3d.cur_texs[unit].set = 1;
    }
    if (base_fmt == 0x81 /* B8 */) {
        s_d3d.tex_src_offset = cellGcmResolveLocated((tex->format & 3) == 1, offset);
        if (s_d3d.tex_w != width || s_d3d.tex_h != height) {
            /* dims changed -> resource must be (re)created in render_frame */
            s_d3d.tex_ready = 0;
        }
        s_d3d.tex_w     = width;
        s_d3d.tex_h     = height;
        s_d3d.tex_bound = 1;
        s_d3d.tex_dirty = 1;
    } else {
        s_d3d.tex_bound = 0;
    }
}

static void d3d12_set_vertex_attribs(void* ud, const rsx_state* state)
{
    (void)ud;
    s_d3d.current_rsx_state = state;

    /* Log enabled vertex attributes for debugging. RSX_VTXDBG=<N> raises the
     * cap: the fixed 5 were all consumed by boot-time setup, so the layouts the
     * real draws use were never printed. */
    static int log_count = 0, log_cap = -1;
    if (log_cap < 0) { const char* e = getenv("RSX_VTXDBG"); log_cap = e ? atoi(e) : 5; }
    if (log_count < log_cap) {
        printf("[D3D12] set_vertex_attribs:\n");
        for (int i = 0; i < 16; i++) {
            const rsx_vertex_attrib* a = &state->vertex_attribs[i];
            if (a->enabled) {
                const char* type_name = "?";
                switch (a->type) {
                case 1: type_name = "snorm16"; break;
                case 2: type_name = "float32"; break;
                case 3: type_name = "float16"; break;
                case 4: type_name = "ubyte"; break;
                case 5: type_name = "s16"; break;
                case 7: type_name = "ubyte256"; break;
                }
                printf("  attrib[%d]: %s x%u, stride=%u, offset=0x%X\n",
                       i, type_name, a->size, a->stride, a->offset);
            }
        }
        log_count++;
    }
}

static void d3d12_set_shader(void* ud, const rsx_state* state)
{
    (void)ud;
    s_d3d.current_rsx_state = state;

    static int log_count = 0;
    if (log_count < 5) {
        printf("[D3D12] set_shader: fp_addr=0x%08X, vp_load=%u, output_mask=0x%08X\n",
               state->fragment_program_addr, state->transform_program_load,
               state->vertex_attrib_output_mask);
        log_count++;
    }

    /* TODO: Look up or compile a PSO matching this shader combination.
     * For now we use the basic vertex-colored PSO for everything. */
}

static void d3d12_set_blend(void* ud, const rsx_state* state)
{
    (void)ud;
    /* TODO: modify PSO blend state or use dynamic state.
     * D3D12 requires PSO recreation for blend state changes,
     * so we'd need a PSO cache keyed by blend configuration. */
    static int log_count = 0;
    if (log_count < 5) {
        printf("[D3D12] set_blend(enable=%d, sfactor=0x%X, dfactor=0x%X)\n",
               state->blend_enable, state->blend_sfactor, state->blend_dfactor);
        log_count++;
    }
}

static void d3d12_set_depth_stencil(void* ud, const rsx_state* state)
{
    (void)ud;
    static int log_count = 0;
    if (log_count < 5) {
        printf("[D3D12] set_depth_stencil(depth=%d, stencil=%d, func=0x%X)\n",
               state->depth_test_enable, state->stencil_test_enable,
               state->depth_func);
        log_count++;
    }
}

/* ---------------------------------------------------------------------------
 * Backend registration
 * -----------------------------------------------------------------------*/

static rsx_backend s_d3d12_backend = {0};
static const char* gx_setting(const char* name) { return getenv(name); }

/* ---------------------------------------------------------------------------
 * Public API
 * -----------------------------------------------------------------------*/

int rsx_d3d12_backend_init(u32 width, u32 height, const char* title)
{
    memset(&s_d3d, 0, sizeof(s_d3d));
    s_d3d.width = width;
    s_d3d.height = height;
    { char bad[160];
      rsx_enhance_parse(&s_gfx, gx_setting, bad, sizeof bad);
      if (bad[0]) fprintf(stderr, "[ENHANCE] not understood, left off:%s\n", bad); }
    s_d3d.hw = width * s_gfx.s4 / 4u; s_d3d.hh = height * s_gfx.s4 / 4u;
    wide_shape();
    if (s_wide.w) {         /* RSX_ASPECT: as high as RSX_SCALE makes it, and as wide as the shape says */
        u32 hw = rsx_enhance_wide(s_d3d.hh, s_wide.w, s_wide.h);
        if (hw > 16384u) hw = 16384u;       /* the widest texture there is */
        if (hw > s_d3d.hw) {
            s_wide.on = 1; s_wide.k = (float)(((double)width * s_d3d.hh) / ((double)height * hw));
            fprintf(stderr, "[ENHANCE] RSX_ASPECT: a picture of %ux%u where it was %ux%u; the camera and the 2D by %.4f\n",
                    hw, s_d3d.hh, s_d3d.hw, s_d3d.hh, (double)s_wide.k);
            s_d3d.hw = hw;
        }
    }
    s_d3d.clear_color[0] = 0.0f;
    s_d3d.clear_color[1] = 0.0f;
    s_d3d.clear_color[2] = 0.1f;
    s_d3d.clear_color[3] = 1.0f;

    /* Debug: dump the first N presented frames to BMP if CELLMARK_DUMP is set
     * (its numeric value when > 1, else 24). */
    {
        const char* dv = getenv("CELLMARK_DUMP");
        int n = dv ? atoi(dv) : 0;
        s_d3d.dump_frames_left = dv ? (n > 1 ? n : 24) : 0;
        /* CELLMARK_DUMP_SKIP=N: ignore the first N presents before dumping.
         * The opening frames are the loading screen; the interesting content
         * only appears once the sim SPUs have advanced the scene. */
        { const char* sv = getenv("CELLMARK_DUMP_SKIP");
          s_d3d.dump_skip_left = sv ? atoi(sv) : 0; }
    }

    /* Create window */
    {
        extern char g_rsx_title_base[128];
        snprintf(g_rsx_title_base, sizeof(g_rsx_title_base), "%s",
                 title ? title : "ps3recomp");
    }
    s_d3d.hwnd = create_window(width, height, title);
    if (!s_d3d.hwnd) {
        printf("[D3D12] ERROR: Window creation failed\n");
        return -1;
    }

    /* Initialize D3D12 */
    if (init_d3d12(width, height) != 0) {
        printf("[D3D12] ERROR: D3D12 initialization failed\n");
        return -1;
    }

    /* Set up backend callbacks */
    s_d3d12_backend.userdata          = &s_d3d;
    s_d3d12_backend.init              = d3d12_init;
    s_d3d12_backend.shutdown          = d3d12_shutdown;
    s_d3d12_backend.begin_frame       = d3d12_begin_frame;
    s_d3d12_backend.end_frame         = d3d12_end_frame;
    s_d3d12_backend.present           = d3d12_present;
    s_d3d12_backend.clear             = d3d12_clear;
    s_d3d12_backend.set_render_target = d3d12_set_render_target;
    s_d3d12_backend.set_viewport      = d3d12_set_viewport;
    s_d3d12_backend.set_blend         = d3d12_set_blend;
    s_d3d12_backend.set_depth_stencil = d3d12_set_depth_stencil;
    s_d3d12_backend.set_shader        = d3d12_set_shader;
    s_d3d12_backend.set_vertex_attribs = d3d12_set_vertex_attribs;
    s_d3d12_backend.draw_arrays       = d3d12_draw_arrays;
    s_d3d12_backend.draw_indexed      = d3d12_draw_indexed;
    s_d3d12_backend.bind_texture      = d3d12_bind_texture;

    rsx_set_backend(&s_d3d12_backend);

    s_d3d.initialized = 1;
    s_d3d.last_fps_time = GetTickCount64();

    printf("[D3D12] Backend ready: %ux%u\n", width, height);
    return 0;
}

void rsx_d3d12_backend_shutdown(void)
{
    if (!s_d3d.initialized) return;

    bt_stop();
    wait_for_gpu();
    if (s_rec.list) { s_d3d.cmd_list = s_rec.list; s_rec.list = NULL; }      /* its thread sleeps from here on */

    /* Release D3D12 resources */
    if (s_d3d.vertex_buffer) {
        s_d3d.vertex_buffer->lpVtbl->Unmap(s_d3d.vertex_buffer, 0, NULL);
        s_d3d.vertex_buffer->lpVtbl->Release(s_d3d.vertex_buffer);
    }
    if (s_d3d.pipeline_state)        s_d3d.pipeline_state->lpVtbl->Release(s_d3d.pipeline_state);
    if (s_d3d.pipeline_state_lines)  s_d3d.pipeline_state_lines->lpVtbl->Release(s_d3d.pipeline_state_lines);
    if (s_d3d.pipeline_state_points) s_d3d.pipeline_state_points->lpVtbl->Release(s_d3d.pipeline_state_points);
    if (s_d3d.depth_buffer) s_d3d.depth_buffer->lpVtbl->Release(s_d3d.depth_buffer);
    if (s_d3d.dsv_heap)     s_d3d.dsv_heap->lpVtbl->Release(s_d3d.dsv_heap);
    if (s_d3d.root_signature) s_d3d.root_signature->lpVtbl->Release(s_d3d.root_signature);
    if (s_d3d.fence) s_d3d.fence->lpVtbl->Release(s_d3d.fence);
    if (s_d3d.fence_event) CloseHandle(s_d3d.fence_event);
    if (s_d3d.cmd_list) s_d3d.cmd_list->lpVtbl->Release(s_d3d.cmd_list);
    if (s_d3d.tex_ring) s_d3d.tex_ring->lpVtbl->Release(s_d3d.tex_ring);
    for (u32 i = 0; i < FRAME_COUNT; i++) {
        if (s_d3d.cmd_allocators[i]) s_d3d.cmd_allocators[i]->lpVtbl->Release(s_d3d.cmd_allocators[i]);
        if (s_d3d.render_targets[i]) s_d3d.render_targets[i]->lpVtbl->Release(s_d3d.render_targets[i]);
        if (s_out.bb[i]) s_out.bb[i]->lpVtbl->Release(s_out.bb[i]);
    }
    if (s_d3d.rtv_heap) s_d3d.rtv_heap->lpVtbl->Release(s_d3d.rtv_heap);
    if (s_d3d.swap_chain) s_d3d.swap_chain->lpVtbl->Release(s_d3d.swap_chain);
    if (s_d3d.cmd_queue) s_d3d.cmd_queue->lpVtbl->Release(s_d3d.cmd_queue);
    if (s_d3d.device) s_d3d.device->lpVtbl->Release(s_d3d.device);

    if (s_d3d.hwnd) DestroyWindow(s_d3d.hwnd);

    rsx_set_backend(NULL);
    s_d3d.initialized = 0;

    printf("[D3D12] Backend shut down\n");
}

/* The host asks after every batch of commands, several times a frame, and each question is a system call (4.6% of the
 * graphics thread in another port of this title, whose patch 0131 this is from). The window's messages are looked for
 * every 2 ms at most. MSG_POLL_MS=<ms> sets that time; 0: at every call, as before. */
int rsx_d3d12_backend_pump_messages(void)
{
    MSG msg;
    { static LONGLONG every = -1, last; LARGE_INTEGER now;
      if (every < 0) { const char* e = getenv("MSG_POLL_MS"); LARGE_INTEGER f; QueryPerformanceFrequency(&f);
                       every = (LONGLONG)((e && *e ? atof(e) : 2.0) * (double)f.QuadPart / 1000.0); if (every < 0) every = 0; }
      if (every) {
          QueryPerformanceCounter(&now);
          if (last && now.QuadPart - last < every) return s_d3d.window_closed ? -1 : 0;
          last = now.QuadPart;
      } }
    while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT) return -1;
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
    return s_d3d.window_closed ? -1 : 0;
}

void rsx_d3d12_backend_present(void)
{
    half_ready();
    if (blink_dbg())
        printf("[PRESENT] draws=%u clears_since_last=%u clear_presents=%u\n",
               s_d3d.draw_count, s_dbg_clears_since_present, s_clear_presents);
    s_dbg_clears_since_present = 0;

    /* A clear boundary may have already rendered this exact guest flip. Skip
     * only that duplicate. A lifetime `s_clear_presents > 0` gate permanently
     * disabled flip presentation when a later title phase stopped issuing
     * display clears, so records accumulated to MAX_DRAWS and were truncated. */
    {
        extern unsigned cellGcm_flip_request_count(void);
        if (rsx_present_flip_already_rendered(
                s_clear_presents, s_last_clear_presented_flip,
                cellGcm_flip_request_count()))
            return;
    }

    /* Same display gate as d3d12_present: a batch of offscreen pass work only
     * (render-to-texture) keeps accumulating until its composite arrives.
     * Empty batches present only until the first real frame -- after that an
     * empty present is a flip/drain race and wipes the screen for a frame
     * (wave: black flashes and layout flicker between frames). */
    static int s_seen_content = 0;
    int has_display = (s_d3d.draw_count == 0 && !s_seen_content);
    for (u32 _i = 0; _i < s_d3d.draw_count && _i < MAX_DRAWS; _i++)
        if (!s_d3d.draws[_i].is_clear && s_d3d.draws[_i].rt_off == 0) {
            has_display = 1;
            break;
        }
    /* The guest-framebuffer present needs the pass to run at all. */
    { static int gfb = -1;
      if (gfb < 0) { const char* e = getenv("GCM_GUEST_FB"); gfb = e ? 1 : 0; }
      if (gfb) has_display = 1; }
    if (s_composite_src) has_display = 1;
    if (has_display && s_d3d.draw_count > 0) s_seen_content = 1;

    /* VP_SUBMIT=<N>: has_display gates render_frame() entirely, so a batch whose
     * records all target an OFFSCREEN rt (rt_off != 0) presents without ever
     * running the draw pass -- the backbuffer then shows only the clear, which
     * reads as "nothing rasterizes" from every downstream check. */
    { static int cap = -1, n = 0;
      if (cap < 0) { const char* e = getenv("VP_SUBMIT"); cap = e ? atoi(e) : 0; }
      if (cap && n < cap && s_d3d.draw_count) { n++;
        u32 onscreen = 0, offscreen = 0, clears = 0;
        for (u32 _i = 0; _i < s_d3d.draw_count && _i < MAX_DRAWS; _i++) {
            if (s_d3d.draws[_i].is_clear) { clears++; continue; }
            if (s_d3d.draws[_i].rt_off) offscreen++; else onscreen++;
        }
        { /* Which surfaces the batch's draws actually target -- "offscreen=57"
           * does not say whether they all go to one RT or scatter. */
          u32 offs[8]; u32 cnt[8]; int nd = 0;
          for (u32 _i = 0; _i < s_d3d.draw_count && _i < MAX_DRAWS; _i++) {
              if (s_d3d.draws[_i].is_clear) continue;
              u32 o = s_d3d.draws[_i].rt_off; int f = -1;
              for (int _j = 0; _j < nd; _j++) if (offs[_j] == o) { f = _j; break; }
              if (f < 0) { if (nd < 8) { offs[nd] = o; cnt[nd] = 1; nd++; } }
              else cnt[f]++;
          }
          { u32 vp = 0, novp = 0;
            for (u32 _i = 0; _i < s_d3d.draw_count && _i < MAX_DRAWS; _i++) {
                if (s_d3d.draws[_i].is_clear) continue;
                if (s_d3d.draws[_i].is_vp) vp++; else novp++;
            }
            /* The execution loop skips anything without is_vp, so a batch full
             * of !is_vp records is counted, gated and then never drawn. */
            fprintf(stderr, "[PRESENTGATE] is_vp=%u not_vp=%u%c", vp, novp, 10); }
          fprintf(stderr, "[PRESENTGATE] targets:");
          for (int _j = 0; _j < nd; _j++)
              fprintf(stderr, " 0x%08X x%u", offs[_j], cnt[_j]);
          fprintf(stderr, "%c", 10); }
        fprintf(stderr, "[PRESENTGATE] records=%u onscreen=%u offscreen=%u clears=%u"
                        " has_display=%d seen_content=%d -> render_frame=%s\n",
                s_d3d.draw_count, onscreen, offscreen, clears, has_display,
                s_seen_content, (s_d3d.initialized && has_display) ? "YES" : "SKIPPED"); } }

    /* Execute the batch whenever it has draws. Gating the whole call on
     * has_display meant a render-to-texture pass -- every draw targeting an
     * offscreen surface -- was DISCARDED rather than deferred, so the texture
     * it produces was never written and whatever sampled it later read an
     * empty resource. Only the Present needs onscreen content. */
    if (s_d3d.initialized && (has_display || s_d3d.draw_count > 0)) {
        { extern void rsx_reset_upload_claims(void);
          static int remap = -1;
          if (remap < 0) { const char* e = getenv("TEX_REMAP"); remap = e ? atoi(e) : 0; }
          if (remap) rsx_reset_upload_claims(); }
        /* Present only when the guest has flipped since the last present. This
         * runs on every frame-clock tick; a long frame (NCAA 14 in-game: ~2,200
         * draws at a few FPS) is cut into several tick batches, and the early
         * ones carry display draws that are not the frame -- presenting them put
         * a mostly empty backbuffer on screen nearly every tick, so the window
         * stayed black although the composite rendered correctly. A tick with
         * no new flip still executes its batch (render targets persist) but
         * skips the Present. PRESENT_ANY_TICK=1 restores the old behaviour. */
        int pres = has_display;
        { static int any = -1; if (any < 0) any = getenv("PRESENT_ANY_TICK") ? 1 : 0;
          extern unsigned cellGcm_flip_request_count(void);
          static unsigned s_last_pres_flip = 0;
          const unsigned fc = cellGcm_flip_request_count();
          if (!any && fc != 0) {
              if (fc == s_last_pres_flip) pres = 0;
              else if (pres) s_last_pres_flip = fc;
          } }
        s_present_this_frame = pres;
        render_frame();
        s_present_this_frame = 1;
    }
}

#else /* !_WIN32 */

#include <ps3emu/ps3types.h>   /* u32 (header includes above are inside the _WIN32 guard) */
#include <stdio.h>

/* Stub for non-Windows — D3D12 is Windows-only */
int rsx_d3d12_backend_init(u32 w, u32 h, const char* t)
{
    (void)w; (void)h; (void)t;
    printf("[D3D12] Not available on this platform (use Vulkan backend)\n");
    return -1;
}
void rsx_d3d12_backend_shutdown(void) {}
int rsx_d3d12_backend_pump_messages(void) { return 0; }
void rsx_d3d12_backend_present(void) {}

#endif /* _WIN32 */
