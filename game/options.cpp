/* The PC options (options.h). The list is menus/options.inc. A file has lines NAME=VALUE; lines that are not ours stay in it. */
#define NOMINMAX
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <algorithm>
#include "options.h"

namespace {
const char LIST[] =
#include "menus/options.inc"
;
std::vector<ncaa_option> all;
std::vector<int> loaded;
std::string folder;

std::string trim(const std::string& t)
{
    const size_t a = t.find_first_not_of(" \t\r\n"), b = t.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? std::string() : t.substr(a, b - a + 1);
}

std::vector<std::string> split(const std::string& t, char at)
{
    std::vector<std::string> out;
    for (size_t i = 0;;) { const size_t n = t.find(at, i); out.push_back(trim(t.substr(i, n == std::string::npos ? n : n - i))); if (n == std::string::npos) return out; i = n + 1; }
}

/* A value's text as our number. Anything that is not understood is the original, as in the program itself. */
int value_of(const ncaa_option& o, const std::string& t)
{
    char* end; const long n = strtol(t.c_str(), &end, 10);
    for (size_t i = 0; i < o.choices.size(); i++) if (o.choices[i].first == t) return (int)i;
    return !o.choices.empty() || t.empty() || *end ? o.original : (int)std::min<long>(std::max<long>(n, o.low), o.high);
}

std::string text_of(const ncaa_option& o) { return o.choices.empty() ? std::to_string(o.value) : o.choices[o.value].first; }

void make(void)
{
    std::string file, page;
    for (const std::string& l : split(LIST, '\n')) {
        if (l.empty() || l[0] == '#') continue;
        if (!l.compare(0, 5, "file ")) { file = l.substr(5); continue; }
        if (!l.compare(0, 5, "page ")) { page = l.substr(5); continue; }
        const std::vector<std::string> p = split(l, '|');
        if (p.size() < 4) continue;
        ncaa_option o = { file, page, p[0], p[1], p[2], {}, 0, 0, 1, 0, 0 };
        if (sscanf(p[3].c_str(), "%d to %d step %d", &o.low, &o.high, &o.step) == 3) o.original = p.size() > 4 ? atoi(p[4].c_str()) : o.low;
        else for (const std::string& c : split(p[3], ';')) { const size_t e = c.find('='); o.choices.emplace_back(trim(c.substr(0, e)), trim(c.substr(e + 1))); }
        o.value = o.running = o.original;
        if (const char* v = getenv(o.name.c_str())) o.running = value_of(o, v);
        all.push_back(o);
    }
}

std::string read(const std::string& path)
{
    std::string t;
    if (FILE* f = fopen(path.c_str(), "rb")) { char b[4096]; for (size_t n; (n = fread(b, 1, sizeof b, f)) > 0;) t.append(b, n); fclose(f); }
    return t;
}

/* A name and a value, or an empty name. */
std::pair<std::string, std::string> pair(const std::string& line)
{
    const size_t e = line.find('=');
    return e == std::string::npos ? std::pair<std::string, std::string>() : std::make_pair(trim(line.substr(0, e)), trim(line.substr(e + 1)));
}
}

std::vector<ncaa_option>& ncaa_options(void) { if (all.empty()) make(); return all; }

void ncaa_options_load(const std::string& from)
{
    folder = from; loaded.clear();
    for (ncaa_option& o : ncaa_options()) {
        o.value = o.original;
        for (const std::string& l : split(read(folder + "\\" + o.file), '\n')) {
            const auto p = pair(l);
            if (p.first == o.name) o.value = value_of(o, p.second);
        }
        loaded.push_back(o.value);
    }
}

int (*ncaa_option_live)(const char* name, const char* value);

void ncaa_option_set(ncaa_option& o, int value)
{
    if (value == o.value || (o.choices.empty() ? value < o.low || value > o.high : value < 0 || value >= (int)o.choices.size())) return;
    o.value = value;
    if (ncaa_option_live && ncaa_option_live(o.name.c_str(), text_of(o).c_str())) o.running = value;
}

bool ncaa_options_restart(void)
{
    for (size_t i = 0; i < all.size() && i < loaded.size(); i++) if (all[i].value != loaded[i] && all[i].value != all[i].running) return true;
    return false;
}

bool ncaa_options_changed(void)
{
    for (size_t i = 0; i < all.size() && i < loaded.size(); i++) if (all[i].value != loaded[i]) return true;
    return false;
}

bool ncaa_options_save(void)
{
    bool good = true;
    CreateDirectoryA(folder.c_str(), NULL);
    std::vector<std::string> done;
    for (size_t i = 0; i < all.size() && i < loaded.size(); i++) {
        const std::string& file = all[i].file;
        if (all[i].value == loaded[i] || std::find(done.begin(), done.end(), file) != done.end()) continue;
        done.push_back(file);
        std::string text;
        for (const ncaa_option& o : all) if (o.file == file) text += o.name + "=" + text_of(o) + "\n";
        for (const std::string& l : split(read(folder + "\\" + file), '\n')) {
            const auto p = pair(l);
            if (!l.empty() && std::none_of(all.begin(), all.end(), [&](const ncaa_option& o) { return o.file == file && o.name == p.first; })) text += l + "\n";
        }
        const std::string to = folder + "\\" + file, part = to + ".part";
        FILE* f = fopen(part.c_str(), "wb");
        bool ok = f && fwrite(text.data(), 1, text.size(), f) == text.size();
        if (f && fclose(f)) ok = false;
        if (!ok || !MoveFileExA(part.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING)) { good = false; continue; }
        for (size_t k = 0; k < all.size(); k++) if (all[k].file == file) loaded[k] = all[k].value;
    }
    return good;
}
