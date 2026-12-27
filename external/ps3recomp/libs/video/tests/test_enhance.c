/* The picture options' settings, the projection found in vertex constants and
 * the fitting of a picture into a window (rsx_enhance.h).
 *
 * gcc -std=gnu17 libs/video/tests/test_enhance.c -o /tmp/test_enhance
 */
#include "../rsx_enhance.h"

static int bad_checks;
#define CHECK(c) do { if (!(c)) { printf("line %d: %s\n", __LINE__, #c); bad_checks++; } } while (0)

static rsx_enhance s;
static char bad[80];
static const char* const* vars;         /* name, value, ..., NULL */
static const char* get(const char* name)
{
    for (const char* const* v = vars; v && *v; v += 2) if (!strcmp(*v, name)) return v[1];
    return NULL;
}
#define SET(...) do { static const char* const v[] = { __VA_ARGS__, NULL }; vars = v; rsx_enhance_parse(&s, get, bad, sizeof bad); } while (0)
static void set(const char* scale, const char* aniso, const char* aa, const char* sharpen, const char* output)
{
    const char* v[] = { "RSX_SCALE", scale, "RSX_ANISO", aniso, "RSX_AA", aa, "RSX_SHARPEN", sharpen, "RSX_OUTPUT", output, NULL };
    vars = v; rsx_enhance_parse(&s, get, bad, sizeof bad); vars = NULL;
}
static int off(void)
{
    return s.s4 == 4 && !s.aniso && !s.aa && s.sharpen == 0 && !s.out_w && !s.out_h && !s.fsr && s.shadow4 == 4 && s.bloom == 1 &&
           s.glare == 1 && s.dof == 1 && s.ao == 0 && !rsx_enhance_grades(&s) && !s.hdr;
}
static int near_to(float a, float b) { return fabsf(a - b) <= 1e-4f * fabsf(b); }

int main(void)
{
    set(NULL, NULL, NULL, NULL, NULL);          CHECK(off() && !*bad);
    set("", "", "", "", "");                    CHECK(off() && !*bad);
    set("1", "1", "off", "0", NULL);            CHECK(off() && !*bad);
    set("720p", "0", "OFF", "0", NULL);         CHECK(off() && !*bad);

    static const struct { const char* v; unsigned s4; } scales[] = {
        { "1.25", 5 }, { "1.5", 6 }, { "2", 8 }, { "2.0", 8 }, { "2.5", 10 }, { "3", 12 },
        { "900p", 5 }, { "1080p", 6 }, { "1440P", 8 }, { "1800p", 10 }, { "2160p", 12 }, { "4K", 12 } };
    for (size_t i = 0; i < sizeof scales / sizeof scales[0]; i++) {
        set(scales[i].v, NULL, NULL, NULL, NULL);
        CHECK(s.s4 == scales[i].s4 && !*bad);
        CHECK(1280 * s.s4 % 4 == 0 && 720 * s.s4 % 4 == 0);
    }
    static const char* const wrong[] = { "0", "-2", "1.1", "1.75", "4", "2x", "1080", "nan", "1e9", "1080pp" };
    for (size_t i = 0; i < sizeof wrong / sizeof wrong[0]; i++) {
        set(wrong[i], NULL, NULL, NULL, NULL);
        CHECK(off() && strstr(bad, wrong[i]));
    }

    set(NULL, "16", "SMAA", "100", "2560x1440");
    CHECK(s.aniso == 16 && s.aa == RSX_AA_SMAA && s.sharpen == 1.0f && s.out_w == 2560 && s.out_h == 1440 && !*bad);
    set(NULL, "3", "msaa", "101", "10x10");     CHECK(off());
    CHECK(strstr(bad, "RSX_ANISO=3") && strstr(bad, "RSX_AA=msaa") && strstr(bad, "RSX_SHARPEN=101") && strstr(bad, "RSX_OUTPUT=10x10"));
    set("a very long value that does not fit into the list of bad ones", "another long one", "and another", "x", "y");
    CHECK(off() && strlen(bad) < sizeof bad);

    SET("RSX_UPSCALE", "cubic", "RSX_SHADOWS", "1", "RSX_BLOOM", "100", "RSX_GLARE", "100", "RSX_DOF", "100", "RSX_AO", "0",
        "RSX_BRIGHTNESS", "100", "RSX_CONTRAST", "100", "RSX_SATURATION", "100", "RSX_HDR", "off");
    CHECK(off() && !*bad);
    SET("RSX_UPSCALE", "FSR", "RSX_SHADOWS", "4", "RSX_BLOOM", "0", "RSX_GLARE", "25", "RSX_DOF", "50", "RSX_AO", "100",
        "RSX_BRIGHTNESS", "50", "RSX_CONTRAST", "150", "RSX_SATURATION", "75", "RSX_HDR", "on", "RSX_HDR_WHITE", "300", "RSX_HDR_PEAK", "600");
    CHECK(s.fsr && s.shadow4 == 16 && s.bloom == 0 && s.glare == 0.25f && s.dof == 0.5f && s.ao == 1 && !*bad);
    CHECK(rsx_enhance_grades(&s) && s.brightness == 0.5f && s.contrast == 1.5f && s.saturation == 0.75f);
    CHECK(s.hdr == RSX_HDR_ON && s.hdr_white == 300 && s.hdr_peak == 600);
    SET("RSX_UPSCALE", "dlss", "RSX_SHADOWS", "3", "RSX_BLOOM", "101", "RSX_AO", "-1", "RSX_BRIGHTNESS", "49");
    CHECK(off() && strstr(bad, "RSX_UPSCALE=dlss") && strstr(bad, "RSX_SHADOWS=3") && strstr(bad, "RSX_BLOOM=101") && strstr(bad, "RSX_AO=-1"));
    SET("RSX_CONTRAST", "1.1", "RSX_HDR", "yes", "RSX_HDR_WHITE", "50"); CHECK(off() && s.hdr_white == 200);
    SET("RSX_HDR", "force"); CHECK(s.hdr == RSX_HDR_FORCE && s.hdr_peak == 0 && !*bad);

    /* The projection and view-projection of a recorded frame, by columns. */
    float p[4];
    static const float proj[16] = { 1.2816f, 0, 0, 0,  0, 2.2784f, 0, 0,  0, 0, -1.0025063f, -1,  0, 0, -5.0125313f, 0 };
    static const float view[16] = { 1.2811f, 0.02239f, 0.02627f, 0.02621f,  0, 2.13333f, -0.352f, -0.35112f,
                                    0.03587f, -0.79969f, -0.93831f, -0.93596f,  -2.10013f, 11.69894f, 28.7913f, 33.71932f };
    CHECK(rsx_enhance_projection(proj, p) == 2 && near_to(p[0], 1.0025063f) && near_to(p[1], 5.0125313f) && near_to(p[2], 1.2816f) && near_to(p[3], 2.2784f));
    { const float z = 40, d = (-1.0025063f * -z - 5.0125313f) / z; CHECK(near_to(p[1] / (p[0] - d), z)); }
    CHECK(rsx_enhance_projection(view, p) == 1 && fabsf(p[0] - 1.0025f) < 1e-3f && fabsf(p[1] - 5.0125f) < 0.05f && fabsf(p[3] / p[2] - 1.7778f) < 1e-3f);
    static const float none[][16] = { { 0 }, { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 },         /* nothing, no lens */
        { 1.2816f, 0, 0, 0, 0, 2.2784f, 0, 0, 0, 0, -1, -1, 0, 0, -5, 0 },                              /* no far end */
        { 0.99847f, 0.00967509f, -0.0544431f, 0, 0.000286f, 0.983657f, 0.180053f, 0, 0.0552952f, -0.179793f, 0.982149f, 0, -0.0009f, -1.1145f, -0.215f, 1 } };
    for (size_t i = 0; i < sizeof none / sizeof none[0]; i++) CHECK(!rsx_enhance_projection(none[i], p));
    { float nan[16]; memcpy(nan, proj, sizeof nan); nan[5] = strtof("nan", NULL); CHECK(!rsx_enhance_projection(nan, p)); }

    unsigned x, y, w, h;
    rsx_enhance_fit(1920, 1080, 1280, 720, &x, &y, &w, &h); CHECK(x == 0 && y == 0 && w == 1920 && h == 1080);
    rsx_enhance_fit(1920, 1200, 1280, 720, &x, &y, &w, &h); CHECK(x == 0 && y == 60 && w == 1920 && h == 1080);
    rsx_enhance_fit(3440, 1440, 1280, 720, &x, &y, &w, &h); CHECK(x == 440 && y == 0 && w == 2560 && h == 1440);
    for (unsigned bw = 1; bw < 4000; bw += 37) for (unsigned bh = 1; bh < 2400; bh += 41) {
        rsx_enhance_fit(bw, bh, 1280, 720, &x, &y, &w, &h);
        if (x + w > bw || y + h > bh || (w != bw && h != bh)) { CHECK(!"outside the box"); return 1; }
    }
    printf("%s\n", bad_checks ? "FAILED" : "ok");
    return bad_checks != 0;
}
