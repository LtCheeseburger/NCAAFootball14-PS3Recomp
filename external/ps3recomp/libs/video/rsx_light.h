/*
 * ps3recomp - the camera, the sun and the lamps of a frame, from its vertex constants
 *
 * No D3D12 here (rsx_d3d12_enhance.h uses it). A title says none of this by name; what is below is where NCAA Football
 * 14 keeps it, and every value is checked before it is believed, so that another title, or another build of this one,
 * gives "not found" and not a wrong answer. Matrices are rows for row vectors: point * matrix.
 *
 *   c[160..163]  projection            c[164..167]  view (world to camera)
 *   c[168..171]  camera to world: right, up, backwards, position          c[208]  the position again
 *   c[204]       direction to the sun (y is up), and how much it is night: 0 to 1
 *   c[205]       the sun's colour, and how much sun is left: 1 by day, 0.3 at night
 *   c[466].xy    how far a point moves over the ground for each unit it is above it, along the sun's light
 *   c[467].xy    half the size of the ground the stadium's shadow map covers: 50 x 100, centred on the field
 *   c[453].x     in the first pass that draws the flares of the lamps: their brightness, 0 to 8
 *
 * World units are yards. The field lies at y = 0 with its length along z.
 */
#ifndef RSX_LIGHT_H
#define RSX_LIGHT_H

#include <math.h>
#include <string.h>

#define RSX_MAX_LAMPS 1024
typedef struct {
    int   camera, sun;          /* found */
    float world[4][4];          /* camera to world */
    float lens[4];              /* the projection, as rsx_enhance_projection gives it: k, c, x, y */
    float to_sun[3], night, color[3], day;      /* day: 1, down to 0 at night */
    float lamp_level;           /* 0 to 1 */
    float lamp_raw, lamp_color[3];  /* as the title has it, 0 to 8; white until its draw is seen */
    int   lamps;
    float lamp[RSX_MAX_LAMPS][4], lamp_out[RSX_MAX_LAMPS][3];   /* place and size; the direction it faces away from */
} rsx_light;

static float rsx_dot3(const float* a, const float* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

/* Camera and sun from a scene draw's constants. Leaves `l` as it was and returns 0 when they do not hold together. */
static int rsx_light_read(rsx_light* l, const float (*c)[4])
{
    const float (*p)[4] = c + 160, (*v)[4] = c + 164, (*w)[4] = c + 168;
    if (!(p[0][0] > 0.2f && p[0][0] < 60.0f && p[1][1] > p[0][0] && p[1][1] < 4.0f * p[0][0]) || p[2][3] != -1.0f || p[3][3] != 0.0f ||
        !(p[2][2] < -1.0f && p[2][2] > -1.2f && p[3][2] < -1e-3f)) return 0;
    for (int i = 0; i < 3; i++) {
        if (!(fabsf(rsx_dot3(w[i], w[i]) - 1.0f) <= 1e-3f) || !(fabsf(rsx_dot3(w[i], w[(i + 1) % 3])) <= 1e-3f)) return 0;
        for (int k = 0; k < 3; k++) if (!(fabsf(w[i][k] - v[k][i]) <= 1e-4f)) return 0;
        if (!(fabsf(w[3][i]) < 1e4f) || !(fabsf(w[3][i] - c[208][i]) <= 1e-3f)) return 0;
    }
    memcpy(l->world, w, sizeof l->world);
    l->lens[0] = -p[2][2]; l->lens[1] = -p[3][2]; l->lens[2] = p[0][0]; l->lens[3] = p[1][1];
    l->camera = 1;
    l->sun = fabsf(rsx_dot3(c[204], c[204]) - 1.0f) < 1e-3f && c[204][1] > 0.02f && c[204][3] >= 0.0f && c[204][3] <= 1.0f;
    if (l->sun) { memcpy(l->to_sun, c[204], sizeof l->to_sun); l->night = c[204][3]; memcpy(l->color, c[205], sizeof l->color);
                  l->day = (c[205][3] - 0.3f) / 0.7f; l->day = l->day > 1.0f ? 1.0f : l->day > 0.0f ? l->day : 0.0f; }
    return 1;
}

/* Does this draw look up the stadium's shadow map with the sun that rsx_light_read found? */
static int rsx_light_ground(const rsx_light* l, const float (*c)[4])
{
    return l->sun && c[467][0] == 50.0f && c[467][1] == 100.0f && fabsf(c[466][0] * l->to_sun[1] + l->to_sun[0]) < 1e-3f &&
           fabsf(c[466][1] * l->to_sun[1] + l->to_sun[2]) < 1e-3f;
}

/* Does this draw of quads hold the lamps? It is drawn from the scene's camera, in world space, once for each step of the
 * flares; the first is meant. */
static int rsx_light_lamps(const rsx_light* l, const float (*c)[4])
{
    if (!l->camera || c[464][0] != 1.0f || !(c[453][0] >= 0.0f && c[453][0] <= 64.0f)) return 0;
    for (int i = 0; i < 4; i++) for (int k = 0; k < 4; k++) if (c[256 + i][k] != (i == k ? 1.0f : 0.0f)) return 0;
    return !memcmp(c + 260, c + 164, 16 * sizeof(float));
}

/* Lamps that hang together, as one light: place and radius, direction, and share of the light on the middle of the field. */
#define RSX_MAX_BANKS 48
typedef struct { float at[4], aim[4]; } rsx_lamp_bank;
static int rsx_light_banks(const rsx_light* l, rsx_lamp_bank* b)
{
    unsigned char of[RSX_MAX_LAMPS];
    int n = 0, left;
    for (float reach = 8.0f; ; reach *= 1.2f) {         /* wider until they are few enough */
        n = 0; left = 0;
        for (int i = 0; i < l->lamps; i++) {
            float best = reach * reach; int k = -1;
            for (int j = 0; j < n; j++) {
                const float d[3] = { l->lamp[i][0] - b[j].at[0], l->lamp[i][1] - b[j].at[1], l->lamp[i][2] - b[j].at[2] };
                if (rsx_dot3(d, d) < best) { best = rsx_dot3(d, d); k = j; }
            }
            if (k < 0) { if (n == RSX_MAX_BANKS) { left = 1; break; } k = n++; memcpy(b[k].at, l->lamp[i], 3 * sizeof(float)); }
            of[i] = (unsigned char)k;
        }
        if (!left) break;
    }
    for (int turn = 0; turn < 4; turn++) {              /* even them out: each lamp to the nearest middle */
        int count[RSX_MAX_BANKS] = { 0 };
        memset(b, 0, (size_t)n * sizeof *b);
        for (int i = 0; i < l->lamps; i++) {
            const int k = of[i]; count[k]++;
            for (int a = 0; a < 3; a++) { b[k].at[a] += l->lamp[i][a]; b[k].aim[a] -= l->lamp_out[i][a]; }
        }
        for (int k = 0; k < n; k++) if (count[k]) for (int a = 0; a < 3; a++) b[k].at[a] /= (float)count[k];
        if (turn == 3) { for (int k = 0; k < n; k++) b[k].aim[3] = (float)count[k]; break; }
        for (int i = 0; i < l->lamps; i++) {
            float best = 1e30f;
            for (int k = 0; k < n; k++) {
                const float d[3] = { l->lamp[i][0] - b[k].at[0], l->lamp[i][1] - b[k].at[1], l->lamp[i][2] - b[k].at[2] };
                if (count[k] && rsx_dot3(d, d) < best) { best = rsx_dot3(d, d); of[i] = (unsigned char)k; }
            }
        }
    }
    int m = 0; float all = 0;
    for (int k = 0; k < n; k++) {
        const float s = sqrtf(rsx_dot3(b[k].aim, b[k].aim));
        if (b[k].aim[3] <= 0 || s < 1e-4f || !(b[k].at[1] > 5.0f && fabsf(b[k].at[0]) < 1e3f && b[k].at[1] < 1e3f && fabsf(b[k].at[2]) < 1e3f)) continue;
        b[m].at[3] = 0.0f;
        for (int i = 0; i < l->lamps; i++) if (of[i] == k) {
            const float d[3] = { l->lamp[i][0] - b[k].at[0], l->lamp[i][1] - b[k].at[1], l->lamp[i][2] - b[k].at[2] };
            if (rsx_dot3(d, d) > b[m].at[3]) b[m].at[3] = rsx_dot3(d, d);
        }
        const float r = sqrtf(b[m].at[3]), count = b[k].aim[3];
        for (int a = 0; a < 3; a++) { b[m].at[a] = b[k].at[a]; b[m].aim[a] = b[k].aim[a] / s; }
        b[m].at[3] = r < 2.0f ? 2.0f : r; b[m].aim[3] = count;
        all += count * b[m].at[1] / powf(rsx_dot3(b[m].at, b[m].at), 1.5f);
        m++;
    }
    for (int k = 0; k < m; k++) b[k].aim[3] /= all;     /* together they light the middle of the field with 1 */
    return m;
}

#endif
