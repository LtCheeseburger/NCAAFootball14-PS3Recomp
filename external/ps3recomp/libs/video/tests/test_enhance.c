/* The picture options' settings and the fitting of a picture into a window
 * (rsx_enhance.h).
 *
 * gcc -std=gnu17 libs/video/tests/test_enhance.c -o /tmp/test_enhance
 */
#include "../rsx_enhance.h"

static int bad_checks;
#define CHECK(c) do { if (!(c)) { printf("line %d: %s\n", __LINE__, #c); bad_checks++; } } while (0)

static rsx_enhance s;
static char bad[80];
static void set(const char* scale, const char* aniso, const char* aa, const char* sharpen, const char* output)
{
    rsx_enhance_parse(&s, scale, aniso, aa, sharpen, output, bad, sizeof bad);
}
static int off(void) { return s.s4 == 4 && !s.aniso && !s.aa && s.sharpen == 0 && !s.out_w && !s.out_h; }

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
