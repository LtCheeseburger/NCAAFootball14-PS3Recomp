/* The mod loader (mods.cpp). */
#pragma once
#include <string>
void        ncaa_mods_start(const char* disc, const char* update);   /* before anything opens a game file */
const char* ncaa_mods_names(void);                                   /* "cfbr, grass" or "none", for reports */
std::string ncaa_mod_file(const std::string& path);                  /* the mod's file for one of the game's, or the same path */
