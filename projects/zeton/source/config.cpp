#include "config.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <sys/stat.h>
#include <cstdlib>
#include <unordered_map>

static std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

static std::string lower(std::string s) {
    for (auto& c : s) c = (char)tolower((unsigned char)c);
    return s;
}

static std::vector<std::string> splitList(const std::string& s) {
    std::vector<std::string> out;
    size_t start = 0;
    while (start <= s.size()) {
        size_t e = s.find(',', start);
        if (e == std::string::npos) e = s.size();
        std::string t = trim(s.substr(start, e - start));
        if (!t.empty()) out.push_back(t);
        start = e + 1;
    }
    return out;
}

static std::string joinList(const std::vector<std::string>& v) {
    std::string s;
    for (size_t i = 0; i < v.size(); i++) { if (i) s += ","; s += v[i]; }
    return s;
}

bool fileExists(const std::string& path) {
    struct stat st;
    return stat(path.c_str(), &st) == 0;
}

void mkdirs(const std::string& path) {
    for (size_t i = 6; i <= path.size(); i++) {
        if (i == path.size() || path[i] == '/') mkdir(path.substr(0, i).c_str(), 0777);
    }
}

// romfs/arcade.txt (tools/arcade-names.py): zip name -> game name, empty for BIOS sets
static const std::unordered_map<std::string, std::string>& arcadeNames() {
    static const std::unordered_map<std::string, std::string> names = [] {
        std::unordered_map<std::string, std::string> m;
        std::string p = "romfs:/arcade.txt";
#ifndef __SWITCH__
        if (const char* r = getenv("ZETON_ROMFS")) p = std::string(r) + "/arcade.txt";
#endif
        if (FILE* f = fopen(p.c_str(), "r")) {
            char line[512];
            while (fgets(line, sizeof line, f)) {
                char* tab = strchr(line, '\t');
                if (!tab) continue;
                *tab = 0;
                size_t n = strlen(tab + 1);
                while (n && (tab[n] == '\n' || tab[n] == '\r')) tab[n--] = 0;
                m[line] = tab + 1;
            }
            fclose(f);
        }
        return m;
    }();
    return names;
}

static const std::string* arcadeName(const std::string& file) {
    std::string base = lower(file.substr(0, file.find_last_of('.')));
    auto it = arcadeNames().find(base);
    return it == arcadeNames().end() ? nullptr : &it->second;
}

Game makeGame(const std::string& path, const std::string& sysId) {
    Game g;
    g.path = path;
    g.sysId = sysId;
    size_t slash = path.find_last_of('/');
    g.file = slash == std::string::npos ? path : path.substr(slash + 1);
    std::string base = g.file;
    size_t dot = base.find_last_of('.');
    if (dot != std::string::npos) base = base.substr(0, dot);
    if (sysId == "arcade")
        if (const std::string* n = arcadeName(g.file))
            if (!n->empty()) {
                g.dbName = *n;
                base = *n;
                // "KOF '98 - The Slugfest / KOF '98 - Dream Match... (NGM-2420)": the first name only
                size_t alt = base.find(" / ");
                if (alt != std::string::npos) {
                    size_t tag = base.find(" (", alt);
                    base.erase(alt, tag == std::string::npos ? std::string::npos : tag - alt);
                }
            }
    size_t tag = std::string::npos;
    for (size_t i = 0; i < base.size(); i++)
        if (base[i] == '(' || base[i] == '[') { tag = i; break; }
    if (tag != std::string::npos && tag > 0) {
        g.title = trim(base.substr(0, tag));
        g.tags = trim(base.substr(tag));
    } else {
        g.title = base;
    }
    return g;
}

static System mk(const char* id, const char* name, const char* shortName, uint32_t color,
                 const char* exts, const char* cores, const char* thumbs, const char* alts = "") {
    System s;
    s.id = id;
    s.name = name;
    s.shortName = shortName;
    s.color = color;
    s.romDir = std::string("sdmc:/roms/") + id;
    s.exts = splitList(exts);
    s.cores = splitList(cores);
    s.thumbs = thumbs;
    s.altDirs = splitList(alts);
    return s;
}

static std::vector<System> defaultSystems() {
    std::vector<System> v = {
        mk("nes",  "Nintendo Entertainment System", "NES",  0xE4202E, "nes,fds,unf,unif,zip,7z", "fceumm,nestopia,mesen", "Nintendo - Nintendo Entertainment System", "famicom"),
        mk("snes", "Super Nintendo",                "SNES", 0x5B4B9E, "sfc,smc,fig,swc,bs,zip,7z", "snes9x,snes9x2010,bsnes", "Nintendo - Super Nintendo Entertainment System", "sfc,superfamicom"),
        mk("gb",   "Game Boy",                      "GB",   0x8BAC0F, "gb,zip,7z", "gambatte,sameboy,mgba", "Nintendo - Game Boy"),
        mk("gbc",  "Game Boy Color",                "GBC",  0x13A39E, "gbc,zip,7z", "gambatte,sameboy,mgba", "Nintendo - Game Boy Color"),
        mk("gba",  "Game Boy Advance",              "GBA",  0x4B3FBF, "gba,zip,7z", "mgba,vba_next,gpsp", "Nintendo - Game Boy Advance"),
        mk("nds",  "Nintendo DS",                   "NDS",  0xA9B0BA, "nds,zip,7z", "melonds,desmume", "Nintendo - Nintendo DS"),
        mk("n64",  "Nintendo 64",                   "N64",  0x1F9E48, "n64,z64,v64,zip,7z", "mupen64plus_next,parallel_n64", "Nintendo - Nintendo 64"),
        mk("md",   "Sega Mega Drive / Genesis",     "MD",   0x1D1D21, "md,gen,smd,bin,zip,7z", "genesis_plus_gx,picodrive", "Sega - Mega Drive - Genesis", "genesis,megadrive,mega-drive"),
        mk("sms",  "Sega Master System",            "SMS",  0xC8102E, "sms,zip,7z", "genesis_plus_gx,picodrive", "Sega - Master System - Mark III", "master-system,mastersystem"),
        mk("gg",   "Sega Game Gear",                "GG",   0x2D3E8C, "gg,zip,7z", "genesis_plus_gx", "Sega - Game Gear", "game-gear,gamegear"),
        mk("pce",  "PC Engine / TurboGrafx-16",     "PCE",  0xF08A24, "pce,cue,chd,zip,7z", "mednafen_pce_fast,mednafen_pce", "NEC - PC Engine - TurboGrafx 16", "pcengine,tg16,turbografx"),
        mk("psx",  "PlayStation",                   "PS1",  0xB8B8BE, "cue,chd,pbp,m3u,iso", "pcsx_rearmed,swanstation", "Sony - PlayStation", "ps1,playstation"),
        mk("dc",   "Sega Dreamcast",                "DC",   0xE8571E, "chd,cdi,gdi,m3u", "flycast", "Sega - Dreamcast", "dreamcast"),
        mk("arcade","Arcade (FBNeo)",               "ARC",  0xD4AF37, "zip,7z", "fbneo,mame2003_plus", "FBNeo - Arcade Games", "fbneo,mame"),
    };
    return v;
}

void Config::load() {
    systems = defaultSystems();
    mkdirs(APP_DIR);

    FILE* f = fopen(SYSTEMS_INI, "r");
    if (!f) { save(); loadLists(); return; }

    std::map<std::string, std::map<std::string, std::string>> ini;
    std::vector<std::string> order;
    std::string section;
    char line[1024];
    while (fgets(line, sizeof line, f)) {
        std::string l = trim(line);
        if (l.empty() || l[0] == ';' || l[0] == '#') continue;
        if (l[0] == '[') {
            size_t e = l.find(']');
            section = lower(trim(l.substr(1, e == std::string::npos ? std::string::npos : e - 1)));
            if (section != "general" && !ini.count(section)) order.push_back(section);
            ini[section];
            continue;
        }
        size_t eq = l.find('=');
        if (eq == std::string::npos) continue;
        ini[section][lower(trim(l.substr(0, eq)))] = trim(l.substr(eq + 1));
    }
    fclose(f);

    auto& g = ini["general"];
    if (g.count("cores_dir")) coresDir = g["cores_dir"];
    if (g.count("roms_root") && !g["roms_root"].empty()) romsRoot = g["roms_root"];
    while (romsRoot.size() > 6 && romsRoot.back() == '/') romsRoot.pop_back();
    for (auto& d : systems) d.romDir = romsRoot + "/" + d.id;
    if (g.count("show_empty")) showEmpty = g["show_empty"] == "1" || lower(g["show_empty"]) == "true";
    if (g.count("theme")) {
        std::string t = lower(g["theme"]);
        theme = (t == "light" || t == "dark") ? t : "system";
    }
    if (g.count("language")) {
        std::string l = lower(g["language"]);
        language = (l == "sr" || l == "ru" || l == "it" || l == "fr" || l == "es") ? l : "en";
    }
    if (g.count("list_view")) rowView = g["list_view"] != "vertical";
    if (g.count("art")) artKind = g["art"] == "title" ? 1 : g["art"] == "snap" ? 2 : 0;
    if (g.count("sync")) syncDirect = g["sync"] == "direct";
    if (g.count("joycon")) joycon = g["joycon"] == "one" ? 1 : g["joycon"] == "two" ? 2 : 0;
    if (g.count("sync_states")) syncStates = g["sync_states"] == "1";
    if (g.count("resume")) resume = !(g["resume"] == "0" || lower(g["resume"]) == "false");
    if (g.count("auto_scrape")) autoScrape = !(g["auto_scrape"] == "0" || lower(g["auto_scrape"]) == "false");
    while (!coresDir.empty() && coresDir.back() == '/') coresDir.pop_back();

    // ini order = tab order
    std::vector<System> result;
    for (auto& id : order) {
        auto& kv = ini[id];
        System s;
        System* def = nullptr;
        for (auto& d : systems) if (d.id == id) def = &d;
        if (def) s = *def; else { s.id = id; s.name = id; s.shortName = id; s.romDir = romsRoot + "/" + id; }
        if (kv.count("enabled")) s.enabled = !(kv["enabled"] == "0" || lower(kv["enabled"]) == "false");
        if (kv.count("name")) s.name = kv["name"];
        if (kv.count("short")) s.shortName = kv["short"];
        if (kv.count("color")) {
            uint32_t c = (uint32_t)strtoul(kv["color"].c_str() + (kv["color"][0] == '#'), nullptr, 16);
            // colours older versions wrote as defaults give way to the current ones
            static const std::vector<std::pair<std::string, uint32_t>> oldDefaults = {
                {"snes", 0x7B5CD6}, {"snes", 0x3060C0}, {"gbc", 0x2EA8E0}, {"nds", 0x9AA3AD},
                {"md", 0x2B2B2B},   {"gg", 0x2F4F9E},   {"psx", 0x6E6E78}};
            bool old = false;
            for (auto& od : oldDefaults) old |= od.first == id && od.second == c;
            if (!(old && def)) s.color = c;
        }
        if (kv.count("rom_dir")) s.romDir = kv["rom_dir"];
        if (kv.count("integer_scale")) s.pixelPerfect = !(kv["integer_scale"] == "0" || lower(kv["integer_scale"]) == "false");
        if (kv.count("upscale")) s.upscale = !(kv["upscale"] == "0" || lower(kv["upscale"]) == "false");
        if (kv.count("show_fps")) s.showFps = kv["show_fps"] == "1" || lower(kv["show_fps"]) == "true";
        if (kv.count("thumbnails")) s.thumbs = kv["thumbnails"];
        if (kv.count("extensions")) { s.exts = splitList(lower(kv["extensions"])); }
        if (kv.count("cores")) s.cores = splitList(kv["cores"]);
        if (kv.count("core")) {
            auto it = std::find(s.cores.begin(), s.cores.end(), kv["core"]);
            if (it == s.cores.end()) { s.cores.insert(s.cores.begin(), kv["core"]); s.coreIdx = 0; }
            else s.coreIdx = it - s.cores.begin();
        }
        while (!s.romDir.empty() && s.romDir.back() == '/') s.romDir.pop_back();
        result.push_back(s);
    }
    for (auto& d : systems) {
        bool seen = false;
        for (auto& id : order) if (id == d.id) seen = true;
        if (!seen) result.push_back(d);
    }
    systems = result;
    loadLists();
}

void Config::save() const {
    mkdirs(APP_DIR);
    FILE* f = fopen(SYSTEMS_INI, "w");
    if (!f) return;
    fprintf(f, "; Zeton systems config. Tab order follows section order.\n");
    fprintf(f, "; Cores are looked up as <cores_dir>/<core>_libretro_libnx.nro\n");
    fprintf(f, "; Set enabled=0 to hide a system. Add your own [section] for new systems.\n\n");
    fprintf(f, "; auto_scrape: download missing box art from thumbnails.libretro.com\n");
    fprintf(f, "; theme: system (follow the console's theme), light or dark\n");
    fprintf(f, "; roms_root: platforms without their own rom_dir use <roms_root>/<platform>\n");
    fprintf(f, "; language: en, sr (Serbian, Cyrillic), ru, it, fr or es\n");
    fprintf(f, "; resume: with Zeton cores, continue a game where you left off\n");
    fprintf(f, "; list_view: horizontal or vertical (the system lists)\n");
    fprintf(f, "; sync: wifi or direct (save sync), sync_states: 1 to sync save states too\n");
    fprintf(f, "; art: box, title or snap (the others are used when it is missing)\n");
    fprintf(f, "; integer_scale=1 (per platform): pixel perfect, scale games by whole numbers only\n");
    fprintf(f, "; upscale=0 (per platform): the emulator's own picture instead of the recommended one\n");
    fprintf(f, "; show_fps=1 (per platform): frames per second in the corner while playing\n");
    fprintf(f, "[general]\ncores_dir=%s\nroms_root=%s\nshow_empty=%d\nauto_scrape=%d\nresume=%d\nart=%s\ntheme=%s\nlanguage=%s\nlist_view=%s\nsync=%s\nsync_states=%d\njoycon=%s\n\n", coresDir.c_str(),
            romsRoot.c_str(), showEmpty ? 1 : 0, autoScrape ? 1 : 0, resume ? 1 : 0,
            artKind == 1 ? "title" : artKind == 2 ? "snap" : "box", theme.c_str(), language.c_str(), rowView ? "horizontal" : "vertical",
            syncDirect ? "direct" : "wifi", syncStates ? 1 : 0, joycon == 1 ? "one" : joycon == 2 ? "two" : "auto");
    for (auto& s : systems) {
        fprintf(f, "[%s]\n", s.id.c_str());
        fprintf(f, "name=%s\nshort=%s\ncolor=%06X\n", s.name.c_str(), s.shortName.c_str(), (unsigned)s.color);
        // only written when it differs from the default
        if (s.romDir != romsRoot + "/" + s.id) fprintf(f, "rom_dir=%s\n", s.romDir.c_str());
        fprintf(f, "extensions=%s\ncores=%s\nthumbnails=%s\n", joinList(s.exts).c_str(), joinList(s.cores).c_str(),
                s.thumbs.c_str());
        if (!s.cores.empty()) fprintf(f, "core=%s\n", s.cores[s.coreIdx].c_str());
        if (!s.enabled) fprintf(f, "enabled=0\n");
        if (s.pixelPerfect) fprintf(f, "integer_scale=1\n");
        if (!s.upscale) fprintf(f, "upscale=0\n");
        if (s.showFps) fprintf(f, "show_fps=1\n");
        fprintf(f, "\n");
    }
    fclose(f);
}

static std::vector<std::string> readLines(const char* path) {
    std::vector<std::string> v;
    FILE* f = fopen(path, "r");
    if (!f) return v;
    char line[1024];
    while (fgets(line, sizeof line, f)) {
        std::string l = trim(line);
        if (!l.empty()) v.push_back(l);
    }
    fclose(f);
    return v;
}

static void writeLines(const char* path, const std::vector<std::string>& v) {
    FILE* f = fopen(path, "w");
    if (!f) return;
    for (auto& l : v) fprintf(f, "%s\n", l.c_str());
    fclose(f);
}

void Config::loadLists() {
    recent = readLines(RECENT_FILE);
    if (recent.size() > 10) recent.resize(10);
    favorites = readLines(FAV_FILE);
}

void Config::saveLists() const {
    mkdirs(APP_DIR);
    writeLines(RECENT_FILE, recent);
    writeLines(FAV_FILE, favorites);
}

static void scanDir(const std::string& dir, const System& s, std::vector<Game>& out, int depth) {
    DIR* d = opendir(dir.c_str());
    if (!d) return;
    struct dirent* e;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        std::string full = dir + "/" + e->d_name;
        bool isDir = e->d_type == DT_DIR;
        if (e->d_type == DT_UNKNOWN) {
            struct stat st;
            isDir = stat(full.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
        }
        if (isDir) {
            if (depth < 2) scanDir(full, s, out, depth + 1);
            continue;
        }
        const char* dot = strrchr(e->d_name, '.');
        if (!dot) continue;
        std::string ext = lower(dot + 1);
        if (std::find(s.exts.begin(), s.exts.end(), ext) == s.exts.end()) continue;
        if (s.id == "arcade") {
            const std::string* n = arcadeName(e->d_name);
            if (n && n->empty()) continue;  // a BIOS set
        }
        out.push_back(makeGame(full, s.id));
    }
    closedir(d);
}

void Config::setRomsRoot(const std::string& root) {
    std::string r = root;
    while (r.size() > 6 && r.back() == '/') r.pop_back();
    for (auto& s : systems)
        if (s.romDir == romsRoot + "/" + s.id) s.romDir = r + "/" + s.id;
    romsRoot = r;
}

void Config::scan() {
    for (auto& s : systems) {
        s.games.clear();
        if (!s.enabled) continue;
        for (auto& d : romDirs(s)) scanDir(d, s, s.games, 0);
        std::sort(s.games.begin(), s.games.end(), [](const Game& a, const Game& b) {
            int c = strcasecmp(a.title.c_str(), b.title.c_str());
            return c ? c < 0 : strcasecmp(a.file.c_str(), b.file.c_str()) < 0;
        });
    }
}

std::string Config::corePath(const System& s, const std::string& core) const {
    std::string file = "/" + core + "_libretro_libnx.nro";
    if (fileExists(ZETON_CORES + file)) return ZETON_CORES + file;  // ours, returns here
    return coresDir + file;
}

bool Config::isZetonCore(const System& s) const {
    return corePath(s).compare(0, strlen(ZETON_CORES), ZETON_CORES) == 0;
}

std::vector<std::string> Config::romDirs(const System& s) const {
    std::vector<std::string> v{s.romDir};
    if (s.romDir != romsRoot + "/" + s.id) return v;
    for (auto& a : s.altDirs) {
        std::string d = romsRoot + "/" + a;
        struct stat st;
        if (stat(d.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) v.push_back(d);
    }
    return v;
}

std::string Config::corePath(const System& s) const {
    if (s.cores.empty()) return "";
    return corePath(s, s.cores[s.coreIdx]);
}

System* Config::systemById(const std::string& id) {
    for (auto& s : systems) if (s.id == id) return &s;
    return nullptr;
}

System* Config::systemForPath(const std::string& path) {
    // longest prefix wins
    System* best = nullptr;
    size_t bestLen = 0;
    for (auto& s : systems) {
        for (auto& d : romDirs(s)) {
            if (path.size() > d.size() && path.compare(0, d.size(), d) == 0 && path[d.size()] == '/' &&
                d.size() > bestLen) {
                best = &s;
                bestLen = d.size();
            }
        }
    }
    return best;
}

bool Config::isFavorite(const std::string& path) const {
    return std::find(favorites.begin(), favorites.end(), path) != favorites.end();
}

void Config::toggleFavorite(const std::string& path) {
    auto it = std::find(favorites.begin(), favorites.end(), path);
    if (it != favorites.end()) favorites.erase(it);
    else favorites.push_back(path);
    saveLists();
}

void Config::pushRecent(const std::string& path) {
    auto it = std::find(recent.begin(), recent.end(), path);
    if (it != recent.end()) recent.erase(it);
    recent.insert(recent.begin(), path);
    if (recent.size() > 10) recent.resize(10);
    saveLists();
}
