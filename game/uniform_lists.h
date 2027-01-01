/* The lists of uniform parts, for the mod loader (mods.cpp). Each team has one, an XML text: <TEAM>_MixAndMatch. It names the
 * team's presets (officialType) and the parts to choose from (part: a helmet, a jersey ...) with the file of each
 * (bigfile) and the presets that wear it (official). The game adds up to ten more lists to it, <TEAM>_Pack0_MixAndMatch to _Pack9_.
 *
 * A mod with a new preset brings the whole list of its team with one more preset in it. Two such mods would leave only the
 * presets of one. So merge() takes what a mod changed against the list that it was made from, and puts that into the list
 * that is there by now. Nothing in here opens a file. */
#pragma once
#include <ctype.h>
#include <algorithm>
#include <functional>
#include <set>
#include <string>
#include <vector>

namespace uniform_lists {

struct Part { std::string type, file, key, head, inside; std::vector<std::string> presets; };   /* key: which part it is. head, inside: its XML without the presets */
struct List { std::vector<std::string> types, presets; std::vector<Part> parts; bool good = false, mended = false; };

inline bool has(const std::vector<std::string>& v, const std::string& s) { return std::find(v.begin(), v.end(), s) != v.end(); }

/* In capitals, and with one space where there are more: for comparing. */
inline std::string flat(const std::string& s)
{
    std::string o;
    for (const char c : s) {
        if (isspace((unsigned char)c)) { if (!o.empty() && o.back() != ' ' && o.back() != '>') o += ' '; continue; }
        if ((c == '/' || c == '>') && !o.empty() && o.back() == ' ') o.pop_back();
        o += (char)toupper((unsigned char)c);
    }
    return o;
}

/* One tag: from '<' to '>', its name, and whether it ends itself. */
struct Tag {
    std::string all, name; bool close = false, single = false;
    std::string get(const char* what) const
    {
        for (size_t i = name.size() + 1; i < all.size(); i++) {
            while (i < all.size() && isspace((unsigned char)all[i])) i++;
            const size_t eq = all.find('=', i);
            if (eq == std::string::npos) break;
            size_t end = eq; while (end > i && isspace((unsigned char)all[end - 1])) end--;
            const size_t a = all.find_first_of("\"'", eq);
            if (a == std::string::npos) break;
            const size_t z = all.find(all[a], a + 1);
            if (z == std::string::npos) break;
            if (!all.compare(i, end - i, what)) return all.substr(a + 1, z - a - 1);
            i = z;
        }
        return std::string();
    }
};

/* The next tag at `at`, which goes behind it. Comments and the line <?xml ...?> are passed over. False: there is none, or it does not end. */
inline bool next_tag(const std::string& x, size_t& at, Tag& t)
{
    for (;;) {
        at = x.find('<', at);
        if (at == std::string::npos) return false;
        const bool note = !x.compare(at, 4, "<!--"), about = !x.compare(at, 2, "<?");
        if (!note && !about) break;
        const size_t end = x.find(note ? "-->" : "?>", at);
        if (end == std::string::npos) return false;
        at = end + (note ? 3 : 2);
    }
    size_t end = at + 1; char in = 0;
    for (; end < x.size() && (in || x[end] != '>'); end++) { if (in) { if (x[end] == in) in = 0; } else if (x[end] == '"' || x[end] == '\'') in = x[end]; else if (x[end] == '<') return false; }
    if (end >= x.size()) return false;
    t = Tag();
    t.all = x.substr(at, end + 1 - at);
    t.close = t.all[1] == '/'; t.single = t.all[t.all.size() - 2] == '/';
    size_t a = t.close ? 2 : 1, z = a;
    while (z < t.all.size() && !isspace((unsigned char)t.all[z]) && t.all[z] != '/' && t.all[z] != '>') z++;
    t.name = t.all.substr(a, z - a);
    if (!t.close) t.all = "<" + t.all.substr(a);                 /* get() counts from the name */
    at = end + 1;
    return !t.name.empty();
}

inline bool looks_like_one(const std::string& x) { return x.find("<officialType") != std::string::npos || x.find("<partType") != std::string::npos; }

/* good: it is a list. mended: a tag had no end, as in two of the lists of College Football Revamped. The game does not mind. */
inline List read(const std::string& x)
{
    List l; Tag t; size_t at = 0; Part p; std::string id; bool in = false, ended = false;
    if (!next_tag(x, at, t) || t.close) return l;
    const std::string root = t.name;
    const auto keep = [&] {
        in = false;
        p.key = flat(id + "|" + p.file);
        int same = 0;
        for (const Part& o : l.parts) if (o.key == p.key || !o.key.compare(0, p.key.size() + 1, p.key + "#")) same++;
        if (same) p.key += "#" + std::to_string(same);
        l.parts.push_back(p);
    };
    l.good = true;
    if (t.single) return l;
    while (!ended && next_tag(x, at, t)) {
        if (t.close) {
            if (in && t.name == "part") keep();
            else if (t.name == root) ended = true;
        }
        else if (t.name == "part") {
            if (in) { keep(); l.mended = true; }
            p = Part(); p.head = t.all; p.type = t.get("type"); in = true;
            id = p.type + "|" + t.get("shade") + "|" + t.get("name");
            if (t.single) { p.head.replace(p.head.size() - 2, 2, ">"); keep(); }
        }
        else if (in && t.name == "official") { if (!has(p.presets, t.get("name"))) p.presets.push_back(t.get("name")); }
        else if (in) {
            if (t.name == "bigfile") p.file = t.get("name");
            p.inside += "    " + t.all + (t.single ? "" : "</" + t.name + ">") + "\n";
        }
        else if (t.name == "partType") { if (!has(l.types, t.get("name"))) l.types.push_back(t.get("name")); }
        else if (t.name == "officialType") { if (!has(l.presets, t.get("name"))) l.presets.push_back(t.get("name")); }
    }
    if (in) { keep(); l.mended = true; }
    if (!ended) l.mended = true;
    return l;
}

inline std::string write(const List& l)
{
    std::string x = "<?xml version=\"1.0\" ?><root>\n";
    for (const std::string& t : l.types) x += "  <partType name=\"" + t + "\"/>\n";
    for (const std::string& p : l.presets) x += "  <officialType name=\"" + p + "\"/>\n";
    for (const Part& p : l.parts) {
        x += "  " + p.head + "\n" + p.inside;
        for (const std::string& o : p.presets) x += "    <official name=\"" + o + "\"/>\n";
        x += "  </part>\n";
    }
    return x + "</root>\n";
}

/* What a preset wears: the keys of its parts. */
inline std::set<std::string> wears(const List& l, const std::string& preset)
{
    std::set<std::string> all;
    for (const Part& p : l.parts) if (has(p.presets, preset)) all.insert(p.key);
    return all;
}
inline const Part* find(const List& l, const std::string& key) { for (const Part& p : l.parts) if (p.key == key) return &p; return nullptr; }
inline bool same_part(const Part& a, const Part& b) { return flat(a.inside) == flat(b.inside); }

/* 0: nothing in common, 1: the same. */
inline double alike(const List& a, const List& b)
{
    const auto all = [](const List& l) {
        std::set<std::string> s;
        for (const std::string& p : l.presets) s.insert("preset " + p);
        for (const Part& p : l.parts) { s.insert("part " + p.key + flat(p.inside)); for (const std::string& o : p.presets) s.insert("wears " + p.key + " " + o); }
        return s;
    };
    const std::set<std::string> x = all(a), y = all(b);
    size_t both = 0;
    for (const std::string& s : x) both += y.count(s);
    return x.empty() && y.empty() ? 1 : (double)both / (double)(x.size() + y.size() - both);
}

/* `now` with what somebody changed between `from` and `mod`. The presets that they made or changed are as in `mod`, and every
 * other one stays as it is in `now`. extra: `mod` is an extra list, made from nothing. Where it has parts for a preset that is
 * there already, only the parts of the same type give way: a new helmet for "Home" leaves the jersey of "Home" alone. */
inline List merge(List now, const List& from, const List& mod, bool extra = false)
{
    for (const std::string& t : mod.types) if (!has(now.types, t)) now.types.push_back(t);
    std::set<std::string> theirs;
    for (const std::string& p : mod.presets) if (!has(from.presets, p) || wears(from, p) != wears(mod, p)) theirs.insert(p);
    const auto take_off = [&](const std::string& p) {
        std::set<std::string> types;
        for (const Part& q : mod.parts) if (has(q.presets, p)) types.insert(flat(q.type));
        for (Part& q : now.parts) if (!extra || types.count(flat(q.type))) q.presets.erase(std::remove(q.presets.begin(), q.presets.end(), p), q.presets.end());
    };
    for (const std::string& p : from.presets) {
        if (has(mod.presets, p) || !has(now.presets, p) || wears(now, p) != wears(from, p)) continue;
        now.presets.erase(std::find(now.presets.begin(), now.presets.end(), p));      /* they took it out, and nobody else changed it */
        take_off(p);
    }
    /* A new one goes behind the one that it follows in theirs, or to the end. Never to the front: the game takes the first one for what the
     * team wears by itself, and would show its name over the home uniform. */
    for (size_t i = 0; i < mod.presets.size(); i++) {
        if (has(now.presets, mod.presets[i]) || !theirs.count(mod.presets[i])) continue;
        const auto before = i ? std::find(now.presets.begin(), now.presets.end(), mod.presets[i - 1]) : now.presets.end();
        now.presets.insert(before == now.presets.end() ? before : before + 1, mod.presets[i]);
    }
    for (const std::string& p : theirs) take_off(p);
    for (const Part& p : mod.parts) {
        std::vector<std::string> worn;
        for (const std::string& o : p.presets) if (theirs.count(o)) worn.push_back(o);
        const Part* const old = find(from, p.key);
        Part* const mine = const_cast<Part*>(find(now, p.key));
        if (!mine) {
            if (old && worn.empty()) continue;                   /* not theirs, and the list has gone on without it */
            now.parts.push_back(p); now.parts.back().presets = worn;
            continue;
        }
        if (!old || !same_part(*old, p)) { mine->head = p.head; mine->inside = p.inside; }
        mine->presets.insert(mine->presets.end(), worn.begin(), worn.end());
    }
    return now;
}

/* The name in a tag of a part, such as its scene, the 3D model in the file. */
inline std::string named(const Part& p, const char* tag)
{
    Tag t; size_t at = 0;
    while (next_tag(p.inside, at, t)) if (!t.close && t.name == tag) return t.get("name");
    return std::string();
}

/* Takes out the parts whose file nobody has, or whose file is without the 3D model that the part names: the game waits for that one for
 * ever. Then the presets that have no jersey without them. Only what a mod brought: EA's own lists have parts without a file too, and
 * they stay as they are in `before`. Returns the names of those files. */
struct Gone { std::vector<std::string> nowhere, no_model; };
inline Gone only_known(List& l, const List& before, const std::function<bool(const Part&)>& there, const std::function<bool(const Part&)>& model)
{
    Gone gone; std::set<std::string> bare;
    for (size_t i = 0; i < l.parts.size(); ) {
        Part& p = l.parts[i];
        const Part* const own = find(before, p.key);
        const bool is = p.file.empty() || own || there(p);
        if (p.file.empty() || (own && same_part(*own, p)) || (is && model(p))) { i++; continue; }
        std::vector<std::string>& g = is ? gone.no_model : gone.nowhere;
        if (!has(g, p.file)) g.push_back(p.file);
        if (own) { p.head = own->head; p.inside = own->inside; i++; continue; }      /* changed by a mod: back to what it was */
        if (flat(p.type) == "JERSEY") bare.insert(p.presets.begin(), p.presets.end());
        l.parts.erase(l.parts.begin() + (std::ptrdiff_t)i);
    }
    for (const Part& p : l.parts) if (flat(p.type) == "JERSEY") for (const std::string& o : p.presets) bare.erase(o);
    for (const std::string& o : bare) {
        l.presets.erase(std::remove(l.presets.begin(), l.presets.end(), o), l.presets.end());
        for (Part& p : l.parts) p.presets.erase(std::remove(p.presets.begin(), p.presets.end(), o), p.presets.end());
    }
    return gone;
}

}   /* namespace uniform_lists */
