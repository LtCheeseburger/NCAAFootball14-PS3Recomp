/*
 * ps3recomp - picture options beyond the console's own picture
 *
 * The settings and the shaders; no D3D12 here (rsx_d3d12_enhance.h runs them).
 * Every option is off unless its variable is set, and with all of them off the
 * renderer takes the paths it took before they existed.
 *
 *   RSX_SCALE       render size: 1, 1.25, 1.5, 2, 2.5, 3, 4, 5 or 6 times the title's own,
 *                   or 720p, 1080p, 1440p, 2160p, 2880p, 4320p (for a 1280x720 title; 4k, 5k
 *                   and 8k are names too). Larger than the window is supersampling: it is
 *                   averaged down. Never smaller than the title's own
 *   RSX_ANISO       anisotropic filtering of mipmapped textures: 2, 4, 8 or 16
 *   RSX_AA          edge smoothing of the 3D picture: fxaa or smaa
 *   RSX_SHARPEN     sharpening of the 3D picture: 1 to 100
 *   RSX_ASPECT      the picture's shape, for a display wider than the title's 16:9: 21:9, 32:9,
 *                   W:H or WxH (3440x1440: only the shape counts, the height is RSX_SCALE's),
 *                   or auto, the shape of the display. The 3D picture shows more at both sides
 *                   and the title's 2D keeps its shape in the middle. At most 32:9. 16:9 = off
 *   RSX_FULLSCREEN  1: start in a borderless window that covers the display. Alt+Enter
 *                   switches while the title runs
 *   RSX_OUTPUT      WxH: a fixed size for the finished picture. Without it the
 *                   picture follows the window
 *   RSX_UPSCALE     how a picture smaller than the window is enlarged: cubic or fsr
 *   RSX_SHADOWS     size of the shadow maps: 2 or 4 times the title's own
 *   RSX_BLOOM, RSX_GLARE, RSX_DOF
 *                   how much of the title's glow around lights, light flares and
 *                   depth of field is kept: 0 to 100 (100 = the title's own)
 *   RSX_AO          ambient occlusion: 1 to 100
 *   RSX_VOLUMETRIC  light in the air, from the sun and from the lamps: 1 to 100
 *   RSX_GRASS       turf: a field with depth and colour of its own. on: that, and drawn
 *                   blades where the title has its 3D grass (rsx_grass.h)
 *   RSX_BRIGHTNESS, RSX_CONTRAST, RSX_SATURATION
 *                   of the finished picture: 50 to 150 (100 = unchanged)
 *   RSX_HDR         on: HDR output where the display has it switched on.
 *                   force: also where it has not (for tests)
 *   RSX_HDR_WHITE   brightness of white in the HUD and in the plain picture,
 *                   in nits: 80 to 500 (200)
 *   RSX_HDR_PEAK    brightness of the brightest light, in nits: 400 to 10000.
 *                   Without it, what the display reports
 */
#ifndef RSX_ENHANCE_H
#define RSX_ENHANCE_H

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { RSX_AA_OFF, RSX_AA_FXAA, RSX_AA_SMAA };
enum { RSX_GRASS_OFF, RSX_GRASS_TURF, RSX_GRASS_ON };
enum { RSX_HDR_OFF, RSX_HDR_ON, RSX_HDR_FORCE };

typedef struct {
    unsigned s4;            /* render size in quarters of the title's own: 4 = unchanged */
    unsigned aniso;         /* 0 = what the title asks for */
    int      aa;            /* RSX_AA_* */
    float    sharpen;       /* 0 to 1 */
    unsigned out_w, out_h;  /* 0 = the window's size */
    int      fsr;           /* enlarge with FSR 1 */
    unsigned shadow4;       /* size of shadow maps, in quarters like s4 */
    float    bloom, glare, dof;             /* 0 to 1: 1 = the title's own */
    float    ao;            /* 0 to 1 */
    float    fog;           /* light in the air: 0 to 1 */
    int      grass;         /* RSX_GRASS_* */
    float    brightness, contrast, saturation;      /* 1 = unchanged */
    int      hdr;           /* RSX_HDR_* */
    float    hdr_white, hdr_peak;           /* nits; peak 0 = the display's */
    unsigned aspect_w, aspect_h;            /* the picture's shape when it is wider than 16:9; 0 = the title's own */
    int      aspect_auto;                   /* the shape of the display instead (rsx_enhance_display_shape) */
    int      fullscreen;                    /* start in a borderless window over the whole display */
} rsx_enhance;

static int rsx_enhance_same(const char* a, const char* b)
{
    for (; *a && *b; a++, b++) if ((*a | 32) != (*b | 32)) return 0;
    return *a == *b;
}

static void rsx_enhance_bad(char* bad, unsigned size, const char* name, const char* v)
{
    const size_t n = strlen(bad);
    if (n < size) snprintf(bad + n, size - n, " %s=%s", name, v);
}

typedef const char* (*rsx_enhance_get)(const char* name);

/* A whole number from lo to hi; `other` when the variable is not set or not understood. */
static float rsx_enhance_number(rsx_enhance_get get, const char* name, long lo, long hi, long other, char* bad, unsigned bad_size)
{
    const char* const s = get(name); char* end;
    if (!s || !*s) return (float)other;
    const long v = strtol(s, &end, 10);
    if (!*end && v >= lo && v <= hi) return (float)v;
    rsx_enhance_bad(bad, bad_size, name, s);
    return (float)other;
}

/* RSX_ASPECT. A shape is two whole numbers, W:H or WxH. Returns 1 with *w = *h = 0 for the title's own 16:9 (also "off"
 * and "0"), 1 with the shape for one that is wider, up to 32:9, 2 for "auto", and 0 for anything else: text that is not a
 * shape, a shape narrower than 16:9 (there is no rule for the 2D then), or one wider than 32:9. */
static int rsx_enhance_aspect(const char* v, unsigned* w, unsigned* h)
{
    unsigned a = 0, b = 0; char x = 0, rest = 0;
    *w = *h = 0;
    if (rsx_enhance_same(v, "auto")) return 2;
    if (rsx_enhance_same(v, "off") || !strcmp(v, "0")) return 1;
    if (sscanf(v, "%u%c%u%c", &a, &x, &b, &rest) != 3 || (x != ':' && (x | 32) != 'x') || !a || !b || a > 100000 || b > 100000) return 0;
    if (a * 9u == b * 16u) return 1;
    if (a * 9u < b * 16u || a * 9u > b * 32u) return 0;
    *w = a; *h = b;
    return 1;
}

/* RSX_ASPECT=auto on a display of dw x dh: its shape, 32:9 for one that is wider still, and nothing (returns 0) for one
 * that is not wider than 16:9. */
static int rsx_enhance_display_shape(unsigned dw, unsigned dh, unsigned* w, unsigned* h)
{
    *w = *h = 0;
    if (!dw || !dh || dw > 100000 || dh > 100000 || dw * 9u <= dh * 16u) return 0;
    if (dw * 9u > dh * 32u) { *w = 32; *h = 9; } else { *w = dw; *h = dh; }
    return 1;
}

/* How wide a picture of that shape is when it is `height` high: a whole, even number. */
static unsigned rsx_enhance_wide(unsigned height, unsigned w, unsigned h)
{
    return (unsigned)((((unsigned long long)height * w + h / 2) / h + 1u) & ~1ull);
}

/* get(name) gives a variable's text or NULL. A value that is not understood leaves its option off and is named in `bad`. */
static void rsx_enhance_parse(rsx_enhance* s, rsx_enhance_get get, char* bad, unsigned bad_size)
{
    const char* v;
    memset(s, 0, sizeof *s);
    s->s4 = s->shadow4 = 4;
    bad[0] = 0;
    if ((v = get("RSX_SCALE")) && *v) {
        static const struct { const char* name; unsigned s4; } named[] = {
            { "720p", 4 }, { "900p", 5 }, { "1080p", 6 }, { "1440p", 8 }, { "1800p", 10 }, { "2160p", 12 }, { "4k", 12 },
            { "2880p", 16 }, { "5k", 16 }, { "3600p", 20 }, { "4320p", 24 }, { "8k", 24 } };
        unsigned r = 0;
        for (size_t i = 0; i < sizeof named / sizeof named[0]; i++)
            if (rsx_enhance_same(v, named[i].name)) r = named[i].s4;
        if (!r) {
            char* end; const double d = strtod(v, &end);
            const unsigned q = d > 0 && d < 100 ? (unsigned)(d * 4.0 + 0.5) : 0;
            if (end != v && !*end && (double)q == d * 4.0 &&
                (q == 4 || q == 5 || q == 6 || q == 8 || q == 10 || q == 12 || q == 16 || q == 20 || q == 24)) r = q;
        }
        if (r) s->s4 = r; else rsx_enhance_bad(bad, bad_size, "RSX_SCALE", v);
    }
    if ((v = get("RSX_ANISO")) && *v) {
        char* end; const long n = strtol(v, &end, 10);
        if (!*end && (n == 2 || n == 4 || n == 8 || n == 16)) s->aniso = (unsigned)n;
        else if (*end || (n != 0 && n != 1)) rsx_enhance_bad(bad, bad_size, "RSX_ANISO", v);
    }
    if ((v = get("RSX_AA")) && *v) {
        if (rsx_enhance_same(v, "fxaa")) s->aa = RSX_AA_FXAA;
        else if (rsx_enhance_same(v, "smaa")) s->aa = RSX_AA_SMAA;
        else if (!rsx_enhance_same(v, "off") && !rsx_enhance_same(v, "0")) rsx_enhance_bad(bad, bad_size, "RSX_AA", v);
    }
    s->sharpen = rsx_enhance_number(get, "RSX_SHARPEN", 0, 100, 0, bad, bad_size) / 100.0f;
    if ((v = get("RSX_OUTPUT")) && *v) {
        unsigned w = 0, h = 0; char x = 0, rest = 0;
        if (sscanf(v, "%u%c%u%c", &w, &x, &h, &rest) == 3 && (x | 32) == 'x' &&
            w >= 320 && h >= 180 && w <= 7680 && h <= 4320) { s->out_w = w; s->out_h = h; }
        else rsx_enhance_bad(bad, bad_size, "RSX_OUTPUT", v);
    }
    if ((v = get("RSX_ASPECT")) && *v) {
        const int is = rsx_enhance_aspect(v, &s->aspect_w, &s->aspect_h);
        if (is == 2) s->aspect_auto = 1; else if (!is) rsx_enhance_bad(bad, bad_size, "RSX_ASPECT", v);
    }
    if ((v = get("RSX_FULLSCREEN")) && *v) {
        if (rsx_enhance_same(v, "on") || !strcmp(v, "1")) s->fullscreen = 1;
        else if (!rsx_enhance_same(v, "off") && strcmp(v, "0")) rsx_enhance_bad(bad, bad_size, "RSX_FULLSCREEN", v);
    }
    if ((v = get("RSX_UPSCALE")) && *v) {
        if (rsx_enhance_same(v, "fsr")) s->fsr = 1;
        else if (!rsx_enhance_same(v, "cubic") && !rsx_enhance_same(v, "off") && !rsx_enhance_same(v, "0"))
            rsx_enhance_bad(bad, bad_size, "RSX_UPSCALE", v);
    }
    if ((v = get("RSX_SHADOWS")) && *v) {
        if (!strcmp(v, "2") || !strcmp(v, "4")) s->shadow4 = 4u * (unsigned)(v[0] - '0');
        else if (strcmp(v, "0") && strcmp(v, "1")) rsx_enhance_bad(bad, bad_size, "RSX_SHADOWS", v);
    }
    s->bloom      = rsx_enhance_number(get, "RSX_BLOOM", 0, 100, 100, bad, bad_size) / 100.0f;
    s->glare      = rsx_enhance_number(get, "RSX_GLARE", 0, 100, 100, bad, bad_size) / 100.0f;
    s->dof        = rsx_enhance_number(get, "RSX_DOF", 0, 100, 100, bad, bad_size) / 100.0f;
    s->ao         = rsx_enhance_number(get, "RSX_AO", 0, 100, 0, bad, bad_size) / 100.0f;
    s->fog        = rsx_enhance_number(get, "RSX_VOLUMETRIC", 0, 100, 0, bad, bad_size) / 100.0f;
    s->brightness = rsx_enhance_number(get, "RSX_BRIGHTNESS", 50, 150, 100, bad, bad_size) / 100.0f;
    s->contrast   = rsx_enhance_number(get, "RSX_CONTRAST", 50, 150, 100, bad, bad_size) / 100.0f;
    s->saturation = rsx_enhance_number(get, "RSX_SATURATION", 50, 150, 100, bad, bad_size) / 100.0f;
    if ((v = get("RSX_GRASS")) && *v) {
        if (rsx_enhance_same(v, "turf")) s->grass = RSX_GRASS_TURF;
        else if (rsx_enhance_same(v, "on") || !strcmp(v, "1")) s->grass = RSX_GRASS_ON;
        else if (!rsx_enhance_same(v, "off") && strcmp(v, "0")) rsx_enhance_bad(bad, bad_size, "RSX_GRASS", v);
    }
    if ((v = get("RSX_HDR")) && *v) {
        if (rsx_enhance_same(v, "on") || !strcmp(v, "1")) s->hdr = RSX_HDR_ON;
        else if (rsx_enhance_same(v, "force")) s->hdr = RSX_HDR_FORCE;
        else if (!rsx_enhance_same(v, "off") && strcmp(v, "0")) rsx_enhance_bad(bad, bad_size, "RSX_HDR", v);
    }
    s->hdr_white  = rsx_enhance_number(get, "RSX_HDR_WHITE", 80, 500, 200, bad, bad_size);
    s->hdr_peak   = rsx_enhance_number(get, "RSX_HDR_PEAK", 400, 10000, 0, bad, bad_size);
}

/* The finished picture's colours are changed. */
static int rsx_enhance_grades(const rsx_enhance* s)
{
    return s->brightness != 1.0f || s->contrast != 1.0f || s->saturation != 1.0f;
}

/* Is this a projection, or a view and a projection in one? m holds four vertex constants, the matrix's columns, which is
 * how the title keeps it. If so: p[0] and p[1] give the distance from the eye of a depth value d, p[1] / (p[0] - (2d - 1)),
 * and p[2] and p[3] are the lens: a point at distance z and x to the side is at x * p[2] / z, from -1 to 1. Returns 2 for
 * a projection alone, whose numbers are the most exact. */
static int rsx_enhance_projection(const float* m, float p[4])
{
    float x[4], y[4], z[4], w[4], xx = 0, yy = 0, zz = 0, ww = 0, zw = 0, xw = 0, yw = 0, xy = 0;
    for (int i = 0; i < 4; i++) {
        x[i] = m[i * 4]; y[i] = m[i * 4 + 1]; z[i] = m[i * 4 + 2]; w[i] = m[i * 4 + 3];
        if (!(fabsf(x[i]) < 1e7f && fabsf(y[i]) < 1e7f && fabsf(z[i]) < 1e7f && fabsf(w[i]) < 1e7f)) return 0;
    }
    for (int i = 0; i < 3; i++) {
        ww += w[i] * w[i]; zw += z[i] * w[i]; zz += z[i] * z[i]; xx += x[i] * x[i]; yy += y[i] * y[i];
        xw += x[i] * w[i]; yw += y[i] * w[i]; xy += x[i] * y[i];
    }
    if (ww < 1e-6f || xx < 1e-6f || yy < 1e-6f) return 0;
    const float k = zw / ww, c = k * w[3] - z[3], one = sqrtf(ww);
    if (!(k > 1.0f && k < 1.2f && c > 1e-3f) || fabsf(zz - zw * k) > 1e-4f * zz) return 0;
    if (fabsf(xw) > 0.01f * sqrtf(xx * ww) || fabsf(yw) > 0.01f * sqrtf(yy * ww) || fabsf(xy) > 0.01f * sqrtf(xx * yy)) return 0;
    p[0] = k; p[1] = c; p[2] = sqrtf(xx) / one; p[3] = sqrtf(yy) / one;
    if (!(p[3] > p[2] && p[3] < 4.0f * p[2])) return 0;
    return w[3] == 0.0f && x[3] == 0.0f && y[3] == 0.0f ? 2 : 1;
}

/* The largest w x h picture shape that fits a box, centred in it. */
static void rsx_enhance_fit(unsigned box_w, unsigned box_h, unsigned w, unsigned h,
                            unsigned* x, unsigned* y, unsigned* fw, unsigned* fh)
{
    if ((unsigned long long)box_w * h > (unsigned long long)box_h * w) {
        *fh = box_h; *fw = (unsigned)(((unsigned long long)box_h * w + h / 2) / h);
    } else {
        *fw = box_w; *fh = (unsigned)(((unsigned long long)box_w * h + w / 2) / w);
    }
    *x = (box_w - *fw) / 2; *y = (box_h - *fh) / 2;
}

/* ---------------------------------------------------------------------------
 * Shaders. One full-screen triangle; each entry point is one pass.
 *   c0  size of t0, and 1 / size
 *   c1  the rectangle of t0 that is read: x, y, and t0 texels per output pixel
 *   c2  the output rectangle's x, y; one number for the pass
 *   c3, c4  eight more, for the passes that say so
 * With FINISH defined a pass is the one that writes to the window: it changes
 * the colours and encodes HDR (see finish).
 * -----------------------------------------------------------------------*/
static const char rsx_enhance_hlsl[] =
"cbuffer C : register(b0) { float4 c0, c1, c2, c3, c4; };\n"
"Texture2D<float4> t0 : register(t0);\n"
"Texture2D<float4> t1 : register(t1);\n"
"Texture2D<float4> t2 : register(t2);\n"
"SamplerState lin : register(s0);\n"
"SamplerState pnt : register(s1);\n"
"float4 vs(uint id : SV_VertexID) : SV_Position {\n"
"    float2 p = float2((id << 1) & 2, id & 2);\n"
"    return float4(p * float2(2, -2) + float2(-1, 1), 0, 1);\n"
"}\n"
"float2 src(float4 pos) { return (pos.xy - c2.xy) * c1.zw + c1.xy; }\n"      /* in texels of t0 */
"float4 at(int2 p) { return t0.Load(int3(clamp(p, int2(0, 0), int2(c0.xy) - 1), 0)); }\n"
"float luma(float3 c) { return dot(c, float3(0.299, 0.587, 0.114)); }\n"
"float noise(float2 p) { return frac(52.9829189 * frac(dot(floor(p), float2(0.06711056, 0.00583715)))); }\n"
"#ifdef FINISH\n"
/* The last step before the window.
 *   c3  brightness (an exponent: black and white stay where they are), contrast, saturation, 1 = use them
 *   c4  HDR: white in units of 80 nits (0 = no HDR), what 1.0 in t0 stands for, the peak in units of 80 nits,
 *       and for a saved picture 1 = as an ordinary display shows it, 2 = with the peak at 1.0 */
"float4 finish(float4 c, float2 p) {\n"
"    float3 v = max(c.rgb, 0) * c4.y;\n"
"    if (c3.w > 0) {\n"
"        float3 u = min(v, 1), over = v - u;\n"
"        u = pow(u, c3.x);\n"
"        u = c3.y > 1 ? lerp(u, u * u * (3 - 2 * u), (c3.y - 1) * 2) : 0.5 + (u - 0.5) * c3.y;\n"
"        v = max(lerp(luma(u).xxx, u, c3.z), 0) + over;\n"
"    }\n"
"    if (c4.w == 2) return float4(v / c4.y, 1);\n"
"    if (c4.x > 0 && c4.w == 0) return float4(min(pow(v, 2.2) * c4.x, c4.z), 1);\n"
"    if (c3.w > 0) v += (noise(p) - 0.5) / 255;\n"          /* the new steps do not show as bands */
"    return float4(v, c.a);\n"
"}\n"
"#define OUT(c) finish(c, pos.xy)\n"
"#else\n"
"#define OUT(c) (c)\n"
"#endif\n"
"float4 point_ps(float4 pos : SV_Position) : SV_Target { return OUT(at(int2(src(pos)))); }\n"
"float4 linear_ps(float4 pos : SV_Position) : SV_Target { return t0.SampleLevel(lin, src(pos) * c0.zw, 0); }\n"
/* The average of everything the output pixel covers, by area. */
"float4 box_ps(float4 pos : SV_Position) : SV_Target {\n"
"    float2 a = src(float4(floor(pos.xy), 0, 0)), b = a + c1.zw;\n"
"    int2 i0 = int2(floor(a + 0.001)), i1 = int2(ceil(b - 0.001));\n"
"    float4 sum = 0; float all = 0;\n"
"    [loop] for (int y = i0.y; y < i1.y; y++)\n"
"        [loop] for (int x = i0.x; x < i1.x; x++) {\n"
"            float2 o = min(b, float2(x + 1, y + 1)) - max(a, float2(x, y));\n"
"            float w = o.x * o.y;\n"
"            sum += w * at(int2(x, y)); all += w;\n"
"        }\n"
"    return OUT(sum / all);\n"
"}\n"
/* Enlarging: Catmull-Rom, held between the four nearest texels so that hard edges get no halo. */
"float4 cubic_ps(float4 pos : SV_Position) : SV_Target {\n"
"    float2 p = src(pos) - 0.5, f = frac(p); int2 i = int2(floor(p));\n"
"    float2 w[4] = { f * (-0.5 + f * (1.0 - 0.5 * f)), 1.0 + f * f * (-2.5 + 1.5 * f),\n"
"                    f * (0.5 + f * (2.0 - 1.5 * f)), f * f * (-0.5 + 0.5 * f) };\n"
"    float4 sum = 0, lo = 1e9, hi = -1e9;\n"
"    [unroll] for (int y = 0; y < 4; y++)\n"
"        [unroll] for (int x = 0; x < 4; x++) {\n"
"            float4 c = at(i + int2(x - 1, y - 1));\n"
"            sum += c * w[x].x * w[y].y;\n"
"            if ((x == 1 || x == 2) && (y == 1 || y == 2)) { lo = min(lo, c); hi = max(hi, c); }\n"
"        }\n"
"    return OUT(clamp(sum, lo, hi));\n"
"}\n"
/* The picture is display-encoded here, so its weighted sum is close to what the eye sees as brightness. */
"float lum(int2 p) { return luma(at(p).rgb); }\n"
"float slum(float2 uv) { return luma(t0.SampleLevel(lin, uv, 0).rgb); }\n"
/* FXAA, after the 3.11 quality method: find the edge a pixel lies on, walk to both its ends, and move the
 * sample towards the edge by how near the closer end is. */
"float4 fxaa_ps(float4 pos : SV_Position) : SV_Target {\n"
"    int2 p = int2(pos.xy); float2 uv = pos.xy * c0.zw; float4 mid = at(p);\n"
"    float M = luma(mid.rgb), N = lum(p + int2(0, -1)), S = lum(p + int2(0, 1)), W = lum(p + int2(-1, 0)), E = lum(p + int2(1, 0));\n"
"    float top = max(M, max(max(N, S), max(W, E))), range = top - min(M, min(min(N, S), min(W, E)));\n"
"    if (range < max(0.0312, top * 0.125)) return mid;\n"
"    float NW = lum(p + int2(-1, -1)), NE = lum(p + int2(1, -1)), SW = lum(p + int2(-1, 1)), SE = lum(p + int2(1, 1));\n"
"    bool horz = abs(NW + SW - 2 * W) + 2 * abs(N + S - 2 * M) + abs(NE + SE - 2 * E) >=\n"
"                abs(SW + SE - 2 * S) + 2 * abs(W + E - 2 * M) + abs(NW + NE - 2 * N);\n"
"    float sub = saturate(abs((2 * (N + S + W + E) + NW + NE + SW + SE) / 12 - M) / range);\n"
"    sub = (3 - 2 * sub) * sub * sub; sub = sub * sub * 0.75;\n"
"    float a = horz ? N : W, b = horz ? S : E;\n"
"    bool first = abs(a - M) >= abs(b - M);\n"
"    float step1 = (horz ? c0.w : c0.z) * (first ? -1 : 1);\n"
"    float grad = max(abs(a - M), abs(b - M)) * 0.25, mean = ((first ? a : b) + M) * 0.5;\n"
"    bool below = M < mean;\n"
"    float2 on = uv + (horz ? float2(0, step1 * 0.5) : float2(step1 * 0.5, 0)), along = horz ? float2(c0.z, 0) : float2(0, c0.w);\n"
"    static const float go[12] = { 1, 1, 1, 1, 1, 1.5, 2, 2, 2, 2, 4, 8 };\n"
"    float2 un = on - along, up = on + along; float en = 0, ep = 0; bool dn = false, dp = false;\n"
"    [loop] for (int k = 0; k < 12 && !(dn && dp); k++) {\n"
"        if (!dn) { en = slum(un) - mean; dn = abs(en) >= grad; if (!dn) un -= along * go[k]; }\n"
"        if (!dp) { ep = slum(up) - mean; dp = abs(ep) >= grad; if (!dp) up += along * go[k]; }\n"
"    }\n"
"    float ln = horz ? uv.x - un.x : uv.y - un.y, lp = horz ? up.x - uv.x : up.y - uv.y;\n"
"    bool good = ((ln < lp ? en : ep) < 0) != below;\n"
"    float move = max(good ? 0.5 - min(ln, lp) / (ln + lp) : 0, sub) * step1;\n"
"    return float4(t0.SampleLevel(lin, uv + (horz ? float2(0, move) : float2(move, 0)), 0).rgb, mid.a);\n"
"}\n"
/* SMAA 1x in its three passes. The published method reads the coverage of each edge shape from a table; here
 * the shader works it out. The diagonal and corner shapes of its highest settings are not included.
 * Pass 1: a pixel's left (r) and top (g) edges, dropped beside a much stronger one. */
"float2 smaa_edge_ps(float4 pos : SV_Position) : SV_Target {\n"
"    int2 p = int2(pos.xy);\n"
"    float M = lum(p); float2 lt = float2(lum(p + int2(-1, 0)), lum(p + int2(0, -1)));\n"
"    float2 d = abs(M - lt), e = step(0.1, d);\n"
"    if (dot(e, 1) == 0) return 0;\n"
"    float2 m = max(d, abs(M - float2(lum(p + int2(1, 0)), lum(p + int2(0, 1)))));\n"
"    m = max(m, abs(lt - float2(lum(p + int2(-2, 0)), lum(p + int2(0, -2)))));\n"
"    return e * step(max(m.x, m.y), 2 * d);\n"
"}\n"
"float2 edge(int2 p) { return t0.Load(int3(p, 0)).rg; }\n"
/* Under the line from a to b, column x to x + 1: how much of the pixel on this side of the edge, and of the one
 * across it, belongs to the other. */
"float2 cover(float2 a, float2 b, float x) {\n"
"    if (x + 1 <= a.x || x >= b.x) return 0;\n"
"    float k = (b.y - a.y) / (b.x - a.x), y1 = a.y + k * (x - a.x), y2 = y1 + k;\n"
"    if (y1 * y2 >= 0 || abs(y1) < 1e-4 || abs(y2) < 1e-4) { float m = (y1 + y2) * 0.5; return m < 0 ? float2(-m, 0) : float2(0, m); }\n"
"    float z = -y1 / k; float2 t = abs(float2(y1 * z, y2 * (1 - z))) * 0.5;\n"
"    t *= float2(x + z > a.x + 1e-3, x + z < b.x - 1e-3);\n"      /* the line starts or ends inside the pixel */
"    return y1 < 0 ? t : t.yx;\n"
"}\n"
/* l, r: pixels to each end of the edge. el, er: the crossing edges there, on this side (x) and across (y). */
"float2 shape(float l, float r, float2 el, float2 er) {\n"
"    float d = l + r + 1, a = (el.y - el.x) * 0.5, b = (er.y - er.x) * 0.5;\n"
"    bool al = el.x + el.y > 1.5, ar = er.x + er.y > 1.5;\n"
"    if (al) a = -b;\n"
"    if (ar) b = -a;\n"
"    if (a == 0 && b == 0) return 0;\n"
"    if (a * b < 0) return cover(float2(0, a), float2(d, b), l);\n"
"    float2 u = a != 0 ? cover(float2(0, a), float2(d * 0.5, 0), l) : 0, v = b != 0 ? cover(float2(d * 0.5, 0), float2(d, b), l) : 0;\n"
"    if (a == 0) return l >= r ? v : 0;\n"
"    if (b == 0) return l <= r ? u : 0;\n"
"    float s = saturate(d / 32);\n"
"    return lerp(sqrt(u * 2) * 0.5, u, s) + lerp(sqrt(v * 2) * 0.5, v, s);\n"
"}\n"
/* Pass 2: weights. rg for the top edge, ba for the left one: this pixel's, then the neighbour's. */
"float4 smaa_weight_ps(float4 pos : SV_Position) : SV_Target {\n"
"    int2 p = int2(pos.xy); float2 e = edge(p); float4 w = 0; int l, r; float2 a, b;\n"
"    if (e.g > 0) {\n"
"        [loop] for (l = 0; l < 32; l++) { a = float2(edge(p - int2(l, 0)).r, edge(p - int2(l, 1)).r); if (a.x + a.y > 0 || edge(p - int2(l + 1, 0)).g == 0) break; }\n"
"        [loop] for (r = 0; r < 32; r++) { b = float2(edge(p + int2(r + 1, 0)).r, edge(p + int2(r + 1, -1)).r); if (b.x + b.y > 0 || edge(p + int2(r + 1, 0)).g == 0) break; }\n"
"        w.rg = shape(l, r, a, b);\n"
"    }\n"
"    if (e.r > 0) {\n"
"        [loop] for (l = 0; l < 32; l++) { a = float2(edge(p - int2(0, l)).g, edge(p - int2(1, l)).g); if (a.x + a.y > 0 || edge(p - int2(0, l + 1)).r == 0) break; }\n"
"        [loop] for (r = 0; r < 32; r++) { b = float2(edge(p + int2(0, r + 1)).g, edge(p + int2(-1, r + 1)).g); if (b.x + b.y > 0 || edge(p + int2(0, r + 1)).r == 0) break; }\n"
"        w.ba = shape(l, r, a, b);\n"
"    }\n"
"    return w;\n"
"}\n"
/* Pass 3: t0 the picture, t1 the weights. */
"float4 smaa_blend_ps(float4 pos : SV_Position) : SV_Target {\n"
"    int2 p = int2(pos.xy); float2 uv = pos.xy * c0.zw; float4 mid = at(p), own = t1.Load(int3(p, 0));\n"
"    float right = t1.Load(int3(p + int2(1, 0), 0)).a, down = t1.Load(int3(p + int2(0, 1), 0)).g;\n"
"    if (right + down + own.r + own.b < 1e-5) return mid;\n"
"    bool h = max(right, own.b) > max(down, own.r);\n"
"    float2 w = h ? float2(right, own.b) : float2(down, own.r), dir = h ? float2(c0.z, 0) : float2(0, c0.w);\n"
"    float3 c = w.x * t0.SampleLevel(lin, uv + dir * w.x, 0).rgb + w.y * t0.SampleLevel(lin, uv - dir * w.y, 0).rgb;\n"
"    return float4(c / (w.x + w.y), mid.a);\n"
"}\n"
/* Contrast-adaptive sharpening (after AMD's CAS): the less room a neighbourhood has before it clips, and the
 * more contrast it already has, the less is added. c2.z is the strength. */
"float4 sharpen_ps(float4 pos : SV_Position) : SV_Target {\n"
"    int2 p = int2(pos.xy); float4 mid = at(p);\n"
"    float3 e = mid.rgb, b = at(p + int2(0, -1)).rgb, d = at(p + int2(-1, 0)).rgb, f = at(p + int2(1, 0)).rgb, h = at(p + int2(0, 1)).rgb;\n"
"    float3 a = at(p + int2(-1, -1)).rgb, c = at(p + int2(1, -1)).rgb, g = at(p + int2(-1, 1)).rgb, i = at(p + int2(1, 1)).rgb;\n"
"    float3 lo = min(e, min(min(b, d), min(f, h))), hi = max(e, max(max(b, d), max(f, h)));\n"
"    lo += min(lo, min(min(a, c), min(g, i))); hi += max(hi, max(max(a, c), max(g, i)));\n"
"    float3 w = sqrt(saturate(min(lo, 2 - hi) / max(hi, 1e-4))) * (-0.2 * c2.z);\n"
"    return float4(saturate((e + (b + d + f + h) * w) / (1 + 4 * w)), mid.a);\n"
"}\n"
/* FidelityFX Super Resolution 1.0, written after AMD's ffx_fsr1.h (Copyright (c) 2021 Advanced Micro Devices, Inc.,
 * MIT licence: see docs/licenses in the port's repository). Two passes: easu_ps enlarges with a kernel that is turned
 * along the edge under it and drawn out on it; rcas_ps sharpens as far as the neighbours allow. */
"void easu_dir(inout float2 dir, inout float len, float w, float A, float B, float C, float D, float E) {\n"
"    float dc = D - C, cb = C - B, x = D - B; dir.x += x * w;\n"
"    x = saturate(abs(x) / max(max(abs(dc), abs(cb)), 1e-5)); len += x * x * w;\n"
"    float ec = E - C, ca = C - A, y = E - A; dir.y += y * w;\n"
"    y = saturate(abs(y) / max(max(abs(ec), abs(ca)), 1e-5)); len += y * y * w;\n"
"}\n"
"void easu_tap(inout float3 sum, inout float all, float2 off, float2 dir, float2 len, float lob, float clp, float3 c) {\n"
"    float2 v = float2(dot(off, dir), dot(off, float2(-dir.y, dir.x))) * len;\n"
"    float d = min(dot(v, v), clp), a = lob * d - 1, b = 0.4 * d - 1;\n"
"    float w = (1.5625 * b * b - 0.5625) * a * a; sum += c * w; all += w;\n"
"}\n"
"float weigh(float3 c) { return c.g + 0.5 * (c.r + c.b); }\n"
"float4 easu_ps(float4 pos : SV_Position) : SV_Target {\n"
"    float2 q = src(pos) - 0.5, f = frac(q); int2 i = int2(floor(q));\n"
"    float3 B = at(i + int2(0, -1)).rgb, C = at(i + int2(1, -1)).rgb;\n"
"    float3 E = at(i + int2(-1, 0)).rgb, F = at(i).rgb, G = at(i + int2(1, 0)).rgb, H = at(i + int2(2, 0)).rgb;\n"
"    float3 I = at(i + int2(-1, 1)).rgb, J = at(i + int2(0, 1)).rgb, K = at(i + int2(1, 1)).rgb, L = at(i + int2(2, 1)).rgb;\n"
"    float3 N = at(i + int2(0, 2)).rgb, O = at(i + int2(1, 2)).rgb;\n"
"    float b = weigh(B), c = weigh(C), e = weigh(E), ff = weigh(F), g = weigh(G), h = weigh(H);\n"
"    float ii = weigh(I), j = weigh(J), k = weigh(K), l = weigh(L), n = weigh(N), o = weigh(O);\n"
"    float2 dir = 0; float len = 0;\n"
"    easu_dir(dir, len, (1 - f.x) * (1 - f.y), b, e, ff, g, j);\n"
"    easu_dir(dir, len, f.x * (1 - f.y), c, ff, g, h, k);\n"
"    easu_dir(dir, len, (1 - f.x) * f.y, ff, ii, j, k, n);\n"
"    easu_dir(dir, len, f.x * f.y, g, j, k, l, o);\n"
"    float r = dot(dir, dir); dir = r < 1.0 / 32768 ? float2(1, 0) : dir / sqrt(r);\n"
"    len *= 0.5; len *= len;\n"
"    float stretch = 1 / max(abs(dir.x), abs(dir.y)), lob = 0.5 - 0.29 * len, clp = 1 / lob;\n"
"    float2 l2 = float2(1 + (stretch - 1) * len, 1 - 0.5 * len);\n"
"    float3 lo = min(min(F, G), min(J, K)), hi = max(max(F, G), max(J, K)), sum = 0; float all = 0;\n"
"    easu_tap(sum, all, float2(0, -1) - f, dir, l2, lob, clp, B); easu_tap(sum, all, float2(1, -1) - f, dir, l2, lob, clp, C);\n"
"    easu_tap(sum, all, float2(-1, 1) - f, dir, l2, lob, clp, I); easu_tap(sum, all, float2(0, 1) - f, dir, l2, lob, clp, J);\n"
"    easu_tap(sum, all, -f, dir, l2, lob, clp, F);                easu_tap(sum, all, float2(-1, 0) - f, dir, l2, lob, clp, E);\n"
"    easu_tap(sum, all, float2(1, 1) - f, dir, l2, lob, clp, K);  easu_tap(sum, all, float2(2, 1) - f, dir, l2, lob, clp, L);\n"
"    easu_tap(sum, all, float2(2, 0) - f, dir, l2, lob, clp, H);  easu_tap(sum, all, float2(1, 0) - f, dir, l2, lob, clp, G);\n"
"    easu_tap(sum, all, float2(1, 2) - f, dir, l2, lob, clp, O);  easu_tap(sum, all, float2(0, 2) - f, dir, l2, lob, clp, N);\n"
"    return float4(clamp(sum / all, lo, hi), at(int2(src(pos))).a);\n"
"}\n"
"float4 rcas_ps(float4 pos : SV_Position) : SV_Target {\n"        /* c2.z: 1 = the most it may sharpen */
"    int2 p = int2(src(pos)); float4 mid = at(p); float3 e = mid.rgb;\n"
"    float3 b = at(p + int2(0, -1)).rgb, d = at(p + int2(-1, 0)).rgb, f = at(p + int2(1, 0)).rgb, h = at(p + int2(0, 1)).rgb;\n"
"    float3 lo = min(min(b, d), min(f, h)), hi = max(max(b, d), max(f, h));\n"
"    float3 a = max(-min(lo, e) / max(4 * hi, 1e-4), (1 - max(hi, e)) / min(4 * lo - 4, -1e-4));\n"
"    float w = max(-0.1875, min(max(a.r, max(a.g, a.b)), 0)) * c2.z;\n"
"    return OUT(float4((e + (b + d + f + h) * w) / (1 + 4 * w), mid.a));\n"
"}\n"
"float4 black_ps(float4 pos : SV_Position) : SV_Target { return 0; }\n"
/* Ambient occlusion from the scene's depth: how much of the space in front of a point is taken up by what is around
 * it (after "Scalable Ambient Obscurance", McGuire, Mara and Luebke, 2012).
 *   c3  the projection: k, c, and 1 / lens x, y (rsx_enhance_projection)
 *   c4  the radius in the title's units, that radius in t0 texels at depth 1, strength, texels of depth per output pixel */
"float viewz(float d) { return c3.y / (c3.x + 1 - 2 * d); }\n"
"float3 place(int2 p) { p = clamp(p, int2(0, 0), int2(c0.xy) - 1); float z = viewz(t0.Load(int3(p, 0)).r);\n"
"    return float3(((p + 0.5) * c0.zw * 2 - 1) * float2(1, -1) * c3.zw * z, z); }\n"
"float ao_ps(float4 pos : SV_Position) : SV_Target {\n"
"    int2 p = int2(src(pos));\n"
"    if (t0.Load(int3(p, 0)).r > 0.9999999) return 1;\n"                     /* sky */
"    float3 at0 = place(p); float R = c4.x, reach = c4.y / at0.z;\n"
"    if (reach < 1.5) return 1;\n"
"    int o = clamp(int(reach * 0.12), 1, 8);\n"                                  /* not from one blade of grass to the next */
"    float3 l = at0 - place(p - int2(o, 0)), r = place(p + int2(o, 0)) - at0;\n"
"    float3 u = at0 - place(p - int2(0, o)), d = place(p + int2(0, o)) - at0;\n"
"    float3 n = normalize(cross(abs(l.z) < abs(r.z) ? l : r, abs(u.z) < abs(d.z) ? u : d));\n"
"    if (dot(n, at0) > 0) n = -n;\n"
"    float fade = saturate((reach - 1.5) / 3), turn = noise(pos.xy) * 6.2831853, sum = 0, low = 0.08 + 0.001 * at0.z / R;\n"
"    reach = min(reach, 0.12 * c0.y);\n"
"    [loop] for (int i = 0; i < 14; i++) {\n"
"        float a = (i + 0.5) / 14, s, c; sincos(a * 43.982297 + turn, s, c);\n"
"        float3 v = (place(p + int2(round(float2(c, s) * a * reach))) - at0) / R;\n"
"        float vv = dot(v, v), f = saturate(1 - vv);\n"
"        sum += f * f * f * max((dot(v, n) - low) / (vv + 0.05), 0);\n"
"    }\n"
"    return lerp(1, saturate(1 - sum / 14 * 7.0), fade);\n"
"}\n"
/* t0 the occlusion, t1 the depth. c2.z: 0 along x, 1 along y. Texels at another depth do not count. */
"float ao_z(int2 p) { return viewz(t1.Load(int3(p * int(c4.w), 0)).r); }\n"
"float ao_blur_ps(float4 pos : SV_Position) : SV_Target {\n"
"    int2 p = int2(pos.xy), way = c2.z > 0 ? int2(0, 1) : int2(1, 0);\n"
"    static const float w[4] = { 0.28, 0.22, 0.11, 0.03 };\n"
"    float z = ao_z(p), sum = at(p).r * w[0], all = w[0];\n"
"    [unroll] for (int i = -3; i <= 3; i++) if (i != 0) {\n"
"        int2 q = clamp(p + way * i, int2(0, 0), int2(c0.xy) - 1);\n"
"        float k = w[abs(i)] * saturate(1 - abs(ao_z(q) - z) / (0.35 * c4.x)); sum += at(q).r * k; all += k;\n"
"    }\n"
"    return sum / all;\n"
"}\n"
/* Multiplied onto the scene. At half size: the four nearest, by place and depth. */
"float4 ao_apply_ps(float4 pos : SV_Position) : SV_Target {\n"
"    int2 p = int2(pos.xy); float a;\n"
"    if (c4.w < 1.5) a = at(p).r;\n"
"    else {\n"
"        float z = viewz(t1.Load(int3(p, 0)).r), sum = 0, all = 0; float2 q = src(pos) - 0.5, f = frac(q); int2 i = int2(floor(q));\n"
"        [unroll] for (int k = 0; k < 4; k++) {\n"
"            int2 o = int2(k & 1, k >> 1), t = clamp(i + o, int2(0, 0), int2(c0.xy) - 1);\n"
"            float w = (o.x ? f.x : 1 - f.x) * (o.y ? f.y : 1 - f.y) * max(saturate(1 - abs(ao_z(t) - z) / (0.35 * c4.x)), 0.001);\n"
"            sum += at(t).r * w; all += w;\n"
"        }\n"
"        a = sum / max(all, 1e-6);\n"
"    }\n"
"    return float4(lerp(1, a, c4.z).xxx, 1);\n"
"}\n"
/* Light in the air. fog_ps, at a part of the scene's size: t0 the scene's depth, t1 the stadium's shadow map.
 *   w0..w3  camera to world (rows, w3 the camera's place); fl  the projection, as c3 above
 *   fs  direction to the sun, how much light its share is; fc  its colour, texels of depth per output pixel
 *   fm  number of lamp banks, how much light their share is, the farthest a ray goes, height at which the haze thins out
 *   fk  the lamps' colour, how far their beams reach
 *   lb  each bank: place and radius; direction and strength. Units are the title's: yards.
 * The sun: steps along the ray, each looked up in the shadow map where the sun's light through it meets the ground. The
 * map knows the ground only: outside the field its black may be a stand or nothing, so there it is read at the field's
 * edge. The lamps: only the part of the ray inside a bank's cone, in steps of equal angle seen from the lamps, which
 * takes the fall-off with distance exactly and needs no noise. */
"cbuffer F : register(b1) { float4 w0, w1, w2, w3, fl, fs, fc, fm, fk, lb[96]; };\n"
"float forward(float c, float g) { float k = 1 + g * g - 2 * g * c; return (1 - g * g) / (k * sqrt(k)); }\n"
"float4 fog_ps(float4 pos : SV_Position) : SV_Target {\n"
"    int part = int(fc.w); int2 p = min(int2(pos.xy) * part + part / 2, int2(c0.xy) - 1);\n"
"    float2 n = ((p + 0.5) * c0.zw * 2 - 1) * float2(1, -1) * fl.zw;\n"
"    float3 D = n.x * w0.xyz + n.y * w1.xyz - w2.xyz, O = w3.xyz; float len = length(D); D /= len;\n"
"    float end = min(fl.y / (fl.x + 1 - 2 * t0.Load(int3(p, 0)).r) * len, fm.z); float3 sum = 0;\n"
"    if (fs.w > 0) {\n"
"        float2 lean = -fs.xz / fs.y; float a = 0, j = noise(pos.xy), step1 = end / 32;\n"
"        [loop] for (int i = 0; i < 32; i++) {\n"
"            float3 P = O + D * ((i + j) * step1); float2 g = clamp(P.xz + P.y * lean, float2(-26, -59), float2(26, 59));\n"
"            a += t1.SampleLevel(lin, g / float2(100, 200) + 0.5, 0).r * exp(-max(P.y, 0) / fm.w);\n"
"        }\n"
"        sum = fc.rgb * (a * step1 * fs.w * (0.35 + 0.65 * forward(dot(D, fs.xyz), 0.6)));\n"
"    }\n"
"    static const float C = 0.9659, C2 = C * C;\n"                              /* a cone of 15 degrees */
"    [loop] for (int k = 0; k < int(fm.x); k++) {\n"
"        float4 A = lb[k * 2], B = lb[k * 2 + 1]; float3 v = O - A.xyz;\n"
"        float dd = dot(D, B.xyz), dv = dot(v, B.xyz), vd = dot(v, D), vv = dot(v, v);\n"
"        float a = dd * dd - C2, b = dd * dv - C2 * vd, c = dv * dv - C2 * vv, q = b * b - a * c;\n"
"        float s = 0, e = end;\n"
"        if (q <= 0) { if (a < 0) continue; if (dv + dd * end * 0.5 < 0) continue; }\n"
"        else {\n"
"            q = sqrt(q); float r0 = (-b - q) / a, r1 = (-b + q) / a, lo = min(r0, r1), hi = max(r0, r1);\n"
"            if (a < 0) { s = max(s, lo); e = min(e, hi); if (dv + dd * (lo + hi) * 0.5 < 0) continue; }\n"      /* in at lo, out at hi */
"            else if (dd > 0) s = max(s, hi); else e = min(e, lo);\n"                                            /* one end lies in the cone */
"        }\n"
"        if (e <= s) continue;\n"
"        float h = sqrt(max(vv - vd * vd, 0) + A.w * A.w), f0 = atan((s + vd) / h), f1 = atan((e + vd) / h), t = 0;\n"
"        [unroll] for (int i = 0; i < 6; i++) {\n"
"            float3 P = v + D * (h * tan(lerp(f0, f1, (i + 0.5) / 6)) - vd); float r = length(P), m = dot(P, B.xyz) / max(r, 1e-3);\n"
"            float w = saturate((m - C) / (0.9976 - C)); t += w * w * (3 - 2 * w) * exp(-r / fk.w) * (0.5 + 0.5 * forward(dot(P, -D) / max(r, 1e-3), 0.5));\n"
"        }\n"
"        sum += fk.rgb * (t / 6 * (f1 - f0) / h * B.w * fm.y);\n"
"    }\n"
"    return float4(sum, 1);\n"
"}\n"
/* As for ambient occlusion: t0 the light, t1 the depth, c3 the projection, c4.w texels of depth per texel of t0. The
 * light changes slowly with depth, so what counts is the difference in depth for its size. */
"float fog_near(float a, float b) { return saturate(1 - abs(a - b) / (0.04 * min(a, b) + 0.3)); }\n"
"float fog_z(int2 p) { return viewz(t1.Load(int3(min(p * int(c4.w) + int(c4.w) / 2, int2(c4.xy) - 1), 0)).r); }\n"
"float4 fog_blur_ps(float4 pos : SV_Position) : SV_Target {\n"
"    int2 p = int2(pos.xy), way = c2.z > 0 ? int2(0, 1) : int2(1, 0); float z = fog_z(p), all = 0.2; float3 sum = at(p).rgb * 0.2;\n"
"    [unroll] for (int i = -4; i <= 4; i++) if (i != 0) {\n"
"        int2 q = clamp(p + way * i, int2(0, 0), int2(c0.xy) - 1);\n"
"        float k = 0.2 * exp(-i * i / 8.0) * fog_near(fog_z(q), z); sum += at(q).rgb * k; all += k;\n"
"    }\n"
"    return float4(sum / all, 1);\n"
"}\n"
/* Added to the scene. The noise keeps the last steps of the finished picture from showing as bands. */
"float4 fog_add_ps(float4 pos : SV_Position) : SV_Target {\n"
"    int2 p = int2(pos.xy); float z = viewz(t1.Load(int3(p, 0)).r), all = 0; float3 sum = 0;\n"
"    float2 q = (pos.xy - 0.5 - int(c4.w) / 2) / c4.w, f = frac(q); int2 i = int2(floor(q));\n"
"    [unroll] for (int k = 0; k < 4; k++) {\n"
"        int2 o = int2(k & 1, k >> 1), t = clamp(i + o, int2(0, 0), int2(c0.xy) - 1);\n"
"        float w = (o.x ? f.x : 1 - f.x) * (o.y ? f.y : 1 - f.y) * max(fog_near(fog_z(t), z), 0.0005) + 1e-7;\n"
"        sum += at(t).rgb * w; all += w;\n"
"    }\n"
"    return float4(sum / all * c2.z * (0.97 + 0.06 * noise(pos.xy)), 0);\n"
"}\n"
/* HDR. The title's own tone curve presses everything above ordinary white into the last steps below 1.0. The scene
 * it is applied to still has the difference, so gain_ps finds, for each pixel, how much brighter it would be had the
 * curve gone on straight from its knee and only levelled off at the display's peak. Values here are the square root
 * of light, which is what the title writes to the picture.
 * The flares on the lamps are added after the curve and cut off at white, so they count for what they would have been.
 * gain_ps: t0 the scene (light, 16-bit float), t1 the title's exposure, one texel, t2 the flares or nothing, spread over
 * the whole picture. c3.x: the peak, white = 1. */
"float most(float3 c) { return max(c.r, max(c.g, c.b)); }\n"
"float film(float x) { return 1.37906 * ((x * (0.15 * x + 0.05) + 0.004) / (x * (0.15 * x + 0.5) + 0.06) - 0.0666667); }\n"
"float gain_ps(float4 pos : SV_Position) : SV_Target {\n"
"    float x = clamp(most(at(int2(src(pos))).rgb * dot(t1.Load(int3(0, 0, 0)).rgb, float3(512, 2, 0.0078125))), 0, 1e4);\n"
"    float room = c3.x - 0.7, y = sqrt(max(film(x), 0)), more = y, f = most(t2.SampleLevel(lin, pos.xy * c0.zw, 0).rgb);\n"
"    if (x > 3.8375) more = max(sqrt(0.7 + room * (1 - exp(-0.08331 * (x - 3.8375) / room))), y);\n"                 /* film(3.8375) = 0.7 */
"    return max((more + f) / clamp(y + f, 1e-3, 1), 1);\n"
"}\n"
/* The glow is laid over the picture as 1 - (1 - picture) * (1 - glow), which never gets past white either. Where the two
 * together would, HDR shows most of that. t0 the picture before it, t1 the gain so far, t2 the glow. */
"float glow_ps(float4 pos : SV_Position) : SV_Target {\n"
"    int2 q = int2(pos.xy); float p = most(at(q).rgb), g = most(t2.SampleLevel(lin, pos.xy * c0.zw, 0).rgb), all = 1 - (1 - p) * (1 - g);\n"
"    return 1 + (p * (t1.Load(int3(q, 0)).r - 1) + 0.7 * max(p + g - 1, 0)) / max(all, 1e-3);\n"
"}\n"
/* What HDR adds to the finished 3D picture. t0 the picture, t1 the gain. Only where the picture is bright too, so that
 * something the title drew over the scene afterwards does not light up. */
"float4 extra_ps(float4 pos : SV_Position) : SV_Target {\n"
"    int2 p = int2(pos.xy); float3 c = at(p).rgb;\n"
"    return float4(c * (t1.Load(int3(p, 0)).r - 1) * smoothstep(0.6, 0.83, most(c)), 0);\n"
"}\n"
/* t0 the picture with the HUD on it, its alpha how much of a pixel the HUD covers, t1 the above. c2.z: 1 / the peak. */
"float4 hdr_ps(float4 pos : SV_Position) : SV_Target {\n"
"    int2 p = int2(pos.xy); float4 c = at(p);\n"
"    return float4((c.rgb + (1 - c.a) * t1.Load(int3(p, 0)).rgb) * c2.z, 1);\n"
"}\n";

#endif
