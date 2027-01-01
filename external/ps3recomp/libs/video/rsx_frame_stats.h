/* One presented frame, for a host that keeps its own performance log. Set
 * g_rsx_frame_hook before the first frame. It is called on the graphics thread
 * after each present, so it must return at once: no files, no locks. Every
 * time except gpu is taken anyway; gpu costs two timestamps in one batch of 16. ms. */
#ifndef RSX_FRAME_STATS_H
#define RSX_FRAME_STATS_H
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    double   t;          /* end of the present */
    double   render;     /* in render_frame, with the three waits below in it */
    double   gpuwait;    /* waiting for the GPU before a batch */
    double   present, nextwait;
    double   compile;    /* waiting for pipelines that were not ready (compiles: how many) */
    double   gpu;        /* the GPU's own time for one batch, 0 when it was not measured */
    double   hold;       /* the game's frame limit holding the queue */
    unsigned flips, draws, batches, compiles;
    void*    device;     /* ID3D12Device* */
} rsx_frame_stats;
extern void (*g_rsx_frame_hook)(const rsx_frame_stats* f);
/* cellAudio.c: gaps the title left in its sound, times the device ran dry. */
extern void cellAudio_counters(unsigned long long* gaps, unsigned long long* dry);
#ifdef __cplusplus
}
#endif
#endif
