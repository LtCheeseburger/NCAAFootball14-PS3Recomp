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
#include "mods.h"

namespace {
/* Inflate (RFC 1951) for data with a zlib head; the checksum is not looked at. */
struct Inflate {
    const uint8_t* p; const uint8_t* end; std::vector<uint8_t>& out; size_t limit;
    uint32_t bits = 0; int n = 0; bool ok = true;
    struct Table { uint16_t count[16], symbol[288]; };

    uint32_t take(int k)
    {
        while (n < k) { if (p >= end) { ok = false; return 0; } bits |= (uint32_t)*p++ << n; n += 8; }
        const uint32_t v = bits & ((1u << k) - 1u); bits >>= k; n -= k;
        return v;
    }
    static bool build(Table& t, const uint8_t* len, int count)
    {
        uint16_t at[16]; int left = 1;
        memset(t.count, 0, sizeof t.count);
        for (int i = 0; i < count; i++) t.count[len[i]]++;
        t.count[0] = 0; at[1] = 0;
        for (int i = 1; i < 16; i++) { left = left * 2 - t.count[i]; if (left < 0) return false; if (i < 15) at[i + 1] = (uint16_t)(at[i] + t.count[i]); }
        for (int i = 0; i < count; i++) if (len[i]) t.symbol[at[len[i]]++] = (uint16_t)i;
        return true;
    }
    int symbol(const Table& t)
    {
        int code = 0, first = 0, index = 0;
        for (int l = 1; l < 16; l++) {
            code |= (int)take(1); if (!ok) return -1;
            const int c = t.count[l];
            if (code - first < c) return t.symbol[index + code - first];
            index += c; first = (first + c) << 1; code <<= 1;
        }
        ok = false; return -1;
    }
    bool codes(const Table& lit, const Table& dist)
    {
        static const uint16_t lb[29] = { 3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258 };
        static const uint8_t  le[29] = { 0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0 };
        static const uint16_t db[30] = { 1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577 };
        static const uint8_t  de[30] = { 0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13 };
        while (ok && out.size() < limit) {
            int s = symbol(lit);
            if (s < 0) return false;
            if (s < 256) { out.push_back((uint8_t)s); continue; }
            if (s == 256) return true;
            if ((s -= 257) >= 29) return false;
            size_t len = lb[s] + take(le[s]);
            const int d = symbol(dist);
            if (d < 0 || d >= 30) return false;
            const size_t back = db[d] + take(de[d]);
            if (!ok || back > out.size()) return false;
            for (size_t from = out.size() - back; len--; from++) out.push_back(out[from]);
        }
        return ok;
    }
    bool run()
    {
        if (end - p < 2 || (p[0] & 15) != 8 || ((p[0] << 8) + p[1]) % 31 || (p[1] & 32)) return false;
        p += 2;
        for (bool last = false; !last && ok && out.size() < limit; ) {
            last = take(1) != 0;
            const uint32_t type = take(2);
            uint8_t len[320] = {};
            Table lit, dist;
            if (type == 0) {
                bits = 0; n = 0;
                if (end - p < 4) return false;
                const size_t k = (size_t)(p[0] | p[1] << 8); p += 4;
                if ((size_t)(end - p) < k) return false;
                out.insert(out.end(), p, p + k); p += k;
                continue;
            }
            if (type == 1) {
                for (int i = 0; i < 288; i++) len[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
                build(lit, len, 288); memset(len, 5, 30); build(dist, len, 30);
            } else if (type == 2) {
                static const uint8_t order[19] = { 16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15 };
                const int nl = (int)take(5) + 257, nd = (int)take(5) + 1, nc = (int)take(4) + 4;
                if (nl > 286 || nd > 30) return false;
                for (int i = 0; i < nc; i++) len[order[i]] = (uint8_t)take(3);
                if (!build(lit, len, 19)) return false;
                memset(len, 0, sizeof len);
                for (int i = 0; i < nl + nd; ) {
                    const int s = symbol(lit);
                    if (s < 0) return false;
                    if (s < 16) { len[i++] = (uint8_t)s; continue; }
                    if (s == 16 && !i) return false;
                    const uint8_t v = s == 16 ? len[i - 1] : 0;
                    int k = s == 16 ? 3 + (int)take(2) : s == 17 ? 3 + (int)take(3) : 11 + (int)take(7);
                    if (i + k > nl + nd) return false;
                    while (k--) len[i++] = v;
                }
                if (!build(lit, len, nl) || !build(dist, len + nl, nd)) return false;
            } else return false;
            if (!codes(lit, dist)) return false;
        }
        return ok;
    }
};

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
