/* Unpacks zlib data, for the game's archives (shader_programs.cpp, menus.cpp). */
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <vector>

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
