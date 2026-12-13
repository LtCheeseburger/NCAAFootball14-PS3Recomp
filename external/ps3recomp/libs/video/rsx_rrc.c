/* RPCS3 RSX frame capture writer (.rrc, format version 6).
 *
 * RSX_CAP_RRC=1 makes an F12 / RSX_CAP_KEY_AT whole-frame capture also write
 * <frame dir>/capture.rrc, which RPCS3 replays with `rpcs3 --rsx-capture`. The
 * replay runs only the RSX commands, so RPCS3 renders exactly the frame this
 * runtime rendered, and the two can be compared draw by draw (RenderDoc on
 * the replay, rsxcap here: tools/rpcs3ref).
 *
 * The layout is RPCS3's frame_capture_data as utils::serial writes it
 * (rpcs3/Emu/RSX/Capture/rsx_replay.h, Utils/rsx_serde.hpp): maps of tile
 * states, memory blocks, memory data and display buffer states, the replay
 * commands, then the initial transform program and method registers. What is
 * recorded follows rpcs3/Emu/RSX/Capture/rsx_capture.cpp: every FIFO method
 * word as a one-word command (multi-word ranges as a counted header plus
 * header-less words), and at each draw end copies of the memory the draw
 * reads -- fragment program, textures, index and vertex ranges -- so the
 * replay sees the values this frame saw even where the guest rewrote them
 * later in the frame.
 *
 * Differences from RPCS3's own captures:
 *  - Memory inside a render target that an earlier draw of the frame wrote is
 *    not captured: the replay renders it itself, and guest memory here never
 *    holds GPU-rendered pixels.
 *  - A linear A8R8G8B8 or W16Z16Y16X16 texture level that a render target of an
 *    earlier frame holds is captured from that target (rsx_d3d12_rrc_rt_bytes),
 *    not from guest memory, which never received those pixels. RSX_RRC_RT=0
 *    captures guest memory as before.
 *  - The vertex constants live when the frame starts are uploaded by a
 *    synthetic preamble; RPCS3's captures leave them out.
 *  - Tile and zcull state are not recorded (all unbound). */
#include "rsx_commands.h"
#include "rsx_texture_layout.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern u8* vm_base;
extern u32 gcm_io_offset_to_ea(u32 io);
extern u32 gcm_local_offset_to_ea(u32 off);
extern int gcm_display_buffer_info(u32 index, u32* w, u32* h, u32* pitch, u32* offset);
extern u32 rsx_fp_program_size(const u8* ucode, u32 max_bytes);
#ifdef _WIN32
extern int rsx_d3d12_rrc_rt_bytes(u32 off, u32 base_fmt, u32 w, u32 h, u32 pitch, u8* dst, u32 size);
#else
static int rsx_d3d12_rrc_rt_bytes(u32 off, u32 base_fmt, u32 w, u32 h, u32 pitch, u8* dst, u32 size)
{ (void)off; (void)base_fmt; (void)w; (void)h; (void)pitch; (void)dst; (void)size; return 0; }
#endif

#define REG(off) s_regs[((off) & 0xFFFCu) >> 2]
#define NOP_HEADER 0x40u          /* NV4097_NO_OPERATION (register index), count 0 */
#define TP_WORDS (544u * 4u)

static u32 s_regs[0x10000 / 4];
static u8  s_written[0x10000 / 4 / 8];   /* registers the title has set */
static int s_enabled = -1;
static int s_active;

typedef struct { u32 hdr, val, nmem, mem0; u64 tile, disp; } cmd_t;
typedef struct { u8* p; u32 size; u64 hash, id; } data_t;
typedef struct { u32 offset, location; u64 data_id, id; } block_t;

static cmd_t* s_cmds;   static u32 s_ncmd, s_capcmd;
static u64* s_mem;      static u32 s_nmem, s_capmem;
static data_t* s_data;  static u32 s_ndata, s_capdata;
static block_t* s_blk;  static u32 s_nblk, s_capblk;
static u64 s_indexer;
static u64 s_tile_id, s_disp_id;
static u8  s_disp_state[8 * 16 + 4];
static u32 s_regs0[0x10000 / 4];
static u8  s_written0[sizeof s_written];
static u32 s_tp0[TP_WORDS];
static u32 s_pending_args;           /* header-less words still owed to a counted header */

/* Draw clause, between SET_BEGIN_END(prim) and SET_BEGIN_END(0). */
static u32 s_ranges[2048][2]; static u32 s_nranges; static int s_indexed;
/* Render targets written so far this frame (local memory). */
static u32 s_rt[128][2]; static u32 s_nrt;

int rsx_rrc_enabled(void)
{
    if (s_enabled < 0) { const char* e = getenv("RSX_CAP_RRC"); s_enabled = e && e[0] == '1'; }
    return s_enabled;
}
int rsx_rrc_active(void) { return s_active; }

#define GROW(arr, n, cap) do { if ((n) >= (cap)) { (cap) = (cap) ? (cap) * 2 : 4096; \
    (arr) = realloc((arr), sizeof(*(arr)) * (cap)); } } while (0)

static void push_cmd(u32 hdr, u32 val)
{
    GROW(s_cmds, s_ncmd, s_capcmd);
    cmd_t* c = &s_cmds[s_ncmd++];
    c->hdr = hdr; c->val = val; c->nmem = 0; c->mem0 = s_nmem; c->tile = 0; c->disp = 0;
}

static u64 fnv64(const u8* p, u32 n)
{
    u64 h = 0xcbf29ce484222325ull;
    for (u32 i = 0; i < n; i++) { h ^= p[i]; h *= 0x100000001b3ull; }
    return h ^ n;
}

/* Copy `size` bytes at RSX `offset` in `location` (0 local, 1 main/IO).
 * Main memory is translated per 1 MB IO page. */
static int read_guest(u32 offset, u32 location, u32 size, u8* dst)
{
    if (!vm_base) return 0;
    while (size) {
        u32 ea, run;
        if (location == 0) { ea = gcm_local_offset_to_ea(offset); run = size; }
        else { ea = gcm_io_offset_to_ea(offset); run = 0x100000u - (offset & 0xFFFFFu); if (run > size) run = size; }
        if (!ea) return 0;
        memcpy(dst, vm_base + ea, run);
        dst += run; offset += run; size -= run;
    }
    return 1;
}

static int in_rendered_rt(u32 offset, u32 location, u32 size)
{
    if (location != 0) return 0;
    for (u32 i = 0; i < s_nrt; i++)
        if (offset < s_rt[i][0] + s_rt[i][1] && s_rt[i][0] < offset + size) return 1;
    return 0;
}

typedef struct { u32 fmt, w, h, mips, pitch; } tex_desc_t;   /* linear texture whose levels may be targets */

static u32 s_rt_fills;
typedef struct { u32 off, w, h, fmt, len; u8* p; } rtfill_t;
static rtfill_t s_fill[256]; static u32 s_nfill;
static void fill_from_targets(u32 offset, u32 size, const tex_desc_t* t, u8* buf)
{
    static int on = -1; if (on < 0) { const char* e = getenv("RSX_RRC_RT"); on = !(e && e[0] == '0'); }
    if (!on) return;
    rsx_tex_level lv[RSX_MAX_TEXTURE_LEVELS];
    const u32 n = rsx_texture_mip_chain(t->fmt, t->w, t->h, t->mips, t->pitch, lv);
    const u32 bpp = (t->fmt & 0x9Fu) == 0x9Au ? 8u : 4u;
    for (u32 k = 0; k < n; k++) {
        if (lv[k].offset >= size) break;
        const u32 lo = offset + lv[k].offset;
        u32 len = t->pitch * (lv[k].h - 1) + lv[k].w * bpp;
        if (len > size - lv[k].offset) len = size - lv[k].offset;
        /* One GPU readback per level per capture: thousands of draws bind the same few. */
        rtfill_t* f = NULL;
        for (u32 i = 0; i < s_nfill; i++)
            if (s_fill[i].off == lo && s_fill[i].w == lv[k].w && s_fill[i].h == lv[k].h &&
                s_fill[i].fmt == t->fmt && s_fill[i].len == len) { f = &s_fill[i]; break; }
        if (!f && s_nfill < 256) {
            f = &s_fill[s_nfill++];
            *f = (rtfill_t){ lo, lv[k].w, lv[k].h, t->fmt, len, NULL };
            u8* tmp = malloc(len);
            if (tmp) {
                memcpy(tmp, buf + lv[k].offset, len);
                if (rsx_d3d12_rrc_rt_bytes(lo, t->fmt & 0x9Fu, lv[k].w, lv[k].h, t->pitch, tmp, len)) {
                    f->p = tmp;
                    if (s_rt_fills++ < 64)
                        fprintf(stderr, "[RRC] level %u of 0x%08X (%ux%u fmt 0x%02X) from its render target\n",
                                k, offset, lv[k].w, lv[k].h, t->fmt);
                } else free(tmp);
            }
        }
        if (f && f->p) memcpy(buf + lv[k].offset, f->p, len);
        else if (k) break;
    }
}

/* Attach a copy of guest memory to the last recorded command. */
static void attach_block_tex(u32 offset, u32 location, u32 size, const tex_desc_t* tex)
{
    if (!s_ncmd || !size || size > (64u << 20)) return;
    if (in_rendered_rt(offset, location, size)) return;
    u8* buf = malloc(size);
    if (!buf || !read_guest(offset, location, size, buf)) { free(buf); return; }
    if (tex && location == 0) fill_from_targets(offset, size, tex, buf);
    const u64 h = fnv64(buf, size);
    u64 data_id = 0;
    for (u32 i = s_ndata; i-- > 0;)
        if (s_data[i].hash == h && s_data[i].size == size && !memcmp(s_data[i].p, buf, size)) { data_id = s_data[i].id; break; }
    if (data_id) free(buf);
    else { GROW(s_data, s_ndata, s_capdata); data_id = ++s_indexer;
           s_data[s_ndata++] = (data_t){ buf, size, h, data_id }; }
    u64 blk_id = 0;
    for (u32 i = s_nblk; i-- > 0;)
        if (s_blk[i].offset == offset && s_blk[i].location == location && s_blk[i].data_id == data_id) { blk_id = s_blk[i].id; break; }
    if (!blk_id) { GROW(s_blk, s_nblk, s_capblk); blk_id = ++s_indexer;
                   s_blk[s_nblk++] = (block_t){ offset, location, data_id, blk_id }; }
    cmd_t* c = &s_cmds[s_ncmd - 1];
    const u64* m = s_mem + c->mem0;
    for (u32 i = 0; i < c->nmem; i++) if (m[i] == blk_id) return;
    GROW(s_mem, s_nmem, s_capmem);
    s_mem[s_nmem++] = blk_id; c->nmem++;
    c->tile = s_tile_id; c->disp = s_disp_id;
}

static void attach_block(u32 offset, u32 location, u32 size) { attach_block_tex(offset, location, size, NULL); }

static u32 vertex_type_size(u32 type, u32 size)
{
    switch (type) {
    case 1: case 3: case 5: return 2 * size;   /* S1, SF, S32K */
    case 2: return 4 * size;                   /* F */
    case 4: case 7: return size;               /* UB, UB256 */
    case 6: return 4;                          /* CMP: one packed word */
    default: return 4 * size;
    }
}

static u32 texture_bytes(u32 fmt_reg, u32 rect, u32 control3)
{
    const u32 tf = (fmt_reg >> 8) & 0xFFu, cube = (fmt_reg >> 2) & 1u, dim = (fmt_reg >> 4) & 0xFu;
    const u32 mips = (fmt_reg >> 16) & 0xFFFFu, w = rect >> 16, h = rect & 0xFFFFu;
    const u32 pitch = control3 & 0xFFFFFu, depth = control3 >> 20;
    if (!w || !h) return 0;
    if (cube) return rsx_texture_cube_face_stride(tf, w, h, mips, pitch) * 6u;
    rsx_tex_level lv[RSX_MAX_TEXTURE_LEVELS];
    const u32 n = rsx_texture_mip_chain(tf, w, h, mips, pitch, lv);
    if (!n) return 0;
    u32 bytes = lv[n - 1].offset + lv[n - 1].tl.face_bytes;
    if (dim == 3 && depth > 1) bytes *= depth;
    return bytes;
}

static void capture_texture(u32 base, u32 control3)
{
    if (!(REG(base + 0x0C) >> 31)) return;                 /* CONTROL0 enable */
    const u32 fmt = REG(base + 0x04);
    const u32 loc = (fmt & 3u) - 1u;
    if (loc > 1) return;
    const u32 tf = (fmt >> 8) & 0xFFu, bf = tf & 0x9Fu, rect = REG(base + 0x18);
    const tex_desc_t t = { tf, rect >> 16, rect & 0xFFFFu, (fmt >> 16) & 0xFFFFu, control3 & 0xFFFFFu };
    const int rt_like = (tf & 0x20u) && !((fmt >> 2) & 1u) && ((fmt >> 4) & 0xFu) == 2 &&
                        (bf == 0x85u || bf == 0x9Au) && t.pitch;
    attach_block_tex(REG(base), loc, texture_bytes(fmt, rect, control3), rt_like ? &t : NULL);
}

static u32 be_index(const u8* p, int u16) { return u16 ? (u32)(p[0] << 8 | p[1]) : (u32)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }

static void capture_draw_memory(void)
{
    /* Fragment program: SET_SHADER_PROGRAM = offset | location (1 local, 2 main). */
    { const u32 v = REG(0x08E4), loc = (v & 3u) - 1u, off = v & ~3u;
      if (loc <= 1) {
          static u8 tmp[0x10000];
          if (read_guest(off, loc, 0x200, tmp)) {      /* size scan needs the program itself */
              u32 sz = rsx_fp_program_size(tmp, 0x200);
              if (!sz || sz >= 0x200) { read_guest(off, loc, sizeof tmp, tmp); sz = rsx_fp_program_size(tmp, sizeof tmp); }
              if (sz && sz <= sizeof tmp) attach_block(off, loc, sz);
          } } }
    for (u32 u = 0; u < 16; u++) capture_texture(0x1A00 + u * 0x20, REG(0x1840 + u * 4));
    for (u32 u = 0; u < 4; u++)  capture_texture(0x0900 + u * 0x20, REG(0x0900 + u * 0x20 + 0x10));

    const u32 mask = REG(0x1FF0), vbase = REG(0x1738), ibase = REG(0x173C);
    u32 lo = 0, hi = 0; int have_range = !s_indexed;
    if (s_indexed) {
        const u32 iaddr = REG(0x181C), dma = REG(0x1820);
        const u32 iloc = dma & 0xFu; const int u16 = ((dma >> 4) & 0xFu) == 1;
        const u32 tsz = u16 ? 2u : 4u;
        const int restart = REG(0x1DAC) & 1u; const u32 rindex = REG(0x1DB0);
        lo = 0xFFFFFFFFu;
        for (u32 r = 0; r < s_nranges; r++) {
            const u32 first = s_ranges[r][0], count = s_ranges[r][1];
            const u32 off = (iaddr & ~(tsz - 1)) + first * tsz, bytes = count * tsz;
            attach_block(off, iloc, bytes);
            u8* buf = malloc(bytes);
            if (buf && read_guest(off, iloc, bytes, buf))
                for (u32 k = 0; k < count; k++) {
                    u32 ix = be_index(buf + k * tsz, u16);
                    if (restart && ix == rindex) continue;
                    ix = (ix + ibase) & 0xFFFFFu;
                    if (ix < lo) lo = ix;
                    if (ix > hi) hi = ix;
                }
            free(buf);
        }
        have_range = lo <= hi;
    }
    for (u32 i = 0; i < 16 && have_range; i++) {
        if (!(mask & (1u << i))) continue;
        const u32 f = REG(0x1740 + i * 4), type = f & 0xFu, size = (f >> 4) & 0xFu, stride = (f >> 8) & 0xFFu;
        if (!size) continue;
        const u32 o = REG(0x1680 + i * 4), loc = o >> 31;
        const u32 base = (vbase + (o & 0x7FFFFFFFu)) & 0x0FFFFFFFu;
        const u32 vsz = vertex_type_size(type, size);
        if (s_indexed)
            attach_block(base + lo * stride, loc, stride * (hi - lo + 1) + vsz);
        else
            for (u32 r = 0; r < s_nranges; r++)
                attach_block(base + s_ranges[r][0] * stride, loc,
                             (s_ranges[r][1] - 1) * stride + vsz);
    }
}

static void note_render_targets(const rsx_state* st)
{
    const u32 target = REG(0x0220);
    static const u8 masks[0x20] = { [1] = 1, [2] = 2, [0x13] = 3, [0x17] = 7, [0x1F] = 15 };
    const u32 m = target < 0x20 ? masks[target] : 0;
    const u32 h = st->surface_clip_y + st->surface_clip_h;
    u32 cand[5][2]; u32 n = 0;
    for (u32 i = 0; i < 4; i++)
        if ((m >> i) & 1u) { cand[n][0] = st->surface_color_offset[i]; cand[n][1] = st->surface_color_pitch[i] * h; n++; }
    if (st->surface_zeta_pitch) { cand[n][0] = st->surface_zeta_offset; cand[n][1] = st->surface_zeta_pitch * h; n++; }
    for (u32 c = 0; c < n; c++) {
        if (!cand[c][1]) continue;
        u32 j = 0;
        for (; j < s_nrt; j++) if (s_rt[j][0] == cand[c][0]) { if (cand[c][1] > s_rt[j][1]) s_rt[j][1] = cand[c][1]; break; }
        if (j == s_nrt && s_nrt < 128) { s_rt[s_nrt][0] = cand[c][0]; s_rt[s_nrt][1] = cand[c][1]; s_nrt++; }
    }
}

static int in_range_method(u32 reg, u32* range_end)
{
    static const u32 r[3][2] = { { 0xA400u, 0x700u * 4 }, { 0x0B80u, 32u * 4 }, { 0x1F00u, 32u * 4 } };
    for (int i = 0; i < 3; i++)
        if (reg >= r[i][0] && reg < r[i][0] + r[i][1]) { *range_end = r[i][0] + r[i][1]; return 1; }
    return 0;
}

/* One FIFO method word. `reg` is the method's byte offset including the
 * subchannel (header & 0xFFFC, plus 4*i for an incrementing block). */
void rsx_rrc_word(u32 reg, u32 value, int non_increment, u32 i, u32 count, const rsx_state* st)
{
    reg &= 0xFFFCu;
    REG(reg) = value;
    s_written[reg >> 5] |= (u8)(1u << ((reg >> 2) & 7u));
    if (!s_active) return;
    /* NV406E reference / semaphores: not replayable (RPCS3 skips them too). */
    if (reg == 0x0050u || reg == 0x0064u || reg == 0x0068u || reg == 0x006Cu) return;

    if (s_pending_args) { push_cmd(0, value); s_pending_args--; }
    else {
        u32 end;
        if (in_range_method(reg, &end)) {
            u32 n = count - i;
            if (!non_increment && n > (end - reg) / 4) n = (end - reg) / 4;
            push_cmd((non_increment ? 0x40000000u : 0) | reg | (n << 18), value);
            s_pending_args = n - 1;
        } else {
            push_cmd(reg | (1u << 18), value);
        }
    }

    switch (reg) {
    case 0x1808:                                         /* SET_BEGIN_END */
        if (value) { s_nranges = 0; s_indexed = 0; note_render_targets(st); }
        else capture_draw_memory();
        break;
    case 0x1814: case 0x1824:                            /* DRAW_ARRAYS / DRAW_INDEX_ARRAY */
        if (s_nranges < 2048) { s_ranges[s_nranges][0] = value & 0xFFFFFFu; s_ranges[s_nranges][1] = (value >> 24) + 1; s_nranges++; }
        s_indexed = reg == 0x1824;
        break;
    case 0xC40C: {                                       /* NV3089_IMAGE_IN: blit source */
        const u32 size = REG(0xC400), fmt = REG(0xC404);
        const u32 in_w = size & 0xFFFFu, in_h = size >> 16, pitch = fmt & 0xFFFFu;
        const u32 bpp = REG(0xC300) == 7u ? 2u : 4u;    /* SET_COLOR_FORMAT R5G6B5 */
        const u32 x = (value & 0xFFFFu) >> 4, y = (value >> 16) >> 4;
        if (in_w && in_h)
            attach_block(REG(0xC408) + x * bpp + y * pitch, REG(0xC184) & 0xFu, pitch * (in_h - 1) + in_w * bpp);
        break; }
    case 0x2328: {                                       /* NV0039_BUFFER_NOTIFY: copy source */
        const u32 pitch = REG(0x2314), len = REG(0x231C), lines = REG(0x2320);
        if (len && lines)
            attach_block(REG(0x230C), REG(0x2184) & 0xFu, pitch * (lines - 1) + len);
        break; }
    }
}

void rsx_rrc_start(const rsx_state* st)
{
    if (!rsx_rrc_enabled() || s_active) return;
    s_ncmd = s_nmem = s_nblk = 0;
    for (u32 i = 0; i < s_ndata; i++) free(s_data[i].p);
    s_ndata = 0; s_indexer = 0x1234; s_pending_args = 0; s_nrt = 0; s_nranges = 0; s_rt_fills = 0;
    for (u32 i = 0; i < s_nfill; i++) free(s_fill[i].p);
    s_nfill = 0;
    memcpy(s_regs0, s_regs, sizeof s_regs);
    memcpy(s_written0, s_written, sizeof s_written);
    memset(s_tp0, 0, sizeof s_tp0);
    memcpy(s_tp0, st->vp_ucode, sizeof s_tp0 < sizeof st->vp_ucode ? sizeof s_tp0 : sizeof st->vp_ucode);

    memset(s_disp_state, 0, sizeof s_disp_state);
    u32 nd = 0;
    for (u32 i = 0; i < 8; i++) {
        u32 w, h, p, o;
        if (!gcm_display_buffer_info(i, &w, &h, &p, &o)) break;
        u32* b = (u32*)(s_disp_state + i * 16); b[0] = w; b[1] = h; b[2] = p; b[3] = o; nd++;
    }
    memcpy(s_disp_state + 8 * 16, &nd, 4);
    s_disp_id = ++s_indexer; s_tile_id = ++s_indexer;

    push_cmd(NOP_HEADER, 0);
    s_cmds[0].tile = s_tile_id; s_cmds[0].disp = s_disp_id;

    /* Preamble: the vertex constants live now, 8 at a time, then the load
     * slot back where it was. */
    const u32 nconst = RSX_MAX_VERTEX_CONSTANTS < 468 ? RSX_MAX_VERTEX_CONSTANTS : 468;
    for (u32 slot = 0; slot < nconst; slot += 8) {
        push_cmd(0x1EFCu | (1u << 18), slot);
        const u32 n = (nconst - slot < 8 ? nconst - slot : 8) * 4;
        for (u32 k = 0; k < n; k++) {
            u32 bits; memcpy(&bits, &st->vertex_constants[slot + k / 4][k % 4], 4);
            push_cmd(k ? 0 : (0x1F00u | (n << 18)), bits);
        }
    }
    push_cmd(0x1EFCu | (1u << 18), REG(0x1EFC));
    s_active = 1;
    fprintf(stderr, "[RRC] recording\n");
}

static void wvle(FILE* f, u64 v)
{
    do { u8 c = v & 0x7F; v >>= 7; if (v) c |= 0x80; fputc(c, f); } while (v);
}
static void w32(FILE* f, u32 v) { fwrite(&v, 4, 1, f); }
static void w64(FILE* f, u64 v) { fwrite(&v, 8, 1, f); }

int rsx_rrc_finish(const char* path)
{
    if (!s_active) return 0;
    s_active = 0;
    FILE* f = fopen(path, "wb");
    if (!f) { fprintf(stderr, "[RRC] cannot write %s\n", path); return 0; }
    w32(f, 0x00435252u); w32(f, 6); w32(f, 1);
    static const u8 zero_tiles[15 * 16 + 8 * 24];
    wvle(f, 1); fwrite(zero_tiles, sizeof zero_tiles, 1, f); w64(f, s_tile_id);
    wvle(f, s_nblk);
    for (u32 i = 0; i < s_nblk; i++) { w32(f, s_blk[i].offset); w32(f, s_blk[i].location); w64(f, s_blk[i].data_id); w64(f, s_blk[i].id); }
    wvle(f, s_ndata);
    u64 bytes = 0;
    for (u32 i = 0; i < s_ndata; i++) { wvle(f, s_data[i].size); fwrite(s_data[i].p, s_data[i].size, 1, f); w64(f, s_data[i].id); bytes += s_data[i].size; }
    wvle(f, 1); fwrite(s_disp_state, sizeof s_disp_state, 1, f); w64(f, s_disp_id);
    wvle(f, s_ncmd);
    for (u32 i = 0; i < s_ncmd; i++) {
        const cmd_t* c = &s_cmds[i];
        w32(f, c->hdr); w32(f, c->val); wvle(f, c->nmem);
        for (u32 k = 0; k < c->nmem; k++) w64(f, s_mem[c->mem0 + k]);
        w64(f, c->tile); w64(f, c->disp);
    }
    fwrite(s_tp0, sizeof s_tp0, 1, f);
    fwrite(s_regs0, sizeof s_regs0, 1, f);
    fclose(f);
    /* <path>.written: which registers the title had set when recording began.
     * The rest still hold their reset values on hardware; tools/rpcs3ref/rrc.py
     * fills them from an RPCS3 capture before replay. */
    { char wp[400]; snprintf(wp, sizeof wp, "%s.written", path);
      FILE* g = fopen(wp, "wb");
      if (g) { fwrite(s_written0, sizeof s_written0, 1, g); fclose(g); } }
    fprintf(stderr, "[RRC] %s: %u commands, %u blocks, %u data (%.1f MB)\n",
            path, s_ncmd, s_nblk, s_ndata, bytes / 1048576.0);
    return 1;
}
