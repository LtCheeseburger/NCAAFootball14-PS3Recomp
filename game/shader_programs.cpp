/* The game's shader programs, for the toolkit's background pipelines (libs/video/rsx_d3d12_pipelines.h).
 *
 * A scene that is shown for the first time needs up to a hundred new pipelines at once. They can be built during the
 * intro and the menus if two things are known by then: which pipelines, and the programs they are made of. The first is
 * a list of numbers that comes with this program (tools/pipelines.txt, found by playing). The programs are the game's,
 * so they are read here from the player's own disc copy: PS3_GAME/USRDIR/qkl_boot.ast holds the effect files, packed
 * with zlib, each starting with XFNR. In an effect a program is a type name (sce_vp_rsx or sce_fp_rsx), its size, a
 * 32-byte head starting with CGB and the microcode up to its end bit.
 *
 * Reading the 86 MB archive once is enough: the programs go to <shader cache>/disc_programs.bin. */
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include "rsx_d3d12_pipelines.h"
#include "inflate.h"
#include "mods.h"

namespace {
uint32_t be32(const uint8_t* p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

struct Program { uint32_t fragment; std::vector<uint8_t> code; };

/* The programs of one unpacked effect file. */
void effect_programs(const std::vector<uint8_t>& x, std::vector<Program>& out)
{
    for (size_t i = 32; i + 48 <= x.size(); i++) {
        if (memcmp(&x[i], "CGB", 4)) continue;
        const char* before = (const char*)&x[i - 32]; int kind = -1;
        for (int k = 0; k + 10 <= 32 && kind < 0; k++) kind = !memcmp(before + k, "sce_vp_rsx", 10) ? 0 : !memcmp(before + k, "sce_fp_rsx", 10) ? 1 : -1;
        const uint32_t size = x[i - 4] | x[i - 3] << 8 | x[i - 2] << 16 | (uint32_t)x[i - 1] << 24;
        if (kind < 0 || size < 48 || size > x.size() - i) continue;
        const size_t from = i + 32, to = i + size;
        for (size_t q = from; q + 16 <= to; ) {
            uint32_t w[4]; for (int k = 0; k < 4; k++) w[k] = be32(&x[q + 4 * k]);
            q += 16;
            bool last = (w[3] & 1u) != 0;
            if (kind) {                                  /* fragment programs have their half-words swapped */
                last = (w[0] >> 16 & 1u) != 0;
                bool constant = false; for (int k = 1; k < 4; k++) constant |= (w[k] >> 16 & 3u) == 2u;
                if (constant) q += 16;
            }
            if (!last) continue;
            if (q > to) break;
            Program g = { (uint32_t)kind, std::vector<uint8_t>(x.begin() + from, x.begin() + q) };
            if (!kind) for (size_t b = 0; b + 4 <= g.code.size(); b += 4) { std::swap(g.code[b], g.code[b + 3]); std::swap(g.code[b + 1], g.code[b + 2]); }
            out.push_back(std::move(g));
            break;
        }
    }
}

struct Head { char magic[8]; uint64_t size, time; uint32_t count, zero; };
const char MAGIC[8] = { 'N', 'C', 'A', 'A', 'P', 'R', 'G', '1' };

bool read_cache(const std::string& path, uint64_t size, uint64_t time, std::vector<Program>& out)
{
    FILE* f = fopen(path.c_str(), "rb"); if (!f) return false;
    Head h; bool ok = fread(&h, sizeof h, 1, f) == 1 && !memcmp(h.magic, MAGIC, 8) && h.size == size && h.time == time;
    for (uint32_t i = 0; ok && i < h.count; i++) {
        uint32_t v[2]; ok = fread(v, 4, 2, f) == 2 && v[0] < 2 && v[1] >= 16 && v[1] <= 65536;
        if (!ok) break;
        Program g = { v[0], std::vector<uint8_t>(v[1]) }; ok = fread(g.code.data(), 1, v[1], f) == v[1];
        out.push_back(std::move(g));
    }
    fclose(f);
    if (!ok) out.clear();
    return ok;
}
void write_cache(const std::string& path, uint64_t size, uint64_t time, const std::vector<Program>& all)
{
    const std::string tmp = path + ".tmp";
    FILE* f = fopen(tmp.c_str(), "wb"); if (!f) return;
    Head h = {}; memcpy(h.magic, MAGIC, 8); h.size = size; h.time = time; h.count = (uint32_t)all.size();
    bool ok = fwrite(&h, sizeof h, 1, f) == 1;
    for (const Program& g : all) { const uint32_t v[2] = { g.fragment, (uint32_t)g.code.size() }; ok &= fwrite(v, 4, 2, f) == 2 && fwrite(g.code.data(), 1, g.code.size(), f) == g.code.size(); }
    ok &= !fclose(f);
    if (!ok || !MoveFileExA(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) DeleteFileA(tmp.c_str());
}

DWORD WINAPI prepare(LPVOID)
{
    const char* disc = getenv("NCAA14_DISC"); const char* cache = getenv("RSX_FP_CACHE_DIR"); const char* list = getenv("NCAA_PIPELINES");
    if (!disc || !*disc || !list || !*list) return 0;
    LARGE_INTEGER f, a, b; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&a);
    std::vector<Program> all;
    HANDLE h = CreateFileA(ncaa_mod_file(std::string(disc) + "\\PS3_GAME\\USRDIR\\qkl_boot.ast").c_str(), GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    LARGE_INTEGER size = {}; FILETIME t = {};
    if (h == INVALID_HANDLE_VALUE || !GetFileSizeEx(h, &size) || !GetFileTime(h, NULL, NULL, &t) || size.QuadPart < 16 || size.QuadPart > (1ll << 30)) {
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
        fprintf(stderr, "[shaders] no qkl_boot.ast: pipelines are built when they are needed\n");
        return 0;
    }
    const uint64_t time = (uint64_t)t.dwHighDateTime << 32 | t.dwLowDateTime;
    const std::string kept = cache && *cache ? std::string(cache) + "\\disc_programs.bin" : std::string();
    const bool cached = !kept.empty() && read_cache(kept, (uint64_t)size.QuadPart, time, all);
    if (!cached) {
        std::vector<uint8_t> d((size_t)size.QuadPart), x; size_t got = 0; DWORD n = 0;
        while (got < d.size() && ReadFile(h, &d[got], (DWORD)min((size_t)4 << 20, d.size() - got), &n, NULL) && n) got += n;
        for (size_t i = 0; i + 2 < got; i++) {
            if (d[i] != 0x78 || d[i + 1] != 0xDA) continue;
            x.clear(); Inflate first{ &d[i], &d[0] + got, x, 4 }; first.run();
            if (x.size() < 4 || memcmp(x.data(), "XFNR", 4)) continue;
            x.clear(); Inflate whole{ &d[i], &d[0] + got, x, (size_t)4 << 20 };
            if (whole.run()) effect_programs(x, all);
        }
        if (!all.empty() && !kept.empty()) { CreateDirectoryA(cache, NULL); write_cache(kept, (uint64_t)size.QuadPart, time, all); }
    }
    CloseHandle(h);
    QueryPerformanceCounter(&b);
    fprintf(stderr, "[shaders] %zu programs from %s in %.2f s\n", all.size(), cached ? "the shader cache" : "the disc", (double)(b.QuadPart - a.QuadPart) / (double)f.QuadPart);
    for (const Program& g : all) rsx_pipe_add_program((int)g.fragment, g.code.data(), (u32)g.code.size());
    rsx_pipe_load(list);
    rsx_pipe_compile_vertex();
    return 0;
}
}

extern "C" void ncaa_shaders_start(void)
{
    HANDLE t = CreateThread(NULL, 0, prepare, NULL, 0, NULL);
    if (t) { SetThreadPriority(t, THREAD_PRIORITY_BELOW_NORMAL); CloseHandle(t); }
}
#else
extern "C" void ncaa_shaders_start(void) {}
#endif
