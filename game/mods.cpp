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
 * A team's list of uniform parts is the one file that many mods have to change. Their changes are put together
 * (uniform_lists.h), and an extra list, <TEAM>_Pack..._MixAndMatch, is put into the team's own one: the game itself reads extra
 * lists only where it finds a folder of uniforms in USRDIR\\DLC. NCAA_MOD_MERGE=0: the list of the last mod, as it is.
 *
 * What cannot be right is left out, so that the game does not crash on it or wait for ever: a file that is cut off or of another
 * kind than the one it replaces, one without the 3D model that the game asks for in it, and a mod with a damaged archive.
 * NCAA_MOD_CHECK=0: everything goes to the game as it is. mods\.cache\report.txt says what became of each mod; the launcher and
 * the Mods screen show it. When the game did not get to its main menu twice in a row, the mods that are new since it last did
 * are switched off (NCAA_SAFE_START=0: never).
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
#include <array>
#include <atomic>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include "ps3emu/vfs_layer.h"
#include "inflate.h"
#include "mods.h"
#include "uniform_lists.h"

extern "C" {                                                     /* libs/filesystem/edat.c */
const char* edat_resolve(const char* host_path, char* buf, size_t cap);
void edat_add_klicensee(const uint8_t klic[16]);
}

namespace {

typedef std::unordered_map<std::string, std::string> Places;
typedef std::unordered_map<std::string, std::map<std::string, std::string>> Folders;
struct Single { std::string path; uint64_t size, from; };          /* one file of the game: all of a file, or `size` bytes at `from` in an archive */
struct Mod {
    std::string id, root, name;
    size_t files = 0;                                            /* in disc and update */
    std::map<uint64_t, Single> assets;                           /* its single files, by number */
    std::map<uint64_t, std::string> labels;                      /* and their names */
    Places places; Folders folders;                              /* its part of the two below */
    std::unordered_map<uint64_t, std::string> loose;             /* its files in the folders of USRDIR\\DLC */
};
std::vector<Mod> mods;                                           /* the later one wins */
std::string top;                                                 /* the folder of all mods */
std::vector<std::string> started;                                /* what mods.txt had switched on at the start */
std::string bases[2];                                            /* the game's own disc and update folder, as keys */
const char* const TOPS[2] = { "disc", "update" };
Places places;                                                   /* key -> file or folder in a mod */
Folders folders;                                                 /* key of a folder -> what the mods add: name -> path */
std::string names = "none";
std::unordered_map<uint64_t, Single> singles;                    /* what the game gets for a number */
std::unordered_map<uint64_t, std::string> shown;                 /* and its name for a report: mod/file */
std::vector<std::pair<uint64_t, const uint8_t*>> fresh;          /* files that the game has nowhere, and their type */
const char DLC[] = "update/usrdir/dlc/";
const char BOOT[] = "disc/ps3_game/usrdir/qkl_boot.ast";
const uint64_t MENUS = 0xF0C44154BECCA876ull;                    /* the menus' common classes, in BOOT and others */
const char INTERFACE_AST[] = "disc/ps3_game/usrdir/qkl_interface.ast";
const uint64_t PICTURES = 0x7C5020A4516D2CA3ull;                 /* the pictures on the menus' tiles, in INTERFACE_AST and others, in Revamped's update too */
std::string game_root[2];

/* ---- files of our own, and what we say about a mod ---------------------- */

std::string slurp(const std::string& path, size_t most = 1 << 20)
{
    std::string t;
    if (FILE* f = fopen(path.c_str(), "rb")) { char b[4096]; for (size_t n; t.size() < most && (n = fread(b, 1, sizeof b, f)) > 0; ) t.append(b, n); fclose(f); }
    return t;
}

/* Whole, or not at all: a start that ends in the middle leaves the old one. */
bool spill(const std::string& path, const std::string& text)
{
    const std::string part = path + ".part";
    FILE* f = fopen(part.c_str(), "wb");
    bool good = f && fwrite(text.data(), 1, text.size(), f) == text.size();
    if (f) good = !fclose(f) && good;
    return good && MoveFileExA(part.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING);
}

/* Without what an editor puts in: a mark at the beginning, and spaces at the end of a line. */
std::vector<std::string> lines(const std::string& t)
{
    std::vector<std::string> all;
    for (size_t i = t.compare(0, 3, "\xEF\xBB\xBF") ? 0 : 3; i < t.size(); ) {
        size_t z = t.find('\n', i); if (z == std::string::npos) z = t.size();
        size_t e = z; while (e > i && isspace((unsigned char)t[e - 1])) e--;
        if (e > i) all.push_back(t.substr(i, e - i));
        i = z + 1;
    }
    return all;
}

/* A line of mods.txt: the name of a mod's folder, and whether it is on. */
bool mod_line(const std::string& l, std::string& id, bool& on)
{
    on = !l.compare(0, 3, "on ");
    if (!on && l.compare(0, 4, "off ")) return false;
    id = l.substr(on ? 3 : 4);
    return !id.empty() && id.find_first_of("/\\:") == std::string::npos && id != "." && id != "..";
}

std::string cache(const char* name) { return top + "\\.cache\\" + name; }

struct Note { std::string id, kind, text; };                     /* kind: ok, info, or bad for something that the player should know */
std::vector<Note> notes;
void note(const Mod& m, const char* kind, const std::string& text)
{
    notes.push_back({ m.id, kind, text });
    fprintf(stderr, "[mods] %s: %s\n", m.id.c_str(), text.c_str());
}
std::string some(const std::vector<std::string>& v)
{
    std::string t;
    for (size_t i = 0; i < v.size() && i < 5; i++) t += (i ? ", " : "") + v[i];
    return v.size() > 5 ? t + " and " + std::to_string(v.size() - 5) + " more" : t;
}
std::string files_of(size_t n) { return std::to_string(n) + (n == 1 ? " file" : " files"); }

/* For a report of a crash: the files of mods that the game read last. */
const char* recent[8];
std::atomic<unsigned> recents{0};
void remember(const char* name) { const unsigned n = recents.load(); if (name && recent[(n - 1) & 7] != name) { recent[n & 7] = name; recents.store(n + 1); } }

/* The text in quotes at i. i goes behind it. */
std::string quoted(const std::string& j, size_t& i)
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
 * "needs" is a list of mods: here one text with spaces. changes: what its list "texts" says, one map of at, from and to for each entry. */
std::map<std::string, std::string> mod_texts(const std::string& path, std::vector<std::map<std::string, std::string>>* changes = nullptr)
{
    const std::string j = slurp(path);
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
            else if (j[i] == '[' && k == "needs") {
                while (++i < j.size() && j[i] != ']') if (j[i] == '"') { all[k] += (all[k].empty() ? "" : " ") + quoted(j, i); i--; }
                i++;
            }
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
        m.places[k] = full;
        m.folders[at][name] = full;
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
/* A name in small letters without the .edat of an encrypted file. */
std::string plain_name(const std::string& name) { return ends(name, ".edat") ? name.substr(0, name.size() - 5) : name; }

/* The number of a file in one of the folders of USRDIR\DLC, from its place in small letters: a package, or a list of uniform
 * parts. 0: this is not one. Each of those folders has an ea_packagemeta.xml of its own. */
uint64_t dlc_number(const std::string& at)
{
    const size_t n = sizeof DLC - 1, name = at.rfind('/') + 1;
    if (at.compare(0, n, DLC) || name <= n) return 0;
    const std::string file = plain_name(at.substr(name));
    return ends(file, ".ast") || (ends(file, ".xml") && file.compare(0, 14, "ea_packagemeta")) ? number_of(file) : 0;
}

typedef std::map<std::string, std::vector<std::string>> Left;     /* what is left out: why -> the files */

void read_assets(Mod& m, const std::string& path, Left& left)
{
    WIN32_FIND_DATAA f;
    HANDLE h = FindFirstFileA((path + "\\*").c_str(), &f);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        const std::string full = path + "\\" + f.cFileName, name = key(f.cFileName);
        if (name[0] == '.' || name == "thumbs.db" || name == "desktop.ini" || ends(name, ".dec")) continue;
        if (f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) { read_assets(m, full, left); continue; }
        if (f.nFileSizeHigh) { left["it has more than 4 GB"].push_back(f.cFileName); continue; }
        const uint64_t n = number_of(plain_name(name));
        if (m.assets.count(n)) left["the mod has the same file twice, and the other one is used"].push_back(m.labels[n]);
        m.assets[n] = Single{ full, f.nFileSizeLow, 0 }; m.labels[n] = f.cFileName;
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
    /* Does the file lie inside the archive? */
    bool inside(uint32_t i)
    {
        const uint64_t o = get(i, off_at(), off), n = stored_of(i);
        return !(shift && o >> (64 - shift)) && o << shift <= size && n <= size - (o << shift);
    }
    const uint8_t* type(uint32_t i) { const uint64_t t = 4 * get(i, 1, flag); return t + 4 <= types.size() ? &types[(size_t)t] : NULL; }
    /* One more entry, for put(). The list moves behind the archive's end then, so there is room for one more type too. */
    bool add(uint64_t number, const uint8_t type[4])
    {
        size_t t = 0;
        while (t < types.size() && memcmp(&types[t], type, 4)) t += 4;
        if (flag != 1 ? flag || t : t / 4 > 255) return false;
        if (t == types.size()) { if (!flag) return false; types.insert(types.end(), type, type + 4); }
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
    /* Places and sizes of more bytes, for files that lie further back or are larger than any of EA's. */
    void widen(int to_off, int to_stored)
    {
        const size_t rest = (size_t)width - off_at() - off - stored, next = off_at() + to_off + to_stored + rest;
        std::vector<uint8_t> all(count * next);
        for (uint32_t i = 0; i < count; i++) {
            const uint8_t* const e = entry(i); uint8_t* const t = &all[i * next];
            memcpy(t, e, off_at()); memcpy(t + off_at(), e + off_at(), off); memcpy(t + off_at() + to_off, e + off_at() + off, stored);
            memcpy(t + next - rest, e + width - rest, rest);
        }
        list.swap(all); width = next; off = to_off; stored = to_stored;
        head[35] = (uint8_t)off; head[36] = (uint8_t)stored;
    }
    /* False for anything that cannot be one: the numbers come from files that anybody can have made. */
    bool read(HANDLE h, uint64_t from = 0, uint64_t length = 0)
    {
        uint8_t b[64]; LARGE_INTEGER z; uint64_t dir, bytes; uint32_t tags, name;
        if (h == INVALID_HANDLE_VALUE || !GetFileSizeEx(h, &z) || read_at(h, from, b, 64) != 64 || memcmp(b, "BGFA", 4)) return false;
        memcpy(&count, b + 12, 4); memcpy(&dir, b + 16, 8); memcpy(&bytes, b + 24, 8); memcpy(&tags, b + 40, 4); memcpy(&name, b + 44, 4);
        flag = b[33]; off = b[35]; stored = b[36]; diff = b[37]; shift = b[38];
        width = 1ull + b[33] + b[34] + b[35] + b[36] + b[37] + b[39] + name; base = from; at = dir + 4ull * tags;
        if (from > (uint64_t)z.QuadPart || length > (uint64_t)z.QuadPart - from) return false;
        size = length ? length : (uint64_t)z.QuadPart - from;
        if (b[34] != 8 || flag > 8 || off > 8 || stored > 8 || diff > 8 || shift > 32 || width > 4096 || tags > 1u << 16 || bytes > 1u << 28) return false;
        if (dir > size || bytes > size - dir || 4ull * tags > bytes || count > (bytes - 4ull * tags) / width) return false;
        head.assign(b, b + 64); types.resize(4 * (size_t)tags); list.resize((size_t)(count * width));
        return read_at(h, base + dir, types.data(), types.size()) == types.size() && read_at(h, base + at, list.data(), list.size()) == list.size();
    }
};

/* What the game is shown of one archive: its list with changed entries, and files behind its end. A list with more entries
 * than before has no room at its place. It goes behind the end too, and the archive's head names the new place. */
struct View {
    struct Piece { uint64_t at, size, from; HANDLE file; const char* name; };
    struct Part { uint64_t at; std::vector<uint8_t> bytes; };
    uint64_t real = 0, total = 0;
    std::vector<Part> parts;
    std::vector<Piece> pieces;                                   /* by place */
};
std::mutex views_lock;
std::unordered_map<std::string, View*> views;

/* ---- the start: what the game gets for each number ---------------------- */

const char* const ARCHIVES[] = {                                 /* in the order in which the game asks them */
    "update/usrdir/dlc/qkl_patch.ast.edat", BOOT, "disc/ps3_game/usrdir/qkl_fe2ig.ast", "disc/ps3_game/usrdir/qkl_interface.ast",
    "disc/ps3_game/usrdir/qkl_misc.ast", "disc/ps3_game/usrdir/qkl_stream.ast",
};
typedef std::array<uint8_t, 4> Type;
const uint8_t PACKAGE[4] = { 0xE5, 0xD2, 0xC2, 0x57 }, XML[4] = { 0xD9, 0xB6, 0xE5, 0x8F }, TABLES[4] = { 0xB4, 0x0A, 0xB5, 0x64 }, MODEL[4] = { 0x65, 0xF5, 0xBA, 0x78 };
std::unordered_map<uint64_t, Type> known;                        /* every file in the archives that the game reads: the game's, or those of a mod */
std::unordered_map<uint64_t, std::string> own_loose;             /* the game's own files in the folders of USRDIR\\DLC */
bool checked = true;                                             /* NCAA_MOD_CHECK */
bool all_archives;                                               /* without one of them nobody can say what is new */

bool is_loose(uint64_t n) { if (own_loose.count(n)) return true; for (const Mod& m : mods) if (m.loose.count(n)) return true; return false; }

/* A file that can be read: of an encrypted one the copy that the toolkit makes beside it, once. */
std::string readable(const std::string& path)
{
    static std::map<std::string, std::string> done;
    if (!ends(key(path.c_str()), ".edat")) return path;
    std::string& to = done[path];
    if (to.empty()) { char b[1024]; to = edat_resolve(path.c_str(), b, sizeof b); }
    return to;
}

/* The archives that are open while the start looks into them. */
struct Shelf {
    struct Book { HANDLE h; Archive a; bool good; std::unordered_map<uint64_t, uint32_t> at; };
    std::map<std::string, Book> books;
    ~Shelf() { for (auto& b : books) if (b.second.h != INVALID_HANDLE_VALUE) CloseHandle(b.second.h); }
    Book& open(const std::string& path)
    {
        const auto had = books.find(path);
        if (had != books.end()) return had->second;
        Book& b = books[path];
        b.h = open_file(path); b.good = b.a.read(b.h);
        if (b.good) for (uint32_t i = 0; i < b.a.count; i++) b.at.emplace(b.a.number(i), i);
        return b;
    }
    /* One file out of an archive, unpacked. */
    bool get(const std::string& path, uint64_t number, std::string& out)
    {
        Book& b = open(path);
        const auto i = b.at.find(number);
        if (i == b.at.end() || !b.a.inside(i->second) || b.a.stored_of(i->second) > 1u << 24) return false;
        std::vector<uint8_t> v((size_t)b.a.stored_of(i->second)), u;
        if (read_at(b.h, b.a.base + b.a.offset_of(i->second), v.data(), v.size()) != v.size()) return false;
        if (b.a.entry(i->second)[0] & 1) { Inflate all{ v.data(), v.data() + v.size(), u, (size_t)1 << 24 }; if (!all.run()) return false; v.swap(u); }
        out.assign(v.begin(), v.end());
        return true;
    }
    /* Only its beginning. */
    std::string head(const std::string& path, uint64_t number, size_t most)
    {
        Book& b = open(path);
        const auto i = b.at.find(number);
        if (i == b.at.end() || !b.a.inside(i->second)) return std::string();
        std::vector<uint8_t> v((size_t)std::min<uint64_t>(b.a.stored_of(i->second), most)), u;
        if (read_at(b.h, b.a.base + b.a.offset_of(i->second), v.data(), v.size()) != v.size()) return std::string();
        if (b.a.entry(i->second)[0] & 1) { Inflate all{ v.data(), v.data() + v.size(), u, most }; all.run(); v.swap(u); }
        return std::string(v.begin(), v.end());
    }
};

/* What lies in a package: the numbers of its files, and which of them are 3D models. */
struct Inside {
    bool good = false;
    std::unordered_set<uint64_t> all, models;
    /* From its beginning, where EA's and everybody's have the list. Not good: it does not reach that far, or is no package that we know. */
    explicit Inside(const std::string& d)
    {
        uint64_t dir, bytes, n; uint32_t count, tags, name;
        if (d.size() < 64 || d.compare(0, 4, "BGFA") || d[34] != 8) return;
        const uint8_t* const b = (const uint8_t*)d.data();
        memcpy(&count, b + 12, 4); memcpy(&dir, b + 16, 8); memcpy(&bytes, b + 24, 8); memcpy(&tags, b + 40, 4); memcpy(&name, b + 44, 4);
        const uint64_t width = 1ull + b[33] + b[34] + b[35] + b[36] + b[37] + b[39] + name;
        if (b[33] > 4 || width > 4096 || tags > 1u << 16 || count > 1u << 16 || dir > d.size() || 4ull * tags + count * width > d.size() - dir) return;
        for (uint32_t i = 0; i < count; i++) {
            const uint8_t* const e = b + dir + 4ull * tags + i * width;
            uint32_t t = 0; memcpy(&t, e + 1, b[33]); memcpy(&n, e + 1 + b[33], 8);
            all.insert(n);
            if (t < tags && !memcmp(b + dir + 4ull * t, MODEL, 4)) models.insert(n);
        }
        good = true;
    }
};
const size_t HEAD = 1 << 17;

/* The key of the game's encrypted files lies in its program, which gives it to the system when it asks for such a file. The
 * mods' update archives are needed before that. A wrong one does no harm: each file says which key it takes. */
void learn_key(const char* elf)
{
    const uint64_t KEY = 0x01C80259;
    const auto be = [](const uint8_t* p, int n) { uint64_t v = 0; while (n--) v = v << 8 | *p++; return v; };
    uint8_t b[64], p[56], k[16];
    HANDLE h = elf ? open_file(elf) : INVALID_HANDLE_VALUE;
    if (h == INVALID_HANDLE_VALUE) return;
    if (read_at(h, 0, b, 64) == 64 && !memcmp(b, "\x7F" "ELF\2\2", 6))
        for (uint64_t i = 0, n = be(b + 56, 2); i < n && read_at(h, be(b + 32, 8) + 56 * i, p, 56) == 56; i++) {
            const uint64_t from = be(p + 16, 8), size = be(p + 32, 8);
            if (be(p, 4) == 1 && KEY >= from && KEY + 16 <= from + size && read_at(h, be(p + 8, 8) + KEY - from, k, 16) == 16) { edat_add_klicensee(k); break; }
        }
    CloseHandle(h);
}

/* Everything that the game has, with the whole files of the mods. */
void look_around(Shelf& shelf)
{
    all_archives = true;
    for (const char* k : ARCHIVES) {
        const auto p = places.find(k);
        Shelf::Book& b = shelf.open(readable(p != places.end() ? p->second : game_file(k)));
        if (!b.good) { if (k != ARCHIVES[0]) all_archives = false; continue; }
        for (uint32_t i = 0; i < b.a.count; i++) if (const uint8_t* t = b.a.type(i)) known.emplace(b.a.number(i), Type{ t[0], t[1], t[2], t[3] });
    }
    WIN32_FIND_DATAA d, f;
    const std::string dlc = game_file("update/usrdir/dlc");
    HANDLE h = FindFirstFileA((dlc + "\\*").c_str(), &d);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (!(d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || d.cFileName[0] == '.') continue;
        HANDLE l = FindFirstFileA((dlc + "\\" + d.cFileName + "\\*").c_str(), &f);
        if (l == INVALID_HANDLE_VALUE) continue;
        do if (const uint64_t n = dlc_number(DLC + key(d.cFileName) + "/" + key(f.cFileName))) own_loose[n] = dlc + "\\" + d.cFileName + "\\" + f.cFileName; while (FindNextFileA(l, &f));
        FindClose(l);
    } while (FindNextFileA(h, &d));
    FindClose(h);
}

/* What is wrong with an archive or a package. NULL: nothing, or its head is of a kind that we do not know. */
const char* damage(const std::string& path)
{
    HANDLE h = open_file(path);
    LARGE_INTEGER z = {}; uint8_t b[64]; uint64_t dir, bytes;
    const char* bad = NULL;
    if (h == INVALID_HANDLE_VALUE || !GetFileSizeEx(h, &z)) bad = "it cannot be read";
    else if (read_at(h, 0, b, 64) != 64 || memcmp(b, "BGFA", 4)) bad = "it is not one of the game's archives";
    else {
        memcpy(&dir, b + 16, 8); memcpy(&bytes, b + 24, 8);
        const uint64_t size = (uint64_t)z.QuadPart;
        Archive a;
        if (dir > size || bytes > size - dir) bad = "it is cut off or damaged";
        else if (a.read(h)) for (uint32_t i = 0; i < a.count && !bad; i++) if (!a.inside(i)) bad = "it is cut off or damaged";
    }
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    return bad;
}

/* The type that the archives give a file, from how it begins: a package, or a text in XML. */
const uint8_t* type_of(const Single& s)
{
    char b[16] = { 0 };
    HANDLE h = open_file(s.path);
    const size_t got = h != INVALID_HANDLE_VALUE ? read_at(h, s.from, b, sizeof b) : 0;
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    if (got > 4 && !memcmp(b, "BGFA", 4)) return PACKAGE;
    size_t i = memcmp(b, "\xEF\xBB\xBF", 3) ? 0 : 3;
    while (i < got && isspace((unsigned char)b[i])) i++;
    return i < got && b[i] == '<' ? XML : NULL;
}

/* Why the game should not get a mod's single file. Empty: it may. */
std::string why_not(Single& s, uint64_t n)
{
    if (!s.size) return "it is empty";
    char b[8] = { 0 };
    const auto first = [&] { HANDLE h = open_file(s.path); const size_t got = h != INVALID_HANDLE_VALUE ? read_at(h, 0, b, 8) : 0; if (h != INVALID_HANDLE_VALUE) CloseHandle(h); return got; };
    if (!first()) return "it cannot be read";
    if (!memcmp(b, "NPD", 4)) {
        char c[1024]; const char* const plain = edat_resolve(s.path.c_str(), c, sizeof c);
        WIN32_FILE_ATTRIBUTE_DATA d;
        if (plain != c || !GetFileAttributesExA(c, GetFileExInfoStandard, &d) || d.nFileSizeHigh) return "it is encrypted, and not with this game's key";
        s.path = c; s.size = d.nFileSizeLow; first();
    }
    const bool package = !memcmp(b, "BGFA", 4), tables = !memcmp(b, "DB\0\x08", 4), picture = !memcmp(b, "DDS ", 4) || !memcmp(b, "p3R\2", 4);
    if (package) if (const char* bad = damage(s.path)) return bad;
    const auto k = known.find(n);
    if (k == known.end()) return is_loose(n) ? package || type_of(s) == XML ? "" : "it is not a package, as the game's file of this name" :
        !all_archives || type_of(s) ? "" : "the game has no file of this name";
    const uint8_t* const t = k->second.data();
    if (!memcmp(t, PACKAGE, 4) && !package) return "it is not a package, as the game's file of this name";
    if (!memcmp(t, XML, 4) && (package || tables || picture)) return "it is not a text, as the game's file of this name";
    if (!memcmp(t, TABLES, 4) && !tables) return "it is not a file of tables, as the game's file of this name";
    return std::string();
}

/* Notes, pictures and the like that lie beside a mod's files. */
bool is_note(const std::string& name) { for (const char* e : { ".txt", ".md", ".json", ".png", ".jpg", ".jpeg", ".url", ".html", ".ini", ".pdf" }) if (ends(name, e)) return true; return false; }

void check_assets(Mod& m, Left& left)
{
    for (auto a = m.assets.begin(); a != m.assets.end();) {
        const std::string& name = m.labels[a->first];
        const std::string why = why_not(a->second, a->first);
        if (why.empty()) { ++a; continue; }
        if (known.count(a->first) || is_loose(a->first) || !is_note(key(name.c_str()))) left[why].push_back(name);
        a = m.assets.erase(a);
    }
}

std::string beginning(const std::string& path, size_t most)
{
    std::string b(most, 0);
    HANDLE h = open_file(path);
    b.resize(h != INVALID_HANDLE_VALUE ? read_at(h, 0, &b[0], most) : 0);
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    return b;
}

/* The versions of a package in the game's archives and DLC folders, and in the whole files of the mods. */
std::vector<Inside> versions_of(Shelf& shelf, uint64_t n)
{
    std::vector<Inside> all;
    const auto one = [&](const Mod* m) {
        const auto& loose = m ? m->loose : own_loose;
        const auto l = loose.find(n);
        if (l != loose.end()) all.emplace_back(beginning(readable(l->second), HEAD));
        for (const char* k : ARCHIVES) {
            const auto p = m ? m->places.find(k) : places.end();
            if (m && p == m->places.end()) continue;
            const std::string b = shelf.head(readable(m ? p->second : game_file(k)), n, HEAD);
            if (!b.empty()) all.emplace_back(b);
        }
    };
    one(NULL);
    for (const Mod& m : mods) one(&m);
    return all;
}

/* A mod's package in the place of one of the game's has to have its 3D models: the game asks for them by their names, and waits for one
 * that is not there for ever. So a jersey of another team does not become this team's by a new file name alone. It may have another model if
 * a mod's list of uniform parts says so. */
void check_models(Shelf& shelf, std::map<std::string, Left>& left)
{
    std::unordered_map<uint64_t, std::unordered_set<uint64_t>> said;
    for (const Mod& m : mods) for (const auto& a : m.assets) {
        if (type_of(a.second) != XML) continue;
        const std::string text = slurp(a.second.path, 1 << 24);
        if (uniform_lists::looks_like_one(text)) for (const auto& p : uniform_lists::read(text).parts) said[number_of(key(p.file.c_str()) + ".ast")].insert(number_of(key(uniform_lists::named(p, "scene").c_str()) + ".x"));
    }
    for (Mod& m : mods) for (auto a = m.assets.begin(); a != m.assets.end();) {
        bool fits = true;
        if ((known.count(a->first) || is_loose(a->first)) && type_of(a->second) == PACKAGE) {
            const Inside mine(beginning(a->second.path, HEAD));
            const auto has_all = [&](const std::unordered_set<uint64_t>& s) { for (uint64_t n : s) if (!mine.all.count(n)) return false; return true; };
            if (mine.good) {
                const std::vector<Inside> versions = versions_of(shelf, a->first);
                fits = versions.empty();
                for (const Inside& v : versions) if (!v.good || has_all(v.models)) fits = true;
                const auto s = said.find(a->first);
                if (!fits && s != said.end()) for (uint64_t n : s->second) if (mine.all.count(n)) fits = true;
            }
        }
        if (fits) { ++a; continue; }
        left[m.id]["it does not have the 3D model of the game's file of this name"].push_back(m.labels[a->first]);
        a = m.assets.erase(a);
    }
}

/* The list of uniform parts under a number: the game's own, or that in the whole files of a mod. Empty: there is none. */
std::string whole_list(Shelf& shelf, const Mod* m, uint64_t n)
{
    std::string t;
    const auto& loose = m ? m->loose : own_loose;
    const auto l = loose.find(n);
    if (l != loose.end()) return slurp(readable(l->second));
    for (const char* k : ARCHIVES) {
        const auto p = m ? m->places.find(k) : places.end();
        if (m && p == m->places.end()) continue;
        if (shelf.get(readable(m ? p->second : game_file(k)), n, t)) return t;
    }
    return std::string();
}

/* The lists of uniform parts among the single files (uniform_lists.h). What each mod changed in such a list goes into the one
 * that the game would read without it, in the order of the mods. Which list a mod was made from is not written anywhere: it is
 * the one that is most like it. */
void merge_lists(Shelf& shelf)
{
    using namespace uniform_lists;
    struct Change { Mod* m; std::string label; Single file; List list; bool extra; };
    std::map<uint64_t, std::vector<Change>> all;
    const auto single = [](uint64_t n) { for (const Mod& m : mods) if (m.assets.count(n)) return true; return false; };
    for (Mod& m : mods) for (auto a = m.assets.begin(); a != m.assets.end();) {
        const std::string text = type_of(a->second) == XML ? slurp(a->second.path, 1 << 24) : std::string();
        if (!looks_like_one(text)) { ++a; continue; }
        uint64_t to = a->first;
        Change c = { &m, m.labels[a->first], a->second, read(text), false };
        if (text.compare(0, 5, "<?xml")) c.list.mended = true;
        std::string team = key(c.label.c_str()); team = team.substr(0, team.rfind('.'));
        const size_t pack = team.find("_pack");
        if (pack && pack != std::string::npos && ends(team, "_mixandmatch") && !known.count(to) && !is_loose(to)) {
            const uint64_t base = number_of(team.substr(0, pack) + "_mixandmatch.xml");
            if (known.count(base) || single(base) || all.count(base)) { to = base; c.extra = true; }
            else note(m, "bad", c.label + ": the game has no team " + m.labels[a->first].substr(0, pack) + ", so nothing reads this list");
        }
        if (!c.list.good) note(m, "bad", "Left out, because it is not a list that can be read: " + c.label);
        else all[to].push_back(c);
        a = m.assets.erase(a);
    }
    if (all.empty()) return;
    const auto there = [&](const Part& p) { const uint64_t n = number_of(key(p.file.c_str()) + ".ast"); return !checked || !all_archives || known.count(n) || is_loose(n) || single(n); };
    const auto model = [&](const Part& p) {
        const std::string scene = named(p, "scene");
        const uint64_t n = number_of(key(p.file.c_str()) + ".ast"), s = number_of(key(scene.c_str()) + ".x");
        if (!checked || scene.empty()) return true;
        std::vector<Inside> all_ = versions_of(shelf, n);
        for (const Mod& m : mods) { const auto a = m.assets.find(n); if (a != m.assets.end()) all_.emplace_back(beginning(a->second.path, HEAD)); }
        for (const Inside& i : all_) if (!i.good || i.all.count(s)) return true;
        return all_.empty();
    };
    const std::string dir = cache("lists");
    CreateDirectoryA(cache("").c_str(), NULL); CreateDirectoryA(dir.c_str(), NULL);
    for (auto& it : all) {
        std::vector<Change>& changes = it.second;
        std::vector<List> versions;
        const std::string own = whole_list(shelf, NULL, it.first);
        if (!own.empty()) versions.push_back(read(own));
        for (const Mod& m : mods) { const std::string t = whole_list(shelf, &m, it.first); if (!t.empty() && t != own) versions.push_back(read(t)); }
        const List before = versions.empty() ? List() : versions.back();
        List now = before;
        bool as_it_is = changes.size() == 1 && !changes[0].extra && !changes[0].list.mended;
        for (const Change& c : changes) {
            const List* from = NULL; double best = 0.02;
            if (!c.extra) for (const List& v : versions) { const double a = alike(v, c.list); if (a >= best) { best = a; from = &v; } }
            if (alike(from ? *from : List(), now) < 1) as_it_is = false;
            now = merge(now, from ? *from : List(), c.list, c.extra);
        }
        const Gone gone = only_known(now, before, there, model);
        for (const Change& c : changes) {
            std::string others;
            for (const auto* g : { &gone.nowhere, &gone.no_model }) {
                std::vector<std::string> theirs;
                for (const Part& p : c.list.parts) if (has(*g, p.file) && !has(theirs, p.file)) theirs.push_back(p.file);
                if (!theirs.empty()) note(*c.m, "bad", c.label + (g == &gone.nowhere ? " names files that are nowhere, so those parts are left out: " : " names 3D models (scene) that are not in their files, so those parts are left out: ") + some(theirs));
            }
            for (const Change& o : changes) if (o.m != c.m && others.find(o.m->name) == std::string::npos) others += (others.empty() ? "" : ", ") + o.m->name;
            if (!others.empty()) note(*c.m, "info", c.label + " is put together with the list of " + others);
        }
        const Change& last = changes.back();
        shown[it.first] = last.m->id + "/" + last.label;
        if (as_it_is && gone.nowhere.empty() && gone.no_model.empty()) { singles[it.first] = last.file; continue; }
        char name[32]; snprintf(name, sizeof name, "\\%016llx.xml", (unsigned long long)it.first);
        const std::string text = write(now);
        if (spill(dir + name, text)) singles[it.first] = Single{ dir + name, text.size(), 0 };
        else { note(*last.m, "bad", "The folder mods cannot be written to, so lists of uniforms are not put together"); if (!last.extra) singles[it.first] = last.file; }
    }
}

/* The files of the game's archives that a mod's archive has in another version. Only those of `ask` are compared. */
void changed_by(Shelf::Book& theirs, Shelf::Book& ours, const std::unordered_set<uint64_t>& ask, std::unordered_map<uint64_t, size_t>& out, size_t mod)
{
    std::vector<uint8_t> p(1 << 20), q(1 << 20);
    for (const uint64_t n : ask) {
        const auto x = theirs.at.find(n), y = ours.at.find(n);
        if (x == theirs.at.end() || out.count(n)) continue;
        bool same = y != ours.at.end() && theirs.a.stored_of(x->second) == ours.a.stored_of(y->second);
        for (uint64_t k = 0, size = same ? theirs.a.stored_of(x->second) : 0; same && k < size; k += p.size()) {
            const size_t part = (size_t)std::min<uint64_t>(p.size(), size - k);
            same = read_at(theirs.h, theirs.a.offset_of(x->second) + k, p.data(), part) == part && read_at(ours.h, ours.a.offset_of(y->second) + k, q.data(), part) == part && !memcmp(p.data(), q.data(), part);
        }
        if (!same) out[n] = mod;
    }
}

/* Which mod's file the game gets for each number. A later mod replaces an earlier one's: with a file of its own, or with an
 * archive in which that file is not the game's own any more. */
void choose_singles(Shelf& shelf)
{
    std::unordered_map<uint64_t, size_t> taken;
    for (size_t i = mods.size(); i-- > 0;) {
        Mod& m = mods[i];
        std::map<size_t, std::vector<std::string>> hidden;
        for (const auto& a : m.assets) {
            const auto t = taken.emplace(a.first, i);
            if (!t.second) { hidden[t.first->second].push_back(m.labels[a.first]); continue; }
            singles[a.first] = a.second;
            shown[a.first] = m.id + "/" + m.labels[a.first];
        }
        for (const auto& h : hidden) note(m, "info", files_of(h.second.size()) + " not used, because " + mods[h.first].name + " is higher in the list and has them too: " + some(h.second));
        std::unordered_set<uint64_t> ask;
        for (size_t j = 0; j < i; j++) for (const auto& a : mods[j].assets) if (!taken.count(a.first)) ask.insert(a.first);
        if (ask.empty()) continue;
        for (const auto& l : m.loose) if (ask.count(l.first)) taken[l.first] = i;
        for (const char* k : ARCHIVES) {
            const auto p = m.places.find(k);
            if (p == m.places.end()) continue;
            Shelf::Book& theirs = shelf.open(readable(p->second));
            if (theirs.good) changed_by(theirs, shelf.open(readable(game_file(k))), ask, taken, i);
            else note(m, "bad", "Its update archive cannot be unpacked. Mods below it may show in its place");
        }
    }
    if (all_archives) for (const auto& s : singles) if (!known.count(s.first) && !is_loose(s.first)) if (const uint8_t* const t = type_of(s.second)) fresh.push_back({ s.first, t });
    std::sort(fresh.begin(), fresh.end());
}

void from_update(const std::string& path, Archive& in, std::unordered_set<uint64_t>& leave);

/* Asked for each file that the game opens to read. */
void* file(const char* host)
{
    const std::string k = key(host);
    if (singles.empty() || !(ends(k, ".ast") || ends(k, ".ast.edat.dec"))) return NULL;
    for (const Mod& m : mods) {
        const std::string in = key((m.root + "\\assets\\").c_str());
        if (k.compare(0, in.size(), in)) continue;
        fprintf(stderr, "[mods] %s comes from %s\n", k.c_str() + in.size(), m.id.c_str());      /* in place of a file in a DLC folder */
        const auto n = shown.find(number_of(plain_name(k.substr(k.rfind('/') + 1))));
        if (n != shown.end()) remember(n->second.c_str());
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
        const uint64_t step = std::max<uint64_t>(0x10000, 1ull << a.shift);
        uint64_t end = (a.size + step - 1) / step * step, last = end, largest = 0;
        int full = 0;
        bool moved = false;                                      /* the list has to go behind the end */
        v = new View;
        std::unordered_set<uint64_t> leave;                      /* stays as the archive has it */
        if (ends(k, "/qkl_patch.ast.edat.dec")) {
            from_update(host, a, leave);
            std::unordered_set<uint64_t> here;
            const uint32_t before = a.count;
            for (uint32_t i = 0; i < a.count; i++) here.insert(a.number(i));
            for (const auto& n : fresh) if (!here.count(n.first) && !a.add(n.first, n.second)) full++;
            moved = a.count != before;
            if (moved) fprintf(stderr, "[mods] %s: %u of them are new to the game\n", strrchr(k.c_str(), '/') + 1, a.count - before);
        }
        std::unordered_set<uint64_t> here;
        for (uint32_t i = 0; i < a.count; i++) {
            const auto s = singles.find(a.number(i));
            if (s == singles.end() || leave.count(s->first) || !here.insert(s->first).second) continue;
            last += (s->second.size + step - 1) / step * step; largest = std::max(largest, s->second.size);
        }
        const int places_ = last >> a.shift >> 8 * std::min(a.off, 7) ? 5 : a.off, sizes = largest >> 8 * std::min(a.stored, 7) ? 4 : a.stored;
        if (places_ > a.off || sizes > a.stored) { a.widen(std::max(places_, a.off), std::max(sizes, a.stored)); moved = true; }
        std::unordered_map<uint64_t, uint64_t> put;
        for (uint32_t i = 0; i < a.count; i++) {
            const auto s = singles.find(a.number(i));
            if (s == singles.end() || leave.count(s->first)) continue;
            uint64_t& at = put[s->first];
            if (!at) {
                HANDLE f = open_file(s->second.path);
                if (f == INVALID_HANDLE_VALUE) continue;
                const auto name = shown.find(s->first);
                v->pieces.push_back({ at = end, s->second.size, s->second.from, f, name != shown.end() ? name->second.c_str() : NULL });
                end = (end + s->second.size + step - 1) / step * step;
            }
            a.put(i, at, s->second.size);
        }
        if (full) fprintf(stderr, "[mods] %s cannot take %d new files\n", host, full);
        if (v->pieces.empty()) { delete v; v = NULL; }
        else {
            fprintf(stderr, "[mods] %s: %zu files come from mods\n", strrchr(k.c_str(), '/') + 1, v->pieces.size());
            v->real = a.size; v->total = v->pieces.back().at + v->pieces.back().size;
            if (!moved) v->parts.push_back({ a.at, std::move(a.list) });
            else {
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
    for (const View::Piece& p : v.pieces) if (both(p.at, p.size, a, z)) { remember(p.name); read_at(p.file, p.from + a - p.at, b + (a - at), (size_t)(z - a)); }
    return std::max(all, got);
}
uint64_t size(void* file) { return ((View*)file)->total; }

/* ---- our menus ---------------------------------------------------------- */

/* The file that the game gets for a key. */
std::string active(const char* k) { const auto p = places.find(k); return p != places.end() ? p->second : game_file(k); }

std::unordered_set<uint64_t> ours;                               /* what whole() took from one of the game's archives, not from a mod's single file */

bool load(const Single& from, std::vector<uint8_t>& all, Archive& a)
{
    HANDLE h = open_file(from.path);
    bool good = from.size && from.size < 1u << 24 && a.read(h, from.from, from.size);
    if (good) { all.resize((size_t)from.size); good = read_at(h, from.from, all.data(), all.size()) == all.size(); }
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    return good;
}

/* One file out of the game's archives, as the game would get it: a mod's, or the one in `archive`. It is an archive itself. */
bool whole(uint64_t number, const char* archive, std::vector<uint8_t>& all, Archive& a)
{
    Single from = { active(archive), 0, 0 };
    const auto mine = singles.find(number);
    if (mine != singles.end()) from = mine->second;
    else {
        Archive in;
        HANDLE h = open_file(from.path);
        ours.insert(number);
        if (in.read(h)) for (uint32_t i = 0; i < in.count; i++) if (in.number(i) == number && !(in.entry(i)[0] & 1)) { from.size = in.stored_of(i); from.from = in.offset_of(i); }
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    }
    return load(from, all, a);
}

/* What an entry gets. saved: how much smaller it is packed, 0 when it is not. */
struct Content { const uint8_t* data; size_t size, saved; };

/* The archive `all` once more, with other contents for some entries, and one more entry at the end when `number` is not 0. A new one,
 * because in the game's the sizes have only two or three bytes. False: it is damaged. */
bool rebuild(std::vector<uint8_t>& all, Archive& a, const std::map<uint32_t, Content>& other, uint64_t number)
{
    std::vector<uint8_t> out(all.begin(), all.begin() + 64);
    uint32_t tags; memcpy(&tags, all.data() + 40, 4);
    const uint32_t count = a.count + (number ? 1 : 0), next = count + 1;
    const size_t rest = (size_t)a.width - a.off_at() - a.off - a.stored - a.diff, width = a.off_at() + 12 + rest, step = std::max<size_t>(16, (size_t)1 << a.shift);
    const uint64_t dir = 64, bytes = 4ull * tags + count * width;
    if (!a.count) return false;
    if (number) { memcpy(&out[8], &next, 4); memcpy(&out[12], &count, 4); }
    memcpy(&out[16], &dir, 8); memcpy(&out[24], &bytes, 8); out[35] = out[36] = out[37] = 4;
    out.insert(out.end(), all.begin() + (size_t)a.at - 4 * (size_t)tags, all.begin() + (size_t)a.at);
    const size_t entries = out.size();
    out.resize(entries + count * width);
    for (uint32_t i = 0; i < count; i++) {
        const uint32_t like = std::min(i, a.count - 1);          /* the new one is of the same kind as the last */
        const auto o = other.find(i);
        if (o == other.end() && (i != like || !a.inside(i))) return false;
        out.resize((out.size() + step - 1) / step * step);
        const Content c = o != other.end() ? o->second : Content{ &all[(size_t)a.offset_of(i)], (size_t)a.stored_of(i), (size_t)a.get(i, a.off_at() + a.off + a.stored, a.diff) };
        const uint32_t place = (uint32_t)(out.size() >> a.shift), size = (uint32_t)c.size, saved = (uint32_t)c.saved;
        out.insert(out.end(), c.data, c.data + c.size);
        uint8_t* to = &out[entries + i * width]; const uint8_t* e = a.entry(like);
        memcpy(to, e, a.off_at()); memcpy(to + a.off_at() + 12, e + a.width - rest, rest);
        if (o != other.end()) to[0] = (uint8_t)((to[0] & ~1) | (saved ? 1 : 0));
        if (i != like) memcpy(to + 1 + a.flag, &number, 8);
        memcpy(to + a.off_at(), &place, 4); memcpy(to + a.off_at() + 4, &size, 4); memcpy(to + a.off_at() + 8, &saved, 4);
    }
    all.swap(out);
    return true;
}

/* Our own version of one of the game's files, in mods\.cache: the game gets it in the place of that file, like a mod's. */
bool serve(uint64_t number, const char* kind, const std::vector<uint8_t>& all)
{
    uint64_t sum = 0xCBF29CE484222325ull;                        /* in the name, so that a program with other menus does not use it */
    for (const uint8_t b : all) { sum ^= b; sum *= 0x100000001B3ull; }
    CreateDirectoryA(top.c_str(), NULL); CreateDirectoryA(cache("").c_str(), NULL);
    char name[48]; snprintf(name, sizeof name, "%s-%016llx.ast", kind, (unsigned long long)sum);
    WIN32_FIND_DATAA old;
    HANDLE l = FindFirstFileA((top + "\\.cache\\" + kind + "-*.ast").c_str(), &old);
    if (l != INVALID_HANDLE_VALUE) { do if (strcmp(old.cFileName, name)) DeleteFileA((top + "\\.cache\\" + old.cFileName).c_str()); while (FindNextFileA(l, &old)); FindClose(l); }
    const std::string path = top + "\\.cache\\" + name;
    FILE* f = fopen(path.c_str(), "wb");
    bool good = f && fwrite(all.data(), 1, all.size(), f) == all.size();
    if (f) good = !fclose(f) && good;
    if (!good) { fprintf(stderr, "[menus] cannot write %s\n", path.c_str()); return false; }
    singles[number] = Single{ path, all.size(), 0 };
    return true;
}

/* Our entries in the menus (menus.cpp): the file with the menus' classes, a mod's or the game's, with our script in it. It is
 * made at every start, and takes the place of that file like a mod's. */
bool add_menus(bool good, std::vector<uint8_t>& all, Archive& a)
{
    std::vector<uint8_t> part[2];
    uint32_t at = 0;
    for (; good && at + 1 < a.count; at++) {
        for (uint32_t k = 0; k < 2; k++) {
            const uint64_t o = a.offset_of(at + k), n = a.stored_of(at + k);
            part[k].clear();
            if (!a.inside(at + k)) continue;
            if (!(a.entry(at + k)[0] & 1)) part[k].assign(all.begin() + (size_t)o, all.begin() + (size_t)(o + n));
            else if (!ncaa_menus->unpack(all.data() + o, (size_t)n, part[k], (size_t)1 << 24)) part[k].clear();
        }
        if (ncaa_menus->add(part[0], part[1])) break;
    }
    if (!good || at + 1 >= a.count) { fprintf(stderr, "[menus] the game's menu file is not one that we know: no entries of our own\n"); return false; }
    if (!rebuild(all, a, { { at, { part[0].data(), part[0].size(), 0 } }, { at + 1, { part[1].data(), part[1].size(), 0 } } }, 0)) {
        fprintf(stderr, "[menus] the game's menu file is damaged: no entries of our own\n");
        return false;
    }
    if (!serve(MENUS, "menus", all)) return false;
    fprintf(stderr, "[menus] our entries are in the main menu\n");
    return true;
}

/* The picture of our Mods tile, as one more in the game's own set. A picture's number is the lower half of its file's. A mod that
 * brings one with our number keeps it. False: there is none, and the tile takes one of EA's. */
bool add_picture(bool good, std::vector<uint8_t>& all, Archive& a)
{
    if (!ncaa_menus->picture || !good || !a.count) { fprintf(stderr, "[menus] the game's menu pictures are not where we know them\n"); return false; }
    const uint64_t number = (a.number(a.count - 1) & ~0xFFFFFFFFull) | ncaa_menus->picture_number;
    for (uint32_t i = 0; i < a.count; i++) if (a.number(i) == number) return true;
    return rebuild(all, a, { { a.count, { ncaa_menus->picture, ncaa_menus->picture_size, ncaa_menus->picture_bytes - ncaa_menus->picture_size } } }, number) && serve(PICTURES, "pictures", all);
}

/* ---- a mod that keeps the game from starting ---------------------------- */

int tries;                                                       /* starts in a row with these mods that did not get to the main menu */
ULONGLONG began;
std::atomic<bool> counting{false};                               /* this start is not there yet */

bool has(const std::vector<std::string>& v, const std::string& s) { return std::find(v.begin(), v.end(), s) != v.end(); }

/* Twice in a row is once too often: what was not on when the game last got to its menu goes off, or else everything. */
void safe_start(std::vector<std::string>& on)
{
    const char* const e = getenv("NCAA_SAFE_START");
    if ((e && *e == '0') || on.empty() || !ncaa_menus) return;
    std::vector<std::string> was = lines(slurp(cache("start.txt"))), good = lines(slurp(cache("good.txt"))), off;
    if (was.empty() || was[0].compare(0, 6, "tries ")) return;
    const int n = atoi(was[0].c_str() + 6);
    was.erase(was.begin());
    if (was != on) return;
    if (n < 2) { tries = n; return; }
    DeleteFileA(cache("start.txt").c_str());                     /* switched on again, it gets two more tries */
    for (const std::string& id : on) if (!has(good, id)) off.push_back(id);
    if (off.empty()) off = on;
    std::vector<ncaa_mod_entry> all = ncaa_mods_list();
    std::vector<std::string> names_;
    for (ncaa_mod_entry& m : all) if (m.on && has(off, m.id)) { m.on = false; names_.push_back(m.name); }
    if (!ncaa_mods_save(all)) fprintf(stderr, "[mods] mods.txt cannot be written\n");
    for (const std::string& id : off) {
        Mod m; m.id = id;
        note(m, "bad", off.size() == 1 ? "Switched off, because the game did not get to its main menu with it, twice in a row" :
            "Switched off, because the game did not get to its main menu twice in a row. One of these is the cause: " + some(names_) + ". Switch them on one at a time");
        on.erase(std::find(on.begin(), on.end(), id));
    }
}
void write_tries(int n)
{
    if (!n) { DeleteFileA(cache("start.txt").c_str()); return; }
    std::string t = "tries " + std::to_string(n) + "\n";
    for (const std::string& id : started) t += id + "\n";
    spill(cache("start.txt"), t);
}

/* The game asks its update archive first. EA's has neither of these two files, but a mod's can: Revamped has its pictures for the
 * tiles there, and ours with EA's pictures would hide them. The archive is encrypted, and to unpack it at the start would keep
 * the window away for up to a minute. So ours are made once more, from its files, when the game has just opened it. singles has
 * both since the start, so nothing moves in it while other threads look for their own. */
void from_update(const std::string& path, Archive& in, std::unordered_set<uint64_t>& leave)
{
    for (uint32_t i = 0; i < in.count; i++) {
        const uint64_t n = in.number(i);
        if (!ours.count(n) || !singles.count(n)) continue;
        Archive a;
        std::vector<uint8_t> all;
        const bool read = !(in.entry(i)[0] & 1) && load(Single{ path, in.stored_of(i), in.offset_of(i) }, all, a);
        if (n == MENUS ? add_menus(read, all, a) : add_picture(read, all, a)) continue;
        leave.insert(n);
        if (n == PICTURES) ncaa_menus_picture = false;
        else if (counting.exchange(false)) write_tries(0);       /* nobody says when the game gets to its menu then */
    }
}

void over(char* host, size_t cap)
{
    const std::string at = place(host);
    if (!singles.empty()) {
        const uint64_t n = dlc_number(at);
        const auto one = n ? singles.find(n) : singles.end();
        if (one != singles.end() && !one->second.from && one->second.path.size() < cap && GetFileAttributesA(one->second.path.c_str()) != INVALID_FILE_ATTRIBUTES) {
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
bool ncaa_menus_picture;

/* The list, from mods.txt: the folders that are there, each once. */
static std::vector<std::string> switched_on(void)
{
    std::vector<std::string> all;
    std::string id; bool on;
    for (const std::string& l : lines(slurp(top + "\\mods.txt"))) {
        if (!mod_line(l, id, on) || !on || has(all, id)) continue;
        if (is_folder((top + "\\" + id).c_str())) all.push_back(id);
        else fprintf(stderr, "[mods] %s is in mods.txt, but there is no such folder\n", id.c_str());
    }
    return all;
}

/* College Football Revamped can also be part of the player's own game files (tools/check_setup.py). */
static std::string built_in;        /* its mod.json, where setup put it over the copy of the game files */
static bool cfbr_in_files(void)
{
    const char* const dir = getenv("NCAA_OPTIONS");
    return dir && *dir && has(lines(slurp(std::string(dir) + "\\edition.txt")), "kind=cfbr");
}

void ncaa_mods_start(const char* disc, const char* update, const char* program)
{
    built_in = disc && *disc ? std::string(disc) + "\\..\\built-in\\mod.json" : "";
    const char* e = getenv("NCAA_MODS");
    if (!e || !*e || !strcmp(e, "0")) return;
    top = e; began = GetTickCount64();
    e = getenv("NCAA_MOD_CHECK"); checked = !(e && *e == '0');
    started = switched_on();
    safe_start(started);
    if (started.empty() && !ncaa_menus) return;
    game_root[0] = disc ? disc : ""; game_root[1] = update ? update : "";
    for (int i = 0; i < 2; i++) bases[i] = key(game_root[i].c_str());
    std::map<std::string, Left> left;
    size_t single = 0;
    for (const std::string& id : started) {
        Mod m; m.id = id; m.root = top + "\\" + id;
        auto about = mod_texts(m.root + "\\mod.json");
        m.name = about["name"].empty() ? id : about["name"];
        for (const char* t : TOPS) read_folder(m, m.root + "\\" + t, t);
        const char* bad = NULL; std::string which;
        for (const auto& p : m.places) {
            if (const uint64_t n = dlc_number(p.first)) { m.loose[n] = p.second; continue; }
            if (bad || !ends(p.first, ".ast") || p.first.find("/qkl_") == std::string::npos) continue;
            bad = checked ? damage(p.second) : NULL; which = p.second.substr(p.second.rfind('\\') + 1);
        }
        /* Half of such a mod would be worse than none of it. */
        if (bad) { note(m, "bad", "Not used, because of its file " + which + ": " + bad + ". Install the mod again"); continue; }
        read_assets(m, m.root + "\\assets", left[id]);
        single += m.assets.size();
        for (size_t i = 0, z; i < about["needs"].size(); i = z + 1) {
            z = std::min(about["needs"].find(' ', i), about["needs"].size());
            const std::string need = about["needs"].substr(i, z - i);
            if (!has(started, need) && !(need == "cfbr" && cfbr_in_files())) note(m, "bad", "It is made for " + (need == "cfbr" ? "College Football Revamped" : need) + ", which is not switched on");
        }
        mods.push_back(std::move(m));
    }
    if (!mods.empty()) names.clear();
    for (const Mod& m : mods) {
        for (const auto& p : m.places) places[p.first] = p.second;
        for (const auto& f : m.folders) for (const auto& n : f.second) folders[f.first][n.first] = n.second;
        names += (names.empty() ? "" : ", ") + m.id;
    }
    if (single) {
        learn_key(program);
        Shelf shelf;
        look_around(shelf);
        if (checked) { for (Mod& m : mods) check_assets(m, left[m.id]); check_models(shelf, left); }
        std::map<std::string, size_t> brought;
        for (const Mod& m : mods) brought[m.id] = m.assets.size();
        e = getenv("NCAA_MOD_MERGE");
        if (!(e && *e == '0')) merge_lists(shelf);
        choose_singles(shelf);
        for (Mod& m : mods) m.files += brought[m.id];
    }
    for (const Mod& m : mods) {
        size_t other = 0;
        for (const auto& l : left[m.id]) { note(m, "bad", files_of(l.second.size()) + " left out, " + l.first + ": " + some(l.second)); other += l.second.size(); }
        std::vector<std::map<std::string, std::string>> texts;
        if (!m.files) mod_texts(m.root + "\\mod.json", &texts);
        if (!m.files && !other && texts.empty() && !is_folder((m.root + "\\saves").c_str())) note(m, "bad", "It has no files for the game: they belong into its folders assets, disc or update");
        else notes.push_back({ m.id, "ok", files_of(m.files) + " in use" });
        fprintf(stderr, "[mods] %s: %zu files\n", m.id.c_str(), m.files);
    }
    std::string report;
    for (const Note& n : notes) report += n.id + "\t" + n.kind + "\t" + n.text + "\n";
    CreateDirectoryA(top.c_str(), NULL); CreateDirectoryA(cache("").c_str(), NULL);
    if (!spill(cache("report.txt"), report)) fprintf(stderr, "[mods] the folder %s cannot be written to\n", top.c_str());
    /* Our script in the main menu says when the game gets there. Without it nobody does. */
    Archive a;
    std::vector<uint8_t> all;
    const bool told = ncaa_menus && add_menus(whole(MENUS, BOOT, all, a), all, a);
    if (told) { const bool good = whole(PICTURES, INTERFACE_AST, all, a = Archive()); ncaa_menus_picture = add_picture(good, all, a); }
    if (told && !mods.empty()) { write_tries(tries + 1); counting = true; }
    if (mods.empty() && singles.empty()) return;
    ps3_vfs_over = &layer;
}

void ncaa_mods_arrived(void)
{
    if (!counting.exchange(false)) return;
    std::string t;
    for (const std::string& id : started) t += id + "\n";
    spill(cache("good.txt"), t);
    write_tries(0);
}

/* The player closed the game before that. Soon after the start this says nothing about the mods; on a picture that stood still,
 * or after minutes of loading, it does. */
void ncaa_mods_closed(bool frozen)
{
    if (!frozen && GetTickCount64() - began < 180000 && counting.exchange(false)) write_tries(tries);
}

const char* ncaa_mods_recent(void)
{
    static char b[1024];
    size_t n = 0;
    b[0] = 0;
    for (unsigned i = 0, z = recents.load(); i < 8 && i < z && n < sizeof b - 1; i++) {
        const int w = snprintf(b + n, sizeof b - n, "%s%s", i ? ", " : "", recent[(z - 1 - i) & 7]);
        if (w < 0) break;
        n += (size_t)w;
    }
    return b;
}

/* As the launcher lists them (launcher/src/mods.rs): a folder that someone put there by hand comes last, switched off. */
std::vector<ncaa_mod_entry> ncaa_mods_list(void)
{
    std::vector<ncaa_mod_entry> all;
    const char* const e = getenv("NCAA_MODS");
    if (!e || !*e || !strcmp(e, "0")) return all;
    const std::string dir = e;
    const auto add = [&](const std::string& id, bool on_) {
        for (const ncaa_mod_entry& m : all) if (m.id == id) return;
        if (GetFileAttributesA((dir + "\\" + id + "\\mod.json").c_str()) == INVALID_FILE_ATTRIBUTES) return;
        auto say = mod_texts(dir + "\\" + id + "\\mod.json");
        const std::string name = say["name"];
        std::string problem;
        for (const Note& n : notes) if (n.id == id && n.kind == "bad") problem += (problem.empty() ? "" : "\n") + n.text + ".";
        all.push_back({ id, name.empty() ? id : name, on_ && !name.empty(), !name.empty(), say["version"], say["author"], say["description"], false, problem });
    };
    std::string id; bool on;
    for (const std::string& l : lines(slurp(dir + "\\mods.txt"))) if (mod_line(l, id, on)) add(id, on);
    std::vector<std::string> found;
    WIN32_FIND_DATAA d;
    HANDLE l = FindFirstFileA((dir + "\\*").c_str(), &d);
    if (l != INVALID_HANDLE_VALUE) { do if (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) found.push_back(d.cFileName); while (FindNextFileA(l, &d)); FindClose(l); }
    std::sort(found.begin(), found.end());
    for (const std::string& id : found) if (id[0] != '.' && !ends(id, ".part") && !ends(id, ".old")) add(id, false);
    return all;
}

bool ncaa_mods_save(const std::vector<ncaa_mod_entry>& all)
{
    std::string text;
    for (const ncaa_mod_entry& m : all) text += (m.on ? "on " : "off ") + m.id + "\n";
    return spill(std::string(getenv("NCAA_MODS")) + "\\mods.txt", text);
}

bool ncaa_mods_changed(const std::vector<ncaa_mod_entry>& all)
{
    std::vector<std::string> now;
    for (const ncaa_mod_entry& m : all) if (m.on) now.push_back(m.id);
    return now != started;
}

/* Words in the game's own program. A text is changed only where EA's words stand, whole, and the new ones have to fit in their
 * place. A later mod may change the same text again. */
void ncaa_mods_words(uint8_t* memory, uint32_t size)
{
    std::map<uint32_t, std::string> was;
    /* College Football Revamped over the copy of the game files (tools/install_cfbr.py) has its texts beside them. It is there
     * with NCAA_MODS=0 too. */
    std::vector<std::pair<std::string, std::string>> all;
    if (!built_in.empty()) all.push_back({ "the game files", built_in });
    for (const Mod& m : mods) all.push_back({ m.id, m.root + "\\mod.json" });
    for (const auto& m : all) {
        std::vector<std::map<std::string, std::string>> changes;
        mod_texts(m.second, &changes);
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
        if (!changes.empty()) fprintf(stderr, "[mods] %s: %zu of %zu texts of the program changed\n", m.first.c_str(), n, changes.size());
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
