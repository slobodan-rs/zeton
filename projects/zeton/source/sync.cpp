#ifdef __SWITCH__
#include <switch.h>
#else
#include "pc_shim.hpp"
#endif
#include "sync.hpp"
#include <SDL.h>
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <map>
#include <mutex>
#include <vector>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>
#include <poll.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>

namespace savesync {

static const int UDP_PORT = 47777, TCP_PORT = 47778;
static const uint16_t LDN_SCENE = 0x5A54;
static const char* MAGIC = "ZSYNC1";

#ifdef ZETON_SWITCH2
static const char* PLATFORM = "Switch 2";
static const char* SAVES = "sdmc:/retroarch/saves";
static const char* STATES = "sdmc:/retroarch/states";
#else
static const char* PLATFORM = "Switch 1";
static const char* SAVES = "sdmc:/retroarch/cores/savefiles";
static const char* STATES = "sdmc:/retroarch/cores/savestates";
#endif

static std::mutex mtx;
static Status st;
static SDL_Thread* thread = nullptr;
static std::atomic<bool> stopFlag{false}, goFlag{false};
static bool optDirect = false, optStates = false, optFinder = false;

template <class F> static void edit(F f) { std::lock_guard<std::mutex> lk(mtx); f(st); }
static bool fail(Error e, unsigned rc = 0) {
    edit([&](Status& s) { s.phase = FAILED; s.error = e; s.rc = rc; });
    return false;
}

// ---- files ----

struct Ent { uint64_t size = 0; int64_t mtime = 0; uint32_t crc = 0; };
using Manifest = std::map<std::string, Ent>;  // "saves/<core>/<file>" -> facts

static uint32_t crcTable[256];
static void crcInit() {
    for (uint32_t i = 0; i < 256; i++) {
        uint32_t c = i;
        for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320 ^ (c >> 1) : c >> 1;
        crcTable[i] = c;
    }
}
static uint32_t crcFile(const std::string& path) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return 0;
    std::vector<unsigned char> buf(65536);
    uint32_t c = 0xFFFFFFFF;
    size_t n;
    while ((n = fread(buf.data(), 1, buf.size(), f)) > 0)
        for (size_t i = 0; i < n; i++) c = crcTable[(c ^ buf[i]) & 0xFF] ^ (c >> 8);
    fclose(f);
    return c ^ 0xFFFFFFFF;
}

static std::string localPath(const std::string& canon) {
    if (canon.compare(0, 6, "saves/") == 0) return std::string(SAVES) + canon.substr(5);
    if (canon.compare(0, 7, "states/") == 0) return std::string(STATES) + canon.substr(6);
    return "";
}

static bool safeName(const std::string& p) {
    return !p.empty() && p.find("..") == std::string::npos && p.find('\n') == std::string::npos && !localPath(p).empty();
}

static void scan(const std::string& dir, const std::string& canon, Manifest& m, int depth = 0) {
    DIR* d = opendir(dir.c_str());
    if (!d) return;
    while (struct dirent* e = readdir(d)) {
        if (e->d_name[0] == '.' || stopFlag) continue;
        std::string name = e->d_name;
        if (name.size() > 6 && name.compare(name.size() - 6, 6, ".zsync") == 0) continue;
        std::string full = dir + "/" + name;
        struct stat sb;
        if (stat(full.c_str(), &sb) != 0) continue;
        if (S_ISDIR(sb.st_mode)) { if (depth < 3) scan(full, canon + "/" + name, m, depth + 1); continue; }
        Ent en;
        en.size = (uint64_t)sb.st_size;
        en.mtime = (int64_t)sb.st_mtime;
        en.crc = crcFile(full);
        m[canon + "/" + name] = en;
    }
    closedir(d);
}

static Manifest localManifest() {
    Manifest m;
    scan(SAVES, "saves", m);
    if (optStates) scan(STATES, "states", m);
    return m;
}

static void mkdirs(const std::string& path) {
    for (size_t p = path.find('/', 6); p != std::string::npos; p = path.find('/', p + 1))
        mkdir(path.substr(0, p).c_str(), 0777);
}

static std::string myId() {
    std::string path = SYNC_DIR "/id";
    char buf[64] = {0};
    if (FILE* f = fopen(path.c_str(), "r")) { if (!fgets(buf, sizeof buf, f)) buf[0] = 0; fclose(f); }
    std::string id = buf;
    while (!id.empty() && (id.back() == '\n' || id.back() == '\r')) id.pop_back();
    if (id.size() == 16) return id;
    uint64_t r;
#ifdef __SWITCH__
    r = randomGet64();
#else
    srand((unsigned)time(nullptr) ^ (unsigned)getpid());
    r = ((uint64_t)rand() << 32) ^ (uint64_t)rand() ^ ((uint64_t)time(nullptr) << 16);
#endif
    snprintf(buf, sizeof buf, "%016llx", (unsigned long long)r);
    mkdirs(path);
    if (FILE* f = fopen(path.c_str(), "w")) { fputs(buf, f); fclose(f); }
    return buf;
}

static std::string myName() {
#ifdef __SWITCH__
    SetSysDeviceNickName nick;
    if (R_SUCCEEDED(setsysInitialize())) {
        Result rc = setsysGetDeviceNickname(&nick);
        setsysExit();
        if (R_SUCCEEDED(rc) && nick.nickname[0]) return nick.nickname;
    }
    return PLATFORM;
#else
    return "PC";
#endif
}

// what both sides had after the last sync with that console: path -> crc
static std::map<std::string, uint32_t> loadState(const std::string& peer) {
    std::map<std::string, uint32_t> m;
    FILE* f = fopen((SYNC_DIR "/" + peer + ".txt").c_str(), "r");
    if (!f) return m;
    char line[1024];
    while (fgets(line, sizeof line, f)) {
        unsigned crc;
        int off = 0;
        if (sscanf(line, "%x %n", &crc, &off) < 1 || !off) continue;
        std::string p = line + off;
        while (!p.empty() && (p.back() == '\n' || p.back() == '\r')) p.pop_back();
        m[p] = crc;
    }
    fclose(f);
    return m;
}

static void saveState(const std::string& peer, const std::map<std::string, uint32_t>& m) {
    std::string path = SYNC_DIR "/" + peer + ".txt";
    mkdirs(path);
    FILE* f = fopen(path.c_str(), "w");
    if (!f) return;
    for (auto& kv : m) fprintf(f, "%08x %s\n", kv.second, kv.first.c_str());
    fclose(f);
}

// ---- network ----

static bool waitFd(int fd, short ev, int ms) {
    for (int left = ms; left > 0 && !stopFlag; left -= 200) {
        struct pollfd p = {fd, ev, 0};
        int r = poll(&p, 1, std::min(left, 200));
        if (r > 0) return true;
        if (r < 0) return false;
    }
    return false;
}

struct Conn {
    int fd = -1;
    std::string buf;
    bool fill() {
        char tmp[32768];
        if (!waitFd(fd, POLLIN, 20000)) return false;
        ssize_t k = recv(fd, tmp, sizeof tmp, 0);
        if (k <= 0) return false;
        buf.append(tmp, (size_t)k);
        return true;
    }
    bool line(std::string& out) {
        size_t p;
        while ((p = buf.find('\n')) == std::string::npos)
            if (buf.size() > 65536 || !fill()) return false;
        out = buf.substr(0, p);
        buf.erase(0, p + 1);
        return true;
    }
    bool read(void* dst, size_t n) {
        char* d = (char*)dst;
        while (n) {
            if (buf.empty() && !fill()) return false;
            size_t k = std::min(n, buf.size());
            memcpy(d, buf.data(), k);
            buf.erase(0, k);
            d += k;
            n -= k;
        }
        return true;
    }
    bool send(const void* src, size_t n) {
        const char* p = (const char*)src;
        while (n) {
            if (!waitFd(fd, POLLOUT, 20000)) return false;
            ssize_t k = ::send(fd, p, n, 0);
            if (k <= 0) return false;
            p += k;
            n -= (size_t)k;
        }
        return true;
    }
    bool sendLine(const std::string& s) { std::string t = s + "\n"; return send(t.data(), t.size()); }
    void close() { if (fd >= 0) ::close(fd); fd = -1; }
};

static void nonBlocking(int fd) { fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK); }

static int listenTcp() {
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) return -1;
    int one = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in a = {};
    a.sin_family = AF_INET;
    a.sin_port = htons(TCP_PORT);
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(s, (struct sockaddr*)&a, sizeof a) < 0 || listen(s, 1) < 0) { ::close(s); return -1; }
    nonBlocking(s);
    return s;
}

static int connectTcp(uint32_t ip) {  // ip in network order
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) return -1;
    nonBlocking(s);
    struct sockaddr_in a = {};
    a.sin_family = AF_INET;
    a.sin_port = htons(TCP_PORT);
    a.sin_addr.s_addr = ip;
    int r = connect(s, (struct sockaddr*)&a, sizeof a);
    if (r < 0 && errno != EINPROGRESS) { ::close(s); return -1; }
    if (r < 0) {
        int err = 0;
        socklen_t l = sizeof err;
        if (!waitFd(s, POLLOUT, 8000) || getsockopt(s, SOL_SOCKET, SO_ERROR, &err, &l) < 0 || err) { ::close(s); return -1; }
    }
    return s;
}

static int udpSocket(int port) {
    int s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s < 0) return -1;
    int one = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    setsockopt(s, SOL_SOCKET, SO_BROADCAST, &one, sizeof one);
    struct sockaddr_in a = {};
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(s, (struct sockaddr*)&a, sizeof a) < 0) { ::close(s); return -1; }
    nonBlocking(s);
    return s;
}

static uint32_t myIp() {  // network order, 0 when not on a network
#ifdef __SWITCH__
    u32 ip = 0;
    if (R_FAILED(nifmGetCurrentIpAddress(&ip))) return 0;
    return ip;
#else
    return htonl(INADDR_LOOPBACK);
#endif
}

// ---- LDN ----

#ifdef __SWITCH__
static bool ldnOn = false;
static int ldnMode = 0;  // 1 access point, 2 station

static void ldnSec(LdnSecurityConfig* s) {
    memset(s, 0, sizeof *s);
    s->security_mode = LdnSecurityMode_Product;
    const char* p = "zeton-save-sync-v1";
    s->passphrase_size = strlen(p);
    memcpy(s->passphrase, p, s->passphrase_size);
}

static void ldnUser(LdnUserConfig* u) {
    memset(u, 0, sizeof *u);
    strncpy(u->user_name, myName().c_str(), sizeof u->user_name - 1);
}

static bool ldnHost() {
    Result rc = ldnInitialize(LdnServiceType_User);
    if (R_FAILED(rc)) return fail(E_LDN, rc);
    ldnOn = true;
    if (R_FAILED(rc = ldnOpenAccessPoint())) return fail(E_LDN, rc);
    ldnMode = 1;
    LdnSecurityConfig sec;
    LdnUserConfig user;
    LdnNetworkConfig net;
    ldnSec(&sec);
    ldnUser(&user);
    memset(&net, 0, sizeof net);
    net.intent_id.local_communication_id = -1;
    net.intent_id.scene_id = LDN_SCENE;
    net.node_count_max = 2;
    if (R_FAILED(rc = ldnCreateNetwork(&sec, &user, &net))) return fail(E_LDN, rc);
    return true;
}

static uint32_t ldnFind() {  // host ip, network order
    Result rc = ldnInitialize(LdnServiceType_User);
    if (R_FAILED(rc)) return fail(E_LDN, rc), 0;
    ldnOn = true;
    if (R_FAILED(rc = ldnOpenStation())) return fail(E_LDN, rc), 0;
    ldnMode = 2;
    static LdnNetworkInfo nets[16];
    LdnScanFilter f;
    memset(&f, 0, sizeof f);
    for (int t = 0; t < 60 && !stopFlag; t++) {
        s32 total = 0;
        if (R_FAILED(rc = ldnScan(0, &f, nets, 16, &total))) return fail(E_LDN, rc), 0;
        for (int i = 0; i < total && i < 16; i++) {
            if (nets[i].network_id.intent_id.scene_id != LDN_SCENE) continue;
            edit([&](Status& s) { s.phase = CONNECTING; s.peer = nets[i].nodes[0].user_name; });
            LdnSecurityConfig sec;
            LdnUserConfig user;
            ldnSec(&sec);
            ldnUser(&user);
            rc = ldnConnect(&sec, &user, nets[i].nodes[0].local_communication_version, 0, &nets[i]);
            // the game's id does not match: Switch 1 started through a game
            if (R_FAILED(rc)) return fail(R_MODULE(rc) == 203 && R_DESCRIPTION(rc) == 97 ? E_LDN_TITLE : E_LDN, rc), 0;
            LdnNetworkInfo ni;
            if (R_FAILED(rc = ldnGetNetworkInfo(&ni))) return fail(E_LDN, rc), 0;
            return htonl(ni.nodes[0].ip_addr.addr);
        }
        svcSleepThread(500000000ULL);
    }
    if (!stopFlag) fail(E_NOT_FOUND);
    return 0;
}

static void ldnDone() {
    if (ldnMode == 1) { ldnDestroyNetwork(); ldnCloseAccessPoint(); }
    if (ldnMode == 2) { ldnDisconnect(); ldnCloseStation(); }
    if (ldnOn) ldnExit();
    ldnOn = false;
    ldnMode = 0;
}
#endif

// ---- the exchange ----

static std::string hello() { return std::string(MAGIC) + " " + myId() + " " + PLATFORM + "|" + myName(); }

static bool parseHello(const std::string& l, std::string& id, std::string& who) {
    char magic[16], pid[32];
    int off = 0;
    if (sscanf(l.c_str(), "%15s %31s %n", magic, pid, &off) < 2 || !off) return false;
    if (strcmp(magic, MAGIC) != 0) return false;
    id = pid;
    std::string rest = l.substr(off);
    size_t bar = rest.find('|');
    std::string plat = bar == std::string::npos ? rest : rest.substr(0, bar);
    std::string name = bar == std::string::npos ? "" : rest.substr(bar + 1);
    who = name.empty() || name == plat ? plat : name + " (" + plat + ")";
    return id.size() == 16 && id.find('/') == std::string::npos;
}

static bool sendFile(Conn& c, const std::string& canon) {
    std::string lp = localPath(canon);
    FILE* f = fopen(lp.c_str(), "rb");
    if (!f) return c.sendLine("F -1");
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    bool ok = c.sendLine("F " + std::to_string(n));
    std::vector<char> buf(65536);
    for (long left = n; ok && left > 0;) {
        size_t k = fread(buf.data(), 1, (size_t)std::min<long>(left, (long)buf.size()), f);
        if (!k) { ok = false; break; }
        ok = c.send(buf.data(), k);
        left -= (long)k;
    }
    fclose(f);
    return ok;
}

// into a temp file, then the old one to the backup folder and the new one in place
static bool recvFile(Conn& c, const std::string& canon, long n) {
    std::string lp = localPath(canon), tmp = lp + ".zsync";
    mkdirs(lp);
    FILE* f = fopen(tmp.c_str(), "wb");
    std::vector<char> buf(65536);
    bool ok = true;
    for (long left = n; left > 0;) {
        size_t k = (size_t)std::min<long>(left, (long)buf.size());
        if (!c.read(buf.data(), k)) { ok = false; break; }
        if (f && fwrite(buf.data(), 1, k, f) != k) { fclose(f); f = nullptr; }
        left -= (long)k;
    }
    if (f) fclose(f);
    if (!ok || !f) { remove(tmp.c_str()); return false; }
    struct stat sb;
    if (stat(lp.c_str(), &sb) == 0) {
        std::string bk = SYNC_BACKUP_DIR "/" + canon;
        mkdirs(bk);
        remove(bk.c_str());
        if (rename(lp.c_str(), bk.c_str()) != 0) remove(lp.c_str());
    }
    if (rename(tmp.c_str(), lp.c_str()) != 0) { remove(tmp.c_str()); return false; }
    return true;
}

static bool sendManifest(Conn& c, const Manifest& m) {
    std::string out = "M " + std::to_string(m.size()) + "\n";
    char line[64];
    for (auto& kv : m) {
        snprintf(line, sizeof line, "%08x %llu %lld ", kv.second.crc, (unsigned long long)kv.second.size, (long long)kv.second.mtime);
        out += line + kv.first + "\n";
    }
    return c.send(out.data(), out.size());
}

static bool recvManifest(Conn& c, Manifest& m) {
    std::string l;
    int n = 0;
    if (!c.line(l) || sscanf(l.c_str(), "M %d", &n) != 1) return false;
    for (int i = 0; i < n; i++) {
        if (!c.line(l)) return false;
        unsigned crc;
        unsigned long long size;
        long long mtime;
        int off = 0;
        if (sscanf(l.c_str(), "%x %llu %lld %n", &crc, &size, &mtime, &off) < 3 || !off) return false;
        std::string p = l.substr(off);
        if (!safeName(p)) continue;
        m[p] = Ent{size, mtime, crc};
    }
    return true;
}

// the waiting side: answers what the finder asks for
static void serve(Conn& c) {
    std::string l, peerId, who;
    if (!c.line(l)) { fail(E_LOST); return; }
    if (!parseHello(l, peerId, who)) { fail(E_VERSION); return; }
    edit([&](Status& s) { s.phase = CONNECTING; s.peer = who; });
    if (!c.sendLine(hello()) || !c.line(l)) { fail(E_LOST); return; }
    optStates = l == "OPT states";
    Manifest mine = localManifest();
    if (stopFlag || !sendManifest(c, mine)) { fail(E_LOST); return; }
    edit([&](Status& s) { s.phase = PLANNED; });
    while (!stopFlag) {
        if (!c.line(l)) { fail(E_LOST); return; }
        if (l.compare(0, 2, "N ") == 0) {
            int total = atoi(l.c_str() + 2);
            edit([&](Status& s) { s.phase = WORKING; s.total = total; s.done = 0; });
        } else if (l.compare(0, 4, "GET ") == 0) {
            std::string p = l.substr(4);
            edit([&](Status& s) { s.file = p; });
            if (!safeName(p) || !sendFile(c, p)) { fail(E_LOST); return; }
            edit([&](Status& s) { s.done++; s.put++; });
        } else if (l.compare(0, 4, "PUT ") == 0) {
            long n = 0;
            int off = 0;
            if (sscanf(l.c_str(), "PUT %ld %n", &n, &off) < 1 || !off) { fail(E_VERSION); return; }
            std::string p = l.substr(off);
            edit([&](Status& s) { s.file = p; });
            if (!safeName(p)) { fail(E_VERSION); return; }
            if (!recvFile(c, p, n)) { fail(E_FILES); return; }
            if (!c.sendLine("OK")) { fail(E_LOST); return; }
            edit([&](Status& s) { s.done++; s.get++; });
        } else if (l.compare(0, 4, "END ") == 0) {
            int n = atoi(l.c_str() + 4);
            std::map<std::string, uint32_t> state;
            for (int i = 0; i < n; i++) {
                if (!c.line(l)) { fail(E_LOST); return; }
                unsigned crc;
                int off = 0;
                if (sscanf(l.c_str(), "%x %n", &crc, &off) >= 1 && off) state[l.substr(off)] = crc;
            }
            saveState(peerId, state);
            c.sendLine("BYE");
            edit([&](Status& s) { s.phase = DONE; s.file = ""; });
            return;
        } else if (l == "QUIT") {
            fail(E_CANCELED);
            return;
        } else { fail(E_VERSION); return; }
    }
}

// the finding side: compares, asks to go ahead, copies
static void drive(Conn& c) {
    std::string l, peerId, who;
    if (!c.sendLine(hello()) || !c.line(l)) { fail(E_LOST); return; }
    if (!parseHello(l, peerId, who)) { fail(E_VERSION); return; }
    edit([&](Status& s) { s.phase = CONNECTING; s.peer = who; });
    if (!c.sendLine(optStates ? "OPT states" : "OPT saves")) { fail(E_LOST); return; }
    Manifest mine = localManifest(), theirs;
    if (stopFlag || !recvManifest(c, theirs)) { fail(E_LOST); return; }

    auto last = loadState(peerId);
    std::vector<std::string> gets, puts;
    std::map<std::string, uint32_t> fin;
    int conflicts = 0, same = 0;
    for (auto& kv : theirs) {
        auto it = mine.find(kv.first);
        if (it == mine.end()) { gets.push_back(kv.first); fin[kv.first] = kv.second.crc; continue; }
        const Ent &L = it->second, &T = kv.second;
        if (L.crc == T.crc) { same++; fin[kv.first] = L.crc; continue; }
        auto ls = last.find(kv.first);
        bool takeTheirs;
        if (ls != last.end() && ls->second == L.crc) takeTheirs = true;        // only theirs changed
        else if (ls != last.end() && ls->second == T.crc) takeTheirs = false;  // only mine changed
        else { conflicts++; takeTheirs = T.mtime > L.mtime; }                 // both: the newer one
        (takeTheirs ? gets : puts).push_back(kv.first);
        fin[kv.first] = takeTheirs ? T.crc : L.crc;
    }
    for (auto& kv : mine)
        if (!theirs.count(kv.first)) { puts.push_back(kv.first); fin[kv.first] = kv.second.crc; }

    edit([&](Status& s) {
        s.phase = PLANNED;
        s.get = (int)gets.size();
        s.put = (int)puts.size();
        s.conflicts = conflicts;
        s.same = same;
    });
    while (!goFlag && !stopFlag) SDL_Delay(30);
    if (stopFlag) { c.sendLine("QUIT"); return; }

    int total = (int)(gets.size() + puts.size());
    edit([&](Status& s) { s.phase = WORKING; s.total = total; s.done = 0; });
    if (!c.sendLine("N " + std::to_string(total))) { fail(E_LOST); return; }
    for (auto& p : gets) {
        if (stopFlag) { c.sendLine("QUIT"); return; }
        edit([&](Status& s) { s.file = p; });
        long n = -1;
        if (!c.sendLine("GET " + p) || !c.line(l) || sscanf(l.c_str(), "F %ld", &n) != 1) { fail(E_LOST); return; }
        if (n >= 0 && !recvFile(c, p, n)) { fail(E_FILES); return; }
        edit([&](Status& s) { s.done++; });
    }
    for (auto& p : puts) {
        if (stopFlag) { c.sendLine("QUIT"); return; }
        edit([&](Status& s) { s.file = p; });
        std::string lp = localPath(p);
        struct stat sb;
        if (stat(lp.c_str(), &sb) != 0) { edit([&](Status& s) { s.done++; }); continue; }
        if (!c.sendLine("PUT " + std::to_string((long)sb.st_size) + " " + p)) { fail(E_LOST); return; }
        FILE* f = fopen(lp.c_str(), "rb");
        std::vector<char> buf(65536);
        bool ok = true;
        for (long left = (long)sb.st_size; ok && left > 0;) {
            size_t k = f ? fread(buf.data(), 1, (size_t)std::min<long>(left, (long)buf.size()), f) : 0;
            if (!k) { k = (size_t)std::min<long>(left, (long)buf.size()); memset(buf.data(), 0, k); }
            ok = c.send(buf.data(), k);
            left -= (long)k;
        }
        if (f) fclose(f);
        if (!ok || !c.line(l) || l != "OK") { fail(E_LOST); return; }
        edit([&](Status& s) { s.done++; });
    }
    std::string end = "END " + std::to_string(fin.size()) + "\n";
    char crc[16];
    for (auto& kv : fin) { snprintf(crc, sizeof crc, "%08x ", kv.second); end += crc + kv.first + "\n"; }
    if (!c.send(end.data(), end.size()) || !c.line(l) || l != "BYE") { fail(E_LOST); return; }
    saveState(peerId, fin);
    edit([&](Status& s) { s.phase = DONE; s.file = ""; });
}

static int hostWifi(int tcp) {  // waits for a finder; answers its broadcasts
    int udp = udpSocket(UDP_PORT);
    std::string reply = "ZSYNC! " + std::string(PLATFORM);
    int fd = -1;
    while (!stopFlag && fd < 0) {
        struct pollfd p[2] = {{tcp, POLLIN, 0}, {udp, POLLIN, 0}};
        if (poll(p, udp >= 0 ? 2 : 1, 200) <= 0) continue;
        if (udp >= 0 && (p[1].revents & POLLIN)) {
            char b[64];
            struct sockaddr_in from;
            socklen_t fl = sizeof from;
            ssize_t k = recvfrom(udp, b, sizeof b - 1, 0, (struct sockaddr*)&from, &fl);
            if (k >= 6 && memcmp(b, "ZSYNC?", 6) == 0)
                sendto(udp, reply.data(), reply.size(), 0, (struct sockaddr*)&from, fl);
        }
        if (p[0].revents & POLLIN) fd = accept(tcp, nullptr, nullptr);
    }
    if (udp >= 0) ::close(udp);
    return fd;
}

static uint32_t findWifi() {  // the waiting console's ip, network order
#ifdef ZETON_PC
    if (const char* peer = getenv("ZETON_SYNC_PEER")) return inet_addr(peer);
#endif
    int udp = udpSocket(0);
    if (udp < 0) return 0;
    uint32_t me = myIp(), found = 0;
    std::vector<uint32_t> targets = {htonl(INADDR_BROADCAST)};
    if (me) targets.push_back((me & htonl(0xFFFFFF00)) | htonl(0xFF));
#ifdef ZETON_PC
    targets.push_back(htonl(INADDR_LOOPBACK));
#endif
    for (int t = 0; t < 120 && !stopFlag && !found; t++) {
        if (t % 4 == 0)
            for (uint32_t ip : targets) {
                struct sockaddr_in a = {};
                a.sin_family = AF_INET;
                a.sin_port = htons(UDP_PORT);
                a.sin_addr.s_addr = ip;
                sendto(udp, "ZSYNC?", 6, 0, (struct sockaddr*)&a, sizeof a);
            }
        if (!waitFd(udp, POLLIN, 250)) continue;
        char b[64];
        struct sockaddr_in from;
        socklen_t fl = sizeof from;
        ssize_t k = recvfrom(udp, b, sizeof b - 1, 0, (struct sockaddr*)&from, &fl);
        if (k >= 6 && memcmp(b, "ZSYNC!", 6) == 0) found = from.sin_addr.s_addr;
    }
    ::close(udp);
    return found;
}

static int worker(void*) {
    crcInit();
    Conn c;
#ifdef ZETON_PC
    if (optDirect) { fail(E_NOT_HERE); return 0; }
#endif
    if (!optDirect && !myIp()) { fail(E_NO_WIFI); return 0; }
    if (!optFinder) {
#ifdef __SWITCH__
        if (optDirect && !ldnHost()) { ldnDone(); return 0; }
#endif
        int tcp = listenTcp();
        if (tcp < 0) fail(E_LOST);
        else {
            c.fd = optDirect ? -1 : hostWifi(tcp);
#ifdef __SWITCH__
            while (optDirect && c.fd < 0 && !stopFlag) {
                if (waitFd(tcp, POLLIN, 200)) c.fd = accept(tcp, nullptr, nullptr);
            }
#endif
            ::close(tcp);
            if (c.fd >= 0) serve(c);
        }
    } else {
        uint32_t ip = 0;
#ifdef __SWITCH__
        if (optDirect) ip = ldnFind();
        else
#endif
            ip = findWifi();
        Phase ph = status().phase;
        if (!ip && ph != FAILED && !stopFlag) fail(E_NOT_FOUND);
        else if (ip) {
            edit([&](Status& s) { s.phase = CONNECTING; });
            c.fd = connectTcp(ip);
            if (c.fd < 0) fail(E_LOST);
            else drive(c);
        }
    }
    c.close();
#ifdef __SWITCH__
    ldnDone();
#endif
    if (stopFlag) edit([&](Status& s) { if (s.phase != DONE && s.phase != FAILED) { s.phase = FAILED; s.error = E_CANCELED; } });
    return 0;
}

static void start(bool direct, bool states, bool finder) {
    cancel();
    close();
    optDirect = direct;
    optStates = states;
    optFinder = finder;
    stopFlag = false;
    goFlag = false;
    edit([&](Status& s) { s = Status(); s.phase = finder ? SEARCHING : WAITING; s.finder = finder; });
    thread = SDL_CreateThread(worker, "sync", nullptr);
    if (!thread) fail(E_LOST);
}

void host(bool direct, bool states) { start(direct, states, false); }
void find(bool direct, bool states) { start(direct, states, true); }
void confirm() { goFlag = true; }

void cancel() {
    stopFlag = true;
    if (thread) { SDL_WaitThread(thread, nullptr); thread = nullptr; }
}

void close() {
    if (thread) cancel();
    edit([](Status& s) { s = Status(); });
}

Status status() {
    std::lock_guard<std::mutex> lk(mtx);
    return st;
}

}
