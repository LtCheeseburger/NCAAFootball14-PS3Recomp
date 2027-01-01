/*
 * ps3recomp - RSX Command Buffer Processor
 *
 * Parses NV47xx GPU methods from the command buffer and updates RSX state.
 * Dispatches to the registered graphics backend for actual rendering.
 *
 * Command buffer format (NV47xx FIFO):
 *   Each command is a 32-bit header followed by N data words.
 *   Header format: [31:29] type | [28:18] count | [17:13] subchannel | [12:2] method | [1:0] flags
 *
 *   Type 0 (increasing): method, method+4, method+8, ... for each data word
 *   Type 2 (non-increasing): same method repeated for each data word
 *   Type 1 (jump): jump to address in data
 *   Type 3 (call/return): call/return from subroutine
 */

#include "rsx_commands.h"
#include "ps3emu/milestone.h"   /* ps3_ms -- boot milestone log */
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>   /* getenv -- an implicit decl returns int, truncating the pointer */
#include <string.h>
#include "../../runtime/memory/vm.h"    /* VM_HLE_INJECT_BASE */
#include "ps3emu/log_first.h"

/* A title waits for the renderer by polling a label word between short sleeps (cellGcmFinish and its kin). A host that
 * would rather sleep on the word sets this: it is called after the renderer has written a label, with the word's guest
 * address, and wakes the sleeper. */
void (*g_rsx_label_written)(uint32_t ea);
static void rsx_label_wake(uint32_t ea) { if (g_rsx_label_written) g_rsx_label_written(ea); }

/* ---------------------------------------------------------------------------
 * Global backend
 * -----------------------------------------------------------------------*/

static rsx_backend* s_backend = NULL;

/* Last NV406E_SET_REFERENCE value seen in the FIFO. The title writes a
 * reference then spins on the GCM control register's `ref` field until the RSX
 * reports it as reached; cellGcmSys mirrors this into the guest control
 * register after each drain so those waits (cellGcmFinish / wait-label) unblock. */
u32 g_rsx_last_reference = 0;

void rsx_set_backend(rsx_backend* backend)
{
    s_backend = backend;
}

rsx_backend* rsx_get_backend(void)
{
    return s_backend;
}

/* ---------------------------------------------------------------------------
 * State initialization
 * -----------------------------------------------------------------------*/

void rsx_state_init(rsx_state* state)
{
    memset(state, 0, sizeof(rsx_state));
    /* RSX reset value for the constant vertex attributes is (0,0,0,1); a zeroed
     * struct would leave w at 0. */
    for (int _i = 0; _i < RSX_MAX_VERTEX_ATTRIBS; _i++)
        state->vertex_data4f[_i][3] = 1.0f;
    state->vertex_constants_hi = RSX_MAX_VERTEX_CONSTANTS - 1u;     /* all of them are new */
    state->vertex_constants_dirty = 1;

    /* Default viewport */
    state->viewport_w = 1280;
    state->viewport_h = 720;
    state->zmin_max_control = 1; /* NV40 reset: clip at near and far planes */
    state->clip_min = 0.0f;
    state->clip_max = 1.0f;

    /* Default scissor */
    state->scissor_w = 4096;
    state->scissor_h = 4096;

    /* Default depth */
    state->depth_func = 1; /* LESS */
    state->depth_mask = 1;

    /* Default cull */
    /* RSX reset values (RPCS3 rsx_state::init): CULL_FACE BACK 0x0405, FRONT_FACE
     * CCW 0x0901. NCAA 14 never writes FRONT_FACE, so the reset value decides
     * which side culling removes: CW here culled every front face and drew back
     * faces instead (one-sided geometry such as the LED ribbon board vanished). */
    state->cull_face = 0x0405; /* BACK */
    state->front_face = 0x0901; /* CCW */

    /* Colour target A, as libgcm sets up. With 0 (NONE) a title that never
     * writes the register would look like it draws depth only. */
    state->color_target = 1;

    /* Default color mask: all channels writable (A|R|G|B) */
    state->color_mask = 0x01010101;

    /* Default stencil: sensible initial values */
    state->stencil_func = 0x0207; /* ALWAYS */
    state->stencil_ref = 0;
    state->stencil_mask = 0xFF;
    state->stencil_op_fail = 0x1E00;  /* KEEP */
    state->stencil_op_zfail = 0x1E00; /* KEEP */
    state->stencil_op_zpass = 0x1E00; /* KEEP */
    state->stencil_write_mask = 0xFF;
    state->back_stencil_func = 0x0207;
    state->back_stencil_mask = 0xFF;
    state->back_stencil_write_mask = 0xFF;
    state->back_stencil_op_fail = 0x1E00;
    state->back_stencil_op_zfail = 0x1E00;
    state->back_stencil_op_zpass = 0x1E00;

    /* Default alpha test */
    state->alpha_func = 0x0207; /* ALWAYS */
    state->alpha_ref = 0;

    /* Default shader control: 32-bit colour exports (r0..) -- matches every
     * title that never programs the register. */
    state->shader_control = CELL_GCM_SHADER_CONTROL_32_BITS_EXPORTS;

    /* Mark everything dirty */
    state->surface_dirty = 1;
    state->viewport_dirty = 1;
    state->blend_dirty = 1;
    state->depth_dirty = 1;
    state->stencil_dirty = 1;
    state->texture_dirty = 1;
    state->vertex_dirty = 1;
    state->color_mask_dirty = 1;
    state->alpha_dirty = 1;
    state->shader_dirty = 1;
}

/* ---------------------------------------------------------------------------
 * Method processing
 * -----------------------------------------------------------------------*/

static int process_surface_method(rsx_state* state, u32 method, u32 data)
{
    switch (method) {
    case NV4097_SET_SURFACE_FORMAT:
        state->surface_format = data;
        state->surface_dirty = 1;
        return 0;
    case NV4097_SET_SURFACE_CLIP_HORIZONTAL:
        state->surface_clip_x = data & 0xFFFF;
        state->surface_clip_w = (data >> 16) & 0xFFFF;
        state->surface_dirty = 1;
        return 0;
    case NV4097_SET_SURFACE_CLIP_VERTICAL:
        state->surface_clip_y = data & 0xFFFF;
        state->surface_clip_h = (data >> 16) & 0xFFFF;
        state->surface_dirty = 1;
        return 0;
    case NV4097_SET_SURFACE_COLOR_AOFFSET:
        state->surface_color_offset[0] = data;
        { static int _s = -1; if (_s < 0) _s = getenv("SURFDBG") ? 1 : 0;
          static unsigned _seen[32]; static int _n = 0;
          if (_s) { int f = 0; for (int k = 0; k < _n; k++) if (_seen[k] == data) f = 1;
              if (!f && _n < 32) { _seen[_n++] = data;
                  fprintf(stderr, "[SURF] color offset -> 0x%08X%c", data, 10); } } }
        state->surface_dirty = 1;
        return 0;
    case NV4097_SET_SURFACE_COLOR_BOFFSET:
        state->surface_color_offset[1] = data;
        state->surface_dirty = 1;
        return 0;
    case NV4097_SET_SURFACE_COLOR_COFFSET:
        state->surface_color_offset[2] = data;
        state->surface_dirty = 1;
        return 0;
    case NV4097_SET_SURFACE_COLOR_DOFFSET:
        state->surface_color_offset[3] = data;
        state->surface_dirty = 1;
        return 0;
    case NV4097_SET_SURFACE_ZETA_OFFSET:
        state->surface_zeta_offset = data;
        state->surface_dirty = 1;
        return 0;
    case NV4097_SET_SURFACE_COLOR_TARGET:
        { static int _ct=0; if (PS3_LOG_FIRST(_ct, 24) && getenv("RTT_DUMP"))
            fprintf(stderr, "[RSXCT] color_target=0x%X offA=0x%X offB=0x%X offC=0x%X offD=0x%X%s",
                    data, state->surface_color_offset[0], state->surface_color_offset[1],
                    state->surface_color_offset[2], state->surface_color_offset[3], "\n"); }
        state->color_target = data;
        state->surface_dirty = 1;
        return 0;
    case NV4097_SET_SURFACE_PITCH_A:
        state->surface_color_pitch[0] = data;
        return 0;
    case NV4097_SET_SURFACE_PITCH_B:
        state->surface_color_pitch[1] = data;
        return 0;
    case NV4097_SET_SURFACE_PITCH_C:
        state->surface_color_pitch[2] = data;
        return 0;
    case NV4097_SET_SURFACE_PITCH_D:
        state->surface_color_pitch[3] = data;
        return 0;
    case NV4097_SET_SURFACE_PITCH_Z:
        state->surface_zeta_pitch = data;
        return 0;
    default:
        return -1;
    }
}

/* ---------------------------------------------------------------------------
 * Texture method processing
 *
 * Texture registers are laid out in 16 units, each spanning 0x20 bytes:
 *   Unit 0: 0x1A00..0x1A1C
 *   Unit 1: 0x1A20..0x1A3C
 *   ...
 *   Unit N: 0x1A00 + N*0x20 .. 0x1A1C + N*0x20
 * -----------------------------------------------------------------------*/

/* TEX_SAME_WORD=0: a word that the register holds already marks its unit as changed, as it did. On: it changes nothing,
 * and the unit is not handed to the backend again at the next draw. NCAA Football 14 sends every unit's registers for
 * every pass; in a recorded frame of a play 18,545 of 29,794 texture words repeat what is there.
 * From another contributor's patch 0131 (their step 0021). */
static int s_tex_same_word = -1;
static inline int tex_same_word(void)
{
    if (__builtin_expect(s_tex_same_word < 0, 0)) { const char* e = getenv("TEX_SAME_WORD"); s_tex_same_word = !(e && *e == '0'); }
    return s_tex_same_word;
}

static int texoff_check(void)
{
    static int on = -1;
    if (on < 0) { const char* e = getenv("TEX_OFF"); on = e && *e == 'c'; }
    return on;
}

static int process_texture_method(rsx_state* state, u32 method, u32 data)
{
    /* Compute texture unit index and register offset within the unit */
    u32 base = method - NV4097_SET_TEXTURE_OFFSET; /* 0x1A00 */
    u32 unit = base / 0x20;
    u32 reg  = base % 0x20;

    if (unit >= RSX_MAX_TEXTURES)
        return -1;

    rsx_texture_state* tex = &state->textures[unit];

    /* RSX_TEXOFF_TRACE=<unit>: log each distinct (offset, size, format) a fragment texture unit
     * is given, once, with the surface targets current at that first sighting. Unit 0 is rewritten
     * on nearly every draw, so logging every write fills any cap long before gameplay. */
    { static int want = -2, ns = 0; static u32 keys[8192];
      if (want == -2) { const char* e = getenv("RSX_TEXOFF_TRACE"); want = e ? atoi(e) : -1; }
      if (want == (int)unit && reg == 0x18) {
          u32 k = tex->offset * 2654435761u ^ (data * 40503u) ^ tex->format; int hit = 0;
          for (int q = 0; q < ns; q++) if (keys[q] == k) { hit = 1; break; }
          if (!hit && ns < 8192) { keys[ns++] = k;
              fprintf(stderr, "[TEXOFF] u%u off=0x%08X rect=%ux%u fmt=0x%08X (zeta=0x%X color0=0x%X)\n",
                      unit, tex->offset, data >> 16, data & 0xFFFF, tex->format,
                      state->surface_zeta_offset, state->surface_color_offset[0]); } } }

    if (tex_same_word()) {
        static const u8 at[8] = { offsetof(rsx_texture_state, offset), offsetof(rsx_texture_state, format), offsetof(rsx_texture_state, address),
            offsetof(rsx_texture_state, control0), offsetof(rsx_texture_state, control1), offsetof(rsx_texture_state, filter),
            offsetof(rsx_texture_state, image_rect), offsetof(rsx_texture_state, border_color) };
        u32 now; memcpy(&now, (const char*)tex + at[(reg >> 2) & 7u], 4);
        if (now == (reg ? data : data & 0x7FFFFFFFu) && !(reg & 3u)) return 0;       /* a marked word of TEX_OFF=check differs in bit 3 */
    }

    switch (reg) {
    case 0x00: /* TEXTURE_OFFSET */
        tex->offset = data & 0x7FFFFFFFu;   /* 31-bit offset; bit 31 is not an address bit */
        break;
    case 0x04: /* TEXTURE_FORMAT */
        tex->format = data;
        break;
    case 0x08: /* TEXTURE_ADDRESS (wrap S/T/R) */
        tex->address = data;
        break;
    case 0x0C: /* TEXTURE_CONTROL0 (enable, min/max LOD, max aniso) */
        /* TEX_OFF=check (runtime/ppu/ppu_loader.cpp, ncaa_gcm_01230628): a word with bit 3 set, which the register does
         * not have, is one the title's writer would have left out because the unit holds it already. Does it? */
        if ((data & 8u) && texoff_check()) {
            static u32 n, bad, by[16]; static unsigned long long said;
            extern unsigned long long ps3_ms_now(void);
            data &= ~8u; n++;
            if (tex->control0 != data && (by[unit]++, bad++ < 40))
                fprintf(stderr, "[TEXOFFCHK] unit %u holds %08X, not %08X (%u of %u)%c", unit, tex->control0, data, bad, n, 10);
            if (!(n & 0x3FFFu)) {
                const unsigned long long now = ps3_ms_now();
                if (now - said >= 10000u) {
                    said = now;
                    fprintf(stderr, "[TEXOFFCHK] %u repeated switches compared, %u differ; by unit:", n, bad);
                    for (int q = 0; q < 16; q++) fprintf(stderr, " %u", by[q]);
                    fputc(10, stderr);
                }
            }
        }
        tex->control0 = data;
        break;
    case 0x10: /* TEXTURE_CONTROL1 (remap) */
        tex->control1 = data;
        break;
    case 0x14: /* TEXTURE_FILTER (bias, min/mag filter) */
        tex->filter = data;
        break;
    case 0x18: /* TEXTURE_IMAGE_RECT (width << 16 | height) */
        tex->image_rect = data;
        break;
    case 0x1C: /* TEXTURE_BORDER_COLOR */
        tex->border_color = data;
        break;
    default:
        return -1;
    }

    tex->dirty = 1;
    state->texture_dirty = 1;
    return 0;
}

/* Vertex texture unit block: 0x0900 + unit*0x20, eight words. Same order as a
 * fragment unit's except at +0x10, which is CONTROL3 (the row pitch) rather
 * than CONTROL1 (the component crossbar) -- a vertex unit has no crossbar. */
static int process_vertex_texture_method(rsx_state* state, u32 method, u32 data)
{
    u32 base = method - NV4097_SET_VERTEX_TEXTURE_OFFSET;
    u32 unit = base / 0x20;
    u32 reg  = base % 0x20;

    if (unit >= RSX_MAX_VERTEX_TEXTURES)
        return -1;

    rsx_texture_state* tex = &state->vertex_textures[unit];

    switch (reg) {
    case 0x00: tex->offset       = data & 0x7FFFFFFFu; break;   /* 31-bit offset */
    case 0x04: tex->format       = data; break;
    case 0x08: tex->address      = data; break;
    case 0x0C: tex->control0     = data; break;
    case 0x10: tex->control3     = data; break;   /* CONTROL1's slot */
    case 0x14: tex->filter       = data; break;
    case 0x18: tex->image_rect   = data; break;
    case 0x1C: tex->border_color = data; break;
    default:
        return -1;
    }

    tex->dirty = 1;
    state->texture_dirty = 1;
    return 0;
}

/* SET_TEXTURE_CONTROL3: 0x1840 + unit*4, one word per unit rather than a slot
 * in the 0x20-byte unit block. */
static int process_texture_control3(rsx_state* state, u32 method, u32 data)
{
    u32 unit = (method - NV4097_SET_TEXTURE_CONTROL3) / 4;
    if (unit >= RSX_MAX_TEXTURES)
        return -1;
    if (state->textures[unit].control3 == data && tex_same_word()) return 0;
    state->textures[unit].control3 = data;
    state->textures[unit].dirty = 1;
    state->texture_dirty = 1;
    return 0;
}

/* ---------------------------------------------------------------------------
 * Vertex attribute method processing
 *
 * FORMAT registers: 0x1740 + attrib*4  (16 attributes)
 * OFFSET registers: 0x1680 + attrib*4  (16 attributes)
 * -----------------------------------------------------------------------*/

/* NV4097_INLINE_ARRAY bytes of the current BEGIN/END batch (see the 0x1818
 * handler). 512 KB covers 2047-dword headers many times over. */
static u8  s_inline[512 * 1024];
static u32 s_inline_n;

static int process_vertex_attrib_method(rsx_state* state, u32 method, u32 data)
{
    if (method >= NV4097_SET_VERTEX_DATA_ARRAY_FORMAT &&
        method < NV4097_SET_VERTEX_DATA_ARRAY_FORMAT + RSX_MAX_VERTEX_ATTRIBS * 4) {
        u32 index = (method - NV4097_SET_VERTEX_DATA_ARRAY_FORMAT) / 4;
        rsx_vertex_attrib* attr = &state->vertex_attribs[index];

        /*
         * Format register layout:
         *   [3:0]   type   (float, half, ubyte, short, etc.)
         *   [7:4]   size   (number of components: 1-4)
         *   [15:8]  stride (bytes between consecutive elements)
         *   [16]    enable
         */
        attr->type      = data & 0xF;
        attr->size      = (data >> 4) & 0xF;
        attr->stride    = (data >> 8) & 0xFF;
        attr->frequency = (data >> 16) & 0xFFFF;   /* instancing divisor */
        /* SIZE (the component count) is what enables the attribute: NV4097 uses
         * size == 0 to mean "this array is off". Keying off `type` instead marked
         * every unused slot enabled-with-zero-components, because PSGL writes a
         * bare type (e.g. 0x00000002 = float32, size 0, stride 0) into the slots
         * it is NOT using -- so the input layout was built from 16 attributes of
         * which most were degenerate, and the draws rasterized nothing. */
        attr->enabled   = (attr->size != 0);
        attr->format    = data;
        state->vertex_dirty = 1;
        return 0;
    }

    if (method >= NV4097_SET_VERTEX_DATA_ARRAY_OFFSET &&
        method < NV4097_SET_VERTEX_DATA_ARRAY_OFFSET + RSX_MAX_VERTEX_ATTRIBS * 4) {
        u32 index = (method - NV4097_SET_VERTEX_DATA_ARRAY_OFFSET) / 4;
        state->vertex_attribs[index].offset = data;
        state->vertex_dirty = 1;
        return 0;
    }

    return -1;
}

/* ---------------------------------------------------------------------------
 * Main method dispatch
 * -----------------------------------------------------------------------*/

/* NV4097_SET_TRANSFORM_PROGRAM[i]: one microcode word at the write cursor. */
static inline void rsx_vp_ucode_word(rsx_state* state, u32 data)
{
    u32 w = state->vp_ucode_write;
    if (w + 4 <= sizeof(state->vp_ucode)) {
        /* data is host-endian already; store as little-endian bytes. */
        /* Titles upload a draw's program before every draw, mostly the
         * one already there. Only a changed word changes the program
         * (vp_dirty lets the backend skip looking it up again). */
        const u8 b[4] = { (u8)data, (u8)(data >> 8), (u8)(data >> 16), (u8)(data >> 24) };
        if (memcmp(&state->vp_ucode[w], b, 4) != 0) {
            memcpy(&state->vp_ucode[w], b, 4);
            state->vp_dirty = 1;
        }
        state->vp_ucode_write = w + 4;
        if (w + 4 > state->vp_ucode_bytes) { state->vp_ucode_bytes = w + 4; state->vp_dirty = 1; }
    }
}

/* NV4097_SET_TRANSFORM_CONSTANT[reg_offset]: one lane of a vertex constant. */
static inline void rsx_vp_const_word(rsx_state* state, u32 reg_offset, u32 data)
{
    u32 slot = state->transform_constant_load + (reg_offset >> 2);
    u32 lane = reg_offset & 3;
    if (slot < RSX_MAX_VERTEX_CONSTANTS) {
        float f;
        memcpy(&f, &data, 4);
        { static int _en=-1; if(_en<0){const char*e=getenv("TCONST_DBG");_en=e?1:0;}
          static int _n=0;
          static int _max=-1; if(_max<0){const char*m=getenv("TCONST_MAX");_max=m?atoi(m):64;}
          int _hit = _en && (getenv("TCONST_ALL") ? (_n<_max) : (slot>=12 && slot<=30 && _n<400));
          if(_hit){ _n++; fprintf(stderr,"[TCONST] load=%u slot=%u lane=%u = %.4f\n", state->transform_constant_load, slot, lane, f); } }
        state->vertex_constants[slot][lane] = f;
        { static int _sq=0, _e=-1; if (_e < 0) _e = getenv("SEQ_DBG") ? 1 : 0; if (_e && slot==256 && lane==0 && PS3_LOG_FIRST(_sq, 500))
            fprintf(stderr, "[SEQ] upload c256.x=%.4f (load=%u)\n", f, state->transform_constant_load); }
        if (!state->vertex_constants_dirty) {
            state->vertex_constants_lo = slot;
            state->vertex_constants_hi = slot;
            state->vertex_constants_dirty = 1;
        } else {
            if (slot < state->vertex_constants_lo) state->vertex_constants_lo = slot;
            if (slot > state->vertex_constants_hi) state->vertex_constants_hi = slot;
        }
    }
}

/* An incrementing run of `count` data words from guest memory (big-endian,
 * `src` at the first) for methods `method`, `method` + 4, ... Vertex-program
 * microcode and constants are most of a frame's words, and every one of them
 * was a call through the FIFO walker and another into rsx_process_method:
 * God of War HD re-uploads each draw's program and constants, about five
 * million microcode words a second. Runs that stay inside the microcode or
 * the constant window (a constant run may open with the load slot) are
 * handled here in one call. Returns 0, having done nothing, for any other run
 * and while RSX_TRACE is on. */
/* A draw's DRAW_INDEX_ARRAY words carry at most 256 indices each. Consecutive ones are handed to the backend as one
 * call, when any other method follows (END at the latest). Lists stay whole: the limit is a multiple of 3 and 4.
 * DRAW_ARRAYS words of quads are treated the same. */
#define INDEX_RUN_MAX 98304u
static u32 s_run_first, s_run_count, s_run_method;
static void index_run_end(rsx_state* state);
static void index_run_add(rsx_state* state, u32 method, u32 first, u32 count)
{
    if (s_run_count && (first != s_run_first + s_run_count || s_run_count + count > INDEX_RUN_MAX)) index_run_end(state);
    if (!s_run_count) { s_run_first = first; s_run_method = method; }
    s_run_count += count;
}
static void index_run_end(rsx_state* state)
{
    const u32 first = s_run_first, count = s_run_count;
    s_run_count = 0;
    ps3_ms("rsx:draw_indexed");
    if (!count || !s_backend) return;
    if (s_run_method == NV4097_DRAW_ARRAYS) {
        if (s_backend->draw_arrays) s_backend->draw_arrays(s_backend->userdata, state->primitive_type, first, count);
    } else if (s_backend->draw_indexed)
        s_backend->draw_indexed(s_backend->userdata, state->primitive_type, first, count);
}

int rsx_process_vp_run(rsx_state* state, u32 method, const u8* src, u32 count)
{
    if (s_run_count) index_run_end(state);
    static int tr = -1;
    if (tr < 0) tr = getenv("RSX_TRACE") ? 1 : 0;
    if (tr || !count) return 0;
    const u32 end = method + count * 4;
    if (method >= NV4097_SET_TRANSFORM_PROGRAM && end <= NV4097_SET_TRANSFORM_PROGRAM + 32 * 4) {
        /* Mostly the microcode that is there already. */
        const u32 at = state->vp_ucode_write;
        if (at <= state->vp_ucode_bytes && count * 4 <= state->vp_ucode_bytes - at) {
            u32 diff = 0;
            for (u32 i = 0; i < count; i++) {
                u32 v, o; memcpy(&v, src + i * 4, 4); memcpy(&o, &state->vp_ucode[at + i * 4], 4);
                diff |= __builtin_bswap32(v) ^ o;
            }
            if (!diff) { state->vp_ucode_write = at + count * 4; return 1; }
        }
        for (u32 i = 0; i < count; i++) {
            u32 v; memcpy(&v, src + i * 4, 4);
            rsx_vp_ucode_word(state, __builtin_bswap32(v));
        }
        return 1;
    }
    if (method >= NV4097_SET_TRANSFORM_CONSTANT_LOAD &&
        end <= NV4097_SET_TRANSFORM_CONSTANT + NV4097_SET_TRANSFORM_CONSTANT_DWORDS * 4) {
        u32 i = 0;
        if (method == NV4097_SET_TRANSFORM_CONSTANT_LOAD) {
            u32 v; memcpy(&v, src, 4);
            rsx_process_method(state, method, __builtin_bswap32(v));   /* the load slot */
            i = 1;
        } else if (method < NV4097_SET_TRANSFORM_CONSTANT) {
            return 0;
        }
        static int dbg = -1; if (dbg < 0) dbg = getenv("TCONST_DBG") || getenv("SEQ_DBG") ? 1 : 0;
        if (!dbg) {
            const u32 lanes = RSX_MAX_VERTEX_CONSTANTS * 4;
            if (state->transform_constant_load >= RSX_MAX_VERTEX_CONSTANTS || i == count) return 1;
            const u32 at = state->transform_constant_load * 4 + (method + i * 4 - NV4097_SET_TRANSFORM_CONSTANT) / 4;
            if (at >= lanes) return 1;
            const u32 n = count - i < lanes - at ? count - i : lanes - at;
            u8* const to = (u8*)&state->vertex_constants[0][0] + at * 4;
            for (u32 k = 0; k < n; k++) {
                u32 v; memcpy(&v, src + (i + k) * 4, 4); v = __builtin_bswap32(v); memcpy(to + k * 4, &v, 4);
            }
            const u32 lo = at / 4, hi = (at + n - 1) / 4;
            if (!state->vertex_constants_dirty || lo < state->vertex_constants_lo) state->vertex_constants_lo = lo;
            if (!state->vertex_constants_dirty || hi > state->vertex_constants_hi) state->vertex_constants_hi = hi;
            state->vertex_constants_dirty = 1;
            return 1;
        }
        for (; i < count; i++) {
            u32 v; memcpy(&v, src + i * 4, 4);
            rsx_vp_const_word(state, (method + i * 4 - NV4097_SET_TRANSFORM_CONSTANT) / 4, __builtin_bswap32(v));
        }
        return 1;
    }
    return 0;
}

/* NV4097_INLINE_ARRAY words that a command hands over together. The handler in rsx_process_method stores each word most
 * significant byte first, which is how guest memory holds it: one copy. The same effect as `count` calls of
 * rsx_process_method(state, NV4097_INLINE_ARRAY, word). */
int rsx_inline_array_run(rsx_state* state, const u8* src, u32 count)
{
    if (s_run_count && NV4097_INLINE_ARRAY != s_run_method) index_run_end(state);
    const u32 room = (u32)(sizeof s_inline - s_inline_n) & ~3u;
    const u32 n = count * 4u < room ? count * 4u : room;
    memcpy(s_inline + s_inline_n, src, n);
    s_inline_n += n;
    return 1;
}

static inline u32 fifo_word(const u8* p) { u32 v; memcpy(&v, p, 4); return __builtin_bswap32(v); }

/* METHOD_TABLE=0: every method through the handlers of rsx_process_method_slow, as before. On: most methods of a frame
 * only store their word in the state and mark a group as changed, and each of them was asked some sixty questions on
 * the way to its handler; here the method number finds the field. kind 1: the word; 2: the word as 0 or 1; 4: its low
 * and high half to two fields; 3 and 5: nothing, with the handlers' result (-1: no handler, 0). 0: the handlers.
 * METHOD_TABLE=check compares every entry with its handler when the first method comes: [MTABLE] in the log. The table is
 * off while methods are traced or logged (RSX_TRACE, VDATA_DBG, LOAD_DBG, RTT_DUMP).
 * From another contributor's patch 0131 (their steps 0017 and 0021). */
typedef struct { u16 off, off2, dirty; u8 kind; } rsx_mt;
static rsx_mt s_mt[0x800];
static int s_mt_on = -1;
static __attribute__((noinline)) int rsx_process_method_slow(rsx_state* state, u32 method, u32 data);     /* one copy: it is long */
static void rsx_method_table(void);
#define MT_(m, k, f, f2, d) do { _Static_assert(sizeof(((rsx_state*)0)->f) == 4 && sizeof(((rsx_state*)0)->f2) == 4, "a 32-bit field"); \
    s_mt[(m) >> 2] = (rsx_mt){ (u16)(offsetof(rsx_state, f) >> 2), (u16)(offsetof(rsx_state, f2) >> 2), (u16)(d), k }; } while (0)
#define MTD(d) (offsetof(rsx_state, d) >> 2)
_Static_assert(sizeof(rsx_state) / 4 < 0x10000, "a field's word offset fits 16 bits");
static inline int rsx_method_table_on(void) { if (__builtin_expect(s_mt_on < 0, 0)) rsx_method_table(); return s_mt_on; }
static inline __attribute__((always_inline)) int rsx_method_quick_(rsx_state* state, u32 method, u32 data, int* result)     /* with the table on */
{
    const rsx_mt e = s_mt[(method >> 2) & 0x7FFu];
    if (!e.kind || method >= 0x2000u) return 0;
    if (s_run_count) index_run_end(state);                    /* none of them is a draw word */
    u8* const w = (u8*)state;
    *result = 0;
    if (e.kind == 1) memcpy(w + e.off * 4u, &data, 4);
    else if (e.kind == 2) { const u32 v = data ? 1u : 0u; memcpy(w + e.off * 4u, &v, 4); }
    else if (e.kind == 4) { const u32 lo = data & 0xFFFFu, hi = data >> 16; memcpy(w + e.off * 4u, &lo, 4); memcpy(w + e.off2 * 4u, &hi, 4); }
    else { if (e.kind == 3) *result = -1; return 1; }
    if (e.dirty) { const u32 one = 1u; memcpy(w + e.dirty * 4u, &one, 4); }
    return 1;
}
static inline __attribute__((always_inline)) int rsx_method_quick(rsx_state* state, u32 method, u32 data, int* result)
{
    return rsx_method_table_on() > 0 && rsx_method_quick_(state, method, data, result);
}
static u32 rsx_method_table_check(void)      /* METHOD_TABLE=check; also from the tests. Returns the entries that differ */
{
    static const u32 v[] = { 0u, 1u, 0x12345678u, 0xFFFFFFFFu, 0x80000000u, 0x00010000u };
    rsx_state* a = (rsx_state*)calloc(2, sizeof *a); u32 n = 0, bad = 0;
    if (!a) return ~0u;
    for (u32 m = 0x200; m < 0x2000; m += 4) {
        if (!s_mt[m >> 2].kind) continue;
        n++;
        for (u32 f = 0; f < 2; f++) for (u32 i = 0; i < sizeof v / sizeof v[0]; i++) {
            int ra = 7, rb = 7;
            memset(a, f ? 0xA5 : 0, 2 * sizeof *a);
            ra = rsx_process_method_slow(&a[0], m, v[i]);
            if (!rsx_method_quick_(&a[1], m, v[i], &rb) || ra != rb || memcmp(&a[0], &a[1], sizeof *a)) {
                bad++; fprintf(stderr, "[MTABLE] method %04X data %08X differs%c", m, v[i], 10); f = 2; break; }
        }
    }
    fprintf(stderr, "[MTABLE] %u methods compared with their handlers, %u differ%c", n, bad, 10);
    free(a);
    return n ? bad : ~0u;
}
static void rsx_method_table_fill(void)
{
#define MT1(m, f, d) MT_(m, 1, f, f, d)
#define MT2(m, f, d) MT_(m, 2, f, f, d)
    memset(s_mt, 0, sizeof s_mt);
    MT_(NV4097_SET_VIEWPORT_HORIZONTAL, 4, viewport_x, viewport_w, MTD(viewport_dirty));
    MT_(NV4097_SET_VIEWPORT_VERTICAL, 4, viewport_y, viewport_h, MTD(viewport_dirty));
    MT_(NV4097_SET_SCISSOR_HORIZONTAL, 4, scissor_x, scissor_w, 0);
    MT_(NV4097_SET_SCISSOR_VERTICAL, 4, scissor_y, scissor_h, 0);
    for (u32 i = 0; i < 4; i++) {
        MT1(0x0A20 + i * 4, viewport_offset[0], 0); s_mt[(0x0A20 + i * 4) >> 2].off += (u16)i;
        MT1(0x0A30 + i * 4, viewport_scale[0], 0);  s_mt[(0x0A30 + i * 4) >> 2].off += (u16)i;
    }
    for (u32 i = 0; i < RSX_MAX_VERTEX_ATTRIBS * 4u; i++) { MT1(0x1C00 + i * 4, vertex_data4f[0][0], 0); s_mt[(0x1C00 + i * 4) >> 2].off += (u16)i; }
    MT1(0x1FC0, frequency_divider_op, 0);
    MT1(NV4097_SET_TRANSFORM_CONSTANT_LOAD, transform_constant_load, 0);
    MT1(NV4097_SET_COLOR_MASK, color_mask, MTD(color_mask_dirty));
    MT2(NV4097_SET_ALPHA_TEST_ENABLE, alpha_test_enable, MTD(alpha_dirty));
    MT1(NV4097_SET_ALPHA_FUNC, alpha_func, MTD(alpha_dirty));
    MT1(NV4097_SET_ALPHA_REF, alpha_ref, MTD(alpha_dirty));
    MT1(NV4097_SET_COLOR_CLEAR_VALUE, color_clear_value, 0);
    MT1(NV4097_SET_ZSTENCIL_CLEAR_VALUE, zstencil_clear_value, 0);
    MT2(NV4097_SET_BLEND_ENABLE, blend_enable, MTD(blend_dirty));
    MT1(NV4097_SET_BLEND_FUNC_SFACTOR, blend_sfactor, MTD(blend_dirty));
    MT1(NV4097_SET_BLEND_FUNC_DFACTOR, blend_dfactor, MTD(blend_dirty));
    MT1(NV4097_SET_BLEND_EQUATION, blend_equation, MTD(blend_dirty));
    MT2(NV4097_SET_DEPTH_TEST_ENABLE, depth_test_enable, MTD(depth_dirty));
    MT1(NV4097_SET_ZMIN_MAX_CONTROL, zmin_max_control, MTD(depth_dirty));
    MT1(NV4097_SET_DEPTH_FUNC, depth_func, MTD(depth_dirty));
    MT2(NV4097_SET_DEPTH_MASK, depth_mask, MTD(depth_dirty));
    MT2(NV4097_SET_STENCIL_TEST_ENABLE, stencil_test_enable, MTD(stencil_dirty));
    MT1(NV4097_SET_STENCIL_FUNC, stencil_func, MTD(stencil_dirty));
    MT1(NV4097_SET_STENCIL_FUNC_REF, stencil_ref, MTD(stencil_dirty));
    MT1(NV4097_SET_STENCIL_FUNC_MASK, stencil_mask, MTD(stencil_dirty));
    MT1(NV4097_SET_STENCIL_OP_FAIL, stencil_op_fail, MTD(stencil_dirty));
    MT1(NV4097_SET_STENCIL_OP_ZFAIL, stencil_op_zfail, MTD(stencil_dirty));
    MT1(NV4097_SET_STENCIL_OP_ZPASS, stencil_op_zpass, MTD(stencil_dirty));
    MT1(NV4097_SET_STENCIL_MASK, stencil_write_mask, MTD(stencil_dirty));
    MT2(NV4097_SET_TWO_SIDED_STENCIL_TEST_ENABLE, two_sided_stencil, MTD(stencil_dirty));
    MT1(NV4097_SET_BACK_STENCIL_MASK, back_stencil_write_mask, MTD(stencil_dirty));
    MT1(NV4097_SET_BACK_STENCIL_FUNC, back_stencil_func, MTD(stencil_dirty));
    MT1(NV4097_SET_BACK_STENCIL_FUNC_REF, back_stencil_ref, MTD(stencil_dirty));
    MT1(NV4097_SET_BACK_STENCIL_FUNC_MASK, back_stencil_mask, MTD(stencil_dirty));
    MT1(NV4097_SET_BACK_STENCIL_OP_FAIL, back_stencil_op_fail, MTD(stencil_dirty));
    MT1(NV4097_SET_BACK_STENCIL_OP_ZFAIL, back_stencil_op_zfail, MTD(stencil_dirty));
    MT1(NV4097_SET_BACK_STENCIL_OP_ZPASS, back_stencil_op_zpass, MTD(stencil_dirty));
    MT1(0x0A68, poly_offset_fill, 0); MT1(0x0A78, poly_offset_scale, 0); MT1(0x0A7C, poly_offset_bias, 0);
    MT2(NV4097_SET_CULL_FACE_ENABLE, cull_face_enable, 0);
    MT1(NV4097_SET_CULL_FACE, cull_face, 0); MT1(NV4097_SET_FRONT_FACE, front_face, 0);
    MT1(NV4097_SET_VERTEX_ATTRIB_OUTPUT_MASK, vertex_attrib_output_mask, 0);
    MT1(NV4097_SET_VERTEX_ATTRIB_INPUT_MASK, vertex_attrib_input_mask, 0);
    MT1(NV4097_SET_TRANSFORM_BRANCH_BITS, transform_branch_bits, 0);
    MT1(0x1FEC, shader_packer, 0);
    MT1(NV4097_SET_SHADER_CONTROL, shader_control, MTD(shader_dirty));
    MT1(NV4097_SET_INDEX_ARRAY_ADDRESS, index_array_offset, 0);
    MT1(NV4097_SET_INDEX_ARRAY_DMA, index_array_dma, 0);
    s_mt[NV4097_INVALIDATE_L2 >> 2].kind = 5;
    s_mt[0x1714 >> 2].kind = s_mt[0x1EF8 >> 2].kind = 3;
    for (u32 m = 0x0B40; m < 0x0B60; m += 4) s_mt[m >> 2].kind = 3;
#undef MT1
#undef MT2
}
static void rsx_method_table(void)
{
    const char* e = getenv("METHOD_TABLE");
    const int on = !(e && *e == '0') && !getenv("RSX_TRACE") && !getenv("VDATA_DBG") && !getenv("LOAD_DBG") && !getenv("RTT_DUMP");
    if (on) {
        rsx_method_table_fill();
        if (e && *e == 'c') rsx_method_table_check();
    }
    s_mt_on = on;                                             /* last: the table is whole before anyone reads it */
}
/* For the tests: the two switches of this file that are read once. -1 leaves one as it is. method_table 1 turns the table
 * on and returns the entries that differ from their handlers; 2 turns it on without that comparison. */
u32 rsx_commands_switches(int method_table, int tex_same)
{
    u32 bad = 0;
    if (tex_same >= 0) s_tex_same_word = tex_same;
    if (method_table > 0) { rsx_method_table_fill(); if (method_table == 1) bad = rsx_method_table_check(); s_mt_on = 1; }
    else if (method_table == 0) { s_mt_on = 0; memset(s_mt, 0, sizeof s_mt); }
    return bad;
}

/* FIFO_FAST: the ordinary part of a command list, from header to header.
 *
 * NCAA Football 14 sends about 67,000 headers a frame, and the walker (gcm_rsx_process_fifo_unlocked) asks each of them
 * some thirty questions about flips, jumps, labels, reports and diagnostics. Here only what is certain to be ordinary is
 * taken: a run of methods on subchannel 0 or 1 that lies whole inside `words`, from method 0x200 up (below are references,
 * semaphores, reports' DMA and flip markers), and that does not touch GET_REPORT (0x1800) or the back-end label writes
 * (0x1D6C to 0x1D74). Anything else ends the walk: zero words, jumps, calls, returns. The walker takes that word as it
 * always did. The methods have the effects they have there, in the same order.
 * Returns the words walked; *headers: how many headers, *last: the word index of the last one. */
u32 rsx_fifo_fast(rsx_state* state, const u8* src, u32 words, u32 ahead, u32* headers, u32* last)
{
    u32 at = 0, n = 0, prev = 0;
    const int table = rsx_method_table_on() > 0;             /* asked once: it does not change */
    while (at < words) {
        const u32 w = fifo_word(src + at * 4u);
        const u32 method = w & 0x1FFCu, count = (w >> 18) & 0x7FFu;
        if ((w & 0xA000C003u) || method < 0x200u || !count || count >= words - at) break;      /* also: subchannels 2-7 */
        const int ni = (w & 0x40000000u) != 0;
        const u32 end = ni ? method + 4u : method + count * 4u;
        if (end > 0x2000u || (method <= 0x1800u && end > 0x1800u) || (method <= 0x1D74u && end > 0x1D6Cu)) break;
        const u8* d = src + at * 4u + 4u;
        __builtin_prefetch(d + ahead);           /* another core has just written the list */
        prev = at; at += 1u + count; n++;
        if (!ni) {
            if (s_run_count) index_run_end(state);              /* as rsx_process_vp_run, which every such run went through */
            if (method >= 0x1A00u && end <= 0x1A00u + RSX_MAX_TEXTURES * 0x20u) {
                for (u32 m = method; m < end; m += 4u, d += 4) process_texture_method(state, m, fifo_word(d));
                continue;
            }
            if ((method >= 0x1740u && end <= 0x1740u + RSX_MAX_VERTEX_ATTRIBS * 4u) ||
                (method >= 0x1680u && end <= 0x1680u + RSX_MAX_VERTEX_ATTRIBS * 4u)) {
                for (u32 m = method; m < end; m += 4u, d += 4) process_vertex_attrib_method(state, m, fifo_word(d));
                continue;
            }
            if (method >= 0x0B40u && end <= 0x0B60u) continue;   /* no handler */
            if (((method >= NV4097_SET_TRANSFORM_PROGRAM && end <= NV4097_SET_TRANSFORM_PROGRAM + 32u * 4u) ||
                 (method >= NV4097_SET_TRANSFORM_CONSTANT_LOAD &&
                  end <= NV4097_SET_TRANSFORM_CONSTANT + NV4097_SET_TRANSFORM_CONSTANT_DWORDS * 4u)) &&
                rsx_process_vp_run(state, method, d, count)) continue;
            if (method == NV4097_INLINE_ARRAY && count == 1u && rsx_inline_array_run(state, d, 1u)) continue;
            for (u32 m = method; m < end; m += 4u, d += 4) { const u32 v = fifo_word(d); int r; if (!(table && rsx_method_quick_(state, m, v, &r))) rsx_process_method_slow(state, m, v); }
        } else {
            if (method == NV4097_INLINE_ARRAY && rsx_inline_array_run(state, d, count)) continue;
            for (u32 i = 0; i < count; i++, d += 4) { const u32 v = fifo_word(d); int r; if (!(table && rsx_method_quick_(state, method, v, &r))) rsx_process_method_slow(state, method, v); }
        }
    }
    *headers = n; *last = prev;
    return at;
}

int rsx_process_method(rsx_state* state, u32 method, u32 data)
{
    int r;
    if (rsx_method_quick(state, method, data, &r)) return r;
    return rsx_process_method_slow(state, method, data);
}

static __attribute__((noinline)) int rsx_process_method_slow(rsx_state* state, u32 method, u32 data)
{
    if (s_run_count && method != s_run_method) index_run_end(state);
    /* Methods without a handler that this title sends hundreds of thousands of times a second: they went through every
     * test below to the final return -1. */
    switch (method) {
    case 0x1714: case 0x1EF8:
    case 0x0B40: case 0x0B44: case 0x0B48: case 0x0B4C: case 0x0B50: case 0x0B54: case 0x0B58: case 0x0B5C:
        { static int tr = -1; if (tr < 0) tr = getenv("RSX_TRACE") ? 1 : 0; if (!tr) return -1; }
        break;
    default: break;
    }
    /* RSX_TRACE=<N>: trace the first N methods (bare "1" keeps the old 250).
     * The fixed 250 was spent entirely on boot-time setup, so the methods around
     * the first real draw -- exactly the ones worth seeing -- were never traced. */
    { static int _rt=-1; if(_rt<0){ const char* e=getenv("RSX_TRACE");
        _rt = e ? (atoi(e) > 1 ? atoi(e) : 250) : 0; }
      if(_rt){ static int _m=0; if(PS3_LOG_FIRST(_m, _rt)) fprintf(stderr,"[rsxm] method=0x%04X data=0x%08X\n", method, data); } }
    /* With METHOD_TABLE: what the table cannot do and every draw sends goes straight to its handler. No test between
     * here and there is about these five, but each was asked all of them on the way. */
    if (s_mt_on > 0) switch (method) {
    case NV4097_SET_BEGIN_END: goto do_begin_end;
    case NV4097_DRAW_INDEX_ARRAY: goto do_index_array;
    case NV4097_DRAW_ARRAYS: goto do_draw_arrays;
    case NV4097_SET_SHADER_PROGRAM: goto do_shader_program;
    case NV4097_SET_TRANSFORM_PROGRAM_START: goto do_program_start;
    default: break;
    }
    /* Vertex-program constants and microcode are most of a frame's method
     * stream (God of War HD: about 140k constant vec4s and 70k microcode
     * headers a second), and their handlers sat behind every check below.
     * None of those checks matches these methods, so they go first. */
    if (method == NV4097_SET_TRANSFORM_PROGRAM_LOAD) {
        /* Vertex program load slot — instruction index (each = 16 bytes).
         * Following NV4097_SET_TRANSFORM_PROGRAM words fill from here. */
        state->transform_program_load = data;
        state->vp_ucode_write = data * 16;
        state->shader_dirty = 1;
        return 0;
    }
    /* NV4097_SET_TRANSFORM_PROGRAM[0..31] — a run of 32-bit vertex-program
     * microcode words appended at the current write cursor. Capture them so the
     * backend can decompile the real VP (4 words = one NV40 instruction). */
    if (method >= NV4097_SET_TRANSFORM_PROGRAM &&
        method <  NV4097_SET_TRANSFORM_PROGRAM + 32 * 4) {
        rsx_vp_ucode_word(state, data);
        return 0;
    }
    /* Then textures and vertex formats, most of the rest: nothing before their usual place below is about them. */
    if (method >= 0x1A00 && method < 0x1A00 + RSX_MAX_TEXTURES * 0x20)
        return process_texture_method(state, method, data);
    if ((method >= 0x1740 && method < 0x1740 + RSX_MAX_VERTEX_ATTRIBS * 4) ||
        (method >= 0x1680 && method < 0x1680 + RSX_MAX_VERTEX_ATTRIBS * 4))
        return process_vertex_attrib_method(state, method, data);
    if (method == NV4097_SET_TRANSFORM_CONSTANT_LOAD) {
        { static int _n=0, _e=-1; if (_e < 0) _e = getenv("LOAD_DBG") ? 1 : 0; if (_e && PS3_LOG_FIRST(_n, 200))
            fprintf(stderr, "[LOAD] transform_constant_load = %u\n", data); }
        state->transform_constant_load = data;
        return 0;
    }
    /* NV4097_SET_TRANSFORM_CONSTANT[0..31] — up to 32 dwords (8 vec4s) per
     * command, 0x1F00..0x1F7C. Each register slot writes to a lane of one
     * vertex constant vec4: vec_index = LOAD + (reg_offset/4), lane = reg_offset%4.
     * The data arrives as a host-endian u32; reinterpret the bits as float
     * because the game's intent is "these 32 bits are a float". The hardware
     * does NOT auto-advance LOAD between commands — games re-issue
     * SET_TRANSFORM_CONSTANT_LOAD before each block. */
    if (method >= NV4097_SET_TRANSFORM_CONSTANT &&
        method <  NV4097_SET_TRANSFORM_CONSTANT + NV4097_SET_TRANSFORM_CONSTANT_DWORDS * 4) {
        rsx_vp_const_word(state, (method - NV4097_SET_TRANSFORM_CONSTANT) / 4, data);
        return 0;
    }
    /* Back-end write label / semaphore (cellGcmSetWriteBackEndLabel): the RSX
     * writes a value to a report/label the CPU polls for CPU<->RSX sync (double
     * buffering). Real hardware DOES this; without it the game's frame-fence
     * loop (func_0006E6E0 polling label 0x41 @ 0x03000410) spins forever and
     * never reaches render. NV4097_SET_SEMAPHORE_OFFSET(0x1D6C)=offset (index*0x10
     * into the GCM label window @0x03000000); NV4097_BACK_END_WRITE_SEMAPHORE_
     * RELEASE(0x1D70)=value. Also NV406E semaphore release (0x0010 offset/0x0014
     * value) for the sub-channel path. */
    /* NV4097_SET_FREQUENCY_DIVIDER_OPERATION: per-attribute modulo/divide mask
     * for the frequency divisor (instancing). Captured for read_vp_vertex. */
    if (method == 0x00001FC0) { state->frequency_divider_op = data; return 0; }

    /* NV4097_SET_CONTEXT_DMA_SEMAPHORE (0x01A4) picks where the semaphore
     * offset points. CELL_GCM_CONTEXT_DMA_MEMORY_HOST_BUFFER (0xFEED0001) is
     * main memory by IO offset: Edge-style SPU geometry jobs release ring
     * segments that way, and their producer polls that very word -- written
     * into the label window instead, the read index never moved and every
     * job spun until the DMA repeat limiter killed it. */
    /* NV4097_SET_CONTEXT_DMA_NOTIFIES (0x0180) / NV4097_NOTIFY (0x0104): write
     * {timestamp, 0} to notify slot (ctx & 7) ^ 7 in IO page 0xF1, for the
     * CELL_GCM_CONTEXT_DMA_NOTIFY_MAIN_n objects (cellGcmGetNotifyDataAddress). */
    { static u32 s_notify_ctx = 0;
      if (method == 0x0180) s_notify_ctx = data;
      if (method == 0x0104) {
          if ((s_notify_ctx & ~7u) == (0x6660420Fu & ~7u)) {
              extern void vm_write32(uint32_t a, uint32_t v);
              extern u32 gcm_io_offset_to_ea(u32 io);
              extern unsigned long long ps3_ms_now(void);
              u32 ea = gcm_io_offset_to_ea(0x0F100000u + ((s_notify_ctx & 7u) ^ 7u) * 0x40u);
              { static int n = 0; if (n++ < 4)   /* TEMP */
                  fprintf(stderr, "[RSX] NOTIFY slot %u -> ea 0x%08X\n", (s_notify_ctx & 7u) ^ 7u, ea); }
              if (ea) {
                  unsigned long long ts = ps3_ms_now() * 1000000ull;
                  vm_write32(ea, (u32)(ts >> 32)); vm_write32(ea + 4, (u32)ts);
                  vm_write32(ea + 8, 0); vm_write32(ea + 12, 0);
              }
          }
          return 0;
      } }
    { static u32 s_sem_off = 0, s_sem_ctx = 0;
      if (method == 0x01A4) {
          if (data != s_sem_ctx) { static int _l = 0; if (_l++ < 8)
              fprintf(stderr, "[RSX] semaphore context dma = 0x%08X\n", data); }
          s_sem_ctx = data;
      }
      if (method == 0x1D6C) { s_sem_off = data; return 0; }
      if ((method == 0x1D70 || method == 0x1D74) && s_sem_ctx == 0xFEED0001u) {
        extern void vm_write32(uint32_t a, uint32_t v);
        extern u32 gcm_io_offset_to_ea(u32 io);
        u32 ea = gcm_io_offset_to_ea(s_sem_off);
        u32 val = method == 0x1D74 ? data
                : (data & 0xff00ff00u) | ((data >> 16) & 0xffu) | ((data & 0xffu) << 16);
        if (ea) vm_write32(ea, val);
        return 0;
      }
      if (method == 0x1D70) {
        extern void vm_write32(uint32_t a, uint32_t v);
        /* The RSX back-end semaphore write swaps bytes 0<->2 of the value (hw
         * quirk); libgcm's cellGcmSetWriteBackEndLabel PRE-swaps to compensate
         * (SDK gcm_implementation_sub.h: "// swap byte 0 and 2"). Writing the
         * FIFO value verbatim left the label byte-swapped, so gcmutil's
         * cellGcmUtilFinish poll (label 255 == sLabelVal, starts at 1) compared
         * 0x00010000 != 1 and spun forever (gcm/cube sample hang after init).
         * Apply the same swap the hardware does so the pre-swap cancels out. */
        u32 val = (data & 0xff00ff00u) | ((data >> 16) & 0xffu) | ((data & 0xffu) << 16);
        vm_write32(VM_HLE_INJECT_BASE + (s_sem_off & 0x00FFFFFFu), val);
        rsx_label_wake(VM_HLE_INJECT_BASE + (s_sem_off & 0x00FFFFFFu));
        { static u32 seen[64]; static int ns = 0; int k = 0;   /* TEMP: distinct release offsets */
          for (; k < ns; k++) if (seen[k] == s_sem_off) break;
          if (k == ns && ns < 64) { seen[ns++] = s_sem_off;
              fprintf(stderr, "[RSX] first back-end release @off 0x%X val 0x%08X\n", s_sem_off, val); } }
        { static int _l=0; if(PS3_LOG_FIRST(_l, 8)) fprintf(stderr,"[RSX] label write @0x%08X = 0x%08X (sync fence, raw 0x%08X)\n", VM_HLE_INJECT_BASE+(s_sem_off&0xFFFFFF), val, data); }
        return 0;
      }
      if (method == 0x1D74) {
        extern void vm_write32(uint32_t a, uint32_t v);
        vm_write32(VM_HLE_INJECT_BASE + (s_sem_off & 0x00FFFFFFu), data);
        return 0;
      } }
    if ((method >= 0x200 && method <= 0x23C) ||
        (method >= 0x280 && method <= 0x28C))
        return process_surface_method(state, method, data);

    /* Texture methods: 0x1A00..0x1A00 + 16*0x20 - 1 */
    if (method >= 0x1A00 && method < 0x1A00 + RSX_MAX_TEXTURES * 0x20)
        return process_texture_method(state, method, data);

    /* Texture CONTROL3: 0x1840..0x187C */
    if (method >= NV4097_SET_TEXTURE_CONTROL3 &&
        method < NV4097_SET_TEXTURE_CONTROL3 + RSX_MAX_TEXTURES * 4)
        return process_texture_control3(state, method, data);

    /* Vertex texture units: 0x0900..0x097C */
    if (method >= NV4097_SET_VERTEX_TEXTURE_OFFSET &&
        method < NV4097_SET_VERTEX_TEXTURE_OFFSET + RSX_MAX_VERTEX_TEXTURES * 0x20)
        return process_vertex_texture_method(state, method, data);

    /* Vertex attribute FORMAT: 0x1740..0x177C */
    if (method >= 0x1740 && method < 0x1740 + RSX_MAX_VERTEX_ATTRIBS * 4)
        return process_vertex_attrib_method(state, method, data);

    /* Vertex attribute OFFSET: 0x1680..0x16BC */
    if (method >= 0x1680 && method < 0x1680 + RSX_MAX_VERTEX_ATTRIBS * 4)
        return process_vertex_attrib_method(state, method, data);

    /* Viewport */
    /* Viewport transform: window = ndc*scale + offset. The z lane is the
     * GL->[0,1] depth remap (offset.z=0.5/scale.z=0.5); without honoring it,
     * GL-convention projections (SDK gcm samples) get their near-camera
     * geometry clipped by D3D's 0<=z<=w rule (gcm/cube: missing polygons). */
    if (method >= 0x0A20 && method < 0x0A30) {
        u32 f = data; float v; memcpy(&v, &f, 4);
        state->viewport_offset[(method - 0x0A20) >> 2] = v;
        return 0;
    }
    if (method >= 0x0A30 && method < 0x0A40) {
        u32 f = data; float v; memcpy(&v, &f, 4);
        state->viewport_scale[(method - 0x0A30) >> 2] = v;
        return 0;
    }

    if (method == NV4097_SET_VIEWPORT_HORIZONTAL) {
        state->viewport_x = data & 0xFFFF;
        state->viewport_w = (data >> 16) & 0xFFFF;
        state->viewport_dirty = 1;
        return 0;
    }
    if (method == NV4097_SET_VIEWPORT_VERTICAL) {
        state->viewport_y = data & 0xFFFF;
        state->viewport_h = (data >> 16) & 0xFFFF;
        state->viewport_dirty = 1;
        return 0;
    }

    /* Color mask */
    if (method == NV4097_SET_COLOR_MASK) {
        state->color_mask = data;
        state->color_mask_dirty = 1;
        return 0;
    }

    /* Alpha test */
    if (method == NV4097_SET_ALPHA_TEST_ENABLE) {
        state->alpha_test_enable = data ? 1 : 0;
        state->alpha_dirty = 1;
        return 0;
    }
    if (method == NV4097_SET_ALPHA_FUNC) {
        state->alpha_func = data;
        state->alpha_dirty = 1;
        return 0;
    }
    if (method == NV4097_SET_ALPHA_REF) {
        state->alpha_ref = data;
        state->alpha_dirty = 1;
        return 0;
    }

    /* Clear */
    if (method == NV4097_SET_COLOR_CLEAR_VALUE) {
        state->color_clear_value = data;
        return 0;
    }
    if (method == NV4097_SET_ZSTENCIL_CLEAR_VALUE) {
        state->zstencil_clear_value = data;
        return 0;
    }
    if (method == NV4097_CLEAR_SURFACE) {
        { static int _c=0; int _first = PS3_LOG_FIRST(_c, 12); if (_first) fprintf(stderr, "[RSX] CLEAR_SURFACE mask=0x%X color=0x%08X\n", data, state->color_clear_value);
          /* Each distinct mask once more, however late: a depth-only clear
           * first shows up long after the boot screens used up the 12. */
          static u32 seen[16]; static int ns = 0; int k = 0;
          while (k < ns && seen[k] != data) k++;
          if (k == ns && ns < 16) { seen[ns++] = data;
              if (!_first) fprintf(stderr, "[RSX] CLEAR_SURFACE new mask=0x%X color=0x%08X\n",
                                   data, state->color_clear_value); } }
        if (s_backend && s_backend->clear) {
            float depth = (float)(state->zstencil_clear_value >> 8) / (float)0xFFFFFF;
            u8 stencil = state->zstencil_clear_value & 0xFF;
            s_backend->clear(s_backend->userdata, data,
                           state->color_clear_value, depth, stencil);
        }
        return 0;
    }

    /* Blend */
    if (method == NV4097_SET_BLEND_ENABLE) {
        state->blend_enable = data ? 1 : 0;
        state->blend_dirty = 1;
        return 0;
    }
    if (method == NV4097_SET_BLEND_FUNC_SFACTOR) {
        state->blend_sfactor = data;
        state->blend_dirty = 1;
        return 0;
    }
    if (method == NV4097_SET_BLEND_FUNC_DFACTOR) {
        state->blend_dfactor = data;
        state->blend_dirty = 1;
        return 0;
    }
    if (method == NV4097_SET_BLEND_EQUATION) {
        state->blend_equation = data;
        state->blend_dirty = 1;
        return 0;
    }

    /* Depth */
    if (method == NV4097_SET_DEPTH_TEST_ENABLE) {
        state->depth_test_enable = data ? 1 : 0;
        state->depth_dirty = 1;
        return 0;
    }
    if (method == NV4097_SET_ZMIN_MAX_CONTROL) {
        state->zmin_max_control = data;
        state->depth_dirty = 1;
        return 0;
    }
    if (method == NV4097_SET_DEPTH_FUNC) {
        state->depth_func = data;
        state->depth_dirty = 1;
        return 0;
    }
    if (method == NV4097_SET_DEPTH_MASK) {
        state->depth_mask = data ? 1 : 0;
        state->depth_dirty = 1;
        return 0;
    }

    /* Stencil */
    if (method == NV4097_SET_STENCIL_TEST_ENABLE) {
        state->stencil_test_enable = data ? 1 : 0;
        state->stencil_dirty = 1;
        return 0;
    }
    if (method == NV4097_SET_STENCIL_FUNC) {
        state->stencil_func = data;
        state->stencil_dirty = 1;
        return 0;
    }
    if (method == NV4097_SET_STENCIL_FUNC_REF) {
        state->stencil_ref = data;
        state->stencil_dirty = 1;
        return 0;
    }
    if (method == NV4097_SET_STENCIL_FUNC_MASK) {
        state->stencil_mask = data;
        state->stencil_dirty = 1;
        return 0;
    }
    if (method == NV4097_SET_STENCIL_OP_FAIL) {
        state->stencil_op_fail = data;
        state->stencil_dirty = 1;
        return 0;
    }
    if (method == NV4097_SET_STENCIL_OP_ZFAIL) {
        state->stencil_op_zfail = data;
        state->stencil_dirty = 1;
        return 0;
    }
    if (method == NV4097_SET_STENCIL_OP_ZPASS) {
        state->stencil_op_zpass = data;
        state->stencil_dirty = 1;
        return 0;
    }
    if (method == NV4097_SET_STENCIL_MASK) {
        state->stencil_write_mask = data;
        state->stencil_dirty = 1;
        return 0;
    }
    if (method == NV4097_SET_TWO_SIDED_STENCIL_TEST_ENABLE) {
        state->two_sided_stencil = data ? 1 : 0;
        state->stencil_dirty = 1;
        return 0;
    }
    if (method >= NV4097_SET_BACK_STENCIL_MASK && method <= NV4097_SET_BACK_STENCIL_OP_ZPASS) {
        u32* const back[] = {
            &state->back_stencil_write_mask, &state->back_stencil_func,
            &state->back_stencil_ref, &state->back_stencil_mask,
            &state->back_stencil_op_fail, &state->back_stencil_op_zfail,
            &state->back_stencil_op_zpass,
        };
        *back[(method - NV4097_SET_BACK_STENCIL_MASK) / 4] = data;
        state->stencil_dirty = 1;
        return 0;
    }

    /* Polygon offset (SET_POLY_OFFSET_FILL_ENABLE, _SCALE_FACTOR, _BIAS): the
     * D3D12 backend applies it to depth-only (shadow map) pipelines. */
    if (method == 0x0A68) { state->poly_offset_fill = data;  return 0; }
    if (method == 0x0A78) { state->poly_offset_scale = data; return 0; }
    if (method == 0x0A7C) { state->poly_offset_bias = data;  return 0; }

    /* Culling */
    if (method == NV4097_SET_CULL_FACE_ENABLE) {
        state->cull_face_enable = data ? 1 : 0;
        return 0;
    }
    if (method == NV4097_SET_CULL_FACE) {
        state->cull_face = data;
        return 0;
    }
    if (method == NV4097_SET_FRONT_FACE) {
        state->front_face = data;
        return 0;
    }

    /* Shader programs */
    if (method == NV4097_SET_SHADER_PROGRAM) { do_shader_program:;
        /*
         * Fragment program address register:
         *   [1:0]  location (0 = local, 1 = main)
         *   [31:2] offset (4-byte aligned)
         */
        state->shader_program = data; state->shader_program_sets++;
        state->fragment_program_addr = data & ~0x3u;
        state->shader_dirty = 1;
        return 0;
    }

    if (method == NV4097_SET_TRANSFORM_PROGRAM_START) { do_program_start:;
        if (state->transform_program_start != data) state->vp_dirty = 1;
        state->transform_program_start = data;
        state->shader_dirty = 1;
        return 0;
    }

    if (method == NV4097_SET_VERTEX_ATTRIB_OUTPUT_MASK) {
        state->vertex_attrib_output_mask = data;
        return 0;
    }
    /* NV4097_SET_VERTEX_DATA4F_M (0x1C00): the constant/"current" value for each
     * vertex attribute, 16 attributes x 4 floats. The hardware feeds this to
     * every vertex when the attribute's ARRAY is disabled -- it is not zero.
     *
     * Rubber Ducky leaves attribute 3 (diffuse colour) disabled and sets it here
     * instead; its duck shader computes (lighting * col0) * texture + spec, so a
     * zero col0 multiplies the texture away and the ducks rendered as a dim grey
     * specular term only -- present in the framebuffer, invisible on screen.
     * SET_VERTEX_DATA2F/4UB/2S/4S are the other encodings of the same register
     * file; add them if a title needs them. */
    if (method >= 0x1C00u && method < 0x1C00u + RSX_MAX_VERTEX_ATTRIBS * 16u) {
        u32 idx  = (method - 0x1C00u) >> 4;         /* attribute */
        u32 lane = ((method - 0x1C00u) >> 2) & 3;   /* x/y/z/w   */
        float f; memcpy(&f, &data, 4);
        state->vertex_data4f[idx][lane] = f;
        { static int _d = -1; if (_d < 0) _d = getenv("VDATA_DBG") ? 1 : 0;
          static int _n = 0;
          if (_d && _n < 400) { _n++;
            fprintf(stderr, "[VDATA4F] attr=%u lane=%u = %.4f%c", idx, lane, f, 10); } }
        return 0;
    }


    /* Registers that sit right after the 32-dword constant window. Taken as
     * constants c(load+8..15) they overwrite whatever was uploaded there. */
    if (method == NV4097_SET_VERTEX_ATTRIB_INPUT_MASK) {
        state->vertex_attrib_input_mask = data;
        return 0;
    }
    if (method == NV4097_SET_TRANSFORM_BRANCH_BITS) {
        state->transform_branch_bits = data;
        return 0;
    }
    if (method == NV4097_INVALIDATE_L2) {
        /* Post-transform/L2 cache invalidate: the host keeps no such cache,
         * nothing to drop. */
        return 0;
    }


    /* NV4097_INLINE_ARRAY: vertex data inside the command stream. Collect it
     * (as big-endian bytes, the layout rsx_fetch_attrib decodes) until
     * BEGIN_END(0), which draws it. It was dropped entirely before: NCAA 14
     * draws its menu UI this way, so the tiles' texture stayed empty. */
    if (method == NV4097_INLINE_ARRAY) {
        if (s_inline_n + 4 <= sizeof s_inline) {
            s_inline[s_inline_n++] = (u8)(data >> 24); s_inline[s_inline_n++] = (u8)(data >> 16);
            s_inline[s_inline_n++] = (u8)(data >> 8);  s_inline[s_inline_n++] = (u8)data;
        }
        return 0;
    }

    /* Draw */
do_begin_end:
    if (method == NV4097_SET_BEGIN_END && data == 0 && s_inline_n) {
        /* End of an inline-array batch: enabled attributes are interleaved in
         * index order, each taking its host size (RPCS3's layout: s1/sf/s32k 2
         * bytes per component, f 4, ub/ub256 always 4 bytes, cmp 4). */
        u32 stride = 0;
        for (int i = 0; i < RSX_MAX_VERTEX_ATTRIBS && i < 16; i++) {
            const rsx_vertex_attrib* a = &state->vertex_attribs[i];
            state->inline_attr_off[i] = stride;
            if (!a->size) continue;
            u32 sz;
            switch (a->type) {
            case 1: case 3: case 5: sz = 2u * a->size; break;   /* S1, SF, S32K */
            case 4: case 7: case 6: sz = 4u; break;              /* UB, UB256, CMP */
            default: sz = 4u * a->size; break;                   /* F */
            }
            stride += sz;
        }
        const u32 nverts = stride ? s_inline_n / stride : 0;
        { static int _n = 0, _all = -1; if (_all < 0) _all = getenv("INLINE_DBG") ? 1 : 0;
          if (PS3_LOG_FIRST(_n, 12) || _all)
            fprintf(stderr, "[RSX] INLINE_ARRAY prim=%u bytes=%u stride=%u -> %u verts (fp=0x%X surf=0x%X)\n",
                    state->primitive_type, s_inline_n, stride, nverts, state->shader_program,
                    state->surface_color_offset[0]); }
        if (nverts && s_backend && s_backend->draw_arrays) {
            state->inline_buf = s_inline;
            state->inline_stride = stride;
            state->inline_active = 1;
            s_backend->draw_arrays(s_backend->userdata, state->primitive_type, 0, nverts);
            state->inline_active = 0;
        }
        s_inline_n = 0;
        state->in_begin_end = 0;
        return 0;
    }
    if (method == NV4097_SET_BEGIN_END) {
        if (data != 0) {
            s_inline_n = 0;
            state->primitive_type = data;
            state->in_begin_end = 1;
            state->begin_epoch++;

            /* Flush dirty state to backend before drawing */
            if (s_backend) {
                if (state->surface_dirty && s_backend->set_render_target)
                    s_backend->set_render_target(s_backend->userdata, state);
                if (state->viewport_dirty && s_backend->set_viewport)
                    s_backend->set_viewport(s_backend->userdata, state);
                if (state->blend_dirty && s_backend->set_blend)
                    s_backend->set_blend(s_backend->userdata, state);
                if ((state->depth_dirty || state->stencil_dirty) && s_backend->set_depth_stencil)
                    s_backend->set_depth_stencil(s_backend->userdata, state);
                if (state->color_mask_dirty && s_backend->set_color_mask)
                    s_backend->set_color_mask(s_backend->userdata, state);
                if (state->alpha_dirty && s_backend->set_alpha_test)
                    s_backend->set_alpha_test(s_backend->userdata, state);
                if (state->shader_dirty && s_backend->set_shader)
                    s_backend->set_shader(s_backend->userdata, state);
                if (state->vertex_dirty && s_backend->set_vertex_attribs)
                    s_backend->set_vertex_attribs(s_backend->userdata, state);

                /* Bind dirty textures */
                if (state->texture_dirty && s_backend->bind_texture) {
                    for (u32 i = 0; i < RSX_MAX_TEXTURES; i++) {
                        if (state->textures[i].dirty) {
                            s_backend->bind_texture(s_backend->userdata, i, &state->textures[i]);
                            state->textures[i].dirty = 0;
                        }
                    }
                }

                state->surface_dirty = 0;
                state->viewport_dirty = 0;
                state->blend_dirty = 0;
                state->depth_dirty = 0;
                state->stencil_dirty = 0;
                state->color_mask_dirty = 0;
                state->alpha_dirty = 0;
                state->shader_dirty = 0;
                state->vertex_dirty = 0;
                state->texture_dirty = 0;
            }
        } else {
            state->in_begin_end = 0;
        }
        return 0;
    }

    if (method == NV4097_DRAW_ARRAYS) { do_draw_arrays:;
        u32 first = data & 0xFFFFFF;
        u32 count = ((data >> 24) & 0xFF) + 1;
        { static int _d=0; if (PS3_LOG_FIRST(_d, 32)) fprintf(stderr, "[RSX] DRAW_ARRAYS prim=%u first=%u count=%u\n", state->primitive_type, first, count); }
        { static int _sq=0, _e=-1; if (_e < 0) _e = getenv("SEQ_DBG") ? 1 : 0; if (_e && PS3_LOG_FIRST(_sq, 500))
            fprintf(stderr, "[SEQ] DRAW surf0=0x%X c256.x=%.4f c257.y=%.4f\n",
                    state->surface_color_offset[0], state->vertex_constants[256][0],
                    state->vertex_constants[257][1]); }
        /* MVPDBG: dump every non-zero vertex-constant slot the FIRST time a
         * G-buffer draw (surf0=0xCC0000) is dispatched -- the true MVP the GPU
         * will use, read live (no snapshot/parity indirection). */
        static int s_mvp = -1; if (s_mvp < 0) s_mvp = getenv("MVPDBG") ? 1 : 0;
        if (s_mvp && state->surface_color_offset[0] == 0xCC0000) {
            static int _once = 0;
            if (!_once) { _once = 1;
                for (int s = 0; s < RSX_MAX_VERTEX_CONSTANTS; s++) {
                    float* v = state->vertex_constants[s];
                    if (v[0]||v[1]||v[2]||v[3])
                        fprintf(stderr, "[MVP] c[%3d] = %10.4f %10.4f %10.4f %10.4f\n",
                                s, v[0], v[1], v[2], v[3]);
                }
            }
        }
        if (state->primitive_type == RSX_PRIMITIVE_QUADS) { index_run_add(state, method, first, count); return 0; }
        ps3_ms("rsx:draw_arrays");
        if (s_backend && s_backend->draw_arrays)
            s_backend->draw_arrays(s_backend->userdata, state->primitive_type, first, count);
        return 0;
    }

    if (method == 0x1FECu) {   /* NV4097_SET_SHADER_PACKER: sRGB framebuffer writes */
        state->shader_packer = data;
        return 0;
    }
    if (method == NV4097_SET_SHADER_CONTROL) {
        { static int _sc=0; if (PS3_LOG_FIRST(_sc, 12) && getenv("RTT_DUMP"))
            fprintf(stderr, "[RSXSC] shader_control=0x%X\n", data); }
        state->shader_control = data;
        state->shader_dirty = 1;
        return 0;
    }
    if (method == NV4097_SET_INDEX_ARRAY_ADDRESS) {
        state->index_array_offset = data;
        return 0;
    }
    if (method == NV4097_SET_INDEX_ARRAY_DMA) {
        state->index_array_dma = data;
        return 0;
    }
    if (method == NV4097_DRAW_INDEX_ARRAY) { do_index_array:;
        /* [23:0] first index, [31:24] count-1 (same packing as DRAW_ARRAYS). */
        u32 first = data & 0xFFFFFF;
        u32 count = ((data >> 24) & 0xFF) + 1;
        { static int _d=0; if (PS3_LOG_FIRST(_d, 8)) fprintf(stderr, "[RSX] DRAW_INDEX_ARRAY prim=%u first=%u count=%u idxoff=0x%X dma=0x%X\n", state->primitive_type, first, count, state->index_array_offset, state->index_array_dma); }
        index_run_add(state, method, first, count);
        return 0;
    }

    /* Scissor */
    if (method == NV4097_SET_SCISSOR_HORIZONTAL) {
        state->scissor_x = data & 0xFFFF;
        state->scissor_w = (data >> 16) & 0xFFFF;
        return 0;
    }
    if (method == NV4097_SET_SCISSOR_VERTICAL) {
        state->scissor_y = data & 0xFFFF;
        state->scissor_h = (data >> 16) & 0xFFFF;
        return 0;
    }

    /* NV406E_SET_REFERENCE (0x0050): the title writes a reference value it then
     * spins on (cellGcmFinish / cellGcmSetWaitLabel). Record the latest so the
     * GCM control register can report completion back to the guest and unblock
     * the spin. Class 0 (software) method, no subchannel state needed here. */
    if (method == 0x0050) {
        g_rsx_last_reference = data;
        return 0;
    }

    /* GCM_FLIP_HEAD (0xE920/0xE924): immediate display flip from the FIFO.
     * The draw engine handles the actual present; suppress the unknown log. */
    if (method == 0xE920 || method == 0xE924) return 0;

    /* Unrecognized method -- log in debug builds */
#ifndef NDEBUG
    static int s_unknown_count = 0;
    if (s_unknown_count < 50) {
        printf("[RSX] unknown method 0x%04X = 0x%08X\n", method, data);
        s_unknown_count++;
    }
#endif

    return -1;
}

/* ---------------------------------------------------------------------------
 * Command buffer parsing
 * -----------------------------------------------------------------------*/

int rsx_process_command_buffer(rsx_state* state, const u32* buf, u32 size)
{
    int methods_processed = 0;
    u32 pos = 0;
    u32 count = size / 4; /* size in dwords */

    { static int _c=0; if (count && PS3_LOG_FIRST(_c, 16)) fprintf(stderr, "[RSX] process_cmd_buffer words=%u first_hdr=0x%08X\n", count, buf[0]); }
    while (pos < count) {
        u32 header = buf[pos++];
        u32 type = (header >> 29) & 0x7;

        if (type == 0 || type == 2) {
            /* Increasing or non-increasing method */
            u32 method = (header >> 2) & 0x7FF;
            method <<= 2; /* method addresses are dword-aligned */
            u32 num_data = (header >> 18) & 0x7FF;
            int increasing = (type == 0);

            for (u32 i = 0; i < num_data && pos < count; i++) {
                u32 data = buf[pos++];
                u32 m = increasing ? (method + i * 4) : method;
                rsx_process_method(state, m, data);
                methods_processed++;
            }
        } else if (type == 1) {
            /* Jump — change command buffer read position */
            /* In recomp context, this is handled by the caller */
            break;
        } else {
            /* Unknown type, skip */
            break;
        }
    }

    return methods_processed;
}
