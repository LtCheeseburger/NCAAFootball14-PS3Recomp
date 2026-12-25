/* Skips the reflection rebuilds that would draw the same picture again.
 *
 * Helmets and visors reflect cube maps of the stadium. EA's code redraws them after every cutscene, whether or not
 * anything changed: 18 frames in a row, each waiting for the graphics card to hand a face back to the SPU texture
 * encoder. On a PS3 at 30 FPS that was hidden. Here it was 0.7 s at 20-25 FPS at the start of most plays.
 *
 * The lighting object counts down from 10 at +0x304, one per frame, and raises +0x300 when it gets to 0. The frame
 * script starts a rebuild whenever that number changes (func_00030040, func_0016B010). Holding the countdown at 0
 * cancels the request before the script sees it. The textures stay where they are: cutscenes use them too.
 *
 * A rebuild goes ahead when the picture would differ: the first one of a stadium, another set of lighting (the
 * cutscenes before kickoff bring their own), or 15 minutes of game-world time, which moves the sun by 4 degrees.
 *
 * NCAA_REFLECTIONS=1 rebuilds after every cutscene like the original. NCAA_REFLECTIONS_DBG=1 logs each decision.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#ifdef _MSC_VER
#define bswap32 _byteswap_ulong
#else
#define bswap32 __builtin_bswap32
#endif

extern "C" uint8_t* vm_base;

namespace {

const uint32_t LIGHTING_HOLDER = 0x01D406A0u;   /* -> object, +8 -> the lighting object */
const uint32_t LIGHTING_VTABLE = 0x0188BAE0u;
const uint32_t SECONDS = 0x90, SETS_BEGIN = 0x164, SETS_END = 0x168, SET_SIZE = 0x54, BUILDS = 0x300, COUNTDOWN = 0x304;
const float    REBUILD_AFTER = 15.0f * 60.0f;   /* seconds of game-world time */

uint32_t rd(uint32_t a) { uint32_t v; memcpy(&v, vm_base + a, 4); return bswap32(v); }
float    rdf(uint32_t a) { const uint32_t v = rd(a); float f; memcpy(&f, &v, 4); return f; }
bool     heap(uint32_t a) { return a >= 0x10000000u && a < 0x1B000000u && !(a & 3); }

struct Look { bool known; uint32_t sets, hash; float seconds; };

/* Which lighting is in use: the list of sets, each 0x54 bytes with its name in it. */
bool look_now(uint32_t o, Look* l)
{
    const uint32_t b = rd(o + SETS_BEGIN), e = rd(o + SETS_END);
    l->known = true; l->seconds = rdf(o + SECONDS); l->sets = 0; l->hash = 2166136261u;
    if (b == e) return true;
    if (!heap(b) || !heap(e) || e < b || (e - b) % SET_SIZE || e - b > 16u * SET_SIZE) return false;
    l->sets = (e - b) / SET_SIZE;
    for (uint32_t s = b; s < e; s += SET_SIZE)
        for (uint32_t i = 0xD; i < 0x4D; i++) {   /* the name: 64 characters */
            const uint8_t c = vm_base[s + i];
            if (!c) break;
            l->hash = (l->hash ^ c) * 16777619u;
        }
    return true;
}

}  // namespace

/* On every vblank, from the vblank thread. The countdown takes 10 game frames, so it cannot pass unseen. */
extern "C" void ncaa_reflections_tick(void)
{
    static int  on = -1, dbg = 0;
    static Look built = {};
    static uint32_t object = 0, builds = 0;
    static bool letting = false;
    if (on < 0) {
        const char* e = getenv("NCAA_REFLECTIONS");
        on  = !(e && atoi(e) == 1);
        dbg = getenv("NCAA_REFLECTIONS_DBG") != NULL;
        /* Only the game version these addresses belong to. */
        if (on && (rd(0x00030040u) != 0x888302FCu || rd(0x00030098u) != 0x90830300u)) {
            on = 0;
            fprintf(stderr, "[reflections] unknown game version: rebuilt after every cutscene\n");
        }
    }
    if (!on) return;
    const uint32_t h = rd(LIGHTING_HOLDER);
    if (!heap(h)) return;
    const uint32_t o = rd(h + 8);
    if (!heap(o) || rd(o) != LIGHTING_VTABLE) return;

    const uint32_t n = rd(o + BUILDS), left = rd(o + COUNTDOWN);
    Look now;
    if (o != object || n < builds) { object = o; built = {}; builds = n; letting = false; }   /* another stadium */
    if (n != builds) {                                                                 /* a rebuild was let through */
        builds = n; letting = false;
        if (look_now(o, &now)) built = now;
        if (dbg) fprintf(stderr, "[reflections] rebuild %u at %.2f h, %u sets\n", n, built.seconds / 3600.0f, built.sets);
        return;
    }
    if (left == 0 || left > 10 || letting) return;
    if (!built.known || !look_now(o, &now) || now.sets != built.sets || now.hash != built.hash ||
        !(fabsf(now.seconds - built.seconds) < REBUILD_AFTER)) { letting = true; return; }
    const uint32_t zero = 0;
    memcpy(vm_base + o + COUNTDOWN, &zero, 4);
    if (dbg) fprintf(stderr, "[reflections] kept at %.2f h (built at %.2f h)\n", now.seconds / 3600.0f, built.seconds / 3600.0f);
}
