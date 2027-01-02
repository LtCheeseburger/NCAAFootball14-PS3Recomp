/* The mod loader (mods.cpp), and our entries in the game's menus (menus.cpp). */
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string>
#include <vector>
void        ncaa_mods_start(const char* disc, const char* update, const char* program);   /* before anything opens a game file */
void        ncaa_mods_arrived(void);                                 /* the main menu is there */
void        ncaa_mods_closed(bool frozen);                           /* the player closed the window */
const char* ncaa_mods_recent(void);                                  /* the files of mods that the game read last, for reports */
const char* ncaa_mods_names(void);                                   /* "cfbr, grass" or "none", for reports */
struct ncaa_mod_entry { std::string id, name; bool on, good; std::string version, author, about; bool locked = false; std::string problem; };   /* good: its mod.json has a name. locked: menus.cpp. problem: what went wrong with it at this start */
std::vector<ncaa_mod_entry> ncaa_mods_list(void);                    /* all installed mods, in the order of mods.txt: the later one wins */
bool        ncaa_mods_save(const std::vector<ncaa_mod_entry>& all);
bool        ncaa_mods_changed(const std::vector<ncaa_mod_entry>& all);   /* not what this start runs with */
void        ncaa_mods_words(uint8_t* memory, uint32_t size);         /* the texts that mods change in the game's program, once it is loaded */
std::string ncaa_mod_file(const std::string& path);                  /* the mod's file for one of the game's, or the same path */

struct ncaa_menu_part {
    bool (*add)(std::vector<uint8_t>& consts, std::vector<uint8_t>& movie);                  /* put our script into a menu file */
    bool (*unpack)(const uint8_t* from, size_t size, std::vector<uint8_t>& to, size_t most);  /* zlib */
    const uint8_t* picture; size_t picture_size, picture_bytes;      /* that of the Mods tile, packed and unpacked */
    uint32_t picture_number;
};
extern const ncaa_menu_part* ncaa_menus;                             /* null: the menus as they are. Set before ncaa_mods_start */
extern bool ncaa_menus_picture;                                      /* our picture is among the game's */
void ncaa_menus_start(void);
void ncaa_menus_link(void);                                          /* when the game's program and its list of functions are there */
void ncaa_memory_link(void);                                         /* memory.cpp: the same */
