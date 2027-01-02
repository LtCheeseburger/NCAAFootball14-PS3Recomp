/* rsx_d3d12_texearly.h: a new texture is read at its draw, not when the batch is drawn. Part of rsx_d3d12_backend.c.
 *
 * On a PS3 the label behind a draw is written once the draw is finished, and the title may then put something else where the draw's
 * texture was. Here the label is written when the FIFO gets to it, while the draw waits for the rest of its batch, and its texture was
 * read only then. NCAA 14 paints its field once, while a match loads, from logos that share memory with what is loaded next: now and
 * then a logo was noise, for the whole match.
 *
 * So the bytes of a texture that is new, or that changed lately, are copied when the draw is recorded, as its vertices are, and
 * vp_upload_tex_slot reads the copy. One that stayed as it is for a few batches is only compared, as before. Only art, block-compressed
 * or swizzled: titles write text and numbers into linear textures during a frame, and those have to be read late.
 *
 * RSX_TEX_EARLY=0: every texture is read when the batch is drawn. RSX_TEX_EARLY_LOG=1: says when a copy was needed, and how many were made.
 * RSX_TEX_EARLY_TEST=<ms>: waits that long before a batch is drawn that paints a surface of 1024x2048, which makes the fault happen. */
#define TE_MAX   1024u
#define TE_BYTES (512ull << 20)
#define TE_KEEP  (16ull << 20)           /* stays committed from batch to batch */
#define TE_PROVEN 4u                     /* batches in a row without a change */
typedef struct { u32 off, w, h, fmt, pitch, mips, bytes; const u8* at; } TexEarly;
static TexEarly s_te[TE_MAX]; static u32 s_te_n, s_te_batch = 1; static u8* s_te_mem; static u64 s_te_used, s_te_have;
static struct { u32 off, w, h, fmt, batch; } s_te_last[16];
static struct { u64 copies, bytes, same, needed; u32 batches; } s_te_sum;
static int te_on(void)  { static int v = -1; if (v < 0) { const char* e = getenv("RSX_TEX_EARLY"); v = !(e && *e == '0'); } return v; }
static int te_log(void) { static int v = -1; if (v < 0) { const char* e = getenv("RSX_TEX_EARLY_LOG"); v = e && *e == '1'; } return v; }

static const TexEarly* te_find(u32 off, u32 w, u32 h, u32 fmt, u32 pitch, u32 mips)
{
    for (u32 i = 0; i < s_te_n; i++) {
        const TexEarly* t = &s_te[i];
        if (t->off == off && t->w == w && t->h == h && t->fmt == fmt && t->pitch == pitch && t->mips == mips) return t;
    }
    return NULL;
}
static VPTexSlot* te_slot(u32 off, u32 w, u32 h, u32 fmt, int cube, int vol, u32 pitch, u32 mips)
{
    const int hi = s_tex_hint[((off >> 4) ^ (off >> 14) ^ (w * 31u) ^ h) & (TEX_HINT_N - 1u)];
    for (int k = hi > 0 ? -1 : 0; k < VP_TEX_SLOTS; k++) {
        VPTexSlot* c = &s_d3d.vp_tex[k < 0 ? hi - 1 : k];
        if (c->res && c->key == off && c->w == w && c->h == h && c->fmt == fmt && !c->cube == !cube && c->vol == vol && c->pitch == pitch && c->mips_arg == mips) return c;
    }
    return NULL;
}
static void te_take(int unit)
{
    extern uint8_t* vm_base;
    const u32 off = s_d3d.cur_texs[unit].off, w = s_d3d.cur_texs[unit].w, h = s_d3d.cur_texs[unit].h, fmt = s_d3d.cur_texs[unit].fmt;
    const u32 pitch = s_d3d.cur_texs[unit].pitch, mips = s_d3d.cur_texs[unit].mips, bf = fmt & 0x9Fu;
    if (!off || !w || !h || !((bf >= 0x86u && bf <= 0x88u) || (bf == 0x85u && !(fmt & 0x20u)))) return;
    if (s_te_last[unit].batch == s_te_batch && s_te_last[unit].off == off && s_te_last[unit].w == w && s_te_last[unit].h == h && s_te_last[unit].fmt == fmt) return;
    s_te_last[unit].off = off; s_te_last[unit].w = w; s_te_last[unit].h = h; s_te_last[unit].fmt = fmt; s_te_last[unit].batch = s_te_batch;
    const int cube = s_d3d.cur_texs[unit].cube, vol = !cube && s_d3d.cur_texs[unit].vol >= 2u && s_d3d.cur_texs[unit].vol <= 512u ? (int)s_d3d.cur_texs[unit].vol : 0;
    VPTexSlot* c = te_slot(off, w, h, fmt, cube, vol, pitch, mips);
    if (c && (c->early == s_te_batch || c->watched || (c->proven >= TE_PROVEN && (u64)c->last_frame + 1u >= (u64)s_d3d.frame_count))) return;
    if (te_find(off, w, h, fmt, pitch, mips) || (bf == 0x85u && off_rt_find(s_d3d.cur_texs[unit].raw) >= 0)) return;

    rsx_tex_level lv[RSX_MAX_TEXTURE_LEVELS];
    const u32 n = rsx_texture_mip_chain(fmt, w, h, vol ? 1u : mips, pitch, lv);
    const u32 chain = lv[n - 1].offset + lv[n - 1].tl.face_bytes, stride = cube ? ((chain + 127u) & ~127u) : chain, faces = cube ? 6u : vol ? (u32)vol : 1u;
    const u64 bytes = (u64)(faces - 1u) * stride + chain, room = (bytes + 63u) & ~63ull;
    if (s_te_n >= TE_MAX || s_te_used + room > TE_BYTES) return;
    if (!s_te_mem && !(s_te_mem = (u8*)VirtualAlloc(NULL, TE_BYTES, MEM_RESERVE, PAGE_NOACCESS))) return;
    if (s_te_used + room > s_te_have) {
        const u64 want = (s_te_used + room + (4ull << 20) - 1u) & ~((4ull << 20) - 1u);
        if (!VirtualAlloc(s_te_mem + s_te_have, (size_t)(want - s_te_have), MEM_COMMIT, PAGE_READWRITE)) return;
        s_te_have = want;
    }
    SIZE_T got = 0;              /* a unit may be left on with an address that is nowhere; asked this way, that is no crash */
    if (!ReadProcessMemory(GetCurrentProcess(), vm_base + off, s_te_mem + s_te_used, (SIZE_T)bytes, &got) || got != bytes) return;
    if (c) {
        const u32 turn = c->csum_turn & 3u;
        if (vp_tex_chain_csum(s_te_mem + s_te_used, fmt, lv, n, faces, stride, (int)turn) == c->csum_part[turn] &&
            vp_tex_chain_csum(s_te_mem + s_te_used, fmt, lv, n, faces, stride, -1) == c->csum) {
            c->csum_turn++; c->early = s_te_batch; if (c->proven < TE_PROVEN) c->proven++;
            s_te_sum.same++; return;
        }
    }
    TexEarly* t = &s_te[s_te_n++];
    t->off = off; t->w = w; t->h = h; t->fmt = fmt; t->pitch = pitch; t->mips = mips; t->bytes = (u32)bytes; t->at = s_te_mem + s_te_used;
    s_te_used += room; s_te_sum.copies++; s_te_sum.bytes += bytes;
}
/* render_frame is about to draw the batch. */
static void te_batch_start(void)
{
    static int test = -1; if (test < 0) { const char* e = getenv("RSX_TEX_EARLY_TEST"); test = e ? atoi(e) : 0; }
    if (test > 0) for (u32 i = 0; i < s_d3d.draw_count && i < MAX_DRAWS; i++)
        if (!s_d3d.draws[i].is_clear && s_d3d.draws[i].rt_off && s_d3d.draws[i].rt_w == 1024u && s_d3d.draws[i].rt_h == 2048u) {
            fprintf(stderr, "[TEXEARLY] test: %d ms before a batch of %u draws that paints 1024x2048, %u copies%c", test, s_d3d.draw_count, s_te_n, 10);
            Sleep((DWORD)test); break; }
    if (!te_log()) return;
    extern uint8_t* vm_base; static u8 now[1u << 16];
    for (u32 i = 0; i < s_te_n; i++) {
        const TexEarly* t = &s_te[i]; u32 bad = 0;
        for (u32 at = 0; at < t->bytes && !bad; at += sizeof now) {
            const u32 n = t->bytes - at < sizeof now ? t->bytes - at : (u32)sizeof now; SIZE_T got = 0;
            if (!ReadProcessMemory(GetCurrentProcess(), vm_base + t->off + at, now, n, &got) || memcmp(now, t->at + at, n)) bad = at + 1u;
        }
        if (bad && s_te_sum.needed++ < 200)
            fprintf(stderr, "[TEXEARLY] the title has replaced texture 0x%08X (%ux%u, format %02X) since its draw%c", t->off, t->w, t->h, t->fmt, 10);
    }
    if (++s_te_sum.batches % 600u == 0) {
        fprintf(stderr, "[TEXEARLY] 600 batches: %llu copies, %.1f MB, %llu only compared, %llu were needed since the start%c",
                s_te_sum.copies, (double)s_te_sum.bytes / 1048576.0, s_te_sum.same, s_te_sum.needed, 10);
        s_te_sum.copies = s_te_sum.bytes = s_te_sum.same = 0;
    }
}
static void te_batch_end(void)
{
    s_te_n = 0; s_te_used = 0; if (!++s_te_batch) s_te_batch = 1;
    if (s_te_have > TE_KEEP && VirtualFree(s_te_mem + TE_KEEP, (size_t)(s_te_have - TE_KEEP), MEM_DECOMMIT)) s_te_have = TE_KEEP;
}
