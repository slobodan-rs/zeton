#pragma once
// libnx stubs for the PC preview. Paths stay "sdmc:/...", run-pc.sh
// runs us inside a folder that has a "sdmc:" directory.

#include <SDL.h>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#define ZETON_PC 1

typedef uint32_t Result;
#define R_SUCCEEDED(r) ((r) == 0)
#define R_FAILED(r) ((r) != 0)

enum : uint64_t {
    HidNpadButton_A = 1ull << 0,  HidNpadButton_B = 1ull << 1,
    HidNpadButton_X = 1ull << 2,  HidNpadButton_Y = 1ull << 3,
    HidNpadButton_L = 1ull << 6,  HidNpadButton_R = 1ull << 7,
    HidNpadButton_ZL = 1ull << 8, HidNpadButton_ZR = 1ull << 9,
    HidNpadButton_Plus = 1ull << 10, HidNpadButton_Minus = 1ull << 11,
    HidNpadButton_Left = 1ull << 12, HidNpadButton_Up = 1ull << 13,
    HidNpadButton_Right = 1ull << 14, HidNpadButton_Down = 1ull << 15,
    HidNpadButton_AnyLeft = HidNpadButton_Left, HidNpadButton_AnyUp = HidNpadButton_Up,
    HidNpadButton_AnyRight = HidNpadButton_Right, HidNpadButton_AnyDown = HidNpadButton_Down,
};
#define HidNpadStyleSet_NpadStandard 0

struct PadState { uint64_t cur = 0, old = 0; };

inline uint64_t& pcPadRaw() { static uint64_t v = 0; return v; }

// the mouse stands in for the touch screen
struct HidTouchState { uint32_t x, y; };
struct HidTouchScreenState { int count; HidTouchState touches[16]; };
inline HidTouchScreenState& pcTouch() { static HidTouchScreenState t{}; return t; }
inline void hidInitializeTouchScreen() {}
inline size_t hidGetTouchScreenStates(HidTouchScreenState* out, size_t) { *out = pcTouch(); return 1; }
inline bool& pcQuit() { static bool q = false; return q; }

inline void padConfigureInput(int, int) {}
inline void padInitializeDefault(PadState* p) { *p = PadState{}; SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER); }

inline uint64_t pcKeyButton(SDL_Keycode k) {
    switch (k) {
        case SDLK_UP: return HidNpadButton_Up;       case SDLK_DOWN: return HidNpadButton_Down;
        case SDLK_LEFT: return HidNpadButton_Left;   case SDLK_RIGHT: return HidNpadButton_Right;
        case SDLK_RETURN: case SDLK_z: return HidNpadButton_A;
        case SDLK_BACKSPACE: case SDLK_x: return HidNpadButton_B;
        case SDLK_c: return HidNpadButton_X;         case SDLK_v: return HidNpadButton_Y;
        case SDLK_q: return HidNpadButton_L;         case SDLK_e: return HidNpadButton_R;
        case SDLK_1: return HidNpadButton_ZL;        case SDLK_3: return HidNpadButton_ZR;
        case SDLK_TAB: return HidNpadButton_Minus;   case SDLK_p: return HidNpadButton_Plus;
        default: return 0;
    }
}

inline uint64_t pcPadButton(uint8_t b) {
    // by position, like the switch layout
    switch (b) {
        case SDL_CONTROLLER_BUTTON_A: return HidNpadButton_B;
        case SDL_CONTROLLER_BUTTON_B: return HidNpadButton_A;
        case SDL_CONTROLLER_BUTTON_X: return HidNpadButton_Y;
        case SDL_CONTROLLER_BUTTON_Y: return HidNpadButton_X;
        case SDL_CONTROLLER_BUTTON_LEFTSHOULDER: return HidNpadButton_L;
        case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER: return HidNpadButton_R;
        case SDL_CONTROLLER_BUTTON_START: return HidNpadButton_Plus;
        case SDL_CONTROLLER_BUTTON_BACK: return HidNpadButton_Minus;
        case SDL_CONTROLLER_BUTTON_DPAD_UP: return HidNpadButton_Up;
        case SDL_CONTROLLER_BUTTON_DPAD_DOWN: return HidNpadButton_Down;
        case SDL_CONTROLLER_BUTTON_DPAD_LEFT: return HidNpadButton_Left;
        case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: return HidNpadButton_Right;
        default: return 0;
    }
}

inline void padUpdate(PadState* p) {
    SDL_Event e;
    uint64_t& raw = pcPadRaw();
    while (SDL_PollEvent(&e)) {
        switch (e.type) {
            case SDL_QUIT: pcQuit() = true; break;
            case SDL_KEYDOWN:
                if (e.key.keysym.sym == SDLK_F11 && !e.key.repeat) {
                    SDL_Window* w = SDL_GetWindowFromID(e.key.windowID);
                    if (w) SDL_SetWindowFullscreen(w, (SDL_GetWindowFlags(w) & SDL_WINDOW_FULLSCREEN_DESKTOP)
                                                          ? 0 : SDL_WINDOW_FULLSCREEN_DESKTOP);
                    break;
                }
                if (!e.key.repeat) raw |= pcKeyButton(e.key.keysym.sym);
                break;
            case SDL_KEYUP: raw &= ~pcKeyButton(e.key.keysym.sym); break;
            case SDL_MOUSEBUTTONDOWN:
                if (e.button.button == SDL_BUTTON_LEFT) pcTouch() = {1, {{(uint32_t)e.button.x, (uint32_t)e.button.y}}};
                break;
            case SDL_MOUSEMOTION:
                if (pcTouch().count) pcTouch().touches[0] = {(uint32_t)e.motion.x, (uint32_t)e.motion.y};
                break;
            case SDL_MOUSEBUTTONUP:
                if (e.button.button == SDL_BUTTON_LEFT) pcTouch().count = 0;
                break;
            case SDL_CONTROLLERDEVICEADDED: SDL_GameControllerOpen(e.cdevice.which); break;
            case SDL_CONTROLLERBUTTONDOWN: raw |= pcPadButton(e.cbutton.button); break;
            case SDL_CONTROLLERBUTTONUP: raw &= ~pcPadButton(e.cbutton.button); break;
            case SDL_CONTROLLERAXISMOTION:
                if (e.caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERLEFT) {
                    if (e.caxis.value > 16000) raw |= HidNpadButton_ZL; else raw &= ~HidNpadButton_ZL;
                } else if (e.caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERRIGHT) {
                    if (e.caxis.value > 16000) raw |= HidNpadButton_ZR; else raw &= ~HidNpadButton_ZR;
                }
                break;
        }
    }
    p->old = p->cur;
    p->cur = raw;
}
inline uint64_t padGetButtons(PadState* p) { return p->cur; }
inline uint64_t padGetButtonsDown(PadState* p) { return p->cur & ~p->old; }

inline bool appletMainLoop() { return !pcQuit(); }

inline Result romfsInit() { return 0; }
inline void romfsExit() {}

typedef enum { PsmChargerType_Unconnected = 0, PsmChargerType_EnoughPower = 1 } PsmChargerType;
inline Result psmInitialize() { return 0; }
inline void psmExit() {}
inline Result psmGetBatteryChargePercentage(uint32_t* p) { *p = 87; return 0; }
inline Result psmGetChargerType(PsmChargerType* t) { *t = PsmChargerType_Unconnected; return 0; }

// ZETON_SYSTEM_THEME=dark
typedef enum { ColorSetId_Light = 0, ColorSetId_Dark = 1 } ColorSetId;
inline Result setsysInitialize() { return 0; }
inline void setsysExit() {}
inline Result setsysGetColorSetId(ColorSetId* out) {
    const char* e = getenv("ZETON_SYSTEM_THEME");
    *out = (e && !strcmp(e, "dark")) ? ColorSetId_Dark : ColorSetId_Light;
    return 0;
}

typedef enum { NifmServiceType_User = 1 } NifmServiceType;
typedef enum { NifmInternetConnectionType_WiFi = 1, NifmInternetConnectionType_Ethernet = 2 } NifmInternetConnectionType;
typedef enum { NifmInternetConnectionStatus_Connected = 4 } NifmInternetConnectionStatus;
inline Result nifmInitialize(NifmServiceType) { return 0; }
inline void nifmExit() {}
// ZETON_AIRPLANE=1
inline bool pcAirplane() { const char* e = getenv("ZETON_AIRPLANE"); return e && *e == '1'; }
inline Result nifmIsWirelessCommunicationEnabled(bool* out) { *out = !pcAirplane(); return 0; }
inline Result nifmGetInternetConnectionStatus(NifmInternetConnectionType* t, uint32_t* strength,
                                              NifmInternetConnectionStatus* st) {
    if (pcAirplane()) return 1;
    *t = NifmInternetConnectionType_WiFi; *strength = 3; *st = NifmInternetConnectionStatus_Connected;
    return 0;
}

// ZETON_FONT=/path/to/font.ttf overrides
typedef enum { PlServiceType_User = 0 } PlServiceType;
typedef enum { PlSharedFontType_Standard = 0 } PlSharedFontType;
struct PlFontData { void* address; uint32_t size; };
inline Result plInitialize(PlServiceType) { return 0; }
inline void plExit() {}
inline Result plGetSharedFontByType(PlFontData* f, PlSharedFontType) {
    const char* cands[] = {getenv("ZETON_FONT"), "/usr/share/fonts/google-noto-vf/NotoSans[wght].ttf",
                           "/usr/share/fonts/google-noto/NotoSans-Regular.ttf",
                           "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans.ttf",
                           "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf", "C:/Windows/Fonts/segoeui.ttf"};
    for (const char* c : cands) {
        if (!c) continue;
        FILE* fp = fopen(c, "rb");
        if (!fp) continue;
        fseek(fp, 0, SEEK_END);
        long n = ftell(fp);
        fseek(fp, 0, SEEK_SET);
        void* buf = malloc(n);
        fread(buf, 1, n, fp);
        fclose(fp);
        f->address = buf;
        f->size = (uint32_t)n;
        return 0;
    }
    return 1;
}

inline bool envHasNextLoad() { return true; }
inline Result envSetNextLoad(const char* path, const char* argv) {
    printf("[zeton] would chain-load: %s\n            argv: %s\n", path, argv);
    fflush(stdout);
    return 0;
}

inline void consoleInit(void*) {}
inline void consoleUpdate(void*) {}
inline void consoleExit(void*) {}
