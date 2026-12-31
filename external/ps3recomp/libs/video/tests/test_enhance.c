/* The picture options' settings, the projection found in vertex constants and
 * the fitting of a picture into a window (rsx_enhance.h). The camera, the sun
 * and the lamps found in them (rsx_light.h). The programs that get better
 * grass (rsx_grass.h).
 *
 * gcc -std=gnu17 libs/video/tests/test_enhance.c -o /tmp/test_enhance
 */
#include "../rsx_enhance.h"
#include "../rsx_light.h"
#include "../rsx_grass.h"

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
static void set1(const char* name, const char* value)       /* one variable, not known until the test runs */
{
    const char* v[] = { name, value, NULL };
    vars = v; rsx_enhance_parse(&s, get, bad, sizeof bad); vars = NULL;
}
static int off(void)
{
    return s.s4 == 4 && !s.aniso && !s.aa && s.sharpen == 0 && !s.out_w && !s.out_h && !s.fsr && s.shadow4 == 4 && s.bloom == 1 &&
           s.glare == 1 && s.dof == 1 && s.ao == 0 && s.fog == 0 && !s.grass && !rsx_enhance_grades(&s) && !s.hdr &&
           !s.aspect_w && !s.aspect_h && !s.aspect_auto && !s.fullscreen;
}
static int near_to(float a, float b) { return fabsf(a - b) <= 1e-4f * fabsf(b); }

/* The constants of a scene: a camera at (10, 20, 30) turned by `turn` and looking down a little, and the sun. */
static float c[512][4];
static rsx_light light;
static void scene(float turn, float down)
{
    const float cy = cosf(turn), sy = sinf(turn), cx = cosf(down), sx = sinf(down);
    const float world[4][4] = { { cy, 0, -sy, 0 }, { sy * sx, cx, cy * sx, 0 }, { sy * cx, -sx, cy * cx, 0 }, { 10, 20, 30, 1 } };
    memset(c, 0, sizeof c); memset(&light, 0, sizeof light);
    c[160][0] = 1.2816f; c[161][1] = 2.2784f; c[162][2] = -1.0025063f; c[162][3] = -1; c[163][2] = -5.0125313f;
    memcpy(c[168], world, sizeof world);
    for (int i = 0; i < 3; i++) for (int k = 0; k < 3; k++) c[164 + i][k] = world[k][i];
    for (int k = 0; k < 3; k++) c[167][k] = -rsx_dot3(world[3], world[k]);
    c[167][3] = 1;
    memcpy(c[208], world[3], sizeof c[208]);
    c[204][0] = -0.6f; c[204][1] = 0.64f; c[204][2] = 0.48f; c[204][3] = 0.25f;
    c[205][0] = 1; c[205][1] = 0.7f; c[205][2] = 0.4f; c[205][3] = 1;
    c[466][0] = 0.6f / 0.64f; c[466][1] = -0.48f / 0.64f; c[467][0] = 50; c[467][1] = 100;
    for (int i = 0; i < 4; i++) c[256 + i][i] = 1;
    memcpy(c[260], c[164], 16 * sizeof(float));
    c[464][0] = 1; c[453][0] = 8;
}

static void test_light(void)
{
    const float nan = strtof("nan", NULL);
    for (int i = 0; i < 12; i++) {
        scene(i * 0.6f, (i % 5) * 0.2f);
        CHECK(rsx_light_read(&light, c) && light.camera && light.sun && light.world[3][0] == 10 && light.world[3][2] == 30);
        CHECK(light.night == 0.25f && light.day > 0.999f && near_to(light.to_sun[1], 0.64f) && near_to(light.lens[2], 1.2816f));
        CHECK(rsx_light_ground(&light, c) && rsx_light_lamps(&light, c));
    }
    scene(1, 0.3f); c[466][0] += 0.01f; rsx_light_read(&light, c); CHECK(!rsx_light_ground(&light, c));    /* left over from another sun */
    scene(1, 0.3f); c[467][1] = 50; rsx_light_read(&light, c);     CHECK(!rsx_light_ground(&light, c));
    scene(1, 0.3f); c[464][0] = 2; rsx_light_read(&light, c);      CHECK(!rsx_light_lamps(&light, c));     /* a later step of the flares */
    scene(1, 0.3f); c[208][0] = 11;     CHECK(!rsx_light_read(&light, c));      /* not the same camera */
    scene(1, 0.3f); c[168][0] *= 1.1f;  CHECK(!rsx_light_read(&light, c));      /* stretched */
    scene(1, 0.3f); c[169][1] = nan;    CHECK(!rsx_light_read(&light, c));
    scene(1, 0.3f); c[160][0] = 0;      CHECK(!rsx_light_read(&light, c));
    memset(c, 0, sizeof c);             CHECK(!rsx_light_read(&light, c));

    /* Two rows of lamps along the field, then more groups than there is room for, then nonsense. */
    static rsx_lamp_bank b[RSX_MAX_BANKS];
    memset(&light, 0, sizeof light);
    for (light.lamps = 0; light.lamps < 200; light.lamps++) {
        const int i = light.lamps; const float side = i & 1 ? 1.0f : -1.0f;
        const float at[4] = { 90 * side, 50, (i / 2) * 1.5f - 75, 1 }, out[3] = { 0.8f * side, 0.6f, 0 };
        memcpy(light.lamp[i], at, sizeof at); memcpy(light.lamp_out[i], out, sizeof out);
    }
    int n = rsx_light_banks(&light, b); float all = 0;
    CHECK(n > 10 && n <= RSX_MAX_BANKS);
    for (int i = 0; i < n; i++) {
        CHECK(fabsf(fabsf(b[i].at[0]) - 90) < 1e-3f && b[i].at[1] == 50 && b[i].at[3] < 12 && b[i].at[0] * b[i].aim[0] < 0 && near_to(b[i].aim[1], -0.6f));
        all += b[i].aim[3] * b[i].at[1] / powf(rsx_dot3(b[i].at, b[i].at), 1.5f);
    }
    CHECK(near_to(all, 1));
    for (light.lamps = 0; light.lamps < RSX_MAX_LAMPS; light.lamps++) {
        const int i = light.lamps; const float at[4] = { (i % 32) * 20.0f - 310, 40, (i / 32) * 20.0f - 310, 1 }, out[3] = { 0, 1, 0 };
        memcpy(light.lamp[i], at, sizeof at); memcpy(light.lamp_out[i], out, sizeof out);
    }
    n = rsx_light_banks(&light, b); CHECK(n > 0 && n <= RSX_MAX_BANKS);
    light.lamps = 3; light.lamp[1][0] = nan; light.lamp[2][1] = -5;
    n = rsx_light_banks(&light, b);
    for (int i = 0; i < n; i++) for (int k = 0; k < 4; k++) CHECK(isfinite(b[i].at[k]) && isfinite(b[i].aim[k]));
    light.lamps = 0; CHECK(rsx_light_banks(&light, b) == 0);
}

int main(void)
{
    test_light();
    set(NULL, NULL, NULL, NULL, NULL);          CHECK(off() && !*bad);
    set("", "", "", "", "");                    CHECK(off() && !*bad);
    set("1", "1", "off", "0", NULL);            CHECK(off() && !*bad);
    set("720p", "0", "OFF", "0", NULL);         CHECK(off() && !*bad);

    static const struct { const char* v; unsigned s4; } scales[] = {
        { "4", 16 }, { "5", 20 }, { "6", 24 }, { "2880p", 16 }, { "5K", 16 }, { "4320p", 24 }, { "8k", 24 }, { "1.25", 5 }, { "1.5", 6 }, { "2", 8 }, { "2.0", 8 }, { "2.5", 10 }, { "3", 12 },
        { "900p", 5 }, { "1080p", 6 }, { "1440P", 8 }, { "1800p", 10 }, { "2160p", 12 }, { "4K", 12 } };
    for (size_t i = 0; i < sizeof scales / sizeof scales[0]; i++) {
        set(scales[i].v, NULL, NULL, NULL, NULL);
        CHECK(s.s4 == scales[i].s4 && !*bad);
        CHECK(1280 * s.s4 % 4 == 0 && 720 * s.s4 % 4 == 0);
    }
    static const char* const wrong[] = { "0", "-2", "0.5", "0.75", "540p", "1.1", "1.75", "7", "8", "2x", "1080", "nan", "1e9", "1080pp" };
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

    SET("RSX_UPSCALE", "cubic", "RSX_SHADOWS", "1", "RSX_BLOOM", "100", "RSX_GLARE", "100", "RSX_DOF", "100", "RSX_AO", "0", "RSX_VOLUMETRIC", "0", "RSX_GRASS", "off",
        "RSX_BRIGHTNESS", "100", "RSX_CONTRAST", "100", "RSX_SATURATION", "100", "RSX_HDR", "off");
    CHECK(off() && !*bad);
    SET("RSX_UPSCALE", "FSR", "RSX_SHADOWS", "4", "RSX_BLOOM", "0", "RSX_GLARE", "25", "RSX_DOF", "50", "RSX_AO", "100", "RSX_VOLUMETRIC", "50",
        "RSX_BRIGHTNESS", "50", "RSX_CONTRAST", "150", "RSX_SATURATION", "75", "RSX_HDR", "on", "RSX_HDR_WHITE", "300", "RSX_HDR_PEAK", "600");
    CHECK(s.fsr && s.shadow4 == 16 && s.bloom == 0 && s.glare == 0.25f && s.dof == 0.5f && s.ao == 1 && s.fog == 0.5f && !*bad);
    CHECK(rsx_enhance_grades(&s) && s.brightness == 0.5f && s.contrast == 1.5f && s.saturation == 0.75f);
    CHECK(s.hdr == RSX_HDR_ON && s.hdr_white == 300 && s.hdr_peak == 600);
    SET("RSX_UPSCALE", "dlss", "RSX_SHADOWS", "3", "RSX_BLOOM", "101", "RSX_AO", "-1", "RSX_BRIGHTNESS", "49");
    CHECK(off() && strstr(bad, "RSX_UPSCALE=dlss") && strstr(bad, "RSX_SHADOWS=3") && strstr(bad, "RSX_BLOOM=101") && strstr(bad, "RSX_AO=-1"));
    SET("RSX_VOLUMETRIC", "101"); CHECK(off() && strstr(bad, "RSX_VOLUMETRIC=101"));
    SET("RSX_CONTRAST", "1.1", "RSX_HDR", "yes", "RSX_HDR_WHITE", "50"); CHECK(off() && s.hdr_white == 200);
    SET("RSX_GRASS", "turf"); CHECK(s.grass == RSX_GRASS_TURF && !*bad);
    SET("RSX_GRASS", "ON"); CHECK(s.grass == RSX_GRASS_ON && !*bad);
    SET("RSX_GRASS", "2"); CHECK(off() && strstr(bad, "RSX_GRASS=2"));
    SET("RSX_HDR", "force"); CHECK(s.hdr == RSX_HDR_FORCE && s.hdr_peak == 0 && !*bad);

    /* The picture's shape. Only one wider than 16:9 is a setting; 16:9 in any spelling is "off". */
    static const struct { const char* v; unsigned w, h; } shapes[] = {
        { "21:9", 21, 9 }, { "32:9", 32, 9 }, { "3440x1440", 3440, 1440 }, { "3440X1440", 3440, 1440 }, { "2560:1080", 2560, 1080 },
        { "5120x1440", 5120, 1440 }, { "3840x1080", 3840, 1080 }, { "64:27", 64, 27 }, { "43:18", 43, 18 }, { "17:9", 17, 9 } };
    for (size_t i = 0; i < sizeof shapes / sizeof shapes[0]; i++) {
        set1("RSX_ASPECT", shapes[i].v);
        CHECK(s.aspect_w == shapes[i].w && s.aspect_h == shapes[i].h && !s.aspect_auto && !*bad);
        CHECK(s.s4 == 4 && !s.out_w && !s.fullscreen);
    }
    static const char* const plain[] = { "16:9", "1280x720", "1920:1080", "3840x2160", "off", "OFF", "0", "" };
    for (size_t i = 0; i < sizeof plain / sizeof plain[0]; i++) { set1("RSX_ASPECT", plain[i]); CHECK(off() && !*bad); }
    SET("RSX_ASPECT", "auto"); CHECK(s.aspect_auto && !s.aspect_w && !s.aspect_h && !*bad);
    SET("RSX_ASPECT", "AUTO"); CHECK(s.aspect_auto && !*bad);
    static const char* const unfit[] = { "16:10", "4:3", "1:1", "33:9", "48:9", "5760x1080", "21", "21:", ":9", "21:9:1", "21-9", "wide", "2.33", "21:0", "0:9",
                                         "-21:9", "21:-9", "21:9 ", "99999999999:9", "1e3:9" };
    for (size_t i = 0; i < sizeof unfit / sizeof unfit[0]; i++) {
        set1("RSX_ASPECT", unfit[i]);
        CHECK(off() && strstr(bad, "RSX_ASPECT="));
    }
    SET("RSX_ASPECT", "21:9", "RSX_SCALE", "1440p", "RSX_FULLSCREEN", "1");
    CHECK(s.aspect_w == 21 && s.aspect_h == 9 && s.s4 == 8 && s.fullscreen == 1 && !*bad);
    SET("RSX_FULLSCREEN", "on"); CHECK(s.fullscreen == 1 && !*bad);
    SET("RSX_FULLSCREEN", "0"); CHECK(off() && !*bad);
    SET("RSX_FULLSCREEN", "off"); CHECK(off() && !*bad);
    SET("RSX_FULLSCREEN", "2"); CHECK(off() && strstr(bad, "RSX_FULLSCREEN=2"));
    { unsigned w, h;
      CHECK(rsx_enhance_aspect("auto", &w, &h) == 2 && !w && !h);
      CHECK(rsx_enhance_aspect("21:9", &w, &h) == 1 && w == 21 && h == 9);
      CHECK(rsx_enhance_aspect("16:9", &w, &h) == 1 && !w && !h);
      CHECK(rsx_enhance_aspect("4:3", &w, &h) == 0 && !w && !h);
      /* auto: the display's own shape, at most 32:9, and nothing on one that is not wider than 16:9 */
      CHECK(rsx_enhance_display_shape(3440, 1440, &w, &h) == 1 && w == 3440 && h == 1440);
      CHECK(rsx_enhance_display_shape(2560, 1080, &w, &h) == 1 && w == 2560 && h == 1080);
      CHECK(rsx_enhance_display_shape(5120, 1440, &w, &h) == 1 && w == 5120 && h == 1440);
      CHECK(rsx_enhance_display_shape(5760, 1080, &w, &h) == 1 && w == 32 && h == 9);
      CHECK(rsx_enhance_display_shape(1920, 1080, &w, &h) == 0 && !w && !h);
      CHECK(rsx_enhance_display_shape(2560, 1440, &w, &h) == 0 && rsx_enhance_display_shape(1920, 1200, &w, &h) == 0);
      CHECK(rsx_enhance_display_shape(1080, 1920, &w, &h) == 0 && rsx_enhance_display_shape(0, 0, &w, &h) == 0);
      /* the width that goes with a height: whole and even (so within a pixel and a half), and exact where the shape allows it */
      CHECK(rsx_enhance_wide(720, 21, 9) == 1680 && rsx_enhance_wide(1440, 21, 9) == 3360 && rsx_enhance_wide(720, 32, 9) == 2560);
      CHECK(rsx_enhance_wide(1440, 3440, 1440) == 3440 && rsx_enhance_wide(720, 3440, 1440) == 1720 && rsx_enhance_wide(1080, 2560, 1080) == 2560);
      CHECK(rsx_enhance_wide(2160, 32, 9) == 7680 && rsx_enhance_wide(4320, 32, 9) == 15360 && rsx_enhance_wide(900, 43, 18) == 2150);
      for (unsigned q = 4; q <= 24; q++) for (size_t i = 0; i < sizeof shapes / sizeof shapes[0]; i++) {
          const unsigned hh = 720 * q / 4, hw = rsx_enhance_wide(hh, shapes[i].w, shapes[i].h);
          const double shape = (double)shapes[i].w / shapes[i].h;
          CHECK(!(hw & 1u) && hw > hh * 16 / 9 && hw <= 15360 && fabs((double)hw - hh * shape) <= 1.5 + 1e-9);
      }
      /* a wide picture into a window: bars above and below in one that is less wide, at the sides in one that is wider */
      unsigned x, y;
      rsx_enhance_fit(3440, 1440, 1720, 720, &x, &y, &w, &h); CHECK(x == 0 && y == 0 && w == 3440 && h == 1440);
      rsx_enhance_fit(1920, 1080, 1680, 720, &x, &y, &w, &h); CHECK(x == 0 && y == 128 && w == 1920 && h == 823);
      rsx_enhance_fit(5120, 1440, 1680, 720, &x, &y, &w, &h); CHECK(x == 880 && y == 0 && w == 3360 && h == 1440); }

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

    /* Better grass: which programs, and what becomes of them. */
#define HEAD "cbuffer PSConstants : register(b1) {\n    float4 _rsx_b1_head[5];\n};\n"
#define TURF "    float4 cc1 = (float4)0;\n rsx_tex[4].Sample rsx_tex[5].Sample(rsx_samp[5], ((input.tc1).xyzw).xy)" \
             " rsx_tex[1].Sample(rsx_samp[1], ((input.tc0).xyzw).xy) rsx_tex[2].Sample(rsx_samp[2], ((input.tc0).zwzz).xy)\n"
#define BLADE " exp2(r[0].w) rsx_tex[2].Sample abs((r[2]).xzxz)\n"
    { static char t[65536], was[4096];
      static const struct { const char* text; int want, got; const char* call; } g[] = {
        { HEAD "float4 main(PSInput input) : SV_TARGET {\n" TURF "    float4 _o = h[0];\n}\n", RSX_GRASS_TURF, RSX_GRASS_TURF, "float4 _o = grass_turf(input, h[0], h[1].xyz);" },
        { HEAD "PSOutput main(PSInput input) {\n" TURF "    float4 _o0 = h[0];\n}\n", RSX_GRASS_ON, RSX_GRASS_TURF, "float4 _o0 = grass_turf(input, h[0], h[1].xyz);" },
        { HEAD "PSOutput main(PSInput input) {\n" BLADE "    float4 _o0 = h[0];\n}\n", RSX_GRASS_ON, RSX_GRASS_ON, "float4 _o0 = grass_blade(input);" },
        { HEAD "PSOutput main(PSInput input) {\n" BLADE "    float4 _o0 = h[0];\n}\n", RSX_GRASS_TURF, 0, NULL },        /* the turf only */
        { HEAD "PSOutput main(PSInput input) {\n    float4 _o0 = h[0];\n}\n", RSX_GRASS_ON, 0, NULL },                    /* another program */
        { HEAD "PSOutput main(PSInput input) {\n" BLADE "    float4 _o0 = r[0];\n}\n", RSX_GRASS_ON, -1, NULL },
        { "PSOutput main(PSInput input) {\n" BLADE "    float4 _o0 = h[0];\n}\n", RSX_GRASS_ON, -1, NULL },               /* no constants */
        { HEAD "PSOutput main(PSInput input) {\n" TURF TURF "    float4 _o0 = h[0];\n}\n", RSX_GRASS_ON, -1, NULL } };
      for (size_t i = 0; i < sizeof g / sizeof g[0]; i++) {
        strcpy(t, g[i].text); strcpy(was, t);
        CHECK(rsx_grass_apply(t, sizeof t, g[i].want) == g[i].got);
        if (g[i].call) CHECK(strstr(t, g[i].call) && strstr(t, g[i].got == RSX_GRASS_ON ? "grass_blade(PSInput i)" : "grass_turf(PSInput i") < strstr(t, "main(PSInput input)") && !strcmp(t + strlen(t) - 2, "}\n"));
        else CHECK(!strcmp(t, was));
      }
      strcpy(t, g[2].text); CHECK(rsx_grass_apply(t, strlen(t) + 400, RSX_GRASS_ON) == -1 && !strcmp(t, g[2].text)); }     /* no room */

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
