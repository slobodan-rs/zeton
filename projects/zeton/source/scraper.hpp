#pragma once
// box art from libretro-thumbnails, saved to BOXART_DIR/<sys>/<rom>.png
// (or titles/, snaps/); misses leave a .nf file so they are not retried
#include <string>
#include <vector>
#include <atomic>

struct ScrapeJob {
    std::string sysId;
    std::string thumbSystem;  // e.g. "Nintendo - Nintendo Entertainment System"
    std::string romPath;
    std::string romFile;
    std::string title;
    std::string dbName;  // the database's name when the file is named otherwise (arcade sets)
};

namespace scraper {
void start(std::vector<ScrapeJob> jobs);
void stop();
void prioritize(const std::string& romPath);
// 0 box art, 1 title screen, 2 screenshot; the others fill in when it is missing
void setKind(int k);
int getKind();
std::string artDir(const std::string& sysId);
std::string artPath(const std::string& sysId, const std::string& romFile, const char* ext = ".png");
bool missed(const std::string& sysId, const std::string& romFile);

extern std::atomic<int> done, total, found;
extern std::atomic<unsigned> version;  // bumped when a new image lands
extern std::atomic<bool> running;
}
