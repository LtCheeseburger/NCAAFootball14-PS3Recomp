/* The PC options in run\picture.txt and run\performance.txt: the same files and the same options as in the launcher. options.cpp */
#pragma once
#include <string>
#include <vector>
struct ncaa_option {
    std::string file, page, name, label, about;                      /* name: the variable that tools/run_game.bat sets from the file */
    std::vector<std::pair<std::string, std::string>> choices;        /* value, name. Empty: a number */
    int low, high, step, original, value;                            /* value: which choice, or the number */
    int running;                                                     /* what this start of the game runs with */
};
std::vector<ncaa_option>& ncaa_options(void);                        /* the list, with the values that ncaa_options_load read */
void ncaa_options_load(const std::string& folder);                   /* again from the files. What a file does not name is the original */
void ncaa_option_set(ncaa_option& o, int value);                     /* shows at once where it can */
bool ncaa_options_changed(void);                                     /* since the load */
bool ncaa_options_restart(void);                                     /* a change since the load needs a new start to show */
extern int (*ncaa_option_live)(const char* name, const char* value); /* 1: the running game took it. Not set: it takes none */
bool ncaa_options_save(void);                                        /* the files that changed */
