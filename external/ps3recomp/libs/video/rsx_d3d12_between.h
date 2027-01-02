/* rsx_d3d12_between.h: pictures in between the title's own (RSX_FPS). Part of rsx_d3d12_backend.c.
 *
 * The title keeps its own rate, and with it its speed, its physics and its sound: nothing here reaches the guest. When the
 * graphics card has drawn the title's picture N, the same command list is run again with constants moved a little in time:
 * a draw's matrices and bones go C(N) + t * (C(N) - C(N-1)), where t is where the moment to be shown lies between the
 * title's pictures. t is -1 at picture N-1 and 0 at picture N.
 *
 *   RSX_FPS=display     one picture for each refresh of the display, or for every second, third... if the card cannot do more
 *   RSX_FPS=<number>    that many a second
 *   RSX_FPS=max         as many as the graphics card makes in 85% of its time
 *   RSX_FPS=0, or not set: off, and the backend does what it did before
 *
 * Time. A host gives the title's own time of each picture (cellGcm_flip_frame_time); t comes from that, not from when a
 * picture happened to be ready. In play, what is shown lies half a picture behind the newest one: no later than without
 * this, as there a picture stands for a whole interval. Up to half an interval is then a look ahead. A scene the title draws
 * at 30 a second is shown a whole picture behind, so nothing in it is ever a guess.
 *
 * What moves. Only the constants that hold positions (bt_moves). Each draw of N is matched with the same draw of N-1. One
 * without a match follows the camera. Text and other flat draws read none of these constants and stay as they are. After a
 * camera cut, or when too few draws match, the title's own picture stands.
 *
 * Sheets of small pictures. NCAA Football 14 draws its crowd's 16 poses into one 2048x256 surface, a few of the cells in each
 * picture: 8 to 15 after 0 to 7, for one. All of them use the same few meshes, so a draw found its match in another cell, and
 * the extra pictures went from one pose to another: a crowd that claps and throws its arms up in turns, 15 times a second. A
 * draw into a part of its surface is matched inside the same part only. Where that was not drawn in N-1, it stays as the
 * title drew it. RSX_FPS_CELLS=0: as before.
 *
 * What must not change. The title's next picture has to start from what its last one left, and so has whatever reads a
 * surface back. bt_note() follows the state of every texture through the command list, and bt_touch() finds out for each
 * surface whether a picture uses its old contents (exposure, the crowd's atlas). An extra picture starts from a copy of these
 * as they were before N. Before the backend sends anything else, bt_settle() puts every surface back that is not about to
 * be drawn anew: from a copy of it as N left it, or, where there is none, by drawing N once more as it was.
 * RSX_FPS_TEST=1 checks this: the extra pictures are then wrong on purpose, and the title's must stay the same. With 2
 * nothing is put back, and they must not.
 *
 * Who does what. A thread of its own (bt_thread) shows every picture, the title's too. It holds s_bt.lock while it writes
 * constants and submits; the backend's thread takes the lock when it submits, and the extra being written is dropped. A
 * title's picture never waits for more than the one extra picture the card has already begun.
 *
 * A busy card. That one extra picture is nothing when it takes 1.5 ms, and too much when it takes 6 (4K with every option).
 * When an extra and one of the title's together do not fit between two pictures, the thread goes over to a beat (bt_beat_one):
 * so many pictures for each of the title's as fit into 85% of its time, evenly spaced, the title's own among them. An
 * extra is begun only if it is done before the title's next picture comes, and each is shown at its moment. That takes a
 * display that follows the program (variable refresh; bt_beat finds out). On one with a fixed rate each picture stands
 * for 2, 3 or 4 refreshes instead. */

enum { BT_RT = 0, BT_DS = BT_RT + MAX_OFF_RTS, BT_CHAIN = BT_DS + MAX_OFF_DS, BT_SURFS = BT_LOW + MAX_OFF_RTS,
       BT_ROWS_MAX = 400000, BT_STATES = 4096, BT_LAYOUTS = 1024, BT_CAMS = 64 };
enum { BT_DISPLAY = 1, BT_NUMBER, BT_MAX };
#define BT_SPARE 2.0            /* ms: how much later than usual a picture of the title's may come and still be shown in time */

typedef struct { u32 parts, rows; struct { u16 at, n; } part[12]; int cam, pos; } BtLayout;      /* the rows kept of a vertex program's constants */
typedef struct { u64 key, loose, cell; u32 at, layout, serial; int cam; float pos[3]; } BtDraw;      /* cell: see bt_cell */
typedef struct { float row[17][4]; u32 draws; int mate; float vp[4][4], turn[4][4], v_turn[4][4]; int turns; } BtCam;   /* rows 156..171 and 208 */
typedef struct {
    u32 serial, n, rows; int whole, ncam;
    u16 order[MAX_DRAWS]; BtDraw d[MAX_DRAWS]; float (*row)[4]; BtCam cam[BT_CAMS];
} BtFrame;
typedef struct { ID3D12Resource* res; D3D12_RESOURCE_STATES first, last; u64 batch; int texture; } BtState;
typedef struct { int k; ID3D12Resource *res, *before, *after; D3D12_RESOURCE_STATES first, last; } BtCarry;     /* before: NULL when the picture does not use it */
typedef struct { u64 batch, seq0; int how; ID3D12Resource *res, *copy[2]; u64 seq[2]; int now, keep; } BtSurf;     /* keep: a copy each time, not only when needed */

static struct {
    int mode, test; double ask, refresh;
    ID3D12GraphicsCommandList *list[2], *post[2]; ID3D12CommandAllocator* post_alloc[2];
    BtFrame* f[3]; u32 w; BtLayout* layout; struct { u32 hash, layout; }* vs; u32 layouts;
    BtState* state; BtSurf surf[BT_SURFS];
    CRITICAL_SECTION lock, chain; volatile LONG hurry, quit, flips;                  /* flips: pictures shown so far */
    HANDLE news, wake, wake_back, timer, slot, thread; ID3D12Resource* back[BT_BUFFERS];
    ID3D12Fence* fence; u64 submitted, settled;                                     /* extra pictures: the last one's number, and the last before the newest base */
    struct { ID3D12CommandAllocator* alloc; ID3D12GraphicsCommandList *head, *tail; u64 done; } use[6]; u32 used, settles;     /* 4 and 5: bt_settle's */
    /* The title's newest picture. Written under the lock. */
    struct {
        int live, extras, matched, clean, dirty; u64 id, fence; u32 part, fi; BtFrame *f, *p; double s, step; int even, saved;     /* even: a scene at 30 a second; saved: N is also in s_bt.kept */
        D3D12_RESOURCE_BARRIER back[1024]; u32 nback; BtCarry carry[96]; u32 ncarry; struct { int k; ID3D12Resource* res; } whole[128]; u32 nwhole;      /* whole: drawn anew, no copy */
    } base;
    struct { int want; u32 fi; u64 id; } show;
    ID3D12Resource* kept; int vrr, beat, share[2]; double own, each, grid;          /* beat: see bt_beat_one. share: pictures for each of the title's, in play and at 30 a second. own, each: ms on the card */
    double lag, delay, freq; int steady, every;                                     /* every: BT_DISPLAY shows one picture in so many refreshes */
    struct { double from; u32 real, extra, shown_real, dropped, cuts, back, again, odd, stops; const char* why; int why_k; double off, off_most; u32 beats; u32 late[4]; double write_ms, gpu_ms, wait_ms; } log;       /* late: refreshes missed while the card drew the title's picture, for the lock, with nothing to show, otherwise */
} s_bt;

extern u64 cellGcm_flip_frame_time(void);        /* cellGcmSys.c: ns, 0 = not known */
static int s_bt_odd;
static void bt_odd(const char* why, int k)
{
    if (!s_bt_odd) { s_bt.log.odd++; s_bt.log.why = why; s_bt.log.why_k = k; }
    s_bt_odd = 1;
}
static double bt_now(void) { LARGE_INTEGER t; QueryPerformanceCounter(&t); return (double)t.QuadPart / s_bt.freq; }     /* seconds */
/* What one extra picture costs on the card, in ms. It is measured on extra pictures, so with none running it stood still:
 * after one heavy moment it went on saying "no room" for as long as the title made 60 a second, long after the view was
 * light again (41% of the play time of a match at 4K). With no extra picture for half a second the title's own picture
 * stands in: it costs about the same. */
static double s_bt_each_at;
static double bt_each_ms(void) { return s_bt.each > 0.1 && bt_now() - s_bt_each_at < 0.5 ? s_bt.each : s_bt.own; }
/* The title is behind its own rate (0 no, 1 for a while, 2 for seconds): its pictures need the processor and the card
 * more than extra ones do. Counted by bt_publish, judged every half second by the display thread. */
static volatile LONG s_bt_frames, s_bt_late; static int s_bt_behind;

/* ---- What a picture leaves behind ---- */

static ID3D12GraphicsCommandList* bt_note(ID3D12GraphicsCommandList* l, UINT n, const D3D12_RESOURCE_BARRIER* b)
{
    if (!s_bt_on || l != s_d3d.cmd_list) return l;
    for (UINT i = 0; i < n; i++) {
        if (b[i].Type != D3D12_RESOURCE_BARRIER_TYPE_TRANSITION) continue;
        ID3D12Resource* const r = b[i].Transition.pResource;
        u32 h = (u32)(((u64)(uintptr_t)r >> 4) * 0x9E3779B97F4A7C15ull >> 52), k = 0;
        for (; k < 64; k++, h = (h + 1u) & (BT_STATES - 1u)) if (s_bt.state[h].batch != s_batch_no || s_bt.state[h].res == r) break;
        BtState* const s = &s_bt.state[h];
        if (k == 64 || b[i].Transition.Subresource != D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES) { bt_odd("a barrier", (int)k); continue; }
        if (s->batch != s_batch_no) {
            D3D12_RESOURCE_DESC d; r->lpVtbl->GetDesc(r, &d);
            s->batch = s_batch_no; s->res = r; s->first = b[i].Transition.StateBefore; s->texture = d.Dimension != D3D12_RESOURCE_DIMENSION_BUFFER;
        }
        s->last = b[i].Transition.StateAfter;
    }
    return l;
}
static const BtState* bt_state_of(ID3D12Resource* r)
{
    u32 h = (u32)(((u64)(uintptr_t)r >> 4) * 0x9E3779B97F4A7C15ull >> 52);
    for (u32 k = 0; k < 64 && s_bt.state[h].batch == s_batch_no; k++, h = (h + 1u) & (BT_STATES - 1u)) if (s_bt.state[h].res == r) return &s_bt.state[h];
    return NULL;
}
static ID3D12Resource* bt_surface(int k, D3D12_RESOURCE_STATES* st, u64* seq)
{
    if (k < BT_DS) { const OffRT* r = &s_d3d.off_rt[k]; *st = r->st; *seq = s_rt_wseq[k]; return r->res; }
    if (k < BT_CHAIN) { const OffDS* z = &s_d3d.off_ds[k - BT_DS]; *st = z->st; *seq = z->gen; return z->res; }
    if (k >= BT_LOW) { const OffRT* r = &s_d3d.off_rt[k - BT_LOW]; *st = r->low_st; *seq = r->low_seq; return r->low; }
    if (k == BT_SCREEN) { *st = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE; *seq = s_screen_seq; return s_screen_copy; }
    const MipChain* m = &s_mipch[k - BT_CHAIN]; *st = m->st; *seq = m->seq; return m->res;
}
/* A surface is used. The first use in a batch says whether its old contents count: BT_BIND does not say yet, BT_WHOLE is a
 * clear or a copy over all of it, BT_OLD a draw into it or a read. BT_NEW: just made. */
static void bt_touch(int k, int how)
{
    if (k < 0) return;
    BtSurf* const s = &s_bt.surf[k];
    if (s->batch != s_batch_no) { D3D12_RESOURCE_STATES st; s->batch = s_batch_no; s->how = BT_BIND; bt_surface(k, &st, &s->seq0); }
    if (how == BT_NEW) s->how = BT_WHOLE;
    else if (s->how == BT_BIND) s->how = how;
}

/* What the batch drew into, for the base. `l` runs right after the batch and copies the surfaces that need it. */
static void bt_carry(ID3D12GraphicsCommandList* l)
{
    s_bt.base.ncarry = s_bt.base.nwhole = 0;
    for (int k = 0; k < BT_SURFS; k++) {
        BtSurf* const s = &s_bt.surf[k]; D3D12_RESOURCE_STATES st; u64 seq;
        if (s->batch != s_batch_no || s->how == BT_BIND) continue;
        ID3D12Resource* const r = bt_surface(k, &st, &seq);
        if (!r || seq == s->seq0) continue;                                     /* only read: an extra leaves it alone */
        const int old = s->how == BT_OLD; s->keep |= old;
        if (!s->keep) {
            if (s_bt.base.nwhole == sizeof s_bt.base.whole / sizeof *s_bt.base.whole) { bt_odd("surfaces", k); continue; }
            s_bt.base.whole[s_bt.base.nwhole].k = k; s_bt.base.whole[s_bt.base.nwhole++].res = r; continue;
        }
        if (s->res != r) { for (int i = 0; i < 2; i++) { res_retire(s->copy[i]); s->copy[i] = NULL; s->seq[i] = 0; } s->res = r; }
        const int was = s->now, now = old ? was ^ 1 : was;
        const int known = !old || (s->copy[was] && s->seq[was] == s->seq0 + 1u);
        if (!s->copy[now]) {
            D3D12_RESOURCE_DESC d; r->lpVtbl->GetDesc(r, &d); D3D12_HEAP_PROPERTIES hp = {0}; hp.Type = D3D12_HEAP_TYPE_DEFAULT;
            if (d.Flags & D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL) d.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
            if (FAILED(s_d3d.device->lpVtbl->CreateCommittedResource(s_d3d.device, &hp, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_COMMON, NULL,
                                                                     &IID_ID3D12Resource, (void**)&s->copy[now]))) { s->copy[now] = NULL; bt_odd("no memory", k); continue; }
        }
        gx_barrier(l, r, st, D3D12_RESOURCE_STATE_COPY_SOURCE); gx_barrier(l, s->copy[now], D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
        l->lpVtbl->CopyResource(l, s->copy[now], r);
        gx_barrier(l, r, D3D12_RESOURCE_STATE_COPY_SOURCE, st); gx_barrier(l, s->copy[now], D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COMMON);
        s->now = now; s->seq[now] = seq + 1u;                                   /* + 1: 0 is no copy */
        if (!known || s_bt.base.ncarry == sizeof s_bt.base.carry / sizeof *s_bt.base.carry) { bt_odd("no copy yet of a surface", k); continue; }     /* from the next picture on */
        const BtState* const b = bt_state_of(r);
        const BtCarry c = { k, r, old ? s->copy[was] : NULL, s->copy[now], b ? b->first : st, st };
        s_bt.base.carry[s_bt.base.ncarry++] = c;
        static u32 told[BT_SURFS / 32 + 1]; static int log = -1; if (log < 0) log = getenv("RSX_FPS_LOG") != NULL;
        if (log && !(told[k >> 5] >> (k & 31) & 1u)) {
            told[k >> 5] |= 1u << (k & 31); D3D12_RESOURCE_DESC d; r->lpVtbl->GetDesc(r, &d);
            fprintf(stderr, "[FPS] carried from picture to picture: %s %d, %ux%u format %u\n", k < BT_DS || k >= BT_LOW ? "surface" : k < BT_CHAIN ? "depth" : "chain", k, (u32)d.Width, d.Height, (u32)d.Format);
        }
    }
}

/* ---- Constants ---- */

/* Constants that hold places in the world or in front of the camera. NCAA Football 14: bones 0-151 (3 rows each), then
 * object to screen (156), projection (160), world to camera (164), camera to world (168), their inverses (172), object to
 * world (180), object to camera (184), normals (188), the camera (208), the player's shadow (232). */
static int bt_moves(u32 k) { return k < 152u || (k >= 156u && k < 191u) || k == 208u || (k >= 232u && k < 236u); }

static u32 bt_layout_of(int vs)
{
    if (vs < 0 || vs >= VP_VS_CACHE) return 0;
    const VPVSEntry* const v = &s_d3d.vp_vs[vs];
    if (s_bt.vs[vs].layout && s_bt.vs[vs].hash == v->hash) return s_bt.vs[vs].layout - 1u;
    u8 use[512], keep[512] = {0}; BtLayout l; memset(&l, 0, sizeof l); l.pos = -1;
    for (u32 k = 0; k < 512; k++) use[k] = (v->c_used[k >> 5] >> (k & 31) & 1u) || (v->c_indexed && k + 1u >= (u32)v->c_indexed && k < 152u);
    for (u32 k = 156; k < 188; k++) l.cam |= use[k];
    for (u32 k = 0; k < 512; k++) keep[k] = use[k] && bt_moves(k);
    if (l.cam) { memset(keep + 156, 1, 16); keep[208] = 1; }
    for (u32 k = 0; k < 512; k++) {
        if (!keep[k]) continue;
        if (l.parts && k < 511u) {                                              /* a short gap of rows that nobody reads is kept as well */
            u32 end = l.part[l.parts - 1].at + l.part[l.parts - 1].n, g = end; while (g < k && !use[g] && k - end <= 8u) g++;
            if (g == k) { l.part[l.parts - 1].n = (u16)(k + 1u - l.part[l.parts - 1].at); continue; }
        }
        if (l.parts == 12) { l.parts = 0; l.cam = 0; break; }
        l.part[l.parts].at = (u16)k; l.part[l.parts++].n = 1;
    }
    for (u32 i = 0; i < l.parts; i++) l.rows += l.part[i].n;
    l.pos = keep[183] ? 183 : keep[0] && keep[1] && keep[2] ? 0 : keep[159] ? 159 : -1;
    u32 i = 0; while (i < s_bt.layouts && memcmp(&s_bt.layout[i], &l, sizeof l)) i++;
    if (i == s_bt.layouts) { if (i == BT_LAYOUTS) return 0; s_bt.layout[s_bt.layouts++] = l; }
    s_bt.vs[vs].hash = v->hash; s_bt.vs[vs].layout = i + 1u;
    return i;
}
static const float* bt_row(const BtFrame* f, const BtDraw* d, u32 k)
{
    const BtLayout* const l = &s_bt.layout[d->layout]; u32 at = d->at;
    for (u32 i = 0; i < l->parts; at += l->part[i].n, i++) if (k >= l->part[i].at && k < (u32)l->part[i].at + l->part[i].n) return f->row[at + k - l->part[i].at];
    return NULL;
}
static u64 bt_mix(u64 h, u64 v) { h = (h ^ v) * 0x9E3779B97F4A7C15ull; return h ^ h >> 29; }

/* A draw's constants are written (vp_record_cb): keep the rows that move, in memory that is quick to read. */
static void bt_record(u32 slot, int vs, const rsx_state* st)
{
    BtFrame* const f = s_bt.f[s_bt.w]; BtDraw* const d = &f->d[slot];
    d->serial = f->serial; d->layout = bt_layout_of(vs); d->at = f->rows; d->key = 0;
    const BtLayout* const l = &s_bt.layout[d->layout];
    if (f->rows + l->rows > BT_ROWS_MAX) { f->whole = 0; d->layout = 0; return; }
    for (u32 i = 0; i < l->parts; f->rows += l->part[i].n, i++) memcpy(f->row[f->rows], st->vertex_constants[l->part[i].at], l->part[i].n * 16u);
    for (int i = 0; i < 16; i++) if (st->vertex_attribs[i].enabled) d->key = bt_mix(d->key, st->vertex_attribs[i].offset);
}

/* The part of its surface that a draw is confined to by the viewport, 0 = all of it. */
static u64 bt_cell(const D3D12DrawRecord* r)
{
    static int on = -1; if (on < 0) { const char* const e = getenv("RSX_FPS_CELLS"); on = !(e && *e == '0'); }
    if (!on || !r->rt_off || r->vp_w < 2u || r->vp_h < 2u || (r->vp_w >= r->rt_w && r->vp_h >= r->rt_h)) return 0;
    return bt_mix(bt_mix(r->rt_off, (u64)r->vp_x << 32 | r->vp_y), (u64)r->vp_w << 32 | r->vp_h) | 1u;
}
static int bt_cell_in(const BtFrame* p, u64 cell)
{
    for (u32 i = 0; i < p->n; i++) if (p->d[p->order[i]].cell == cell) return 1;
    return 0;
}

/* When the batch is drawn: what tells its draws apart, and the cameras in it. */
static void bt_keys(void)
{
    BtFrame* const f = s_bt.f[s_bt.w];
    f->n = 0; f->ncam = 0;
    for (u32 i = 0; i < s_d3d.draw_count && i < MAX_DRAWS; i++) {
        const D3D12DrawRecord* const r = &s_d3d.draws[i];
        if (r->is_clear || !r->is_vp || r->cb_slot >= MAX_DRAWS) continue;
        BtDraw* const d = &f->d[r->cb_slot]; const BtLayout* const l = &s_bt.layout[d->layout];
        if (d->serial != f->serial || !l->rows) continue;
        u64 h = bt_mix(d->layout + 1u, r->vs_idx >= 0 ? s_d3d.vp_vs[r->vs_idx].hash : 0);
        h = bt_mix(h, (u64)r->rt_off << 32 | r->zeta_off); h = bt_mix(h, (u64)(r->indexed ? r->index_count : r->vertex_count) << 32 | r->blend_key);
        h = bt_mix(h, r->zs_key ^ (u64)r->cmask << 40);
        if ((d->cell = bt_cell(r)) != 0) h = bt_mix(h, d->cell);
        d->loose = h; d->key = bt_mix(bt_mix(h, d->key), (u64)(TEX_ON(r, 0) ? r->tex[0].raw : 0u) << 32 | (TEX_ON(r, 1) ? r->tex[1].raw : 0u));
        d->cam = -1; memset(d->pos, 0, sizeof d->pos);
        if (l->pos == 183 || l->pos == 159) memcpy(d->pos, bt_row(f, d, (u32)l->pos), 12);
        else if (l->pos == 0) for (int k = 0; k < 3; k++) d->pos[k] = f->row[d->at + (u32)k][3];
        if (l->cam) {
            const float* const c = bt_row(f, d, 160);
            int k = f->ncam - 1; while (k >= 0 && memcmp(f->cam[k].row[4], c, 12 * 16)) k--;
            if (k < 0 && f->ncam < BT_CAMS) {
                BtCam* const m = &f->cam[k = f->ncam++]; m->draws = 0; m->mate = -1; m->turns = 0;
                memcpy(m->row[4], c, 12 * 16); memcpy(m->row[16], bt_row(f, d, 208), 16);
            }
            d->cam = k; if (k >= 0) f->cam[k].draws++;
        }
        f->order[f->n++] = (u16)r->cb_slot;
    }
}

static void bt_mul(float o[4][4], const float a[4][4], const float b[4][4])
{
    for (int i = 0; i < 4; i++) {
        __m128 v = _mm_mul_ps(_mm_set1_ps(a[i][0]), _mm_loadu_ps(b[0])); for (int k = 1; k < 4; k++) v = _mm_add_ps(v, _mm_mul_ps(_mm_set1_ps(a[i][k]), _mm_loadu_ps(b[k])));
        _mm_storeu_ps(o[i], v);
    }
}
static int bt_invert(float o[4][4], const float a[4][4])
{
    double m[4][8];
    for (int i = 0; i < 4; i++) for (int k = 0; k < 4; k++) { m[i][k] = a[i][k]; m[i][k + 4] = i == k; }
    for (int c = 0; c < 4; c++) {
        int p = c; for (int i = c + 1; i < 4; i++) if (fabs(m[i][c]) > fabs(m[p][c])) p = i;
        if (!(fabs(m[p][c]) > 1e-12)) return 0;
        for (int k = 0; k < 8 && p != c; k++) { const double x = m[c][k]; m[c][k] = m[p][k]; m[p][k] = x; }
        const double q = 1.0 / m[c][c]; for (int k = 0; k < 8; k++) m[c][k] *= q;
        for (int i = 0; i < 4; i++) if (i != c) { const double x = m[i][c]; for (int k = 0; k < 8; k++) m[i][k] -= x * m[c][k]; }
    }
    for (int i = 0; i < 4; i++) for (int k = 0; k < 4; k++) o[i][k] = (float)m[i][k + 4];
    return 1;
}

/* Each draw of the base with its own of the picture before. mate: a slot, -1 = none, -2 = the same constants.
 * (-2 also for a draw into a cell that N-1 left alone.) Returns 0 when the title's picture has to stand: a camera cut, too little in common, or the backend wants the lock. */
static int s_bt_mate[MAX_DRAWS];
static int bt_match(BtFrame* f, BtFrame* p, double step)
{
    static int head[8192], next[MAX_DRAWS]; static u8 taken[MAX_DRAWS];
    const float far1 = (float)(step / 0.0167); u32 found = 0, same = 0, wanted = 0, lost = 0;
    if (!f->whole || !p->whole || !f->n || !p->n) return 0;
    for (u32 i = 0; i < f->n; i++) s_bt_mate[f->order[i]] = -1;
    memset(taken, 0, sizeof taken);
    for (int pass = 0; pass < 2; pass++) {
        memset(head, -1, sizeof head);
        for (int i = (int)p->n - 1; i >= 0; i--) {
            const int s = p->order[i]; if (taken[s]) continue;
            const u32 h = (u32)((pass ? p->d[s].loose : p->d[s].key) >> 51); next[s] = head[h]; head[h] = s;
        }
        for (u32 i = 0; i < f->n; i++) {
            const int s = f->order[i]; const BtDraw* const d = &f->d[s];
            if (s_bt_mate[s] != -1) continue;
            if (!(i & 63u) && s_bt.hurry) return 0;
            const u64 key = pass ? d->loose : d->key; int best = -1; float dist = far1 * far1;     /* a yard in 1/60 s: a pass goes half of that */
            for (int q = head[key >> 51]; q >= 0; q = next[q]) {
                const BtDraw* const e = &p->d[q];
                if (taken[q] || (pass ? e->loose : e->key) != key || e->layout != d->layout) continue;
                const float x = d->pos[0] - e->pos[0], y = d->pos[1] - e->pos[1], z = d->pos[2] - e->pos[2], r = x * x + y * y + z * z;
                if (s_bt.layout[d->layout].pos == 159 ? best < 0 : r < dist) { best = q; dist = r; if (r < 1e-10f) break; }
            }
            if (best >= 0) { s_bt_mate[s] = best; taken[best] = 1; found++; }
        }
    }
    u64 cell = 0; int there = 0;                                                /* the last cell asked for, and whether N-1 drew it */
    for (u32 i = 0; i < f->n; i++) {
        const int s = f->order[i]; const BtDraw* const d = &f->d[s];
        if (s_bt_mate[s] != -1 || !d->cell) continue;
        if (d->cell != cell) { cell = d->cell; there = bt_cell_in(p, cell); }
        if (!there) s_bt_mate[s] = -2;
    }
    for (u32 i = 0; i < f->n; i++) {
        const int s = f->order[i], q = s_bt_mate[s]; const BtDraw* const d = &f->d[s];
        if (q >= 0 && d->cam >= 0 && f->cam[d->cam].mate < 0) f->cam[d->cam].mate = p->d[q].cam;
        if (q >= 0 && !memcmp(f->row[d->at], p->row[p->d[q].at], s_bt.layout[d->layout].rows * 16u)) { s_bt_mate[s] = -2; same++; }
        if (d->cam >= 0) { wanted++; lost += q == -1; }
    }
    int main = -1; for (int k = 0; k < f->ncam; k++) if (main < 0 || f->cam[k].draws > f->cam[main].draws) main = k;
    if (s_bt.test) return main >= 0;
    if (main < 0 || found == same) return 0;                                    /* nothing moves: menus */
    for (int k = 0; k < f->ncam; k++) {
        BtCam* const c = &f->cam[k]; float inv[4][4], now[4][4], was[4][4];
        if (c->mate < 0) { if (k == main) return 0; continue; }
        const BtCam* const o = &p->cam[c->mate]; float move = 0, turn = 1e9f, zoom;
        for (int i = 0; i < 3; i++) { const float x = c->row[15][i] - o->row[15][i]; move += x * x; const float a = rsx_dot3(c->row[12 + i], o->row[12 + i]); if (a < turn) turn = a; }
        zoom = fabsf(c->row[4][0] - o->row[4][0]) / (fabsf(c->row[4][0]) + 1e-6f);
        if (k == main && (move > 4.0f * far1 * far1 || turn < 0.97f || zoom > 0.1f)) return 0;
        bt_mul(now, &c->row[8], &c->row[4]); bt_mul(was, &o->row[8], &o->row[4]);
        if (!bt_invert(inv, now)) continue;
        for (int i = 0; i < 4; i++) for (int j = 0; j < 4; j++) was[i][j] = now[i][j] - was[i][j];
        bt_mul(c->turn, inv, was);                                              /* object to screen, times (1 + t * turn) */
        if (!bt_invert(inv, &c->row[8])) continue;
        for (int i = 0; i < 4; i++) for (int j = 0; j < 4; j++) was[i][j] = c->row[8 + i][j] - o->row[8 + i][j];
        bt_mul(c->v_turn, inv, was); c->turns = 1;
    }
    return lost * 3u < wanted;
}

/* The moved constants, over the title's own in its half of vp_cb. Returns 0 when the backend wants the lock. */
static int bt_write(const BtFrame* f, const BtFrame* p, u32 part, float t)
{
    const __m128 k = _mm_set1_ps(t);
    char* const at = (char*)s_d3d.vp_cb_mapped + (u64)part * MAX_DRAWS * VP_CB_STRIDE;
    for (u32 i = 0; i < f->n; i++) {
        const int s = f->order[i], q = s_bt_mate[s]; const BtDraw* const d = &f->d[s]; const BtLayout* const l = &s_bt.layout[d->layout];
        float* const c = (float*)(at + (u64)s * VP_CB_STRIDE);
        if (!(i & 31u) && s_bt.hurry) return 0;
        if (q >= 0) {
            const float* a = f->row[d->at]; const float* b = p->row[p->d[q].at];
            for (u32 j = 0; j < l->parts; j++) {
                float* o = c + l->part[j].at * 4u;
                for (u32 n = l->part[j].n; n; n--, a += 4, b += 4, o += 4) { const __m128 x = _mm_loadu_ps(a); _mm_store_ps(o, _mm_add_ps(x, _mm_mul_ps(k, _mm_sub_ps(x, _mm_loadu_ps(b))))); }
            }
        } else if (q == -1 && d->cam >= 0 && f->cam[d->cam].turns) {
            const BtCam* const m = &f->cam[d->cam]; const BtCam* const o = &p->cam[m->mate];
            for (int j = 0; j < 8; j++) {                                       /* 156..159 on the screen, 184..187 before the camera */
                const float* const r = bt_row(f, d, j < 4 ? 156u + (u32)j : 180u + (u32)j); const float (*const w)[4] = j < 4 ? m->turn : m->v_turn;
                if (!r) continue;
                __m128 v = _mm_mul_ps(_mm_set1_ps(r[0]), _mm_loadu_ps(w[0])); for (int e = 1; e < 4; e++) v = _mm_add_ps(v, _mm_mul_ps(_mm_set1_ps(r[e]), _mm_loadu_ps(w[e])));
                _mm_store_ps(c + (j < 4 ? 156 + j : 180 + j) * 4, _mm_add_ps(_mm_loadu_ps(r), _mm_mul_ps(k, v)));
            }
            for (int j = 4; j < 17; j++) {
                const __m128 x = _mm_loadu_ps(m->row[j]); _mm_store_ps(c + (j < 16 ? 156 + j : 208) * 4, _mm_add_ps(x, _mm_mul_ps(k, _mm_sub_ps(x, _mm_loadu_ps(o->row[j])))));
            }
        }
        if (s_bt.test && d->cam >= 0) for (int j = 0; j < 4; j++) {             /* RSX_FPS_TEST: everything shifted by half the picture */
            const float* const r = bt_row(f, d, 156u + (u32)j); if (!r) break;
            const float v[4] = { r[0] + 1.5f * t * r[3], r[1] - 0.7f * t * r[3], r[2], r[3] }; memcpy(c + (156 + j) * 4, v, 16);
        }
    }
    _mm_sfence();
    return 1;
}

/* ---- The backend's thread ---- */

static void bt_lock(void)
{
    if (!TryEnterCriticalSection(&s_bt.lock)) { InterlockedExchange(&s_bt.hurry, 1); while (!TryEnterCriticalSection(&s_bt.lock)) rec_wait(); InterlockedExchange(&s_bt.hurry, 0); }
}
static void bt_wait_for(u64 v)
{
    if (s_bt.fence->lpVtbl->GetCompletedValue(s_bt.fence) >= v) return;
    s_bt.fence->lpVtbl->SetEventOnCompletion(s_bt.fence, v, s_bt.wake_back);
    for (int i = 0; i < 60 && s_bt.fence->lpVtbl->GetCompletedValue(s_bt.fence) < v; i++) if (WaitForSingleObject(s_bt.wake_back, 100) == WAIT_TIMEOUT && i % 20 == 19) device_lost_check("extra pictures");
}
/* The title's own constants again. */
static void bt_exact(const BtFrame* f, u32 part)
{
    char* const at = (char*)s_d3d.vp_cb_mapped + (u64)part * MAX_DRAWS * VP_CB_STRIDE;
    for (u32 i = 0; i < f->n; i++) {
        const BtDraw* const d = &f->d[f->order[i]]; const BtLayout* const l = &s_bt.layout[d->layout]; const float* a = f->row[d->at];
        float* const c = (float*)(at + (u64)f->order[i] * VP_CB_STRIDE);
        for (u32 j = 0; j < l->parts; a += l->part[j].n * 4u, j++) memcpy(c + l->part[j].at * 4u, a, l->part[j].n * 16u);
    }
    _mm_sfence();
}
/* The states and surfaces picture N began with. */
static void bt_rewind(ID3D12GraphicsCommandList* l)
{
    if (s_bt.base.nback) l->lpVtbl->ResourceBarrier(l, s_bt.base.nback, s_bt.base.back);
    for (u32 i = 0; i < s_bt.base.ncarry; i++) {
        const BtCarry* const c = &s_bt.base.carry[i];
        if (!c->before || s_bt.test == 2) { gx_barrier(l, c->res, c->last, c->first); continue; }
        gx_barrier(l, c->res, c->last, D3D12_RESOURCE_STATE_COPY_DEST); gx_barrier(l, c->before, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_SOURCE);
        l->lpVtbl->CopyResource(l, c->res, c->before);
        gx_barrier(l, c->res, D3D12_RESOURCE_STATE_COPY_DEST, c->first); gx_barrier(l, c->before, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_COMMON);
    }
}
/* With the lock held, before the backend sends anything: what extra pictures drew into is again as picture N left it. next:
 * what is sent is the next batch, so a surface that it draws anew can stay as it is. */
static void bt_settle(int next)
{
    if (!s_bt.base.dirty) return;
    s_bt.base.dirty = 0;
    if (s_bt.test == 2) return;
    int again = 0; D3D12_RESOURCE_STATES st; u64 seq;
#define BT_ANEW(k_) (next && s_bt.surf[k_].batch == s_batch_no && s_bt.surf[k_].how == BT_WHOLE)
    for (u32 i = 0; i < s_bt.base.nwhole; i++) {
        const int k = s_bt.base.whole[i].k;
        if (BT_ANEW(k) || bt_surface(k, &st, &seq) != s_bt.base.whole[i].res) continue;     /* or it is gone */
        s_bt.surf[k].keep = 1; again = 1;                                       /* from now on there is a copy */
    }
    const u32 u = 4u + (s_bt.settles++ & 1u); ID3D12GraphicsCommandList* const h = s_bt.use[u].head;
    bt_wait_for(again ? s_bt.submitted : s_bt.use[u].done);
    s_bt.use[u].alloc->lpVtbl->Reset(s_bt.use[u].alloc); h->lpVtbl->Reset(h, s_bt.use[u].alloc, NULL);
    if (again) { bt_exact(s_bt.base.f, s_bt.base.part); bt_rewind(h); s_bt.log.again++; }
    else for (u32 i = 0; i < s_bt.base.ncarry; i++) {
        const BtCarry* const c = &s_bt.base.carry[i];
        if (BT_ANEW(c->k)) continue;
        gx_barrier(h, c->res, c->last, D3D12_RESOURCE_STATE_COPY_DEST); gx_barrier(h, c->after, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_SOURCE);
        h->lpVtbl->CopyResource(h, c->res, c->after); s_bt.log.back++;
        gx_barrier(h, c->res, D3D12_RESOURCE_STATE_COPY_DEST, c->last); gx_barrier(h, c->after, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_COMMON);
    }
#undef BT_ANEW
    h->lpVtbl->Close(h);
    ID3D12CommandList* const c[] = { (ID3D12CommandList*)h, (ID3D12CommandList*)s_bt.list[s_bt.base.part] };
    s_d3d.cmd_queue->lpVtbl->ExecuteCommandLists(s_d3d.cmd_queue, again ? 2 : 1, c);
    s_d3d.cmd_queue->lpVtbl->Signal(s_d3d.cmd_queue, s_bt.fence, s_bt.use[u].done = ++s_bt.submitted);
}
/* No more extra pictures of the base, and those begun are done: what it uses may change or go. */
static void bt_cancel(void)
{
    if (!s_bt.thread) return;
    bt_lock(); s_bt.log.stops += s_bt.base.live; s_bt.base.live = 0; bt_settle(0); const u64 v = s_bt.submitted; LeaveCriticalSection(&s_bt.lock);
    bt_wait_for(v);
}

/* In place of handing the closed list to the queue. The lock is held until bt_publish. */
static void bt_submit(void)
{
    bt_lock(); bt_settle(1);
    s_bt.base.live = 0; s_bt.settled = s_bt.submitted;
    if (s_present_this_frame && s_bt.show.want && s_bt.show.fi == s_d3d.frame_index) { s_bt.show.want = 0; s_bt.log.dropped++; }
    ID3D12GraphicsCommandList* const l = s_bt.post[s_batch_part];
    s_bt.post_alloc[s_batch_part]->lpVtbl->Reset(s_bt.post_alloc[s_batch_part]); l->lpVtbl->Reset(l, s_bt.post_alloc[s_batch_part], NULL);
    bt_carry(l); l->lpVtbl->Close(l);
    ID3D12CommandList* const c[] = { (ID3D12CommandList*)s_d3d.cmd_list, (ID3D12CommandList*)l };
    s_d3d.cmd_queue->lpVtbl->ExecuteCommandLists(s_d3d.cmd_queue, 2, c);
}
static void bt_publish(u64 fence)
{
    static u64 id; static double last_s, last_at; static int parts;
    BtFrame* const f = s_bt.f[s_bt.w];
    parts++;
    if (s_present_this_frame) {
        const double now = bt_now(); double s = (double)cellGcm_flip_frame_time() * 1e-9;
        if (s <= 0) s = last_s + (last_at > 0 ? floor((now - last_at) * 59.94 + 0.5) / 59.94 : 0);     /* a title whose own time is not known */
        double step = s - last_s; const int known = last_at > 0 && step > 0.004 && step < 0.12;
        last_s = s; last_at = now;
        const double lag = now - s;
        if (!known || fabs(lag - s_bt.lag) > 0.1) s_bt.lag = lag; else s_bt.lag += 0.05 * (lag - s_bt.lag);
        s_bt.steady = known && step > 0.0300 && step < 0.0367 ? s_bt.steady + 1 : 0;
        InterlockedIncrement(&s_bt_frames); if (known && (step > 0.040 || (step > 0.020 && step < 0.030))) InterlockedIncrement(&s_bt_late);     /* 30 to 37 ms is a scene the title holds at 30 */
        const int even = s_bt.steady > 8, share = s_bt.share[even] > 1 ? s_bt.share[even] : 1;
        double want = !known ? s_bt.delay : even ? step : step * 0.5;
        if (known && s_bt.beat) want = even ? (s_bt.own + bt_each_ms() + BT_SPARE) * 1e-3 + step * (share - 1) / share : (s_bt.own + BT_SPARE) * 1e-3;     /* the first picture of N can be there */
        const double by = want - s_bt.delay;
        s_bt.delay += by > 0.0005 ? 0.0005 : by < -0.0005 ? -0.0005 : by;
        s_bt.base.id = ++id; s_bt.base.fence = fence; s_bt.base.part = s_batch_part; s_bt.base.fi = s_d3d.frame_index;
        s_bt.base.f = f; s_bt.base.p = s_bt.f[(s_bt.w + 2u) % 3u]; s_bt.base.s = s; s_bt.base.step = step; s_bt.base.clean = 1; s_bt.base.dirty = 0; s_bt.base.matched = 0; s_bt.base.even = even; s_bt.base.saved = 0;
        s_bt.base.nback = 0;
        for (u32 i = 0; i < BT_STATES; i++) {
            const BtState* const b = &s_bt.state[i]; int carried = 0;
            if (b->batch != s_batch_no || !b->texture || b->first == b->last) continue;
            for (u32 k = 0; k < s_bt.base.ncarry; k++) carried |= s_bt.base.carry[k].res == b->res;
            if (carried) continue;
            if (s_bt.base.nback == 1024) { bt_odd("textures", 0); break; }
            D3D12_RESOURCE_BARRIER* const o = &s_bt.base.back[s_bt.base.nback++]; memset(o, 0, sizeof *o);
            o->Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; o->Transition.pResource = b->res; o->Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            o->Transition.StateBefore = b->last; o->Transition.StateAfter = b->first;
        }
        s_bt.base.extras = known && step < 0.040 && parts == 1 && !s_bt_odd && f->n > 100u && s_bt.base.p->n > 100u;      /* under 25 a second an extra picture is a guess */
        if (s_bt.test) s_bt.base.extras = parts == 1 && !s_bt_odd && f->n;
        { static u32 told; if (s_bt.test && told++ < 6) fprintf(stderr, "[FPS] test: picture %llu in %d parts, odd %d, %u draws\n", (unsigned long long)id, parts, s_bt_odd, f->n); }
        s_bt.base.live = 1;
        s_bt.show.want = 1; s_bt.show.fi = s_d3d.frame_index; s_bt.show.id = id; s_bt.log.real++;
        parts = 0;
    }
    s_bt_odd = 0; s_bt.w = (s_bt.w + 1u) % 3u;
    BtFrame* const n = s_bt.f[s_bt.w]; n->serial++; n->rows = 0; n->n = 0; n->whole = 1;
    LeaveCriticalSection(&s_bt.lock);
    if (s_present_this_frame) SetEvent(s_bt.news);
}

/* RSX_FPS_TEST=1: two extra pictures of each of the title's, before it goes on. Not of one that is saved: an extra would
 * save itself over it. */
static void bt_test(void)
{
    static u32 n; if (s_bt.test && ++n % 10u == 0) fprintf(stderr, "[FPS] test: %u pictures, extras %d, matched %d, %u submitted, draws %u, copies %u, whole %u\n", n, s_bt.base.extras, s_bt.base.matched, (u32)s_bt.submitted, s_bt.base.f ? s_bt.base.f->n : 0, s_bt.base.ncarry, s_bt.base.nwhole);
    if (!s_bt.test || !s_bt.base.extras) return;
    const u64 to = s_bt.submitted + 2u; const double t0 = bt_now();
    while (ReadAcquire64((volatile LONG64*)&s_bt.submitted) < (LONG64)to && bt_now() - t0 < 0.5) rec_wait();
}

/* ---- The thread that shows pictures ---- */

static int bt_done(u64 v) { return s_bt.fence->lpVtbl->GetCompletedValue(s_bt.fence) >= v; }
static void bt_until(u64 v)     /* bt_thread waits for an extra picture. The event may still be set from an earlier wait. */
{
    if (bt_done(v)) return;
    s_bt.fence->lpVtbl->SetEventOnCompletion(s_bt.fence, v, s_bt.wake);
    for (int i = 0; i < 60 && !bt_done(v); i++) WaitForSingleObject(s_bt.wake, 100);
}

static u32 bt_lists(void)       /* a free set of lists, open */
{
    const u32 i = s_bt.used++ & 3u;
    bt_until(s_bt.use[i].done);
    s_bt.use[i].alloc->lpVtbl->Reset(s_bt.use[i].alloc);
    return i;
}
static void bt_copy(ID3D12GraphicsCommandList* l, ID3D12Resource* from, ID3D12Resource* to)      /* s_bt.kept rests as PRESENT too */
{
    const D3D12_RESOURCE_STATES P = D3D12_RESOURCE_STATE_PRESENT;
    gx_barrier(l, from, P, D3D12_RESOURCE_STATE_COPY_SOURCE); gx_barrier(l, to, P, D3D12_RESOURCE_STATE_COPY_DEST);
    l->lpVtbl->CopyResource(l, to, from);
    gx_barrier(l, from, D3D12_RESOURCE_STATE_COPY_SOURCE, P); gx_barrier(l, to, D3D12_RESOURCE_STATE_COPY_DEST, P);
}
static void bt_flip(int extras)
{
    const int free_run = extras && s_bt.mode != BT_DISPLAY; const UINT every = extras ? (UINT)s_bt.every : 1u;
    const HRESULT hr = s_d3d.swap_chain->lpVtbl->Present(s_d3d.swap_chain, free_run || d3d12_vsync_off() ? 0 : every,
                                                         (free_run || d3d12_vsync_off()) && s_d3d.tearing ? DXGI_PRESENT_ALLOW_TEARING : 0);
    if (FAILED(hr)) device_lost_check("Present");
}
/* RSX_FPS_SHOTS=<folder>:<every>: pictures to compare. See bt_shoot. */
static void bt_shot(ID3D12GraphicsCommandList* l, u32 fi, const char* name, u64 id);
static void bt_shot_save(void);

/* An extra picture of the base at t, with the lock held. to: the swap chain's buffer, or -1 to draw it and show nothing. */
static int bt_extra(float t, int to, const char* shot)
{
    const double w0 = bt_now();
    if (!bt_write(s_bt.base.f, s_bt.base.p, s_bt.base.part, t)) return 0;
    s_bt.log.write_ms += (bt_now() - w0) * 1e3;
    const u32 u = bt_lists(); ID3D12GraphicsCommandList *const h = s_bt.use[u].head, *const e = s_bt.use[u].tail;
    h->lpVtbl->Reset(h, s_bt.use[u].alloc, NULL);
    if (s_bt.beat && s_bt.base.even && s_bt.base.clean && s_bt.kept) { bt_copy(h, s_out.bb[s_bt.base.fi], s_bt.kept); s_bt.base.saved = 1; }     /* N comes last */
    bt_rewind(h); h->lpVtbl->Close(h); e->lpVtbl->Reset(e, s_bt.use[u].alloc, NULL);
    if (to >= 0) bt_copy(e, s_out.bb[s_bt.base.fi], s_bt.back[to]);
    if (shot) bt_shot(e, s_bt.base.fi, shot, s_bt.base.id);
    e->lpVtbl->Close(e);
    ID3D12CommandList* const c[] = { (ID3D12CommandList*)h, (ID3D12CommandList*)s_bt.list[s_bt.base.part], (ID3D12CommandList*)e };
    s_d3d.cmd_queue->lpVtbl->ExecuteCommandLists(s_d3d.cmd_queue, 3, c);
    s_d3d.cmd_queue->lpVtbl->Signal(s_d3d.cmd_queue, s_bt.fence, s_bt.use[u].done = ++s_bt.submitted);
    s_bt.base.clean = 0; s_bt.base.dirty = 1;
    return 1;
}
static void bt_real(u32 fi, int to, const char* shot, u64 id)       /* fi FRAME_COUNT: s_bt.kept */
{
    const u32 u = bt_lists(); ID3D12GraphicsCommandList* const e = s_bt.use[u].tail;
    e->lpVtbl->Reset(e, s_bt.use[u].alloc, NULL);
    if (to >= 0) bt_copy(e, fi == FRAME_COUNT ? s_bt.kept : s_out.bb[fi], s_bt.back[to]);
    if (shot) bt_shot(e, fi, shot, id);
    e->lpVtbl->Close(e);
    ID3D12CommandList* const c[] = { (ID3D12CommandList*)e };
    s_d3d.cmd_queue->lpVtbl->ExecuteCommandLists(s_d3d.cmd_queue, 1, c);
    s_d3d.cmd_queue->lpVtbl->Signal(s_d3d.cmd_queue, s_bt.fence, s_bt.use[u].done = ++s_bt.submitted);
}
static float bt_gpu_ms(u32 part)      /* of the last run of this half's list */
{
    const u64* q = NULL; const D3D12_RANGE rr = { part * 16u, part * 16u + 16u }, none = { 0, 0 }; float ms = 0;
    if (s_gt.state != 1 || FAILED(s_gt.buf->lpVtbl->Map(s_gt.buf, 0, &rr, (void**)&q)) || !q) return 0;
    if (q[part * 2u + 1u] > q[part * 2u]) ms = (float)((double)(q[part * 2u + 1u] - q[part * 2u]) * 1e3 / (double)s_gt.freq);
    s_gt.buf->lpVtbl->Unmap(s_gt.buf, 0, &none);
    return ms;
}
static void bt_sleep(double s)
{
    LARGE_INTEGER at; at.QuadPart = -(LONGLONG)(s * 1e7);
    if (s > 0.0002 && s_bt.timer && SetWaitableTimer(s_bt.timer, &at, 0, NULL, NULL, FALSE)) WaitForSingleObject(s_bt.timer, 200);
}

/* Pictures to compare, every so many: the title's own N-1, N and N+1, and extra ones that should look like N-1 (t = -1), like
 * N (t = 0) and nearly like N+1 (t = 1). */
static struct { char dir[260]; u32 every; ID3D12Resource* buf; u32 pitch, w, h; char name[300]; int full; } s_shot;
static void bt_shot(ID3D12GraphicsCommandList* l, u32 fi, const char* name, u64 id)
{
    if (s_out.hdr) return;
    if (!s_shot.buf || s_shot.w != s_out.w || s_shot.h != s_out.h) {
        if (s_shot.buf) s_shot.buf->lpVtbl->Release(s_shot.buf);
        s_shot.w = s_out.w; s_shot.h = s_out.h; s_shot.pitch = (s_out.w * 4u + 255u) & ~255u;
        D3D12_HEAP_PROPERTIES hp = {0}; hp.Type = D3D12_HEAP_TYPE_READBACK; D3D12_RESOURCE_DESC rd = {0};
        rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; rd.Width = (u64)s_shot.pitch * s_shot.h; rd.Height = 1; rd.DepthOrArraySize = 1; rd.MipLevels = 1; rd.SampleDesc.Count = 1; rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if (FAILED(s_d3d.device->lpVtbl->CreateCommittedResource(s_d3d.device, &hp, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_COPY_DEST, NULL, &IID_ID3D12Resource, (void**)&s_shot.buf))) { s_shot.buf = NULL; return; }
    }
    D3D12_TEXTURE_COPY_LOCATION d = {0}, s = {0};
    d.pResource = s_shot.buf; d.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; d.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    d.PlacedFootprint.Footprint.Width = s_shot.w; d.PlacedFootprint.Footprint.Height = s_shot.h; d.PlacedFootprint.Footprint.Depth = 1; d.PlacedFootprint.Footprint.RowPitch = s_shot.pitch;
    s.pResource = s_out.bb[fi]; s.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    gx_barrier(l, s_out.bb[fi], D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_COPY_SOURCE);
    l->lpVtbl->CopyTextureRegion(l, &d, 0, 0, 0, &s, NULL);
    gx_barrier(l, s_out.bb[fi], D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_PRESENT);
    snprintf(s_shot.name, sizeof s_shot.name, "%s/%06llu_%s_%ux%u.raw", s_shot.dir, (unsigned long long)id, name, s_shot.w, s_shot.h); s_shot.full = 1;
}
static void bt_shot_save(void)
{
    if (!s_shot.full) return;
    s_shot.full = 0; bt_until(s_bt.submitted);
    const u8* m = NULL; const D3D12_RANGE none = { 0, 0 };
    if (FAILED(s_shot.buf->lpVtbl->Map(s_shot.buf, 0, NULL, (void**)&m)) || !m) return;
    FILE* const f = fopen(s_shot.name, "wb");
    if (f) { for (u32 y = 0; y < s_shot.h; y++) fwrite(m + (size_t)y * s_shot.pitch, 4, s_shot.w, f); fclose(f); }
    s_shot.buf->lpVtbl->Unmap(s_shot.buf, 0, &none);
}
static void bt_shoot(void)      /* with the lock held, before the base is shown */
{
    static u64 seen; const u64 id = s_bt.base.id, k = id % s_shot.every;
    if (id == seen || !s_bt.base.live || (k > 1 && k != s_shot.every - 1u)) return;
    seen = id;
    while (s_d3d.fence->lpVtbl->GetCompletedValue(s_d3d.fence) < s_bt.base.fence) SwitchToThread();
    if (s_bt.base.clean) { bt_real(s_bt.base.fi, -1, "real", id); bt_shot_save(); }
    if (k || !s_bt.base.extras) return;
    if (!s_bt.base.matched) s_bt.base.matched = bt_match(s_bt.base.f, s_bt.base.p, s_bt.base.step) ? 1 : -1;
    if (s_bt.base.matched < 0) return;
    static const struct { float t; const char* name; } at[] = { { -1, "last" }, { 1, "next" }, { 0, "same" } };
    for (int i = 0; i < 3; i++) if (bt_extra(at[i].t, -1, at[i].name)) bt_shot_save();
}

/* Of the display the window is on, which can change without a new swap chain. The mode's own number is rounded (74 for 74.97),
 * so the exact one is asked for when it changes. */
static double bt_exact_rate(const char* name)
{
    static DISPLAYCONFIG_PATH_INFO p[32]; static DISPLAYCONFIG_MODE_INFO m[64]; UINT32 np = 32, nm = 64;
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &np, p, &nm, m, NULL) != ERROR_SUCCESS) return 0;
    for (UINT32 i = 0; i < np; i++) {
        DISPLAYCONFIG_SOURCE_DEVICE_NAME n; char s[64]; memset(&n, 0, sizeof n);
        n.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME; n.header.size = sizeof n; n.header.adapterId = p[i].sourceInfo.adapterId; n.header.id = p[i].sourceInfo.id;
        if (DisplayConfigGetDeviceInfo(&n.header) != ERROR_SUCCESS) continue;
        snprintf(s, sizeof s, "%ls", n.viewGdiDeviceName);
        if (!strcmp(s, name) && p[i].targetInfo.refreshRate.Denominator) return (double)p[i].targetInfo.refreshRate.Numerator / (double)p[i].targetInfo.refreshRate.Denominator;
    }
    return 0;
}
static void bt_refresh_rate(void)
{
    static HMONITOR on; static DWORD hz;
    MONITORINFOEXA mi; DEVMODEA dm; memset(&mi, 0, sizeof mi); mi.cbSize = sizeof mi; memset(&dm, 0, sizeof dm); dm.dmSize = sizeof dm;
    const HMONITOR m = MonitorFromWindow(s_d3d.hwnd, MONITOR_DEFAULTTONEAREST);
    if (!GetMonitorInfoA(m, (MONITORINFO*)&mi) || !EnumDisplaySettingsA(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm) || dm.dmDisplayFrequency < 2) { if (s_bt.refresh < 1) s_bt.refresh = 60; return; }
    if (m == on && dm.dmDisplayFrequency == hz) return;
    on = m; hz = dm.dmDisplayFrequency;
    const double r = bt_exact_rate(mi.szDevice);
    s_bt.refresh = fabs(r - hz) < 1.5 ? r : hz;
    if (getenv("RSX_FPS_LOG")) fprintf(stderr, "[FPS] the display is at %.3f Hz%c", s_bt.refresh, 10);
}
/* The display's beat. The thread notices a refresh a little sooner or later each time; what a picture shows must not wobble with
 * that. A display with variable refresh shows a picture when it comes, not at a beat: its pictures lie anywhere between two. */
static double bt_beat(double now, double period)
{
    static double at; double n = floor((now - at) / period + 0.5); if (n < 1) n = 1;
    const double off = now - (at + n * period), part = fabs(off) / period;
    if (n > 1.5 && n < 12 && part <= 0.5) s_bt.grid += 0.03 * (part - s_bt.grid);        /* a quarter on average, or nearly nothing */
    const int vrr = s_bt.grid > 0.14 ? 1 : s_bt.grid < 0.07 ? 0 : s_bt.vrr;
    if (vrr != s_bt.vrr) { s_bt.vrr = vrr; if (getenv("RSX_FPS_LOG")) fprintf(stderr, "[FPS] the display %s%c", vrr ? "shows a picture when it comes" : "keeps a fixed beat", 10); }
    if (part > (vrr ? 0.1 : 0.5)) return at = now;
    s_bt.log.off += fabs(off); s_bt.log.beats++; if (fabs(off) > s_bt.log.off_most) s_bt.log.off_most = fabs(off);
    return at += n * period + 0.1 * off;
}

/* How many pictures there is time for in each of the title's, its own included. q: how much of the time may be used. */
static int bt_fits(double step_ms, int even, double cap, double q)
{
    const double own = s_bt.own, each = bt_each_ms(); int k = 1;
    if (s_bt_behind > 1 && !s_bt.test) return 1;
    for (; k < 32 && (k + 1) <= step_ms * 1e-3 * cap * 1.02; k++) {
        const int n = k + 1; const double p = step_ms / n;
        if (own + (n - 1) * each > q * step_ms || each > 0.95 * p) break;
        /* the last extra begins when the picture before it is shown, and is done before the title's next one comes */
        if ((even ? own + 2 * each + BT_SPARE + (n - 3) * p : own + each + BT_SPARE + (n - 2) * p) > step_ms) break;
    }
    return k;
}
static int bt_share(double step, int even, double cap)
{
    const int most = bt_fits(step * 1e3, even, cap, 0.90), sure = bt_fits(step * 1e3, even, cap, 0.80); int* const k = &s_bt.share[even];
    if (*k > most || *k < 1) *k = most; else if (*k < sure) *k = sure;
    return *k;
}
/* One picture at its moment, when the card has its hands full. In play the title's picture comes first and the ones after it look
 * ahead; at 30 a second the ones before it come first. Returns 0 if there is nothing to show yet: *wait is what to wait for. */
static int bt_beat_one(double cap, double* at, u64* shown, u64* last, u32* last_part, HANDLE* wait, int* slot)
{
    int did = 0; double when = 0;
    const u32 to = s_d3d.swap_chain->lpVtbl->GetCurrentBackBufferIndex(s_d3d.swap_chain);
    if (s_shot.every && s_bt.base.live) bt_shoot();
    const double step = s_bt.base.step > 0.004 && s_bt.base.step < 0.12 ? s_bt.base.step : 1 / 60.0, start = s_bt.base.s + s_bt.lag + s_bt.delay;
    const int even = s_bt.base.even, k = bt_share(step, even, cap), live = s_bt.base.live; const double p = step / k;
    if (fabs(*at - start) > 0.15) *at = start - step;
    if (live && s_d3d.fence->lpVtbl->GetCompletedValue(s_d3d.fence) < s_bt.base.fence) {
        s_d3d.fence->lpVtbl->SetEventOnCompletion(s_d3d.fence, s_bt.base.fence, s_bt.wake); *wait = s_bt.wake; return 0;
    }
    if (live && s_bt.base.extras && k > 1 && !s_bt.base.matched) { s_bt.base.matched = bt_match(s_bt.base.f, s_bt.base.p, step) ? 1 : s_bt.hurry ? 0 : -1; if (s_bt.base.matched < 0) s_bt.log.cuts++; }
    const double now = bt_now(), each = bt_each_ms() * 1e-3;
    if (live && s_bt.base.extras && k > 1 && s_bt.base.matched > 0) {
        int j = (int)ceil((*at + 0.5 * p - start) / p); if (j < 1 - k) j = 1 - k;
        for (; j < k; j++) if ((!j && *shown != s_bt.base.id) || start + j * p >= now + (!j && s_bt.base.saved ? 0 : each) - 0.25 * p) break;
        static u64 told; const int first = told != s_bt.base.id;               /* late: counted once for a picture */
        if (j >= k) { if (first && *at < start + (even ? 0 : k - 1) * p - 0.5 * p) { s_bt.log.late[0]++; told = s_bt.base.id; } return 0; }
        when = start + j * p;
        if (!j && (s_bt.base.clean || s_bt.base.saved)) { bt_real(s_bt.base.clean ? s_bt.base.fi : FRAME_COUNT, (int)to, NULL, 0); did = 1; }
        else if (now + each > s_bt.base.s + s_bt.lag + step + 0.001) { if (first) { s_bt.log.late[1]++; told = s_bt.base.id; } return 0; }      /* it would be in the way of the title's next picture */
        else if (bt_extra((float)j / (float)k, (int)to, NULL)) { *last = s_bt.submitted; *last_part = s_bt.base.part; did = 2; }
        else return 0;
        *shown = s_bt.base.id; if (s_bt.show.id <= *shown) s_bt.show.want = 0;
    } else if (s_bt.show.want && s_bt.show.id > *shown && !(live && s_bt.base.extras && k > 1 && !s_bt.base.matched)) {      /* the title's own, for as long as its extra pictures would stand */
        when = even ? start - (k - 1) * p : start; if (when < *at + 0.5 * p) when = *at + 0.5 * p;
        bt_real(s_bt.show.fi, (int)to, NULL, 0); *shown = s_bt.show.id; s_bt.show.want = 0; did = 1;
    }
    if (!did) return 0;
    *at = when;
    LeaveCriticalSection(&s_bt.lock);
    if (did == 2) bt_until(*last);
    if (!*slot && s_bt.mode == BT_DISPLAY) WaitForSingleObject(s_bt.slot, 100);     /* the display has taken the picture before. Only now: this one could be drawn meanwhile */
    *slot = 0;
    double left = when - bt_now(); if (left > 0.05) left = 0.05;
    const double until = bt_now() + left; if (left > 0.0004) bt_sleep(left - 0.0003); while (bt_now() < until) SwitchToThread();
    bt_flip(did == 2 || s_bt.mode != BT_DISPLAY);
    const double off = fabs(bt_now() - when); s_bt.log.off += off; s_bt.log.beats++; if (off > s_bt.log.off_most) s_bt.log.off_most = off;
    s_bt.flips++; if (did == 2) s_bt.log.extra++; else s_bt.log.shown_real++;
    EnterCriticalSection(&s_bt.lock);
    return did;
}

/* Present shows a picture for 4 refreshes at most. One step further there are no extra pictures: the title needs the whole card. */
#define BT_NONE 5
static DWORD WINAPI bt_thread(LPVOID unused)
{
    const char* const re = getenv("RSX_FPS_ROOM"); const double room_most = re && atoi(re) > 0 ? atoi(re) * 0.01 : 0.93;   /* of the card's time */
    (void)unused; SetThreadDescription(GetCurrentThread(), L"RSX display"); SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
    int slot = 0, over = 0; u32 last_part = 0; u64 last = 0, shown = 0; double due = 0, hold = 0, rest = 10, check = bt_now(), looked = check, tick = 0, seen = 0, extra_ms = 0, busy = 0, flipped = 0, wait0 = 0; u32 real0 = 0; int why = 3;
    const HANDLE wait_slot = s_bt.slot;
    s_bt.log.from = check; double at = 0; u64 own_id = 0;
    while (!s_bt.quit) {
        if (!slot && s_bt.mode == BT_DISPLAY && !s_bt.beat) {                                 /* the display took the last picture */
            if (WaitForSingleObject(wait_slot, 100) == WAIT_TIMEOUT) continue;
            slot = 1; tick = bt_beat(bt_now(), s_bt.every / s_bt.refresh);
        }
        double now = bt_now();
        if (last && bt_done(last)) { const double ms1 = bt_gpu_ms(last_part); extra_ms = extra_ms > 0 && now - seen < 0.5 ? extra_ms + (ms1 > extra_ms ? 0.5 : 0.1) * (ms1 - extra_ms) : ms1; busy += ms1; s_bt.log.gpu_ms += ms1; last = 0; seen = now; s_bt.each = extra_ms; s_bt_each_at = now; }
        if (own_id != s_bt.base.id) { own_id = s_bt.base.id; s_bt.own += (s_bt.own > 0 ? 0.1 : 1) * (s_bt_gpu_ms - s_bt.own); }
        if (now - looked > 2) { bt_refresh_rate(); looked = now; }
        if (now - check > 0.5) {                                                /* is there room on the graphics card? */
            const u32 real = s_bt.log.real - real0; real0 = s_bt.log.real;
            {   /* behind in two looks running: no more extra pictures than the display shows. In four more: none. Four good looks: back a step. */
                static int bad, good; const LONG n = InterlockedExchange(&s_bt_frames, 0), late = InterlockedExchange(&s_bt_late, 0);
                const int was = s_bt_behind;
                if (n >= 5 && late * 100 > n * 15) { good = 0; bad++; if (!s_bt_behind && bad >= 2) { s_bt_behind = 1; bad = 0; } else if (s_bt_behind == 1 && bad >= 4) { s_bt_behind = 2; bad = 0; } }
                else { bad = 0; if (++good >= 4 && s_bt_behind) { s_bt_behind--; good = 0; } }
                if (was != s_bt_behind && getenv("RSX_FPS_LOG")) fprintf(stderr, "[FPS] the game is %s its rate: %s%c", s_bt_behind > was ? "behind" : "back at", s_bt_behind == 2 ? "no extra pictures" : s_bt_behind ? "no more extra pictures than the display shows" : "extra pictures as asked", 10);
            }
            const double each = now - seen < 1 ? extra_ms : s_bt.own * 0.6;     /* it runs slower when it has little to do */
            const double cap = s_bt.mode == BT_DISPLAY ? s_bt.refresh : s_bt.mode == BT_NUMBER ? s_bt.ask : 200, both = (each + s_bt.own) * 1e-3 * cap;       /* in pictures */
            const int beat = !s_bt.test && (s_bt.mode != BT_DISPLAY || s_bt.vrr) && both > (s_bt.beat ? 0.75 : 0.9);
            if (beat != s_bt.beat) {
                s_bt.beat = beat; s_bt.every = 1; at = 0;
                if (getenv("RSX_FPS_LOG")) fprintf(stderr, "[FPS] %s (the title's picture takes %.1f ms, an extra one %.1f)%c", beat ? "on the beat of the title's pictures" : "free", s_bt.own, each, 10);
            }
            const double load = (busy + (double)real * each) * 1e-3 / (now - check), rate = (double)real / (now - check);
            over = s_bt.mode == BT_DISPLAY && !beat && (load > room_most || (s_bt.every < BT_NONE && both > 0.97 * s_bt.every)) ? over + 1 : 0;
            if (over >= 2 && s_bt.every < BT_NONE) {
                s_bt.every++; over = 0; hold = now + rest;
                static int log = -1; if (log < 0) log = getenv("RSX_FPS_LOG") != NULL;
                if (log) fprintf(stderr, s_bt.every == BT_NONE ? "[FPS] the graphics card is %.0f%% busy: no extra pictures (%d) for %.0f s\n" : "[FPS] the graphics card is %.0f%% busy: a picture every %d refreshes for %.0f s\n", load * 100, s_bt.every, rest);
                rest = rest < 40 ? rest * 2 : 60;
            } else if (s_bt.every > 1 && now > hold && each * 1e-3 * (s_bt.refresh / (s_bt.every - 1) + rate) < room_most - 0.13 && both < 0.87 * (s_bt.every - 1)) { s_bt.every--; hold = now + 1; }
            if (now > hold + 60) rest = 10;
            busy = 0; check = now;
        }
        if (now - s_bt.log.from > 5) {
            static int log = -1; if (log < 0) log = getenv("RSX_FPS_LOG") != NULL;
            const double s = now - s_bt.log.from; const u32 x = s_bt.log.extra ? s_bt.log.extra : 1;
            if (log) fprintf(stderr, "[FPS] %.1f shown a second: %.1f extra, %.1f the game's, which made %.1f (%u not shown, %u cuts) | an extra: %.2f ms to write, %.2f ms on the card, the game's %.2f | late: %u the game's picture (%.1f ms), %u lock, %u nothing, %u other | put back %u surfaces, %u pictures | alone: %u (%s %d), stopped: %u | beat off by %.2f ms, at most %.2f\n",
                    (s_bt.log.extra + s_bt.log.shown_real) / s, s_bt.log.extra / s, s_bt.log.shown_real / s, s_bt.log.real / s, s_bt.log.dropped, s_bt.log.cuts, s_bt.log.write_ms / x, s_bt.log.gpu_ms / x, s_bt_gpu_ms, s_bt.log.late[0], s_bt.log.wait_ms / (s_bt.log.late[0] ? s_bt.log.late[0] : 1), s_bt.log.late[1], s_bt.log.late[2], s_bt.log.late[3], s_bt.log.back, s_bt.log.again, s_bt.log.odd, s_bt.log.why ? s_bt.log.why : "", s_bt.log.why_k, s_bt.log.stops, s_bt.log.off * 1e3 / (s_bt.log.beats ? s_bt.log.beats : 1), s_bt.log.off_most * 1e3);
            memset(&s_bt.log, 0, sizeof s_bt.log); s_bt.log.from = now; real0 = 0;
        }
        if (last) { bt_until(last); continue; }                                 /* its constants are in use */
        if (s_bt.beat) {
            HANDLE wait = s_bt.news; const double cap = s_bt.mode == BT_DISPLAY ? s_bt.refresh : s_bt.mode == BT_NUMBER ? s_bt.ask : 1000;
            EnterCriticalSection(&s_bt.chain); EnterCriticalSection(&s_bt.lock);
            const int did = bt_beat_one(cap, &at, &shown, &last, &last_part, &wait, &slot);
            LeaveCriticalSection(&s_bt.lock); LeaveCriticalSection(&s_bt.chain);
            if (did) { flipped = 0; due = 0; } else WaitForSingleObject(wait, 20);
            continue;
        }
        if (s_bt.mode != BT_DISPLAY) {
            if (now < due) { bt_sleep(due - now); if (bt_now() < due) SwitchToThread(); }
            tick = now = bt_now();
        }
        EnterCriticalSection(&s_bt.chain); EnterCriticalSection(&s_bt.lock);
        if (s_shot.every && s_bt.base.live) bt_shoot();
        const u32 to = s_d3d.swap_chain->lpVtbl->GetCurrentBackBufferIndex(s_d3d.swap_chain);
        int did = 0; HANDLE wait = s_bt.news; DWORD ms = 50;
        const double want = s_bt.mode == BT_DISPLAY ? s_bt.refresh / s_bt.every : s_bt.mode == BT_NUMBER ? s_bt.ask : s_bt_behind ? s_bt.refresh : 1000;
        const int extras = s_bt.base.live && s_bt.base.extras && s_bt.base.matched >= 0 && (want * s_bt.base.step > 1.08 || s_bt.test) && s_bt.every < BT_NONE && (s_bt_behind < 2 || s_bt.test);
        if (extras) {
            if (s_d3d.fence->lpVtbl->GetCompletedValue(s_d3d.fence) < s_bt.base.fence) {
                s_d3d.fence->lpVtbl->SetEventOnCompletion(s_d3d.fence, s_bt.base.fence, s_bt.wake); wait = s_bt.wake; ms = 20; if (why == 3) { why = 0; wait0 = now; }
            } else {
                if (!s_bt.base.matched) { s_bt.base.matched = bt_match(s_bt.base.f, s_bt.base.p, s_bt.base.step) ? 1 : s_bt.hurry ? 0 : -1; if (s_bt.base.matched < 0) s_bt.log.cuts++; }
                double t = (tick - s_bt.lag - s_bt.delay - s_bt.base.s) / s_bt.base.step;
                if (s_bt.test) { static u32 n; t = (n++ % 5u) * 0.25 - 0.5; }
                if (s_bt.base.matched > 0 && t <= 1.02) {
                    if (t < -1) t = -1;
                    if (fabs(t) < 0.03 && s_bt.base.clean) { bt_real(s_bt.base.fi, (int)to, NULL, 0); did = 1; }
                    else if (bt_extra((float)t, (int)to, NULL)) { last = s_bt.submitted; last_part = s_bt.base.part; did = 2; }
                    else { wait = NULL; if (why == 3) why = 1; }
                    if (did) { shown = s_bt.base.id; if (s_bt.show.id <= shown) s_bt.show.want = 0; }
                }
            }
        }
        if (!did && s_bt.show.want && s_bt.show.id > shown && !(extras && s_bt.base.matched >= 0)) {     /* the title's own */
            bt_real(s_bt.show.fi, (int)to, NULL, 0); shown = s_bt.show.id; s_bt.show.want = 0; did = 1;
        }
        LeaveCriticalSection(&s_bt.lock);
        if (did) {
            bt_flip(did == 2 || (extras && s_bt.mode != BT_DISPLAY)); slot = 0;
            s_bt.flips++; if (did == 2) s_bt.log.extra++; else s_bt.log.shown_real++;
            const double each = extra_ms * 1e-3, room = 0.85 - each / (s_bt.base.step > 0.004 ? s_bt.base.step : 0.0167);
            const double least = room > 0.05 ? each / room : 0.1, ask = s_bt.mode == BT_NUMBER ? 1 / s_bt.ask : s_bt_behind && s_bt.refresh > 1 ? 1 / s_bt.refresh : 0;
            due = (due > now - 0.05 ? due : now) + (ask > least ? ask : s_bt.mode == BT_DISPLAY ? 0 : least);
            if (due < now) due = now;
        }
        if (did) {
            const double at = bt_now();
            if (flipped > 0 && (at - flipped) * s_bt.refresh > 1.6 * s_bt.every && s_bt.mode == BT_DISPLAY) { s_bt.log.late[why]++; if (!why) s_bt.log.wait_ms += (at - wait0) * 1e3; }
            flipped = at; why = 3;
        } else if (wait == s_bt.news && why == 3) why = 2;
        LeaveCriticalSection(&s_bt.chain);
        if (!did && wait) { WaitForSingleObject(wait, ms); if (wait == s_bt.news) { const double p = s_bt.every / s_bt.refresh; tick = s_bt.mode == BT_DISPLAY ? tick + p * floor((bt_now() - tick) / p) : bt_now(); } }
    }
    return 0;
}

/* ---- Start, resize, stop ---- */

/* Before the swap chain is described. */
static void bt_begin(void)
{
    const char* const e = getenv("RSX_FPS"); const char* const rec = getenv("RSX_RECORD_THREAD");
    s_bt_on = 0;
    if (!e || !*e || !strcmp(e, "0")) return;
    s_bt.ask = atof(e); s_bt.mode = !_stricmp(e, "display") ? BT_DISPLAY : !_stricmp(e, "max") ? BT_MAX : s_bt.ask >= 30 ? BT_NUMBER : 0;
    if (!s_bt.mode) { fprintf(stderr, "[FPS] RSX_FPS=%s: display, max, or a number from 30\n", e); return; }
    if (!gpu_overlap() || (rec && *rec != '0' && *rec)) { fprintf(stderr, "[FPS] RSX_FPS needs GPU_OVERLAP on and RSX_RECORD_THREAD off\n"); return; }
    {   /* Two processors or fewer are all taken by the title: the thread that shows extra pictures would stand in its way. RSX_FPS_FORCE=1 shows them all the same. */
        DWORD_PTR own = 0, all = 0; unsigned n = 0; const char* const force = getenv("RSX_FPS_FORCE");
        if (GetProcessAffinityMask(GetCurrentProcess(), &own, &all)) for (; own; own &= own - 1) n++;
        if (n && n <= 2 && !(force && *force == '1')) { fprintf(stderr, "[FPS] %u processors: no extra pictures (RSX_FPS=%s is left aside)\n", n, e); return; }
    }
    s_bt_on = 1;
}
static int bt_buffers(void)     /* the swap chain's buffers; the thread is held off by s_bt.chain */
{
    for (u32 i = 0; i < BT_BUFFERS; i++) if (FAILED(s_d3d.swap_chain->lpVtbl->GetBuffer(s_d3d.swap_chain, i, &IID_ID3D12Resource, (void**)&s_bt.back[i]))) return 0;
    if (!s_bt.kept) s_bt.kept = gx_texture(s_out.w, s_out.h, gx_out_format(), D3D12_RESOURCE_STATE_PRESENT, NULL);
    bt_refresh_rate();
    return 1;
}
static void bt_chain(int hold)  /* the backend's thread changes the swap chain */
{
    if (!s_bt_on || !s_bt.thread) return;
    if (!hold) { LeaveCriticalSection(&s_bt.chain); return; }
    bt_cancel(); while (!TryEnterCriticalSection(&s_bt.chain)) rec_wait();
    s_bt.show.want = 0; bt_wait_for(s_bt.submitted);
    for (u32 i = 0; i < BT_BUFFERS; i++) if (s_bt.back[i]) { s_bt.back[i]->lpVtbl->Release(s_bt.back[i]); s_bt.back[i] = NULL; }
    if (s_bt.kept) { s_bt.kept->lpVtbl->Release(s_bt.kept); s_bt.kept = NULL; }
}
/* Once everything else is there. */
static int bt_start(void)
{
    ID3D12Device* const v = s_d3d.device; LARGE_INTEGER q; QueryPerformanceFrequency(&q); s_bt.freq = (double)q.QuadPart; int ok = 1;
    InitializeCriticalSection(&s_bt.lock); InitializeCriticalSection(&s_bt.chain);
    s_bt.news = CreateEventA(NULL, FALSE, FALSE, NULL); s_bt.wake = CreateEventA(NULL, FALSE, FALSE, NULL); s_bt.wake_back = CreateEventA(NULL, FALSE, FALSE, NULL);
    s_bt.timer = CreateWaitableTimerExW(NULL, NULL, 2 /* high resolution */, TIMER_ALL_ACCESS);
    s_bt.state = calloc(BT_STATES, sizeof *s_bt.state); s_bt.layout = calloc(BT_LAYOUTS, sizeof *s_bt.layout); s_bt.layouts = 1; s_bt.vs = calloc(VP_VS_CACHE, sizeof *s_bt.vs);
    ok &= s_bt.state && s_bt.layout && s_bt.vs;
    for (int i = 0; i < 3; i++) { s_bt.f[i] = calloc(1, sizeof(BtFrame)); ok &= s_bt.f[i] && (s_bt.f[i]->row = malloc(BT_ROWS_MAX * 16u)); if (ok) { s_bt.f[i]->serial = 1; s_bt.f[i]->whole = 1; } }
    ok &= SUCCEEDED(v->lpVtbl->CreateFence(v, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void**)&s_bt.fence));
#define BT_LIST(a_, l_) (ok &= SUCCEEDED(v->lpVtbl->CreateCommandList(v, 0, D3D12_COMMAND_LIST_TYPE_DIRECT, a_, NULL, &IID_ID3D12GraphicsCommandList, (void**)&(l_))) && SUCCEEDED((l_)->lpVtbl->Close(l_)))
#define BT_ALLOC(a_) (ok &= SUCCEEDED(v->lpVtbl->CreateCommandAllocator(v, D3D12_COMMAND_LIST_TYPE_DIRECT, &IID_ID3D12CommandAllocator, (void**)&(a_))))
    s_bt.list[0] = s_d3d.cmd_list; if (ok) BT_LIST(s_d3d.cmd_allocators[1], s_bt.list[1]);
    for (int i = 0; i < 2 && ok; i++) { BT_ALLOC(s_bt.post_alloc[i]); if (ok) BT_LIST(s_bt.post_alloc[i], s_bt.post[i]); }
    for (int i = 0; i < 6 && ok; i++) { BT_ALLOC(s_bt.use[i].alloc); if (ok) BT_LIST(s_bt.use[i].alloc, s_bt.use[i].head); if (ok) BT_LIST(s_bt.use[i].alloc, s_bt.use[i].tail); }
#undef BT_LIST
#undef BT_ALLOC
    IDXGISwapChain2* const sc = (IDXGISwapChain2*)s_d3d.swap_chain;
    if (ok) { sc->lpVtbl->SetMaximumFrameLatency(sc, 1); s_bt.slot = sc->lpVtbl->GetFrameLatencyWaitableObject(sc); }
    { const char* e = getenv("RSX_FPS_TEST"); s_bt.test = e ? atoi(e) : 0; e = getenv("RSX_FPS_SHOTS"); const char* c = e ? strrchr(e, ':') : NULL;
      if (c && atoi(c + 1) > 3) { snprintf(s_shot.dir, sizeof s_shot.dir, "%.*s", (int)(c - e), e); s_shot.every = (u32)atoi(c + 1); } }
    s_bt.delay = 0.008; s_bt.every = 1;
    if (ok && s_bt.slot) s_bt.thread = CreateThread(NULL, 1 << 20, bt_thread, NULL, 0, NULL);
    if (!s_bt.thread) { fprintf(stderr, "[FPS] RSX_FPS could not start\n"); return 0; }
    char what[32]; snprintf(what, sizeof what, s_bt.mode == BT_NUMBER ? "%.0f a second" : s_bt.mode == BT_MAX ? "as many as fit" : "one per refresh", s_bt.ask);
    fprintf(stderr, "[FPS] pictures in between the game's own: %s, the display is at %.0f Hz\n", what, s_bt.refresh);
    return 1;
}
static void bt_stop(void)
{
    if (!s_bt_on || !s_bt.thread) return;
    bt_cancel(); InterlockedExchange(&s_bt.quit, 1); SetEvent(s_bt.news);
    for (int i = 0; i < 300 && WaitForSingleObject(s_bt.thread, 10) == WAIT_TIMEOUT; i++) rec_wait();
    for (u32 i = 0; i < BT_BUFFERS; i++) if (s_bt.back[i]) { s_bt.back[i]->lpVtbl->Release(s_bt.back[i]); s_bt.back[i] = NULL; }
    if (s_bt.kept) { s_bt.kept->lpVtbl->Release(s_bt.kept); s_bt.kept = NULL; }
    s_bt_on = 0;
}
