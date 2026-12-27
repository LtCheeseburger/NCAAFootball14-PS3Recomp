/*
 * ps3recomp - picture options beyond the console's own picture
 *
 * The settings and the shaders; no D3D12 here (rsx_d3d12_enhance.h runs them).
 * Every option is off unless its variable is set, and with all of them off the
 * renderer takes the paths it took before they existed.
 *
 *   RSX_SCALE    render size: 1, 1.25, 1.5, 2, 2.5 or 3 times the title's own,
 *                or 720p, 1080p, 1440p, 2160p (for a 1280x720 title)
 *   RSX_ANISO    anisotropic filtering of mipmapped textures: 2, 4, 8 or 16
 *   RSX_AA       edge smoothing of the 3D picture: fxaa or smaa
 *   RSX_SHARPEN  sharpening of the 3D picture: 1 to 100
 *   RSX_OUTPUT   WxH: a fixed size for the finished picture. Without it the
 *                picture follows the window
 */
#ifndef RSX_ENHANCE_H
#define RSX_ENHANCE_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { RSX_AA_OFF, RSX_AA_FXAA, RSX_AA_SMAA };

typedef struct {
    unsigned s4;            /* render size in quarters of the title's own: 4 = unchanged */
    unsigned aniso;         /* 0 = what the title asks for */
    int      aa;            /* RSX_AA_* */
    float    sharpen;       /* 0 to 1 */
    unsigned out_w, out_h;  /* 0 = the window's size */
} rsx_enhance;

static int rsx_enhance_same(const char* a, const char* b)
{
    for (; *a && *b; a++, b++) if ((*a | 32) != (*b | 32)) return 0;
    return *a == *b;
}

/* A value that is not understood leaves its option off and is named in `bad`. */
static void rsx_enhance_parse(rsx_enhance* s, const char* scale, const char* aniso, const char* aa,
                              const char* sharpen, const char* output, char* bad, unsigned bad_size)
{
    memset(s, 0, sizeof *s);
    s->s4 = 4;
    if (bad_size) bad[0] = 0;
#define RSX_ENHANCE_BAD(name, v) do { const size_t n_ = strlen(bad); \
        if (n_ < bad_size) snprintf(bad + n_, bad_size - n_, " %s=%s", name, v); } while (0)
    if (scale && *scale) {
        static const struct { const char* name; unsigned s4; } named[] = {
            { "720p", 4 }, { "900p", 5 }, { "1080p", 6 }, { "1440p", 8 }, { "1800p", 10 }, { "2160p", 12 }, { "4k", 12 } };
        unsigned v = 0;
        for (size_t i = 0; i < sizeof named / sizeof named[0]; i++)
            if (rsx_enhance_same(scale, named[i].name)) v = named[i].s4;
        if (!v) {
            char* end; const double d = strtod(scale, &end);
            const unsigned q = d > 0 && d < 100 ? (unsigned)(d * 4.0 + 0.5) : 0;
            if (end != scale && !*end && (double)q == d * 4.0 &&
                (q == 4 || q == 5 || q == 6 || q == 8 || q == 10 || q == 12)) v = q;
        }
        if (v) s->s4 = v; else RSX_ENHANCE_BAD("RSX_SCALE", scale);
    }
    if (aniso && *aniso) {
        char* end; const long v = strtol(aniso, &end, 10);
        if (!*end && (v == 2 || v == 4 || v == 8 || v == 16)) s->aniso = (unsigned)v;
        else if (*end || (v != 0 && v != 1)) RSX_ENHANCE_BAD("RSX_ANISO", aniso);
    }
    if (aa && *aa) {
        if (rsx_enhance_same(aa, "fxaa")) s->aa = RSX_AA_FXAA;
        else if (rsx_enhance_same(aa, "smaa")) s->aa = RSX_AA_SMAA;
        else if (!rsx_enhance_same(aa, "off") && !rsx_enhance_same(aa, "0")) RSX_ENHANCE_BAD("RSX_AA", aa);
    }
    if (sharpen && *sharpen) {
        char* end; const long v = strtol(sharpen, &end, 10);
        if (!*end && v >= 0 && v <= 100) s->sharpen = (float)v / 100.0f;
        else RSX_ENHANCE_BAD("RSX_SHARPEN", sharpen);
    }
    if (output && *output) {
        unsigned w = 0, h = 0; char x = 0, rest = 0;
        if (sscanf(output, "%u%c%u%c", &w, &x, &h, &rest) == 3 && (x | 32) == 'x' &&
            w >= 320 && h >= 180 && w <= 7680 && h <= 4320) { s->out_w = w; s->out_h = h; }
        else RSX_ENHANCE_BAD("RSX_OUTPUT", output);
    }
#undef RSX_ENHANCE_BAD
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
 * -----------------------------------------------------------------------*/
static const char rsx_enhance_hlsl[] =
"cbuffer C : register(b0) { float4 c0, c1, c2; };\n"
"Texture2D<float4> t0 : register(t0);\n"
"Texture2D<float4> t1 : register(t1);\n"
"SamplerState lin : register(s0);\n"
"SamplerState pnt : register(s1);\n"
"float4 vs(uint id : SV_VertexID) : SV_Position {\n"
"    float2 p = float2((id << 1) & 2, id & 2);\n"
"    return float4(p * float2(2, -2) + float2(-1, 1), 0, 1);\n"
"}\n"
"float2 src(float4 pos) { return (pos.xy - c2.xy) * c1.zw + c1.xy; }\n"      /* in texels of t0 */
"float4 at(int2 p) { return t0.Load(int3(clamp(p, int2(0, 0), int2(c0.xy) - 1), 0)); }\n"
"float4 point_ps(float4 pos : SV_Position) : SV_Target { return at(int2(src(pos))); }\n"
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
"    return sum / all;\n"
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
"    return clamp(sum, lo, hi);\n"
"}\n"
/* The picture is display-encoded here, so its weighted sum is close to what the eye sees as brightness. */
"float luma(float3 c) { return dot(c, float3(0.299, 0.587, 0.114)); }\n"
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
"}\n";

#endif
