/* A title that is late with its sound: the ring waits for it, a bridge plays, and
 * nothing clicks. Windows only; no device and no thread are started.
 *
 * clang -std=gnu17 -I include libs/audio/tests/test_audio_late.c
 *   -Wl,/OPT:REF -o test_audio_late.exe */
#include "../cellAudio.c"
#undef NDEBUG
#include <assert.h>
#include <math.h>

uint8_t* vm_base;
uint32_t ppu_vm_size;
int g_resv_store_active;
uint32_t g_ww_lo, g_ww_hi;
void ppu_resv_break_store(uint64_t ea) { (void)ea; }
void ps3_ww_report_inline(uint32_t a, uint64_t v, int w) { (void)a; (void)v; (void)w; }
int spu_coh_is_reserved(uint32_t a) { (void)a; return 0; }
void spu_coh_notify_write(uint32_t a) { (void)a; }
void spu_lockline_lock(void) {}
void spu_lockline_unlock(void) {}
int sys_event_queue_push_by_id(uint32_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e) { (void)a; (void)b; (void)c; (void)d; (void)e; return 0; }
uint32_t sys_event_queue_create_direct(uint64_t key, int32_t size) { (void)key; (void)size; return 0; }
uint32_t sys_event_find_queue_by_key(uint64_t k) { (void)k; return 0; }

enum { BLOCKS = 8 };
static u32 written;     /* frames the title has mixed */
static void title_mixes(AudioPortSlot* port)
{
    float* b = port->buffer + (written / CELL_AUDIO_BLOCK_SAMPLES % BLOCKS) * CELL_AUDIO_BLOCK_SAMPLES * 2;
    for (u32 i = 0; i < CELL_AUDIO_BLOCK_SAMPLES; i++, written++) {
        const float f = 0.5f * sinf((float)written * 6.2831853f * 220.0f / 48000.0f) + 1e-6f;
        u32 v; memcpy(&v, &f, 4); v = _byteswap_ulong(v);
        memcpy(&b[i * 2], &v, 4); memcpy(&b[i * 2 + 1], &v, 4);
    }
}
static float last, step;     /* the largest step between two samples that were played */
static void played(void)
{
    for (u32 i = 0; i < CELL_AUDIO_BLOCK_SAMPLES; i++) {
        const float d = fabsf(s_mix_buffer[i * 2] - last);
        if (d > step) step = d;
        last = s_mix_buffer[i * 2];
    }
}
static void take(void) { audio_mix_one_block(); audio_cover_done(); played(); }

int main(void)
{
    mutex_init(&s_audio_mutex);
    vm_base = calloc(1, 0x1000);
    s_wasapi_buf_frames = 2880;
    const int full = 256, low = 2880 - 500, waits = 2880 - 800;
    AudioPortSlot* port = &s_ports[0];
    port->in_use = port->running = 1;
    port->param.nChannel = 2; port->param.nBlock = BLOCKS; port->param.level = 1.0f;
    port->buffer = calloc(BLOCKS * CELL_AUDIO_BLOCK_SAMPLES * 2, sizeof(float));
    s_ports[1] = *port; s_ports[1].buffer = calloc(BLOCKS * CELL_AUDIO_BLOCK_SAMPLES * 2, sizeof(float));   /* never plays */

    assert(audio_hold(full) == AUDIO_WAIT && audio_hold(low) == AUDIO_TAKE);   /* silence: the device sets the pace */
    take();
    written = 256;                                                            /* block 1 is the next one to be read */
    for (int i = 0; i < 4; i++) title_mixes(port);
    for (int i = 0; i < 3; i++) { Sleep(5); assert(audio_hold(low) == AUDIO_TAKE); take(); if (!i) step = 0; }
    const float smooth = step; const unsigned long long gaps = g_audio_gaps;

    /* One block is left: the title is late. */
    assert(audio_hold(waits) == AUDIO_WAIT && audio_hold(low) == AUDIO_COVER);   /* the device's own buffer first */
    const u64 at = port->read_index;
    for (int i = 0; i < 12; i++) { assert(audio_hold(low) == AUDIO_COVER); audio_cover(); played(); }
    assert(port->read_index == at && last == 0.0f);                           /* it waited, and the bridge has faded out */
    title_mixes(port);
    assert(audio_hold(low) == AUDIO_TAKE && g_audio_lates == 1 && g_audio_covers == 13); take(); take();
    assert(g_audio_gaps == gaps && step < smooth * 2.5f);             /* no gap, no click */

    /* A short bridge, cut by the next real block. */
    title_mixes(port); title_mixes(port); audio_hold(low); take();
    assert(audio_hold(low) == AUDIO_COVER); audio_cover(); played();
    title_mixes(port); assert(audio_hold(low) == AUDIO_TAKE); take(); take();
    assert(step < smooth * 2.5f);
    const float bridged = step;

    /* The sound ended: after AUDIO_LATE_MS the device sets the pace again. */
    assert(audio_hold(low) == AUDIO_COVER);
    Sleep(170);
    assert(audio_hold(low) == AUDIO_TAKE); take();
    assert(audio_hold(low) == AUDIO_TAKE && g_audio_gaps == gaps + 1);
    printf("PASS (largest step %.4f with bridges, %.4f without)\n", bridged, smooth);
    return 0;
}
