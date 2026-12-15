"""Compile the actual D3D12 target lookup against a minimal fake surface table.

Run in a VS x64 developer prompt with clang-cl after applying the patch series.
An argument names another backend source to test instead.
"""
from pathlib import Path
import subprocess
import sys
import tempfile

source = (Path(sys.argv[1]) if len(sys.argv) > 1 else
          Path(__file__).resolve().parents[2] / 'external/ps3recomp/libs/video/rsx_d3d12_backend.c')
text = source.read_text(encoding='utf-8')
lookup = text[text.index('static int rt_holding('):text.index('void rsx_d3d12_blit_rt(')]
sampled = text[text.index('static int rt_for_texture('):text.index('/* Stale-target check')]
test = r"""
#include <assert.h>
typedef unsigned u32;
#define DXGI_FORMAT_R8G8B8A8_UNORM 28
#define MAX_OFF_RTS 4
typedef struct { unsigned res, off, w, h, dxgi, pitch; } OffRT;
static struct { OffRT off_rt[MAX_OFF_RTS]; } s_d3d;
static unsigned long long s_rt_wseq[MAX_OFF_RTS];
static int off_rt_find(u32 off)
{
    for (int i = 0; i < MAX_OFF_RTS; i++)
        if (s_d3d.off_rt[i].res && s_d3d.off_rt[i].off == off) return i;
    return -1;
}
static int rt_tex_compatible(u32 fmt) { return (fmt & 0x9Fu) == 0x85u; }
""" + lookup + sampled + r"""
int main(void) {
    u32 x, y;
    s_d3d.off_rt[0] = (OffRT){1, 0x1000, 1280, 720, 28};
    s_d3d.off_rt[1] = (OffRT){1, 0x800000, 1280, 720, 28};
    assert(rt_holding(0x1000, 5120, 1024, 720, &x, &y) == 0 && !x && !y);
    assert(rt_holding(0x2000, 5120, 256, 720, &x, &y) == 0 && x == 1024 && !y);
    assert(rt_holding(0x801000, 5120, 256, 720, &x, &y) == 1 && x == 1024);
    assert(rt_holding(0x800000+5120+16, 5120, 4, 1, &x, &y) == 1 && x == 4 && y == 1);
    assert(rt_holding(0x2000, 5120, 257, 720, &x, &y) < 0);
    assert(rt_holding(0x1001, 5120, 1, 1, &x, &y) < 0);
    assert(rt_holding(0x1000, 4096, 1, 1, &x, &y) < 0);
    /* Overlap: the surface written last owns the memory, whatever its base. */
    s_d3d.off_rt[2] = (OffRT){1, 0x2000, 1280, 720, 28};
    s_rt_wseq[0] = 1; s_rt_wseq[2] = 2;
    assert(rt_holding(0x2000, 5120, 256, 720, &x, &y) == 2 && !x);
    s_d3d.off_rt[2].dxgi = 10;
    assert(rt_holding(0x2000, 5120, 256, 720, &x, &y) == 0 && x == 1024);

    /* NCAA 14's field texture: a 512x1024 mip keeps the base level's 4096-byte
     * pitch and is read back in 256-row tiles, over a stale 1280x720 menu
     * surface the frontend left inside its range. */
    s_d3d.off_rt[0] = (OffRT){1, 0x08F10000, 512, 1024, 28, 4096}; s_rt_wseq[0] = 9;
    s_d3d.off_rt[1] = (OffRT){1, 0x08FB0000, 1280, 720, 28, 5120}; s_rt_wseq[1] = 5;
    s_d3d.off_rt[2] = (OffRT){0};
    for (u32 t = 0; t < 4; t++)
        assert(rt_holding(0x08F10000 + t * 0x100000, 4096, 512, 256, &x, &y) == 0 && !x && y == t * 256);
    /* Same pitch does not save the stale one either. */
    s_d3d.off_rt[1].w = 1024; s_d3d.off_rt[1].pitch = 4096;
    assert(rt_holding(0x09010000, 4096, 512, 256, &x, &y) == 0 && y == 256);
    s_rt_wseq[1] = 10;
    assert(rt_holding(0x09010000, 4096, 512, 256, &x, &y) == 1 && !x && y == 96);

    /* Sampling: 0x04336000 was a 512x1024 normal map (pitch 2048); the score bar
     * later keeps a 32x32 linear texture (A5, pitch 128) at the same address. */
    s_d3d.off_rt[3] = (OffRT){1, 0x04336000, 512, 1024, 28, 2048};
    assert(rt_for_texture(0x04336000, 0xA5, 2048) == 3);
    assert(rt_for_texture(0x04336000, 0xA5, 128) < 0);
    assert(rt_for_texture(0x04336000, 0x85, 128) == 3);   /* swizzled: no pitch */
    assert(rt_for_texture(0x04336000, 0x86, 2048) < 0);
    assert(rt_for_texture(0x04337000, 0xA5, 2048) < 0);
    return 0;
}
"""
with tempfile.TemporaryDirectory() as tmp:
    Path(tmp, 'lookup.c').write_text(test)
    subprocess.run(['clang-cl', '/nologo', '/std:c17', 'lookup.c'], cwd=tmp, check=True)
    subprocess.run([str(Path(tmp, 'lookup.exe'))], check=True)
