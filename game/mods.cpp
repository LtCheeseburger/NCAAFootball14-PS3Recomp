/* The mod loader: files of the mods in the folder mods\ take the place of the game's. Nothing is copied or changed.
 *
 * A mod is a folder mods\<id> with mod.json and the files it brings (docs/mods.md). mods\mods.txt names them, one per
 * line, "on <id>" or "off <id>". The last one in the list wins. NCAA_MODS names the folder; unset or 0, or with no mod
 * switched on and NCAA_MENUS=0, the game's files are opened as if this file did not exist.
 *
 * disc\ and update\ hold whole files, by their place on the disc and in the update. assets\ holds single files out of the
 * game's archives: the game finds such a file by a number made from its name, and every archive that has the same number
 * holds a copy of it. So the number says what a mod's file replaces, whichever archive that is in. When the game reads an
 * archive's list of contents, the entry with that number points behind the archive's end, and what it reads there is the
 * mod's file. Uniforms that were added later lie on their own in the folders of USRDIR\\DLC. Their file names give the same
 * numbers, and a mod's file is opened in place of such a file. A number that the game has nowhere is a new file: the update
 * archive, which the game asks first, is shown with one more entry for it.
 *
 * The game's own copies of 64 common files (update\USRDIR\hdcache) would outlive the mod that they came from. They are
 * switched off (no_disk_cache in main.cpp), so a mod's hdcache is never read either.
 *
 * The folders are read once, before the game starts. A file added while the game runs counts from the next start on. */
#define NOMINMAX
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <algorithm>
#include <map>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include "ps3emu/vfs_layer.h"
#include "mods.h"

namespace {

struct Single { std::string path; uint64_t size, from; };          /* one file of the game: all of a file, or `size` bytes at `from` in an archive */
struct Mod { std::string id, root; size_t files; std::map<uint64_t, Single> assets; };
std::vector<Mod> mods;                                           /* the later one wins */
std::string bases[2];                                            /* the game's own disc and update folder, as keys */
const char* const TOPS[2] = { "disc", "update" };
std::unordered_map<std::string, std::string> places;             /* key -> file or folder in a mod */
std::unordered_map<std::string, std::map<std::string, std::string>> folders;   /* key of a folder -> what the mods add: name -> path */
std::string names = "none";
std::unordered_map<uint64_t, Single> singles;                    /* what the game gets for a number */
const char DLC[] = "update/usrdir/dlc/";
const char BOOT[] = "disc/ps3_game/usrdir/qkl_boot.ast";
const uint64_t MENUS = 0xF0C44154BECCA876ull;                    /* the menus' common classes, in BOOT and others */
std::string game_root[2];

std::string key(const char* path)
{
    std::string k;
    for (const char* p = path; *p; p++) {
        const char c = *p == '\\' ? '/' : (char)tolower((unsigned char)*p);
        if (c == '/' && !k.empty() && k.back() == '/') continue;
        k += c;
    }
    while (!k.empty() && k.back() == '/') k.pop_back();
    return k;
}

/* "disc/ps3_game/usrdir/x" for a path in the game's own folders or in a mod's. Empty: somewhere else. */
std::string place(const char* path)
{
    const std::string k = key(path);
    auto below = [&](const std::string& top) { return !top.empty() && k.compare(0, top.size(), top) == 0 && (k.size() == top.size() || k[top.size()] == '/'); };
    for (int i = 0; i < 2; i++) {
        if (!below(bases[i])) continue;
        std::string rest = k.substr(bases[i].size());
        /* A path that the game gives without PS3_GAME, for a file that the disc folder does not have. */
        if (i == 0 && (rest == "/usrdir" || rest.compare(0, 8, "/usrdir/") == 0)) rest = "/ps3_game" + rest;
        return TOPS[i] + rest;
    }
    for (const Mod& m : mods) for (const char* top : TOPS) {
        const std::string root = key((m.root + "/" + top).c_str());
        if (below(root)) return top + k.substr(root.size());
    }
    return std::string();
}

/* The game's own file for a key. */
std::string game_file(const std::string& k)
{
    for (int i = 0; i < 2; i++) { const size_t n = strlen(TOPS[i]); if (!k.compare(0, n, TOPS[i])) return game_root[i] + k.substr(n); }
    return std::string();
}

void read_folder(Mod& m, const std::string& path, const std::string& at)
{
    WIN32_FIND_DATAA f;
    HANDLE h = FindFirstFileA((path + "\\*").c_str(), &f);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (!strcmp(f.cFileName, ".") || !strcmp(f.cFileName, "..")) continue;
        const std::string full = path + "\\" + f.cFileName, name = key(f.cFileName), k = at + "/" + name;
        const bool folder = f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY;
        /* The plain copy that the game's start makes of an encrypted file (libs/filesystem/edat.c) is not a file of the mod. */
        if (!folder && name.size() > 4 && !name.compare(name.size() - 4, 4, ".dec")) continue;
        places[k] = full;
        folders[at][name] = full;
        if (folder) read_folder(m, full, k); else m.files++;
    } while (FindNextFileA(h, &f));
    FindClose(h);
}

bool is_folder(const char* path) { const DWORD a = GetFileAttributesA(path); return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY); }

/* FNV-1a over the name in capitals without its extension, as the game makes it (00EBFFE8). __ASSET__ and 16 hex digits
 * is the number itself, for a file whose name nobody knows. */
uint64_t number_of(const std::string& file)
{
    std::string n = file.substr(0, file.rfind('.'));
    for (char& c : n) c = (char)toupper((unsigned char)c);
    if (n.size() == 25 && n.compare(0, 9, "__ASSET__") == 0 && n.find_first_not_of("0123456789ABCDEF", 9) == std::string::npos) return strtoull(n.c_str() + 9, NULL, 16);
    uint64_t h = 0xCBF29CE484222325ull;
    for (const char c : n) { h ^= (uint8_t)c; h *= 0x100000001B3ull; }
    return h;
}

bool ends(const std::string& s, const char* end) { const size_t n = strlen(end); return s.size() >= n && !s.compare(s.size() - n, n, end); }

/* The number of a file in one of the folders of USRDIR\DLC, from its place in small letters. 0: this is not one. */
uint64_t dlc_number(const std::string& at)
{
    const size_t n = sizeof DLC - 1, name = at.rfind('/') + 1;
    if (at.compare(0, n, DLC) || name <= n) return 0;
    if (ends(at, ".ast.edat")) return number_of(at.substr(name, at.size() - name - 5));
    return ends(at, ".ast") ? number_of(at.substr(name)) : 0;
}

void read_assets(Mod& m, const std::string& path)
{
    WIN32_FIND_DATAA f;
    HANDLE h = FindFirstFileA((path + "\\*").c_str(), &f);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (!strcmp(f.cFileName, ".") || !strcmp(f.cFileName, "..")) continue;
        const std::string full = path + "\\" + f.cFileName, name = key(f.cFileName);
        if (f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) { read_assets(m, full); continue; }
        if (ends(name, ".txt") || ends(name, ".json") || ends(name, ".md") || !f.nFileSizeLow || f.nFileSizeHigh) continue;
        m.assets[number_of(name)] = Single{ full, f.nFileSizeLow, 0 };
    } while (FindNextFileA(h, &f));
    FindClose(h);
}

/* ---- archives ----------------------------------------------------------- */

/* A handle of our own for reads at any place from any thread. Kept open for good. */
size_t read_at(HANDLE h, uint64_t at, void* to, size_t size)
{
    OVERLAPPED o = {}; DWORD n = 0;
    o.Offset = (DWORD)at; o.OffsetHigh = (DWORD)(at >> 32);
    return ReadFile(h, to, (DWORD)size, &n, &o) ? n : 0;
}
HANDLE open_file(const std::string& path)
{
    return CreateFileA(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
}

/* An archive's list of contents (the BGFA format, as in tools/scorebug_fix.py). Every number has a width of its own.
 * An archive can lie inside another one: places count from its own start, `base`. */
struct Archive {
    uint64_t base = 0, size = 0, at = 0, width = 0;
    uint32_t count = 0;
    int flag = 0, off = 0, stored = 0, diff = 0, shift = 0;
    std::vector<uint8_t> head, types, list;                      /* the first 64 bytes, the types of files, and the entries */
    uint8_t* entry(uint32_t i) { return list.data() + i * width; }
    uint64_t number(uint32_t i) { uint64_t n; memcpy(&n, entry(i) + 1 + flag, 8); return n; }
    uint64_t get(uint32_t i, int from, int bytes) { uint64_t v = 0; memcpy(&v, entry(i) + from, bytes); return v; }
    int off_at() const { return 9 + flag; }
    uint64_t offset_of(uint32_t i) { return get(i, off_at(), off) << shift; }
    uint64_t stored_of(uint32_t i) { return get(i, off_at() + off, stored); }
    /* One more entry, for put(). */
    bool add(uint64_t number, const uint8_t type[4])
    {
        size_t t = 0;
        while (t < types.size() && memcmp(&types[t], type, 4)) t += 4;
        if (t == types.size() || flag > 1 || (!flag && t)) return false;
        std::vector<uint8_t> e((size_t)width);
        e[0] = 0x10; if (flag) e[1] = (uint8_t)(t / 4);
        memcpy(&e[1 + flag], &number, 8);
        list.insert(list.end(), e.begin(), e.end()); count++;
        return true;
    }
    /* Point an entry to a file that is not packed. */
    void put(uint32_t i, uint64_t place, uint64_t bytes)
    {
        uint8_t* e = entry(i) + off_at();
        const uint64_t o = place >> shift, zero = 0;
        entry(i)[0] &= ~1;
        memcpy(e, &o, off); memcpy(e + off, &bytes, stored); memcpy(e + off + stored, &zero, diff);
    }
    bool read(HANDLE h, uint64_t from = 0, uint64_t length = 0)
    {
        uint8_t b[64]; LARGE_INTEGER z; uint64_t dir, bytes; uint32_t tags, name;
        if (h == INVALID_HANDLE_VALUE || !GetFileSizeEx(h, &z) || read_at(h, from, b, 64) != 64 || memcmp(b, "BGFA", 4)) return false;
        memcpy(&count, b + 12, 4); memcpy(&dir, b + 16, 8); memcpy(&bytes, b + 24, 8); memcpy(&tags, b + 40, 4); memcpy(&name, b + 44, 4);
        flag = b[33]; off = b[35]; stored = b[36]; diff = b[37]; shift = b[38];
        width = 1ull + b[33] + b[34] + b[35] + b[36] + b[37] + b[39] + name; base = from; size = length ? length : (uint64_t)z.QuadPart; at = dir + 4ull * tags;
        if (b[34] != 8 || off > 8 || stored > 8 || diff > 8 || shift > 32 || bytes > 1u << 28 || 4ull * tags + count * width > bytes || dir + bytes > size) return false;
        head.assign(b, b + 64); types.resize(4 * (size_t)tags); list.resize((size_t)(count * width));
        return read_at(h, base + dir, types.data(), types.size()) == types.size() && read_at(h, base + at, list.data(), list.size()) == list.size();
    }
};

/* What the game is shown of one archive: its list with changed entries, and files behind its end. A list with more entries
 * than before has no room at its place. It goes behind the end too, and the archive's head names the new place. */
struct View {
    struct Piece { uint64_t at, size, from; HANDLE file; };
    struct Part { uint64_t at; std::vector<uint8_t> bytes; };
    uint64_t real = 0, total = 0;
    std::vector<Part> parts;
    std::vector<Piece> pieces;                                   /* by place */
};
std::mutex views_lock;
std::unordered_map<std::string, View*> views;

/* The files of the game's archives that a mod's archive has in another version. Only those of `ask` are compared. */
void changed_by(const Single& theirs, const Single& ours, const std::unordered_set<uint64_t>& ask, std::unordered_set<uint64_t>& out)
{
    HANDLE a = open_file(theirs.path), b = open_file(ours.path);
    Archive x, y;
    if (x.read(a, theirs.from, theirs.size)) {
        std::unordered_map<uint64_t, uint32_t> at;
        if (y.read(b, ours.from, ours.size)) for (uint32_t i = 0; i < y.count; i++) at.emplace(y.number(i), i);
        for (uint32_t i = 0; i < x.count; i++) {
            const uint64_t n = x.number(i);
            if (!ask.count(n) || out.count(n)) continue;
            const auto o = at.find(n);
            bool same = o != at.end() && x.stored_of(i) == y.stored_of(o->second);
            std::vector<uint8_t> p(1 << 20), q(1 << 20);
            for (uint64_t k = 0, size = same ? x.stored_of(i) : 0; same && k < size; k += p.size()) {
                const size_t part = (size_t)std::min<uint64_t>(p.size(), size - k);
                same = read_at(a, x.base + x.offset_of(i) + k, p.data(), part) == part && read_at(b, y.base + y.offset_of(o->second) + k, q.data(), part) == part && !memcmp(p.data(), q.data(), part);
            }
            if (!same) out.insert(n);
        }
    }
    for (HANDLE h : { a, b }) if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
}

/* Which mod's file the game gets for each number. A later mod replaces an earlier one's: with a file of its own, or with an
 * archive in which that file is not the game's own any more. */
void choose_singles(void)
{
    std::unordered_set<uint64_t> taken;
    for (size_t i = mods.size(); i-- > 0;) {
        Mod& m = mods[i];
        size_t hidden = 0;
        for (const auto& a : m.assets) {
            if (!taken.insert(a.first).second) { hidden++; continue; }
            singles[a.first] = a.second;
        }
        if (!m.assets.empty()) fprintf(stderr, "[mods] %s: %zu single files, %zu of them replaced by a later mod\n", m.id.c_str(), m.assets.size(), hidden);
        std::unordered_set<uint64_t> ask;
        for (size_t j = 0; j < i; j++) for (const auto& a : mods[j].assets) if (!taken.count(a.first)) ask.insert(a.first);
        for (const auto& p : places) {
            if (ask.empty()) break;
            if (p.second.compare(0, m.root.size() + 1, m.root + "\\")) continue;
            if (const uint64_t n = dlc_number(p.first)) { if (ask.count(n)) taken.insert(n); continue; }
            if (ends(p.first, "/hdcache.ast")) continue;           /* never read */
            if (ends(p.first, ".ast")) changed_by({ p.second, 0, 0 }, { game_file(p.first), 0, 0 }, ask, taken);
            if (!ends(p.first, ".ast.edat")) continue;
            /* The update archive. The toolkit unpacks it when the game first opens it, with the key that the game has. */
            if (GetFileAttributesA((p.second + ".dec").c_str()) != INVALID_FILE_ATTRIBUTES) changed_by({ p.second + ".dec", 0, 0 }, { game_file(p.first) + ".dec", 0, 0 }, ask, taken);
            else fprintf(stderr, "[mods] %s: its update archive is not unpacked yet, so what it replaces counts from the next start on\n", m.id.c_str());
        }
    }
}

/* The mods' files that the game has nowhere: not in an archive, and not in a folder of USRDIR\\DLC. */
std::vector<uint64_t> new_files(void)
{
    std::unordered_set<uint64_t> known;
    for (const char* name : { "boot", "fe2ig", "interface", "misc", "stream" }) {
        const std::string k = std::string("disc/ps3_game/usrdir/qkl_") + name + ".ast";
        const auto p = places.find(k);
        HANDLE h = open_file(p != places.end() ? p->second : game_file(k));
        Archive a;
        /* Without one of them nobody can say what is new. */
        const bool good = a.read(h);
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
        if (!good) return {};
        for (uint32_t i = 0; i < a.count; i++) known.insert(a.number(i));
    }
    for (const auto& p : places) if (const uint64_t n = dlc_number(p.first)) known.insert(n);
    WIN32_FIND_DATAA d, f;
    const std::string dlc = game_file("update/usrdir/dlc");
    HANDLE h = FindFirstFileA((dlc + "\\*").c_str(), &d);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!(d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || d.cFileName[0] == '.') continue;
            HANDLE l = FindFirstFileA((dlc + "\\" + d.cFileName + "\\*").c_str(), &f);
            if (l == INVALID_HANDLE_VALUE) continue;
            do if (const uint64_t n = dlc_number(DLC + key(d.cFileName) + "/" + key(f.cFileName))) known.insert(n); while (FindNextFileA(l, &f));
            FindClose(l);
        } while (FindNextFileA(h, &d));
        FindClose(h);
    }
    std::vector<uint64_t> fresh;
    for (const auto& s : singles) if (!known.count(s.first)) fresh.push_back(s.first);
    std::sort(fresh.begin(), fresh.end());
    return fresh;
}

/* The type that the archives give a file, from how it begins: a package, or a text in XML. */
const uint8_t* type_of(const Single& s)
{
    static const uint8_t package[4] = { 0xE5, 0xD2, 0xC2, 0x57 }, xml[4] = { 0xD9, 0xB6, 0xE5, 0x8F };
    char b[5] = { 0 };
    HANDLE h = open_file(s.path);
    const size_t got = h != INVALID_HANDLE_VALUE ? read_at(h, s.from, b, 5) : 0;
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    return got == 5 && !memcmp(b, "BGFA", 4) ? package : got == 5 && !memcmp(b, "<?xml", 5) ? xml : NULL;
}

/* Asked for each file that the game opens to read. */
void* file(const char* host)
{
    const std::string k = key(host);
    if (singles.empty() || !(ends(k, ".ast") || ends(k, ".ast.edat.dec"))) return NULL;
    for (const Mod& m : mods) {
        const std::string in = key((m.root + "\\assets\\").c_str());
        if (k.compare(0, in.size(), in)) continue;
        fprintf(stderr, "[mods] %s comes from %s\n", k.c_str() + in.size(), m.id.c_str());      /* in place of a file in a DLC folder */
        return NULL;
    }
    const size_t dlc = k.find("/usrdir/dlc/");                   /* a single file, not an archive of the game */
    if (dlc != std::string::npos && k.find('/', dlc + 12) != std::string::npos) return NULL;
    std::lock_guard<std::mutex> hold(views_lock);
    const auto known = views.find(k);
    if (known != views.end()) return known->second;
    HANDLE h = open_file(host);
    Archive a;
    View* v = NULL;
    if (a.read(h)) {
        const uint64_t step = std::max<uint64_t>(0x10000, 1ull << a.shift), room = a.off == 8 ? ~0ull : (1ull << 8 * a.off) << a.shift;
        uint64_t end = (a.size + step - 1) / step * step;
        int full = 0, unknown = 0;
        const uint32_t before = a.count;
        v = new View;
        if (ends(k, "/qkl_patch.ast.edat.dec")) {
            std::unordered_set<uint64_t> here;
            for (uint32_t i = 0; i < a.count; i++) here.insert(a.number(i));
            for (const uint64_t n : new_files()) {
                if (here.count(n)) continue;
                const Single& s = singles[n];
                const uint8_t* const type = type_of(s);
                if (!type || (a.stored < 8 && s.size >> 8 * a.stored) || !a.add(n, type)) unknown++;
            }
        }
        std::unordered_map<uint64_t, uint64_t> put;
        for (uint32_t i = 0; i < a.count; i++) {
            const auto s = singles.find(a.number(i));
            if (s == singles.end()) continue;
            uint64_t& at = put[s->first];
            if (!at) {
                if (end + s->second.size > room || (a.stored < 8 && s->second.size >> 8 * a.stored)) { full++; continue; }
                HANDLE f = open_file(s->second.path);
                if (f == INVALID_HANDLE_VALUE) continue;
                v->pieces.push_back({ at = end, s->second.size, s->second.from, f });
                end = (end + s->second.size + step - 1) / step * step;
            }
            a.put(i, at, s->second.size);
        }
        if (full) fprintf(stderr, "[mods] %s has no room for %d more files\n", host, full);
        if (unknown) fprintf(stderr, "[mods] %d files have a name that the game does not know, and are neither a package nor XML: left out\n", unknown);
        if (v->pieces.empty()) { delete v; v = NULL; }
        else {
            fprintf(stderr, "[mods] %s: %zu files come from mods\n", strrchr(k.c_str(), '/') + 1, v->pieces.size());
            v->real = a.size; v->total = v->pieces.back().at + v->pieces.back().size;
            if (a.count == before) v->parts.push_back({ a.at, std::move(a.list) });
            else {
                fprintf(stderr, "[mods] %s: %u of them are new to the game\n", strrchr(k.c_str(), '/') + 1, a.count - before);
                std::vector<uint8_t>& all = a.types;
                all.insert(all.end(), a.list.begin(), a.list.end());
                const uint64_t bytes = all.size();
                const uint32_t next = a.count + 1;               /* EA's archives have this number in front of the count */
                memcpy(&a.head[8], &next, 4); memcpy(&a.head[12], &a.count, 4); memcpy(&a.head[16], &end, 8); memcpy(&a.head[24], &bytes, 8);
                v->total = end + bytes;
                v->parts.push_back({ 0, std::move(a.head) }); v->parts.push_back({ end, std::move(all) });
            }
        }
    }
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    return views[k] = v;
}

size_t read(void* file, uint64_t at, void* to, size_t size, size_t got)
{
    const View& v = *(View*)file;
    uint8_t* const b = (uint8_t*)to;
    auto both = [&](uint64_t from, uint64_t n, uint64_t& a, uint64_t& z) { a = std::max(at, from); z = std::min(at + size, from + n); return a < z; };
    uint64_t a, z;
    const size_t all = at + size <= v.real || at >= v.total ? got : (size_t)std::min<uint64_t>(size, v.total - at);
    if (all > got) memset(b + got, 0, all - got);
    for (const View::Part& p : v.parts) if (both(p.at, p.bytes.size(), a, z)) memcpy(b + (a - at), p.bytes.data() + (a - p.at), (size_t)(z - a));
    if (at + size <= v.real) return got;
    for (const View::Piece& p : v.pieces) if (both(p.at, p.size, a, z)) read_at(p.file, p.from + a - p.at, b + (a - at), (size_t)(z - a));
    return std::max(all, got);
}
uint64_t size(void* file) { return ((View*)file)->total; }

/* ---- our menus ---------------------------------------------------------- */

/* The file that the game gets for a key. */
std::string active(const char* k) { const auto p = places.find(k); return p != places.end() ? p->second : game_file(k); }

/* Our entries in the menus (menus.cpp): the file with the menus' classes, a mod's or the game's, with our script in it. It is
 * made at every start, and takes the place of that file like a mod's. */
void add_menus(const std::string& top)
{
    Single from = { active(BOOT), 0, 0 };
    const auto mine = singles.find(MENUS);
    HANDLE h = INVALID_HANDLE_VALUE;
    if (mine != singles.end()) from = mine->second;
    else {
        Archive boot;
        h = open_file(from.path);
        if (boot.read(h)) for (uint32_t i = 0; i < boot.count; i++) if (boot.number(i) == MENUS && !(boot.entry(i)[0] & 1)) { from.size = boot.stored_of(i); from.from = boot.offset_of(i); }
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    }
    h = open_file(from.path);
    Archive a;
    std::vector<uint8_t> all, part[2];
    bool good = from.size && from.size < 1u << 24 && a.read(h, from.from, from.size);
    if (good) { all.resize((size_t)from.size); good = read_at(h, from.from, all.data(), all.size()) == all.size(); }
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    uint32_t at = 0;
    for (; good && at + 1 < a.count; at++) {
        for (uint32_t k = 0; k < 2; k++) {
            const uint64_t o = a.offset_of(at + k), n = a.stored_of(at + k);
            part[k].clear();
            if (o + n > all.size()) continue;
            if (!(a.entry(at + k)[0] & 1)) part[k].assign(all.begin() + (size_t)o, all.begin() + (size_t)(o + n));
            else if (!ncaa_menus->unpack(all.data() + o, (size_t)n, part[k], (size_t)1 << 24)) part[k].clear();
        }
        if (ncaa_menus->add(part[0], part[1])) break;
    }
    if (!good || at + 1 >= a.count) { fprintf(stderr, "[menus] the game's menu file is not one that we know: no entries of our own\n"); return; }
    /* A new archive: in the game's one the sizes have two bytes, too few for the two parts unpacked. */
    std::vector<uint8_t> out(all.begin(), all.begin() + 64);
    uint32_t tags; memcpy(&tags, all.data() + 40, 4);
    const size_t rest = (size_t)a.width - a.off_at() - a.off - a.stored - a.diff, width = a.off_at() + 12 + rest, step = std::max<size_t>(16, (size_t)1 << a.shift);
    const uint64_t dir = 64, bytes = 4ull * tags + a.count * width;
    memcpy(&out[16], &dir, 8); memcpy(&out[24], &bytes, 8); out[35] = out[36] = out[37] = 4;
    out.insert(out.end(), all.begin() + (size_t)a.at - 4 * (size_t)tags, all.begin() + (size_t)a.at);
    const size_t entries = out.size();
    out.resize(entries + a.count * width);
    for (uint32_t i = 0; i < a.count; i++) {
        const uint8_t* e = a.entry(i);
        const bool ours = i == at || i == at + 1;
        const uint64_t o = a.offset_of(i), n = a.stored_of(i);
        if (!ours && o + n > all.size()) { fprintf(stderr, "[menus] the game's menu file is damaged: no entries of our own\n"); return; }
        out.resize((out.size() + step - 1) / step * step);
        const uint32_t place = (uint32_t)(out.size() >> a.shift), size = (uint32_t)(ours ? part[i - at].size() : n), saved = ours ? 0 : (uint32_t)a.get(i, a.off_at() + a.off + a.stored, a.diff);
        if (ours) out.insert(out.end(), part[i - at].begin(), part[i - at].end()); else out.insert(out.end(), all.begin() + (size_t)o, all.begin() + (size_t)(o + n));
        uint8_t* to = &out[entries + i * width];
        memcpy(to, e, a.off_at()); memcpy(to + a.off_at() + 12, e + a.width - rest, rest);
        if (ours) to[0] &= ~1;                                   /* not packed */
        memcpy(to + a.off_at(), &place, 4); memcpy(to + a.off_at() + 4, &size, 4); memcpy(to + a.off_at() + 8, &saved, 4);
    }
    all.swap(out);
    uint64_t sum = 0xCBF29CE484222325ull;                        /* in the name, so that a program with other menus does not use it */
    for (const uint8_t b : all) { sum ^= b; sum *= 0x100000001B3ull; }
    CreateDirectoryA(top.c_str(), NULL); CreateDirectoryA((top + "\\.cache").c_str(), NULL);
    char name[32]; snprintf(name, sizeof name, "menus-%016llx.ast", (unsigned long long)sum);
    WIN32_FIND_DATAA old;
    HANDLE l = FindFirstFileA((top + "\\.cache\\menus-*.ast").c_str(), &old);
    if (l != INVALID_HANDLE_VALUE) { do if (strcmp(old.cFileName, name)) DeleteFileA((top + "\\.cache\\" + old.cFileName).c_str()); while (FindNextFileA(l, &old)); FindClose(l); }
    const std::string path = top + "\\.cache\\" + name;
    FILE* f = fopen(path.c_str(), "wb");
    good = f && fwrite(all.data(), 1, all.size(), f) == all.size();
    if (f) good = !fclose(f) && good;
    if (!good) { fprintf(stderr, "[menus] cannot write %s\n", path.c_str()); return; }
    singles[MENUS] = Single{ path, all.size(), 0 };
    fprintf(stderr, "[menus] our entries are in the main menu\n");
}

void over(char* host, size_t cap)
{
    const std::string at = place(host);
    if (!singles.empty()) {
        const uint64_t n = dlc_number(at);
        const auto one = n ? singles.find(n) : singles.end();
        if (one != singles.end() && !one->second.from && one->second.path.size() < cap) {
            memcpy(host, one->second.path.c_str(), one->second.path.size() + 1);
            return;
        }
    }
    const auto it = at.empty() ? places.end() : places.find(at);
    if (it == places.end()) return;
    const DWORD a = GetFileAttributesA(it->second.c_str());
    if (a == INVALID_FILE_ATTRIBUTES) return;                     /* deleted since the start */
    if ((a & FILE_ATTRIBUTE_DIRECTORY) && is_folder(host)) return;  /* the game's own folder; open() lists the two together */
    if (it->second.size() < cap) memcpy(host, it->second.c_str(), it->second.size() + 1);
}

struct List { std::vector<std::string> paths; size_t next; };

/* In the order of the names, as Windows lists a folder that holds all of it. */
void* open_list(const char* dir)
{
    const std::string at = place(dir);
    const auto more = at.empty() ? folders.end() : folders.find(at);
    if (more == folders.end()) return NULL;
    std::map<std::string, std::string> all;
    WIN32_FIND_DATAA f;
    HANDLE h = FindFirstFileA((std::string(dir) + "\\*").c_str(), &f);
    if (h != INVALID_HANDLE_VALUE) {
        do all[key(f.cFileName)] = std::string(dir) + "/" + f.cFileName; while (FindNextFileA(h, &f));
        FindClose(h);
    }
    for (const auto& e : more->second) if (GetFileAttributesA(e.second.c_str()) != INVALID_FILE_ATTRIBUTES) all[e.first] = e.second;
    List* l = new List{ {}, 0 };
    for (const char* dot : { ".", ".." }) { l->paths.push_back(std::string(dir) + "/" + dot); all.erase(dot); }
    for (const auto& e : all) l->paths.push_back(e.second);
    return l;
}
const char* next_of(void* list) { List* l = (List*)list; return l->next < l->paths.size() ? l->paths[l->next++].c_str() : NULL; }
void close_list(void* list) { delete (List*)list; }

const ps3_vfs_layer layer = { over, open_list, next_of, close_list, file, read, size };

}   /* namespace */

const ncaa_menu_part* ncaa_menus;

void ncaa_mods_start(const char* disc, const char* update)
{
    const char* const top = getenv("NCAA_MODS");
    if (!top || !*top || !strcmp(top, "0")) return;
    FILE* f = fopen((std::string(top) + "\\mods.txt").c_str(), "rb");
    char line[256];
    while (f && fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (strncmp(line, "on ", 3) || !line[3] || strpbrk(line + 3, "/\\:") || !strcmp(line + 3, "..")) continue;
        Mod m = { line + 3, std::string(top) + "\\" + (line + 3), 0, {} };
        if (!is_folder(m.root.c_str())) { fprintf(stderr, "[mods] %s is in mods.txt, but there is no such folder\n", m.id.c_str()); continue; }
        mods.push_back(m);
    }
    if (f) fclose(f);
    if (mods.empty() && !ncaa_menus) return;
    game_root[0] = disc ? disc : ""; game_root[1] = update ? update : "";
    for (int i = 0; i < 2; i++) bases[i] = key(game_root[i].c_str());
    if (!mods.empty()) names.clear();
    for (Mod& m : mods) {
        for (const char* t : TOPS) read_folder(m, m.root + "\\" + t, t);
        read_assets(m, m.root + "\\assets");
        fprintf(stderr, "[mods] %s: %zu files\n", m.id.c_str(), m.files);
        names += (names.empty() ? "" : ", ") + m.id;
    }
    choose_singles();
    if (ncaa_menus) add_menus(top);
    if (mods.empty() && singles.empty()) return;
    ps3_vfs_over = &layer;
}

/* The text in quotes at i. i goes behind it. */
static std::string quoted(const std::string& j, size_t& i)
{
    std::string t;
    for (i++; i < j.size() && j[i] != '"'; i++) {
        if (j[i] != '\\') { t += j[i]; continue; }
        const char c = ++i < j.size() ? j[i] : 0;
        if (c == 'u') {
            const unsigned u = (unsigned)strtoul(j.substr(i + 1, 4).c_str(), NULL, 16); i += 4;
            if (u < 0x80) t += (char)u;
            else if (u < 0x800) { t += (char)(0xC0 | u >> 6); t += (char)(0x80 | (u & 63)); }
            else { t += (char)(0xE0 | u >> 12); t += (char)(0x80 | (u >> 6 & 63)); t += (char)(0x80 | (u & 63)); }
        }
        else t += c == 'n' || c == 't' || c == 'r' ? ' ' : c;
    }
    i++;
    return t;
}

/* The texts at the top level of a mod.json: name, version, author, description. A name further in belongs to something else.
 * changes: what its list "texts" says, one map of at, from and to for each entry. */
static std::map<std::string, std::string> mod_texts(const std::string& path, std::vector<std::map<std::string, std::string>>* changes = nullptr)
{
    std::string j;
    if (FILE* f = fopen(path.c_str(), "rb")) { char b[4096]; for (size_t n; j.size() < 1 << 20 && (n = fread(b, 1, sizeof b, f)) > 0; ) j.append(b, n); fclose(f); }
    std::map<std::string, std::string> all;
    int deep = 0; bool key = false;
    for (size_t i = 0; i < j.size(); ) {
        const char c = j[i];
        if (c == '"') {
            const std::string k = quoted(j, i);
            if (deep != 1 || !key) { key = false; continue; }
            key = false;
            i = j.find_first_not_of(" \t\r\n:", i);
            if (i >= j.size()) break;
            if (j[i] == '"') all.emplace(k, quoted(j, i));
            else if (j[i] == '[' && k == "texts" && changes) {
                while (++i < j.size() && j[i] != ']') {
                    if (j[i] == '{') changes->emplace_back();
                    if (j[i] != '"' || changes->empty()) continue;
                    const std::string what = quoted(j, i);
                    i = j.find('"', i);
                    if (i >= j.size()) return all;
                    changes->back()[what] = quoted(j, i);
                    i--;
                }
                i++;
            }
            continue;
        }
        if (c == '{' || c == '[') { deep++; key = true; }
        else if (c == '}' || c == ']') deep--;
        else if (c == ',') key = true;
        i++;
    }
    return all;
}

/* As the launcher lists them (launcher/src/mods.rs): a folder that someone put there by hand comes last, switched off. */
std::vector<ncaa_mod_entry> ncaa_mods_list(void)
{
    std::vector<ncaa_mod_entry> all;
    const char* const e = getenv("NCAA_MODS");
    if (!e || !*e || !strcmp(e, "0")) return all;
    const std::string top = e;
    const auto add = [&](const std::string& id, bool on_) {
        for (const ncaa_mod_entry& m : all) if (m.id == id) return;
        if (id.empty() || id.find_first_of("/\\:") != std::string::npos || id == "..") return;
        if (GetFileAttributesA((top + "\\" + id + "\\mod.json").c_str()) == INVALID_FILE_ATTRIBUTES) return;
        auto say = mod_texts(top + "\\" + id + "\\mod.json");
        const std::string name = say["name"];
        all.push_back({ id, name.empty() ? id : name, on_ && !name.empty(), !name.empty(), say["version"], say["author"], say["description"] });
    };
    if (FILE* f = fopen((top + "\\mods.txt").c_str(), "rb")) {
        char line[256];
        while (fgets(line, sizeof line, f)) {
            line[strcspn(line, "\r\n")] = 0;
            if (!strncmp(line, "on ", 3)) add(line + 3, true); else if (!strncmp(line, "off ", 4)) add(line + 4, false);
        }
        fclose(f);
    }
    std::vector<std::string> found;
    WIN32_FIND_DATAA d;
    HANDLE l = FindFirstFileA((top + "\\*").c_str(), &d);
    const auto ends = [](const std::string& s, const char* with) { const size_t n = strlen(with); return s.size() > n && !s.compare(s.size() - n, n, with); };
    if (l != INVALID_HANDLE_VALUE) { do if (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) found.push_back(d.cFileName); while (FindNextFileA(l, &d)); FindClose(l); }
    std::sort(found.begin(), found.end());
    for (const std::string& id : found) if (id != "." && !ends(id, ".part") && !ends(id, ".old")) add(id, false);
    return all;
}

bool ncaa_mods_save(const std::vector<ncaa_mod_entry>& all)
{
    const std::string to = std::string(getenv("NCAA_MODS")) + "\\mods.txt", part = to + ".part";
    std::string text;
    for (const ncaa_mod_entry& m : all) text += (m.on ? "on " : "off ") + m.id + "\n";
    FILE* f = fopen(part.c_str(), "wb");
    bool good = f && fwrite(text.data(), 1, text.size(), f) == text.size();
    if (f) good = !fclose(f) && good;
    return good && MoveFileExA(part.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING);
}

bool ncaa_mods_changed(const std::vector<ncaa_mod_entry>& all)
{
    std::vector<std::string> now, then;
    for (const ncaa_mod_entry& m : all) if (m.on) now.push_back(m.id);
    for (const Mod& m : mods) then.push_back(m.id);
    return now != then;
}

/* Words in the game's own program. A text is changed only where EA's words stand, whole, and the new ones have to fit in their
 * place. A later mod may change the same text again. */
void ncaa_mods_words(uint8_t* memory, uint32_t size)
{
    std::map<uint32_t, std::string> was;
    for (const Mod& m : mods) {
        std::vector<std::map<std::string, std::string>> changes;
        mod_texts(m.root + "\\mod.json", &changes);
        size_t n = 0;
        for (auto& c : changes) {
            const uint32_t at = (uint32_t)strtoul(c["at"].c_str(), NULL, 16);
            const std::string &from = c["from"], &to = c["to"];
            if (!at || from.empty() || to.size() > from.size() || at >= size || from.size() >= size - at) continue;
            char* const p = (char*)memory + at;
            const auto old = was.find(at);
            if (old != was.end() ? old->second != from : p[-1] || memcmp(p, from.c_str(), from.size() + 1) != 0) continue;
            was[at] = from;
            memset(p, 0, from.size());
            memcpy(p, to.data(), to.size());
            n++;
        }
        if (!changes.empty()) fprintf(stderr, "[mods] %s: %zu of %zu texts of the program changed\n", m.id.c_str(), n, changes.size());
    }
}

const char* ncaa_mods_names(void) { return names.c_str(); }

std::string ncaa_mod_file(const std::string& path)
{
    char p[1024];
    if (!ps3_vfs_over || path.size() >= sizeof p) return path;
    memcpy(p, path.c_str(), path.size() + 1);
    over(p, sizeof p);
    return p;
}
