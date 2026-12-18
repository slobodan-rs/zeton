#pragma once
#include <string>
#include <vector>
#include <map>
#include <cstdint>

#define APP_DIR      "sdmc:/config/zeton"
#define SYSTEMS_INI  APP_DIR "/systems.ini"
#define RECENT_FILE  APP_DIR "/recent.txt"
#define FAV_FILE     APP_DIR "/favorites.txt"
#define BOXART_DIR   APP_DIR "/boxart"
#define ART_CACHE    APP_DIR "/cache/art3"  // bump when the card look changes
#define RETURN_FILE  APP_DIR "/return"  // our cores relaunch us from this
#define LAST_FILE    APP_DIR "/last"    // tab and game of the last launch, to come back to
#define ERROR_FILE   APP_DIR "/error"   // left by our cores when a game did not start
// switch 2 cores are separate builds
#ifdef ZETON_SWITCH2
#define ZETON_CORES  "sdmc:/zeton/switch2/cores"
#else
#define ZETON_CORES  "sdmc:/zeton/cores"
#endif

struct Game {
    std::string path;  // sdmc:/roms/nes/Foo (USA).nes
    std::string file;
    std::string title;
    std::string tags;
    std::string sysId;
    std::string dbName;  // arcade: the set's name in the libretro database
};

struct System {
    std::string id;
    std::string name;
    std::string shortName;
    uint32_t color = 0x808080;
    std::string romDir;
    std::string thumbs;  // libretro-thumbnails system name
    std::vector<std::string> exts;  // lowercase, no dot
    std::vector<std::string> altDirs;  // e.g. "genesis" for md
    std::vector<std::string> cores;  // fceumm -> fceumm_libretro_libnx.nro
    size_t coreIdx = 0;
    bool enabled = true;
    bool pixelPerfect = false;  // whole-number scaling
    bool upscale = true;        // recommended picture: sharp 2D, higher 3D resolution
    bool showFps = false;       // frame counter while playing
    std::vector<Game> games;
};

struct Config {
    std::string coresDir = "sdmc:/retroarch/cores";
    std::string romsRoot = "sdmc:/roms";
    bool showEmpty = false;
    bool autoScrape = true;
    int artKind = 0;  // 0 box art, 1 title screen, 2 screenshot
    bool resume = false;
    bool rowView = true;  // system lists run across the screen, not down
    int joycon = 0;           // detached Joy-Con: 0 auto, 1 one player, 2 two players
    bool syncDirect = false;  // save sync over LDN instead of the Wi-Fi network
    bool syncStates = false;  // save states go along
    std::string language = "en";  // en sr ru it fr es
    std::string theme = "system";  // system | light | dark
    std::vector<System> systems;
    std::vector<std::string> recent;  // newest first
    std::vector<std::string> favorites;

    void load();
    void save() const;
    void loadLists();
    void saveLists() const;
    void scan();
    void setRomsRoot(const std::string& root);

    std::string corePath(const System& s) const;
    bool isZetonCore(const System& s) const;
    std::vector<std::string> romDirs(const System& s) const;
    std::string corePath(const System& s, const std::string& core) const;
    System* systemById(const std::string& id);
    System* systemForPath(const std::string& path);
    bool isFavorite(const std::string& path) const;
    void toggleFavorite(const std::string& path);
    void pushRecent(const std::string& path);
};

bool fileExists(const std::string& path);
void mkdirs(const std::string& path);
Game makeGame(const std::string& path, const std::string& sysId);
