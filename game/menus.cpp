/* Our own entries in the game's menus: Mods and Quit on the main menu.
 *
 * The menus are Flash movies in EA's APT format. game/menus/menus.as is a script of ours. tools/menu_script.py translates it
 * on our side, and add() below puts it at the end of the movie that holds the menus' common classes, in a copy of the
 * player's own file, which the mod loader then serves like a mod's (mods.cpp). So nothing of EA's is in our program or in a
 * release, and the file on the player's disk stays as it is.
 *
 * The script talks to this program through one call that the game has for its old usage statistics,
 * GameTelemetryEventLongString(four texts). With "recomp" as the first text it is ours and gets a text back. Everything
 * else is answered with an empty text, as the game does.
 *
 * NCAA_MENUS=0: the menus as they are. How it fits together: docs/menus.md. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <algorithm>
#include <string>
#include <vector>
#include "inflate.h"
#include "mods.h"
#include "options.h"
#include "menus/menus.inc"
#include "menus/picture.inc"

namespace {
typedef std::vector<uint8_t> Bytes;

uint32_t get(const Bytes& b, size_t at) { return at + 4 <= b.size() ? (uint32_t)b[at] << 24 | b[at + 1] << 16 | b[at + 2] << 8 | b[at + 3] : 0; }
void put(Bytes& b, size_t at, uint32_t v) { for (int i = 0; i < 4; i++) b[at + i] = (uint8_t)(v >> (24 - 8 * i)); }
void more(Bytes& b, uint32_t v) { b.resize(b.size() + 4); put(b, b.size() - 4, v); }
void even(Bytes& b, size_t step) { b.resize((b.size() + step - 1) / step * step); }

/* Is this thing that a picture does a script of ours? Ours has the text "recomp" in its table. */
bool ours(const Bytes& consts, const Bytes& movie, uint32_t record)
{
    const uint32_t code = get(movie, record + 4), count = get(movie, code + 4), table = get(movie, code + 8), items = get(consts, 0x1C), all = get(consts, 0x18);
    if (get(movie, record) != 1 || code + 12ull > movie.size() || movie[code] != 0x88 || table + 4ull * count > movie.size()) return false;
    for (uint32_t i = 0; i < count; i++) {
        const uint32_t n = get(movie, table + 4 * i), at = n < all ? get(consts, items + 8 * (size_t)n + 4) : 0;
        if (at && get(consts, items + 8 * (size_t)n) == 1 && at + 7ull <= consts.size() && !memcmp(&consts[at], "recomp", 7)) return true;
    }
    return false;
}

/* Our script as the last thing that the movie's first picture does. consts: its table of numbers and texts ("Apt1"), movie: the
 * rest ("Apt Data"). Places in both count from their starts; what is moved goes to the end, and the old place stays unused.
 * False, and nothing changed: these are not the files that we know. A script of ours that is in the file already, because a mod was made from
 * a changed one, is left out: two of them call each other without end. */
bool add(Bytes& consts, Bytes& movie)
{
    if (consts.size() < 0x20 || movie.size() < 0x20 || consts.size() > 1u << 24 || movie.size() > 1u << 24 || memcmp(consts.data(), "Apt1", 4) || memcmp(movie.data(), "Apt Data", 8)) return false;
    const uint32_t top = get(consts, 0x14), count = get(consts, 0x18), items = get(consts, 0x1C);
    const uint32_t pictures = get(movie, top + 16), frame = get(movie, top + 20), does = get(movie, frame), table = get(movie, frame + 4);
    if (top + 24ull > movie.size() || !pictures || frame + 8ull > movie.size() || !does || table + 4ull * does > movie.size() || !count || count > 0xFFFF || items + 8ull * count > consts.size()) return false;
    Bytes c = consts, m = movie;
    const uint32_t texts = sizeof menus_texts / sizeof *menus_texts;
    even(c, 16);
    const uint32_t list = (uint32_t)c.size();
    c.resize(list + 8 * (size_t)(count + texts));
    memcpy(&c[list], &consts[items], 8 * (size_t)count);
    for (uint32_t i = 0; i < texts; i++) {
        put(c, list + 8 * (count + i), 1); put(c, list + 8 * (count + i) + 4, (uint32_t)c.size());
        c.insert(c.end(), menus_texts[i], menus_texts[i] + strlen(menus_texts[i]) + 1);
    }
    even(c, 16);
    put(c, 0x18, count + texts); put(c, 0x1C, list);
    even(m, 16);
    const uint32_t code = (uint32_t)m.size();
    m.insert(m.end(), menus_code, menus_code + sizeof menus_code);
    for (const unsigned p : menus_pointers) put(m, code + p, code + get(m, code + p));
    even(m, 4);
    put(m, code + 8, (uint32_t)m.size());                        /* the script's own table: numbers of texts */
    for (uint32_t i = 0; i < texts; i++) more(m, count + i);
    const uint32_t record = (uint32_t)m.size();
    more(m, 1); more(m, code);                                   /* 1: run a script */
    const uint32_t all = (uint32_t)m.size();
    uint32_t kept = 0;
    for (uint32_t i = 0; i < does; i++) if (!ours(consts, movie, get(movie, table + 4 * i))) { more(m, get(movie, table + 4 * i)); kept++; }
    more(m, record);
    even(m, 16);
    put(m, frame, kept + 1); put(m, frame + 4, all);
    consts.swap(c); movie.swap(m);
    return true;
}

bool unpack(const uint8_t* from, size_t size, Bytes& to, size_t most)
{
    Inflate all{ from, from + size, to, most };
    return all.run() && to.size() < most;
}

enum { PICTURE = 2000 };                                         /* also in menus.as. EA's go up to 1305 */
const ncaa_menu_part part = { add, unpack, menus_picture, sizeof menus_picture, menus_picture_bytes, PICTURE };
bool on;
}

void ncaa_menus_start(void)
{
    const char* e = getenv("NCAA_MENUS");
    on = !(e && *e == '0');
    if (on) ncaa_menus = &part;
}

#ifndef NCAA_MENUS_TEST
#include "ppu_recomp.h"
#include "rsx_d3d12_backend.h"

extern "C" {
extern uint8_t* vm_base;
void ppu_register_function(uint64_t addr, void (*fn)(ppu_context*));
void ps3_indirect_call(ppu_context* ctx);
extern PPU_THREAD_LOCAL void (*g_trampoline_fn)(void*);
void ps3_host_quit(const char* why);
extern int ps3_host_exit_code;                                   /* cellSysutil.c */
bool ncaa_report_closing(void);
}

namespace {
/* Places in the official v1.02. */
enum : uint32_t {
    CALL = 0x008A2814, CALL_ENTRY = 0x01C18B30,                  /* the call for the old statistics, and where the game keeps its address */
    OURS = CALL + 4,                                             /* no function of the game begins here */
    ARGUMENTS = 0x0056D5F0, KINDS = 0x017EA540,                  /* (kinds, the script's values, how many, 0, 0, 0, 0): makes them ready to be read */
    TEXT_ARGUMENT = 0x0056CAF0,                                  /* (which) -> text that the script gave */
    TEXT_VALUE = 0x00807FA4,                                     /* (text) -> value for the script, with a copy of the text */
};

uint32_t game(ppu_context* ctx, uint32_t fn, uint32_t with)
{
    ctx->gpr[3] = with; ctx->ctr = fn; ctx->lr = CALL + 0x90;
    ps3_indirect_call(ctx);
    while (g_trampoline_fn) { void (*f)(void*) = g_trampoline_fn; g_trampoline_fn = nullptr; f(ctx); }
    return (uint32_t)ctx->gpr[3];
}

enum { RESTART = 75 };                                           /* exit code: tools/run_game.bat starts the game again */
std::vector<ncaa_mod_entry> list;                                /* the Mods screen: the first row wins, so the other way round than mods.txt */

/* A text that fits on the page beside the list. The launcher has room for all of it. */
static std::string brief(const std::string& s)
{
    if (s.size() <= 150) return s;
    const size_t end = s.rfind(' ', 120);
    return s.substr(0, end == std::string::npos ? 120 : end) + " ... The launcher says more.";
}

/* PC Settings. a: an option, or a page; b: more. */
std::string setting(const std::string& what, const std::string& a, const std::string& b)
{
    std::vector<ncaa_option>& all = ncaa_options();
    const size_t i = strtoul(a.c_str(), NULL, 10);
    if (what == "settings") { ncaa_option_live = rsx_d3d12_backend_option; const char* f = getenv("NCAA_OPTIONS"); ncaa_options_load(f && *f ? f : "run"); return std::to_string(all.size()); }
    if (what == "settings-page") {
        std::vector<std::string> pages;
        for (const ncaa_option& o : all) if (pages.empty() || pages.back() != o.page) pages.push_back(o.page);
        return i < pages.size() ? pages[i] : std::string();
    }
    if (what == "settings-done") { const bool again = ncaa_options_restart(); return !ncaa_options_changed() ? "" : !ncaa_options_save() ? "failed" : again ? "restart" : ""; }
    if (i >= all.size()) return std::string();
    ncaa_option& o = all[i];
    if (what == "setting-choice") { const size_t n = strtoul(b.c_str(), NULL, 10); return n < o.choices.size() ? o.choices[n].second : std::string(); }
    if (what == "setting-set") ncaa_option_set(o, (int)strtod(b.c_str(), NULL));
    if (b == "page") return o.page;
    if (b == "name") return o.label;
    if (b == "about") return o.about;
    if (b == "kind") return o.choices.empty() ? "2" : "1";       /* EA's numbers for a slider and for a choice */
    if (b == "low") return std::to_string(o.low);
    if (b == "high") return std::to_string(o.high);
    if (b == "step") return std::to_string(o.step);
    if (b == "original") return std::to_string(o.original);
    return std::to_string(o.value);
}

/* College Football Revamped that is part of the player's own game files, as tools/check_setup.py found at this start: a row of
 * its own, which cannot be switched off. */
void built_in(std::vector<ncaa_mod_entry>& to)
{
    const char* const dir = getenv("NCAA_OPTIONS");
    FILE* const f = dir && *dir ? fopen((std::string(dir) + "\\edition.txt").c_str(), "rb") : NULL;
    if (!f) return;
    bool cfbr = false; std::string version; char line[512];
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (!strcmp(line, "kind=cfbr")) cfbr = true;
        else if (!strncmp(line, "version=", 8)) version = line + 8;
    }
    fclose(f);
    if (cfbr) to.push_back({ "game-files", "College Football Revamped", true, true, version, "", "Part of your game files. It cannot be switched off.", true });
}

/* What the menus ask for, on the game's thread that runs them. a: a row, b: more. */
std::string command(const std::string& what, const std::string& a, const std::string& b)
{
    if (what != "mod" && what != "setting" && what != "setting-choice" && what != "settings-page") fprintf(stderr, "[menus] %s %s %s\n", what.c_str(), a.c_str(), b.c_str());
    if (!what.compare(0, 7, "setting")) return setting(what, a, b);
    const size_t row = strtoul(a.c_str(), NULL, 10);
    if (what == "exit" || what == "restart") {
        if (what == "restart") ps3_host_exit_code = RESTART;
        ncaa_report_closing(); ps3_host_quit(what == "exit" ? "Quit in the menus" : "restart for the menus");
    }
    else if (what == "main-menu") ncaa_mods_arrived();
    else if (what == "picture") return ncaa_menus_picture ? "yes" : "no";
    else if (what == "mods") {
        list = ncaa_mods_list(); std::reverse(list.begin(), list.end());
        built_in(list);
        /* What the program itself adds to the game. It is no mod on the disk, so it is always there and always fits the program. */
        list.push_back({ "native-options", "Native Options", true, true, "Built in", "", "Mods, Quit and PC Settings. Always on.\n\nThe launcher installs more mods: files that end in .cfbrmod.", true });
        return std::to_string(list.size());
    }
    else if (what == "mods-on") return std::to_string(std::count_if(list.begin(), list.end(), [](const ncaa_mod_entry& m) { return m.on; })) + " of " + std::to_string(list.size()) + " mods";
    else if (what == "mod" && row < list.size()) {
        const ncaa_mod_entry& m = list[row];
        if (b == "name") return m.name;
        if (b == "on") return m.on ? "1" : "0";
        if (b == "locked") return m.locked ? "1" : "0";
        if (b == "version") return m.version;
        if (b == "about") return m.name + (m.version.empty() ? "" : "\n" + m.version) + (m.author.empty() ? "" : "\nby " + m.author) + (!m.problem.empty() ? "\n\nProblem: " + brief(m.problem) : m.about.empty() ? "" : "\n\n" + m.about);
    }
    else if (what == "mod-switch" && row < list.size() && list[row].good && !list[row].locked) list[row].on = !list[row].on;
    else if (what == "mod-move") {
        const size_t to = b == "up" ? row - 1 : row + 1;
        if (row < list.size() && to < list.size() && !list[row].locked && !list[to].locked) { std::swap(list[row], list[to]); return "moved"; }
    }
    else if (what == "mods-done") {
        std::vector<ncaa_mod_entry> all(list.rbegin(), list.rend());
        all.erase(std::remove_if(all.begin(), all.end(), [](const ncaa_mod_entry& m) { return m.locked; }), all.end());
        if (!ncaa_mods_save(all)) return "failed";
        if (ncaa_mods_changed(all)) return "restart";
    }
    return std::string();
}

extern "C" void ncaa_menus_call(ppu_context* ctx)
{
    const uint64_t sp = ctx->gpr[1], lr = ctx->lr;
    const uint32_t frame = (uint32_t)sp - 0x800;                 /* room for a text, and for what the game's functions keep above theirs */
    const uint64_t back = _byteswap_uint64(sp);
    memcpy(vm_base + frame, &back, 8);
    ctx->gpr[1] = frame;
    ctx->gpr[4] = (uint32_t)ctx->gpr[4]; ctx->gpr[5] = 4; ctx->gpr[6] = ctx->gpr[7] = ctx->gpr[8] = ctx->gpr[9] = 0;
    game(ctx, ARGUMENTS, KINDS);
    std::string given[4];
    for (uint32_t i = 0; i < 4; i++) { const char* t = (const char*)vm_base + game(ctx, TEXT_ARGUMENT, i); given[i].assign(t, strnlen(t, 0x400)); }
    std::string answer;
    if (given[0] == "recomp") answer = command(given[1], given[2], given[3]);
    answer.resize(answer.size() < 0x6F0 ? answer.size() : 0x6F0);
    memcpy(vm_base + frame + 0x100, answer.c_str(), answer.size() + 1);
    game(ctx, TEXT_VALUE, frame + 0x100);
    ctx->gpr[1] = sp; ctx->lr = lr;
}
}

/* The game's code finds its functions through a list inside game.dll and asks this program only for an address that is not
 * in there. So the call gets an address of its own: a function registered here for CALL would never run. */
void ncaa_menus_link(void)
{
    if (!on) return;
    uint32_t at; memcpy(&at, vm_base + CALL_ENTRY, 4);
    if (_byteswap_ulong(at) != CALL) { fprintf(stderr, "[menus] another version of the game: the menus cannot reach this program\n"); return; }
    ppu_register_function(OURS, ncaa_menus_call);
    at = _byteswap_ulong(OURS); memcpy(vm_base + CALL_ENTRY, &at, 4);
}
#endif
