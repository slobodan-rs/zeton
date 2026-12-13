#pragma once
// save sync between two consoles, over the same Wi-Fi or directly (LDN).
// One side waits, the other finds it, compares and copies; the newer save wins
// and the one it replaces goes to SYNC_BACKUP_DIR.
#include <string>

#define SYNC_DIR "sdmc:/config/zeton/sync"
#define SYNC_BACKUP_DIR "sdmc:/config/zeton/sync-backup"

namespace savesync {
enum Phase { IDLE, WAITING, SEARCHING, CONNECTING, PLANNED, WORKING, DONE, FAILED };
enum Error { E_NONE, E_NO_WIFI, E_LDN, E_LDN_TITLE, E_NOT_FOUND, E_LOST, E_VERSION, E_FILES, E_CANCELED, E_NOT_HERE };

struct Status {
    Phase phase = IDLE;
    Error error = E_NONE;
    unsigned rc = 0;
    bool finder = false;  // this side decides what to copy
    std::string peer;     // the other console
    int get = 0, put = 0, conflicts = 0, same = 0;
    int done = 0, total = 0;
    std::string file;  // being copied
};

void host(bool direct, bool states);
void find(bool direct, bool states);
void confirm();  // the finder runs the plan
void cancel();
void close();    // back to IDLE once it has ended
Status status();
}
