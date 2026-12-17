#include "scraper.hpp"
#include "config.hpp"
#include "version.hpp"
#include <SDL.h>
#include <curl/curl.h>
#include <cstdio>
#include <mutex>
#include <sys/stat.h>
#include <ctime>
#include <map>
#include <unordered_map>
#include <cstring>
#include <algorithm>

namespace scraper {

std::atomic<int> done{0}, total{0}, found{0};
std::atomic<unsigned> version{0};
std::atomic<bool> running{false};

static std::atomic<bool> stopFlag{false};
static SDL_Thread* thread = nullptr;
static std::vector<ScrapeJob> queue;
static std::mutex mtx;
static std::string priority;
static std::atomic<int> kind{0};

static const char* TYPES[3] = {"Named_Boxarts", "Named_Titles", "Named_Snaps"};
static const char* DIRS[3] = {BOXART_DIR, APP_DIR "/titles", APP_DIR "/snaps"};

static std::string baseName(const std::string& file) {
    size_t dot = file.find_last_of('.');
    return dot == std::string::npos ? file : file.substr(0, dot);
}

void setKind(int k) { kind = std::max(0, std::min(2, k)); }
int getKind() { return kind; }
std::string artDir(const std::string& sysId) { return std::string(DIRS[kind]) + "/" + sysId; }

std::string artPath(const std::string& sysId, const std::string& romFile, const char* ext) {
    return artDir(sysId) + "/" + baseName(romFile) + ext;
}

// .miss came from exact-name lookups only, so those games get another try
bool missed(const std::string& sysId, const std::string& romFile) {
    return fileExists(artPath(sysId, romFile, ".nf"));
}

// libretro-thumbnails uses '_' for these
static std::string thumbName(const std::string& s) {
    std::string o = s;
    for (auto& c : o)
        if (strchr("&*/:`<>?\\|\"", c)) c = '_';
    return o;
}

static std::string urlEncode(const std::string& s) {
    static const char* hex = "0123456789ABCDEF";
    std::string o;
    for (unsigned char c : s) {
        if (isalnum(c) || strchr("-_.~()!',", c)) o += (char)c;
        else { o += '%'; o += hex[c >> 4]; o += hex[c & 15]; }
    }
    return o;
}

static size_t writeCb(void* data, size_t sz, size_t n, void* user) {
    auto* buf = (std::string*)user;
    buf->append((const char*)data, sz * n);
    return buf->size() > 8 * 1024 * 1024 ? 0 : sz * n;
}

static int progressCb(void*, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
    return stopFlag ? 1 : 0;
}

// http status, -1 on network error
static long httpGet(CURL* c, const std::string& url, std::string& out) {
    out.clear();
    curl_easy_setopt(c, CURLOPT_URL, url.c_str());
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, writeCb);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &out);
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(c, CURLOPT_USERAGENT, "zeton/" ZETON_VERSION);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 8L);
    curl_easy_setopt(c, CURLOPT_TIMEOUT, 30L);
    curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, progressCb);
#ifdef __SWITCH__
    // no CA bundle on the console, these are public images
    curl_easy_setopt(c, CURLOPT_SSL_VERIFYPEER, 0L);
    curl_easy_setopt(c, CURLOPT_SSL_VERIFYHOST, 0L);
#endif
    if (curl_easy_perform(c) != CURLE_OK) return -1;
    long code = 0;
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
    return code;
}

static void writeFile(const std::string& path, const std::string& data) {
    mkdirs(path.substr(0, path.find_last_of('/')));
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) return;
    fwrite(data.data(), 1, data.size(), f);
    fclose(f);
}

static bool isPng(const std::string& d) { return d.size() > 8 && (unsigned char)d[0] == 0x89 && d[1] == 'P'; }

// "Legend of Zelda, The - A Link (USA) [!]" -> "legendofzeldaalink"
static std::string matchKey(const std::string& name) {
    std::string k, word;
    int depth = 0;
    auto flush = [&] { if (word != "the") k += word; word.clear(); };
    for (char ch : name) {
        if (ch == '(' || ch == '[') { flush(); depth++; }
        else if ((ch == ')' || ch == ']') && depth) depth--;
        else if (!depth && isalnum((unsigned char)ch)) word += (char)tolower((unsigned char)ch);
        else if (!depth) flush();
    }
    flush();
    return k;
}

static int regionScore(const std::string& cand, const std::string& rom) {
    int s = 4;
    const char* order[] = {"USA", "World", "Europe", "Japan"};
    for (int i = 0; i < 4; i++)
        if (cand.find(order[i]) != std::string::npos) { s = i; break; }
    for (const char* r : {"USA", "Europe", "Japan"})
        if (rom.find(r) != std::string::npos && cand.find(r) != std::string::npos) s -= 2;
    for (const char* bad : {"(Beta", "(Proto", "(Demo", "(Sample", "(Pirate", "(Unl"})
        if (cand.find(bad) != std::string::npos) s += 10;
    return s;
}

struct Index {
    bool tried = false;
    std::unordered_map<std::string, std::vector<std::string>> byKey;
    std::unordered_map<std::string, bool> names;
};
static std::map<std::string, Index> indexes;  // per thumbnail system, worker thread only

static std::string repoOf(const std::string& thumbSystem) {
    std::string r = thumbSystem;
    for (auto& ch : r) if (ch == ' ') ch = '_';
    return r;
}

// every game name the libretro database knows for a system (thumbnails are named after them),
// kept on the SD card for a month
static Index& indexFor(CURL* c, const std::string& thumbSystem, bool& netError) {
    Index& ix = indexes[thumbSystem];
    if (ix.tried) return ix;
    std::string file = std::string(APP_DIR) + "/cache/index/" + thumbSystem + ".txt";
    std::vector<std::string> list;
    struct stat st;
    if (stat(file.c_str(), &st) == 0 && time(nullptr) - st.st_mtime < 30 * 24 * 3600) {
        if (FILE* f = fopen(file.c_str(), "r")) {
            char line[512];
            while (fgets(line, sizeof line, f)) {
                size_t n = strlen(line);
                while (n && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = 0;
                if (n) list.push_back(line);
            }
            fclose(f);
        }
    } else {
        std::string body;
        for (const char* set : {"no-intro", "redump", "fbneo-split"}) {
            long code = httpGet(c, "https://raw.githubusercontent.com/libretro/libretro-database/master/metadat/" +
                                       std::string(set) + "/" + urlEncode(thumbSystem) + ".dat", body);
            if (code < 0) { netError = true; return ix; }
            if (code == 200) break;
            body.clear();
        }
        // game ( \n\tname "..." -- the rom lines inside have their own names
        size_t p = 0;
        while ((p = body.find("\n\tname \"", p)) != std::string::npos) {
            p += 8;
            size_t e = body.find('"', p);
            if (e == std::string::npos) break;
            list.push_back(body.substr(p, e - p));
            p = e;
        }
        if (!list.empty()) {
            mkdirs(std::string(APP_DIR) + "/cache/index");
            if (FILE* f = fopen(file.c_str(), "w")) {
                for (auto& n : list) fprintf(f, "%s\n", n.c_str());
                fclose(f);
            }
        }
    }
    ix.tried = true;
    for (auto& n : list) {
        ix.names[n] = true;
        ix.byKey[matchKey(n)].push_back(n);
    }
    return ix;
}

// names to try, best first. Besides the same name: a longer one ("FireRed" -> "FireRed Version"),
// a cut-off one ("... The Directo" -> "...") or the part before " - " ("Pepsiman - The Running
// Hero" -> "Pepsiman"), each ranked a little lower
static std::vector<std::string> candidates(Index& ix, const ScrapeJob& j) {
    std::string base = j.dbName.empty() ? baseName(j.romFile) : j.dbName, key = matchKey(base);
    std::vector<std::pair<std::string, int>> found;
    auto add = [&](const std::string& k, int pen) {
        auto it = ix.byKey.find(k);
        if (it != ix.byKey.end())
            for (auto& n : it->second) found.push_back({n, pen});
    };
    add(key, 0);
    if (key.size() >= 5) {
        std::string longer, shorter;
        for (auto& kv : ix.byKey) {
            const std::string& k = kv.first;
            if (k.size() > key.size() && k.compare(0, key.size(), key) == 0 && (longer.empty() || k.size() < longer.size()))
                longer = k;
            if (k.size() < key.size() && k.size() * 10 >= key.size() * 7 && key.compare(0, k.size(), k) == 0 &&
                k.size() > shorter.size())
                shorter = k;
        }
        if (!longer.empty()) add(longer, 5);
        if (!shorter.empty()) add(shorter, 5);
    }
    size_t dash = j.title.find(" - ");
    if (dash != std::string::npos) add(matchKey(j.title.substr(0, dash)), 5);
    std::stable_sort(found.begin(), found.end(), [&](const std::pair<std::string, int>& a, const std::pair<std::string, int>& b) {
        return regionScore(a.first, base) + a.second < regionScore(b.first, base) + b.second;
    });
    std::vector<std::string> v;
    if (ix.names.count(base)) v.push_back(base);
    for (auto& f : found)
        if (v.size() < 4 && std::find(v.begin(), v.end(), f.first) == v.end()) v.push_back(f.first);
    if (v.empty()) {
        v.push_back(base);
        for (const char* r : {" (USA)", " (World)", " (Europe)", " (USA, Europe)", " (Japan)"})
            v.push_back(j.title + r);
    }
    return v;
}

static bool fetchImage(CURL* c, const std::string& url, const ScrapeJob& j, bool& netError) {
    std::string body;
    long code = httpGet(c, url, body);
    if (code < 0) { netError = true; return false; }
    if (code != 200 || !isPng(body)) return false;
    writeFile(artPath(j.sysId, j.romFile), body);
    return true;
}

// the chosen kind first, then the others, so a game without a box still gets a picture
static bool scrapeOne(CURL* c, const ScrapeJob& j, bool& netError) {
    std::string raw = "https://raw.githubusercontent.com/libretro-thumbnails/" + urlEncode(repoOf(j.thumbSystem)) + "/master/";
    Index& ix = indexFor(c, j.thumbSystem, netError);
    if (netError) return false;
    std::vector<std::string> names = candidates(ix, j);
    int k = kind;
    for (int t : {k, (k + 1) % 3, (k + 2) % 3})
        for (auto& n : names) {
            if (stopFlag) return false;
            if (fetchImage(c, raw + TYPES[t] + "/" + urlEncode(thumbName(n)) + ".png", j, netError)) return true;
            if (netError) return false;
        }
    return false;
}

static bool hasArt(const ScrapeJob& j) {
    return fileExists(artPath(j.sysId, j.romFile, ".png")) || fileExists(artPath(j.sysId, j.romFile, ".jpg")) ||
           missed(j.sysId, j.romFile);
}

static int worker(void*) {
    CURL* c = curl_easy_init();
    if (!c) { running = false; return 0; }
    mkdirs(DIRS[kind]);
    int netErrors = 0;
    while (!stopFlag) {
        ScrapeJob job;
        {
            std::lock_guard<std::mutex> lk(mtx);
            if (queue.empty()) break;
            size_t pick = 0;
            if (!priority.empty())
                for (size_t i = 0; i < queue.size(); i++)
                    if (queue[i].romPath == priority) { pick = i; break; }
            job = queue[pick];
            queue.erase(queue.begin() + pick);
        }
        if (!hasArt(job)) {
            bool netError = false;
            if (scrapeOne(c, job, netError)) { found++; version++; }
            else if (netError) { if (++netErrors >= 3) break; }  // offline
            else if (!stopFlag) writeFile(artPath(job.sysId, job.romFile, ".nf"), "");
        }
        done++;
    }
    curl_easy_cleanup(c);
    running = false;
    return 0;
}

void start(std::vector<ScrapeJob> jobs) {
    stop();
    std::vector<ScrapeJob> todo;
    for (auto& j : jobs)
        if (!j.thumbSystem.empty() && !hasArt(j)) todo.push_back(j);
    {
        std::lock_guard<std::mutex> lk(mtx);
        queue = std::move(todo);
        total = (int)queue.size();
        done = 0;
        found = 0;
    }
    if (total == 0) return;
    stopFlag = false;
    running = true;
    thread = SDL_CreateThread(worker, "scraper", nullptr);
    if (!thread) running = false;
}

void stop() {
    stopFlag = true;
    if (thread) { SDL_WaitThread(thread, nullptr); thread = nullptr; }
    running = false;
}

void prioritize(const std::string& romPath) {
    std::lock_guard<std::mutex> lk(mtx);
    priority = romPath;
}

}
