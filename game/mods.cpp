/* The mod loader: files of the mods in the folder mods\ take the place of the game's. Nothing is copied or changed.
 *
 * A mod is a folder mods\<id> with mod.json and the files it brings, below disc\ and update\ (docs/mods.md). mods\mods.txt
 * names them, one per line, "on <id>" or "off <id>". The last one in the list wins. NCAA_MODS names the folder; unset or
 * 0, or with no mod switched on, the game's files are opened as if this file did not exist.
 *
 * The folders are read once, before the game starts. A file added while the game runs counts from the next start on. */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <algorithm>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>
#include "ps3emu/vfs_layer.h"
#include "mods.h"

namespace {

struct Mod { std::string id, root; size_t files; };
std::vector<Mod> mods;                                           /* the later one wins */
std::string bases[2];                                            /* the game's own disc and update folder, as keys */
const char* const TOPS[2] = { "disc", "update" };
std::unordered_map<std::string, std::string> places;             /* key -> file or folder in a mod */
std::unordered_map<std::string, std::map<std::string, std::string>> folders;   /* key of a folder -> what the mods add: name -> path */
std::string names = "none";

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

void over(char* host, size_t cap)
{
    const std::string at = place(host);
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

const ps3_vfs_layer layer = { over, open_list, next_of, close_list };

}   /* namespace */

void ncaa_mods_start(const char* disc, const char* update)
{
    const char* const top = getenv("NCAA_MODS");
    if (!top || !*top || !strcmp(top, "0")) return;
    FILE* f = fopen((std::string(top) + "\\mods.txt").c_str(), "rb");
    if (!f) return;
    char line[256];
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (strncmp(line, "on ", 3) || !line[3] || strpbrk(line + 3, "/\\:") || !strcmp(line + 3, "..")) continue;
        Mod m = { line + 3, std::string(top) + "\\" + (line + 3), 0 };
        if (!is_folder(m.root.c_str())) { fprintf(stderr, "[mods] %s is in mods.txt, but there is no such folder\n", m.id.c_str()); continue; }
        mods.push_back(m);
    }
    fclose(f);
    if (mods.empty()) return;
    bases[0] = key(disc ? disc : ""); bases[1] = key(update ? update : "");
    names.clear();
    for (Mod& m : mods) {
        for (const char* t : TOPS) read_folder(m, m.root + "\\" + t, t);
        fprintf(stderr, "[mods] %s: %zu files\n", m.id.c_str(), m.files);
        names += (names.empty() ? "" : ", ") + m.id;
    }
    ps3_vfs_over = &layer;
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
