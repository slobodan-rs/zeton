// Zeton - libretro frontend for Switch and Switch 2

#ifdef __SWITCH__
#include <switch.h>
#else
#include "pc_shim.hpp"
#include <unistd.h>
#endif
#include <SDL.h>
#include <SDL_ttf.h>
#include <SDL_image.h>
#include <ctime>
#include <cmath>
#include <algorithm>
#include <map>
#include <array>
#include <tuple>
#include <unordered_map>
#include <functional>
#include <dirent.h>
#include <sys/stat.h>
#include "config.hpp"
#include "scraper.hpp"
#include "sync.hpp"
#include "version.hpp"
#include <curl/curl.h>

static const int W = 1280, H = 720;

namespace col {
uint32_t bg, ink, ink2, ink3, card, glyph, glyphInk, sel, toastBg, toastInk;
uint8_t wash, shadowA;
const uint32_t danger = 0xD64545;
const uint32_t star = 0xF2B705;
const uint32_t brand = 0x7B5CFF;
const uint32_t shadow = 0x000000;
const uint32_t darkInk = 0x2D2D2D;
}
static bool darkTheme = false;

static uint32_t mix(uint32_t a, uint32_t b, float t) {
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    uint32_t o = 0;
    for (int sh = 0; sh <= 16; sh += 8) {
        float va = (a >> sh) & 0xFF, vb = (b >> sh) & 0xFF;
        o |= (uint32_t)(va + (vb - va) * t + .5f) << sh;
    }
    return o;
}

static void applyTheme(bool dark) {
    darkTheme = dark;
    if (!dark) {
        col::bg = 0xEBEBEB; col::ink = 0x2D2D2D; col::ink2 = 0x6B6B6B; col::ink3 = 0xA3A3A3;
        col::card = 0xFFFFFF; col::glyph = 0x2D2D2D; col::glyphInk = 0xFFFFFF; col::sel = col::brand;
        col::toastBg = 0x2D2D2D; col::toastInk = 0xFFFFFF; col::wash = 190; col::shadowA = 150;
    } else {
        col::bg = 0x2D2D2D; col::ink = 0xFFFFFF; col::ink2 = 0xBDBDBD; col::ink3 = 0x858585;
        col::card = 0x464646; col::glyph = 0xFFFFFF; col::glyphInk = 0x2D2D2D; col::sel = mix(col::brand, 0xFFFFFF, .12f);
        col::toastBg = 0xEBEBEB; col::toastInk = 0x2D2D2D; col::wash = 205; col::shadowA = 255;
    }
}

struct Text {
    SDL_Texture* tex = nullptr;
    int w = 0, h = 0;
    uint32_t lastUse = 0;
};

static SDL_Renderer* R;
enum { F_S = 0, F_M, F_L, F_XL, F_TITLE, F_RT, F_RS, F_COUNT };  // RT/RS: settings rows
static TTF_Font* fonts[F_COUNT];
#ifdef ZETON_SWITCH2
// the larger panel: smaller game title, bigger tabs and a clock that sits with the icons
static const int fontSizes[F_COUNT] = {18, 22, 28, 40, 32, 18, 15};
static const int F_TAB = F_M, F_CLOCK = F_M, TAB_H = 42, TAB_PAD = 22;
#else
static const int fontSizes[F_COUNT] = {18, 22, 28, 40, 40, 18, 15};
static const int F_TAB = F_S, F_CLOCK = F_L, TAB_H = 36, TAB_PAD = 18;
#endif
static const bool fontBold[F_COUNT] = {false, false, true, true, true, false, false};
static std::unordered_map<std::string, Text> textCache;
static uint32_t frameNo = 0;
static float dt = 1.f / 60;

static SDL_Color rgb(uint32_t c, uint8_t a = 255) {
    return SDL_Color{(uint8_t)(c >> 16), (uint8_t)(c >> 8), (uint8_t)c, a};
}

static void setColor(uint32_t c, uint8_t a = 255) {
    SDL_SetRenderDrawColor(R, c >> 16, (c >> 8) & 0xFF, c & 0xFF, a);
}

static std::string romfsPath(const char* name);

// the system font lacks some letters: those come from Montserrat
static TTF_Font* fallbackFonts[F_COUNT];
static TTF_Font* fallbackFont(int font) {
    static bool tried[F_COUNT];
    if (!tried[font]) {
        tried[font] = true;
        fallbackFonts[font] = TTF_OpenFont(romfsPath("fonts/Montserrat-SemiBold.otf").c_str(), fontSizes[font]);
        if (fallbackFonts[font] && fontBold[font]) TTF_SetFontStyle(fallbackFonts[font], TTF_STYLE_BOLD);
    }
    return fallbackFonts[font];
}

// љ and њ out of the system font's own л or н and ь, joined at the upright they
// share: the same weight and height as the letters around them. White, cached.
static SDL_Surface* joinedGlyph(int font, uint32_t cp) {
    static std::map<std::pair<int, uint32_t>, SDL_Surface*> cache;
    auto it = cache.find({font, cp});
    if (it != cache.end()) return it->second;
    SDL_Surface*& out = cache[{font, cp}];
    out = nullptr;
    const char *left, *right;
    switch (cp) {
        case 0x0409: left = "Л"; right = "Ь"; break;
        case 0x0459: left = "л"; right = "ь"; break;
        case 0x040A: left = "Н"; right = "Ь"; break;
        case 0x045A: left = "н"; right = "ь"; break;
        default: return nullptr;
    }
    const bool upper = cp < 0x0430, l = cp == 0x0409 || cp == 0x0459;
    if (!TTF_GlyphIsProvided32(fonts[font], upper ? 0x042C : 0x044C) ||
        !TTF_GlyphIsProvided32(fonts[font], l ? (upper ? 0x041B : 0x043B) : (upper ? 0x041D : 0x043D)))
        return nullptr;
    SDL_Surface* half[2] = {};
    const char* str[2] = {left, right};
    for (int i = 0; i < 2; i++) {
        SDL_Surface* raw = TTF_RenderUTF8_Blended(fonts[font], str[i], SDL_Color{255, 255, 255, 255});
        if (!raw) continue;
        half[i] = SDL_ConvertSurfaceFormat(raw, SDL_PIXELFORMAT_ARGB8888, 0);
        SDL_FreeSurface(raw);
    }
    auto alpha = [](SDL_Surface* sf, int x, int y) {
        return (int)(((uint32_t*)((uint8_t*)sf->pixels + y * sf->pitch))[x] >> 24);
    };
    if (half[0] && half[1]) {
        // where the ink ends on the left half, and starts (and from which row) on the right one
        int inkR = -1, inkL = half[1]->w, top = half[1]->h, bottom = -1;
        for (int y = 0; y < half[0]->h; y++)
            for (int x = 0; x < half[0]->w; x++)
                if (alpha(half[0], x, y) > 127) inkR = std::max(inkR, x);
        for (int y = 0; y < half[1]->h; y++)
            for (int x = 0; x < half[1]->w; x++)
                if (alpha(half[1], x, y) > 127) {
                    inkL = std::min(inkL, x);
                    top = std::min(top, y);
                    bottom = std::max(bottom, y);
                }
        if (inkR >= 0 && bottom >= 0) {
            // ь is the bare upright in its upper part: its thickness
            int row = top + (bottom - top) / 5, stem = 0;
            for (int x = inkL; x < half[1]->w && alpha(half[1], x, row) > 127; x++) stem++;
            int at = std::max(0, inkR + 1 - stem - inkL);
            int h = std::max(half[0]->h, half[1]->h), w = std::max(half[0]->w, at + half[1]->w);
            out = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_ARGB8888);
            for (int i = 0; out && i < 2; i++)
                for (int y = 0; y < half[i]->h; y++) {
                    uint32_t* d = (uint32_t*)((uint8_t*)out->pixels + y * out->pitch) + (i ? at : 0);
                    for (int x = 0; x < half[i]->w; x++)
                        d[x] = std::max(d[x] >> 24, (uint32_t)alpha(half[i], x, y)) << 24 | 0xFFFFFF;
                }
        }
    }
    for (SDL_Surface* sf : half) SDL_FreeSurface(sf);
    return out;
}

// pieces of s, each drawn by one font, or one joined letter
struct Run { std::string s; TTF_Font* f; SDL_Surface* joined; };
static std::vector<Run> textRuns(const std::string& s, int font) {
    std::vector<Run> runs;
    for (size_t i = 0; i < s.size();) {
        unsigned char c = s[i];
        size_t n = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
        if (i + n > s.size()) n = s.size() - i;
        uint32_t cp = n == 1 ? c : n == 2 ? (c & 0x1F) : n == 3 ? (c & 0x0F) : (c & 0x07);
        for (size_t k = 1; k < n; k++) cp = (cp << 6) | (s[i + k] & 0x3F);
        TTF_Font* f = fonts[font];
#ifdef ZETON_SWITCH2
        const bool bad = cp == 0x0409 || cp == 0x0459;  // Switch 2's љ is drawn broken
#else
        const bool bad = false;
#endif
        SDL_Surface* joined = nullptr;
        if (cp > 0x7F && (bad || !TTF_GlyphIsProvided32(f, cp))) {
            joined = joinedGlyph(font, cp);
            if (!joined && fallbackFont(font) && TTF_GlyphIsProvided32(fallbackFont(font), cp)) f = fallbackFont(font);
        }
        if (runs.empty() || joined || runs.back().joined || runs.back().f != f) runs.push_back({"", f, joined});
        runs.back().s.append(s, i, n);
        i += n;
    }
    return runs;
}

static SDL_Surface* renderRuns(const std::string& s, int font, SDL_Color col) {
    auto runs = textRuns(s, font);
    if (runs.size() == 1 && runs[0].f == fonts[font] && !runs[0].joined) return TTF_RenderUTF8_Blended(fonts[font], s.c_str(), col);
    std::vector<SDL_Surface*> parts;
    int w = 0, h = TTF_FontHeight(fonts[font]), asc = TTF_FontAscent(fonts[font]);
    for (auto& r : runs) {
        SDL_Surface* p = r.joined ? SDL_ConvertSurfaceFormat(r.joined, SDL_PIXELFORMAT_ARGB8888, 0)
                                  : TTF_RenderUTF8_Blended(r.f, r.s.c_str(), col);
        if (p && r.joined) SDL_SetSurfaceColorMod(p, col.r, col.g, col.b);
        parts.push_back(p);
        if (p) w += p->w;
    }
    SDL_Surface* out = SDL_CreateRGBSurfaceWithFormat(0, std::max(w, 1), h, 32, SDL_PIXELFORMAT_ARGB8888);
    int x = 0;
    for (size_t i = 0; i < runs.size(); i++) {
        SDL_Surface* p = parts[i];
        if (!p) continue;
        if (out) {
            SDL_SetSurfaceBlendMode(p, SDL_BLENDMODE_NONE);
            SDL_Rect d{x, asc - TTF_FontAscent(runs[i].f), p->w, p->h};
            SDL_BlitSurface(p, nullptr, out, &d);
        }
        x += p->w;
        SDL_FreeSurface(p);
    }
    return out;
}

static Text* text(const std::string& s, int font, uint32_t color) {
    if (s.empty()) return nullptr;
    char key[16];
    snprintf(key, sizeof key, "%d|%06X|", font, (unsigned)color);
    std::string k = key + s;
    auto it = textCache.find(k);
    if (it != textCache.end()) { it->second.lastUse = frameNo; return &it->second; }

    SDL_Surface* surf = renderRuns(s, font, rgb(color));
    if (!surf) return nullptr;
    Text t;
    t.tex = SDL_CreateTextureFromSurface(R, surf);
    t.w = surf->w;
    t.h = surf->h;
    t.lastUse = frameNo;
    SDL_FreeSurface(surf);
    return &(textCache[k] = t);
}

static void gcText() {
    if (textCache.size() < 400) return;
    for (auto it = textCache.begin(); it != textCache.end();) {
        if (frameNo - it->second.lastUse > 120) { SDL_DestroyTexture(it->second.tex); it = textCache.erase(it); }
        else ++it;
    }
}

static int textWidth(const std::string& s, int font) {
    int w = 0;
    for (auto& r : textRuns(s, font)) {
        int rw = r.joined ? r.joined->w : 0;
        if (!r.joined) TTF_SizeUTF8(r.f, r.s.c_str(), &rw, nullptr);
        w += rw;
    }
    return w;
}

static std::string fitText(const std::string& s, int font, int maxW) {
    if (maxW <= 0 || textWidth(s, font) <= maxW) return s;
    std::string t = s;
    while (!t.empty()) {
        // don't cut a utf-8 char in half
        while (!t.empty() && ((unsigned char)t.back() & 0xC0) == 0x80) t.pop_back();
        if (!t.empty()) t.pop_back();
        while (!t.empty() && t.back() == ' ') t.pop_back();
        if (textWidth(t + "…", font) <= maxW) return t + "…";
    }
    return "…";
}

// align: 0 left, 1 center, 2 right
static int drawText(const std::string& s, int x, int y, int font, uint32_t color, int align = 0, int maxW = 0,
                    uint8_t alpha = 255) {
    Text* t = text(maxW > 0 ? fitText(s, font, maxW) : s, font, color);
    if (!t) return 0;
    int dx = align == 1 ? x - t->w / 2 : align == 2 ? x - t->w : x;
    SDL_Rect dst{dx, y, t->w, t->h};
    SDL_SetTextureAlphaMod(t->tex, alpha);
    SDL_RenderCopy(R, t->tex, nullptr, &dst);
    return t->w;
}

// a title too long for its space scrolls once it has been looked at for 3 s
static void drawMarquee(const std::string& s, int x, int y, int font, uint32_t color, int maxW) {
    static std::string shown;
    static uint32_t since = 0;
    uint32_t now = SDL_GetTicks();
    if (s != shown) { shown = s; since = now; }
    Text* t = text(s, font, color);
    if (!t || t->w <= maxW || now - since < 3000) { drawText(s, x, y, font, color, 0, maxW); return; }
    const int gap = 80;
    const float speed = 60;  // px/s
    float run = (t->w + gap) / speed, pause = 2;
    float p = fmodf((now - since - 3000) / 1000.f, run + pause);
    int off = p < pause ? 0 : (int)((p - pause) * speed);
    SDL_Rect old;
    SDL_bool had = SDL_RenderIsClipEnabled(R);
    SDL_RenderGetClipRect(R, &old);
    SDL_Rect clip{x, y - 8, maxW, t->h + 16};
    SDL_RenderSetClipRect(R, &clip);
    SDL_SetTextureAlphaMod(t->tex, 255);
    for (int k = 0; k < 2; k++) {
        SDL_Rect d{x - off + k * (t->w + gap), y, t->w, t->h};
        SDL_RenderCopy(R, t->tex, nullptr, &d);
    }
    SDL_RenderSetClipRect(R, had ? &old : nullptr);
}

static float clampf(float v, float a, float b) { return v < a ? a : v > b ? b : v; }
static float smoothstep(float a, float b, float x) {
    float t = clampf((x - a) / (b - a), 0, 1);
    return t * t * (3 - 2 * t);
}

static float roundedSd(float px, float py, float cx, float cy, float hw, float hh, float r) {
    float qx = fabsf(px - cx) - (hw - r), qy = fabsf(py - cy) - (hh - r);
    float ox = std::max(qx, 0.f), oy = std::max(qy, 0.f);
    return sqrtf(ox * ox + oy * oy) + std::min(std::max(qx, qy), 0.f) - r;
}

static int scaleQ() {
    float sx = 1, sy = 1;
    SDL_RenderGetScale(R, &sx, &sy);
    return std::max(4, (int)lroundf(std::max(sx, sy) * 4));
}

static SDL_Texture* shapeTexture(int S, float cx, float cy, float hw, float hh, float r, float soft) {
    SDL_Surface* sf = SDL_CreateRGBSurfaceWithFormat(0, S, S, 32, SDL_PIXELFORMAT_ARGB8888);
    for (int y = 0; y < S; y++) {
        uint32_t* row = (uint32_t*)((uint8_t*)sf->pixels + y * sf->pitch);
        for (int x = 0; x < S; x++) {
            float sd = roundedSd(x + .5f, y + .5f, cx, cy, hw, hh, r);
            float a = soft > 0 ? 1 - smoothstep(-soft * .6f, soft, sd) : clampf(.5f - sd, 0, 1);
            row[x] = ((uint32_t)(a * 255 + .5f) << 24) | 0xFFFFFF;
        }
    }
    SDL_Texture* t = SDL_CreateTextureFromSurface(R, sf);
    SDL_FreeSurface(sf);
    SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
    SDL_SetTextureScaleMode(t, SDL_ScaleModeLinear);
    return t;
}

struct Nine {
    SDL_Texture* tex = nullptr;
    int k = 0, pad = 0;
    int kt = 0;
};
static std::map<std::tuple<int, int, int>, Nine> nineCache;
static std::map<std::pair<int, int>, SDL_Texture*> circleCache;

static Nine& nine(int r, int soft) {
    int q = scaleQ();
    Nine& n = nineCache[{r, soft, q}];
    if (n.tex) return n;
    float sc = q / 4.f;
    n.pad = soft;
    n.k = soft ? soft * 2 + r + 1 : r;
    n.kt = (int)ceilf(n.k * sc);
    int S = n.kt * 2 + 4;  // flat middle so linear filtering never samples a corner
    float half = S / 2.f - soft * sc;
    n.tex = shapeTexture(S, S / 2.f, S / 2.f, half, half, r * sc, soft * sc);
    return n;
}

static void drawNine(Nine& n, int x, int y, int w, int h, uint32_t c, uint8_t a) {
    x -= n.pad; y -= n.pad; w += 2 * n.pad; h += 2 * n.pad;
    int k = std::min(n.k, std::min(w, h) / 2);
    SDL_SetTextureColorMod(n.tex, c >> 16, (c >> 8) & 0xFF, c & 0xFF);
    SDL_SetTextureAlphaMod(n.tex, a);
    int sx[3] = {0, n.kt + 1, n.kt + 4}, sw[3] = {n.kt, 2, n.kt};
    int dx[3] = {x, x + k, x + w - k}, dw[3] = {k, w - 2 * k, k};
    int dy[3] = {y, y + k, y + h - k}, dh[3] = {k, h - 2 * k, k};
    for (int j = 0; j < 3; j++)
        for (int i = 0; i < 3; i++) {
            if (dw[i] <= 0 || dh[j] <= 0) continue;
            SDL_Rect s{sx[i], sx[j], sw[i], sw[j]}, d{dx[i], dy[j], dw[i], dh[j]};
            SDL_RenderCopy(R, n.tex, &s, &d);
        }
}

static void fillRound(int x, int y, int w, int h, int r, uint32_t c, uint8_t a = 255) {
    r = std::max(0, std::min(r, std::min(w, h) / 2));
    if (r == 0) {
        setColor(c, a);
        SDL_Rect rc{x, y, w, h};
        SDL_RenderFillRect(R, &rc);
        return;
    }
    drawNine(nine(r, 0), x, y, w, h, c, a);
}

// the focus frame, as on Switch 2: colours that turn around it. A band inside the edge is
// filled; whatever is drawn next covers the middle
static const uint32_t FOCUS_COLS[] = {0x7B5CFF, 0xB54DFF, 0xF052C8, 0xB54DFF, 0x5C7CFF};
static void focusFrame(int x, int y, int w, int h, int r, uint8_t a = 255) {
    const int n = sizeof FOCUS_COLS / sizeof *FOCUS_COLS, K = 10;
    const float band = 12, turn = SDL_GetTicks() / 1000.f * .35f;
    const float cx = x + w / 2.f, cy = y + h / 2.f;
    r = std::max(0, std::min(r, std::min(w, h) / 2));
    const float cs[4][3] = {{(float)(x + w - r), (float)(y + r), -90}, {(float)(x + w - r), (float)(y + h - r), 0},
                            {(float)(x + r), (float)(y + h - r), 90}, {(float)(x + r), (float)(y + r), 180}};
    std::vector<SDL_Vertex> v;
    for (auto& c : cs)
        for (int k = 0; k <= K; k++) {
            float ang = (c[2] + 90.f * k / K) * (float)M_PI / 180.f, ca = cosf(ang), sa = sinf(ang);
            float ox = c[0] + ca * r, oy = c[1] + sa * r;
            float p = atan2f(oy - cy, ox - cx) / (2 * (float)M_PI) + turn;
            p = (p - floorf(p)) * n;
            int i = (int)p % n;
            uint32_t col = mix(FOCUS_COLS[i], FOCUS_COLS[(i + 1) % n], p - floorf(p));
            SDL_Color sc{(uint8_t)(col >> 16), (uint8_t)(col >> 8), (uint8_t)col, a};
            SDL_Color edge = sc;
            edge.a = 0;
            v.push_back({{ox + ca, oy + sa}, edge, {0, 0}});  // one pixel of fade outside: no jagged edge
            v.push_back({{ox, oy}, sc, {0, 0}});
            v.push_back({{ox - ca * band, oy - sa * band}, sc, {0, 0}});
        }
    std::vector<int> idx;
    const int P = (int)v.size() / 3;
    for (int i = 0; i < P; i++) {
        int a0 = 3 * i, b0 = 3 * ((i + 1) % P);
        for (int j = 0; j < 2; j++) {
            int q[6] = {a0 + j, a0 + j + 1, b0 + j + 1, a0 + j, b0 + j + 1, b0 + j};
            idx.insert(idx.end(), q, q + 6);
        }
    }
    SDL_RenderGeometry(R, nullptr, v.data(), (int)v.size(), idx.data(), (int)idx.size());
}

static void fillCircle(int cx, int cy, int r, uint32_t c, uint8_t a = 255) {
    int q = scaleQ();
    SDL_Texture*& t = circleCache[{r, q}];
    if (!t) {
        int S = (int)ceilf(2 * r * q / 4.f);
        t = shapeTexture(S, S / 2.f, S / 2.f, S / 2.f, S / 2.f, S / 2.f, 0);
    }
    SDL_SetTextureColorMod(t, c >> 16, (c >> 8) & 0xFF, c & 0xFF);
    SDL_SetTextureAlphaMod(t, a);
    SDL_Rect d{cx - r, cy - r, 2 * r, 2 * r};
    SDL_RenderCopy(R, t, nullptr, &d);
}

static void dropShadow(int x, int y, int w, int h, int r, int soft, uint8_t a, int offY = 4) {
    drawNine(nine(std::max(1, r), soft), x, y + offY, w, h, col::shadow, (uint8_t)(a * col::shadowA / 255));
}

static void fillRect(int x, int y, int w, int h, uint32_t c, uint8_t a = 255) {
    setColor(c, a);
    SDL_Rect r{x, y, w, h};
    SDL_RenderFillRect(R, &r);
}

static const int GLYPH_R = 13;

static int capMidOf(int font) {
    static int cache[F_COUNT] = {-1, -1, -1, -1, -1, -1, -1};
    if (cache[font] < 0) {
        int minx, maxx, miny, maxy, adv;
        cache[font] = TTF_GlyphMetrics(fonts[font], 'H', &minx, &maxx, &miny, &maxy, &adv) == 0
                          ? TTF_FontAscent(fonts[font]) - maxy / 2
                          : fontSizes[font] * 2 / 3;
    }
    return cache[font];
}

static void drawButtonGlyph(int cx, int cy, const char* button) {
    fillCircle(cx, cy, GLYPH_R, col::glyph);
    std::string b = button;
    if (b == "+" || b == "-") {
        fillRound(cx - 6, cy - 1, 12, 3, 1, col::glyphInk);
        if (b == "+") fillRound(cx - 1, cy - 6, 3, 12, 1, col::glyphInk);
        return;
    }
    Text* t = text(b, F_S, col::glyphInk);
    if (!t) return;
    // center the ink, not the text box; measured from the pixels, as fonts report some glyphs' width wrong (Y)
    static std::map<std::string, std::pair<int, int>> inkMid;
    auto it = inkMid.find(b);
    if (it == inkMid.end()) {
        std::pair<int, int> m{t->w, t->h};  // doubled
        SDL_Surface* s = TTF_RenderUTF8_Blended(fonts[F_S], b.c_str(), SDL_Color{255, 255, 255, 255});
        SDL_Surface* a = s ? SDL_ConvertSurfaceFormat(s, SDL_PIXELFORMAT_ARGB8888, 0) : nullptr;
        if (a) {
            int x0 = a->w, x1 = -1, y0 = a->h, y1 = -1;
            for (int y = 0; y < a->h; y++) {
                const Uint32* row = (const Uint32*)((const Uint8*)a->pixels + y * a->pitch);
                for (int x = 0; x < a->w; x++)
                    if ((row[x] >> 24) > 100) { x0 = std::min(x0, x); x1 = std::max(x1, x); y0 = std::min(y0, y); y1 = std::max(y1, y); }
            }
            if (x1 >= 0) m = {x0 + x1 + 1, y0 + y1 + 1};
        }
        SDL_FreeSurface(a);
        SDL_FreeSurface(s);
        it = inkMid.emplace(b, m).first;
    }
    SDL_Rect d{cx - it->second.first / 2, cy - it->second.second / 2, t->w, t->h};
    SDL_SetTextureAlphaMod(t->tex, 255);
    SDL_RenderCopy(R, t->tex, nullptr, &d);
}

static const char* tr(const char* en);
static int hintWidth(const char* action) { return 2 * GLYPH_R + 8 + textWidth(tr(action), F_S) + 28; }
static int drawHint(int x, int cy, const char* button, const char* action) {
    drawButtonGlyph(x + GLYPH_R, cy, button);
    action = tr(action);
    int w = drawText(action, x + 2 * GLYPH_R + 8, cy - capMidOf(F_S), F_S, col::ink);
    return 2 * GLYPH_R + 8 + w + 28;
}

static std::map<std::pair<int, int>, SDL_Texture*> ringCache;
static void drawRing(int cx, int cy, int r, int thick, float frac, uint32_t c, uint8_t a = 255) {
    if (frac <= 0) return;
    int q = scaleQ();
    float sc = q / 4.f, half = r + thick;
    SDL_Texture*& t = ringCache[{r * 64 + thick, q}];
    if (!t) {
        int S = (int)ceilf(2 * half * sc);
        SDL_Surface* sf = SDL_CreateRGBSurfaceWithFormat(0, S, S, 32, SDL_PIXELFORMAT_ARGB8888);
        float m = S / 2.f;
        for (int y = 0; y < S; y++) {
            uint32_t* row = (uint32_t*)((uint8_t*)sf->pixels + y * sf->pitch);
            for (int x = 0; x < S; x++) {
                float d = hypotf(x + .5f - m, y + .5f - m);
                float sd = fabsf(d - r * sc) - thick * sc / 2;
                row[x] = ((uint32_t)(clampf(.5f - sd, 0, 1) * 255 + .5f) << 24) | 0xFFFFFF;
            }
        }
        t = SDL_CreateTextureFromSurface(R, sf);
        SDL_FreeSurface(sf);
        SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
        SDL_SetTextureScaleMode(t, SDL_ScaleModeLinear);
    }
    if (frac >= 1) {
        SDL_SetTextureColorMod(t, c >> 16, (c >> 8) & 0xFF, c & 0xFF);
        SDL_SetTextureAlphaMod(t, a);
        SDL_FRect d{cx - half, cy - half, 2 * half, 2 * half};
        SDL_RenderCopyF(R, t, nullptr, &d);
        return;
    }
    // partial ring: overlapping round dots along the arc, so it needs nothing but circles
    int n = std::max(2, (int)ceilf(frac * 2 * 3.14159f * r / 1.5f));
    for (int i = 0; i <= n; i++) {
        float ang = frac * i / n * 6.2831853f - 1.5707963f;
        fillCircle((int)lroundf(cx + cosf(ang) * r), (int)lroundf(cy + sinf(ang) * r), std::max(1, thick / 2 + 1), c, a);
    }
}

static const uint32_t EXIT_HOLD_MS = 1000;
static float exitHold = 0;
static float exitHoldPreview = -1;  // ZETON_EXIT_HOLD, for screenshots
static void drawExitHint(int x, int cy) {
    float h = exitHoldPreview >= 0 ? exitHoldPreview : exitHold;
    drawHint(x, cy, "B", tr("Exit"));
    if (h > 0) {
        drawRing(x + GLYPH_R, cy, GLYPH_R + 3, 3, 1, col::ink3, 70);
        drawRing(x + GLYPH_R, cy, GLYPH_R + 3, 3, h, col::danger);
    }
}

// english strings are the keys, missing ones stay english
enum { L_EN, L_SR, L_RU, L_IT, L_FR, L_ES, L_COUNT };
static int lang = L_EN;
static const char* const LANG_CODES[L_COUNT] = {"en", "sr", "ru", "it", "fr", "es"};
static const char* const LANG_NAMES[L_COUNT] = {"English", "Српски", "Русский", "Italiano", "Français", "Español"};
static int langFromCode(const std::string& c) {
    for (int i = 0; i < L_COUNT; i++) if (c == LANG_CODES[i]) return i;
    return L_EN;
}
static const std::map<std::string, std::array<const char*, L_COUNT - 1>> TR = {
    {"Exit", {"Изађи", "Выход", "Esci", "Quitter", "Salir"}},
    {"Recent", {"Недавно", "Недавние", "Recenti", "Récents", "Recientes"}},
    {"Favorites", {"Омиљено", "Избранное", "Preferiti", "Favoris", "Favoritos"}},
    {"Favorite", {"Омиљено", "Избранное", "Preferito", "Favori", "Favorito"}},
    {"Settings", {"Подешавања", "Настройки", "Impostazioni", "Paramètres", "Ajustes"}},
    {"Play", {"Играј", "Играть", "Gioca", "Jouer", "Jugar"}},
    {"Back", {"Назад", "Назад", "Indietro", "Retour", "Atrás"}},
    {"Close", {"Затвори", "Закрыть", "Chiudi", "Fermer", "Cerrar"}},
    {"Select", {"Изабери", "Выбрать", "Seleziona", "Valider", "Aceptar"}},
    {"Hold B to exit", {"Држи B за излаз", "Удерживайте B для выхода", "Tieni premuto B per uscire", "Maintenez B pour quitter", "Mantén B para salir"}},
    {"Added to favorites", {"Додато у омиљене", "Добавлено в избранное", "Aggiunto ai preferiti", "Ajouté aux favoris", "Añadido a favoritos"}},
    {"Removed from favorites", {"Уклоњено из омиљених", "Удалено из избранного", "Rimosso dai preferiti", "Retiré des favoris", "Quitado de favoritos"}},
    {"No core configured for this system", {"За ову платформу није подешено језгро", "Для этой платформы не задано ядро", "Nessun core configurato per questa piattaforma", "Aucun cœur configuré pour cette plateforme", "No hay núcleo configurado para esta plataforma"}},
    {"Core not found: ", {"Језгро није пронађено: ", "Ядро не найдено: ", "Core non trovato: ", "Cœur introuvable : ", "Núcleo no encontrado: "}},
    {"This loader does not support launching other NROs", {"Овај учитавач не може да покреће друге NRO програме", "Этот загрузчик не может запускать другие NRO", "Questo loader non può avviare altri NRO", "Ce chargeur ne peut pas lancer d'autres NRO", "Este cargador no puede iniciar otros NRO"}},
    {"PC preview: would launch ", {"PC преглед: покренуло би се ", "Предпросмотр на ПК: запустится ", "Anteprima PC: verrebbe avviato ", "Aperçu PC : lancerait ", "Vista previa en PC: se iniciaría "}},
    {"No games here yet", {"Овде још нема игара", "Здесь пока нет игр", "Ancora nessun gioco qui", "Aucun jeu ici pour l'instant", "Aún no hay juegos aquí"}},
    {"Put ROMs in ", {"Убаци игре у ", "Скопируйте игры в ", "Copia i giochi in ", "Copiez les jeux dans ", "Copia los juegos en "}},
    {"Core  ", {"Језгро  ", "Ядро  ", "Core  ", "Cœur  ", "Núcleo  "}},
    {"Core not installed", {"Језгро није инсталирано", "Ядро не установлено", "Core non installato", "Cœur non installé", "Núcleo no instalado"}},
    {"not installed", {"није инсталирано", "не установлено", "non installato", "non installé", "no instalado"}},
    {"No games found", {"Нема пронађених игара", "Игры не найдены", "Nessun gioco trovato", "Aucun jeu trouvé", "No se encontraron juegos"}},
    {"Copy ROMs to sdmc:/roms/<system>/  e.g. sdmc:/roms/nes, sdmc:/roms/snes, sdmc:/roms/gba", {"Убаци игре у sdmc:/roms/<платформа>/  нпр. sdmc:/roms/nes, sdmc:/roms/snes, sdmc:/roms/gba", "Скопируйте игры в sdmc:/roms/<платформа>/  например sdmc:/roms/nes, sdmc:/roms/snes, sdmc:/roms/gba", "Copia i giochi in sdmc:/roms/<piattaforma>/  es. sdmc:/roms/nes, sdmc:/roms/snes, sdmc:/roms/gba", "Copiez les jeux dans sdmc:/roms/<plateforme>/  p. ex. sdmc:/roms/nes, sdmc:/roms/snes, sdmc:/roms/gba", "Copia los juegos en sdmc:/roms/<plataforma>/  p. ej. sdmc:/roms/nes, sdmc:/roms/snes, sdmc:/roms/gba"}},
    {"Cores go in ", {"Језгра иду у ", "Ядра хранятся в ", "I core vanno in ", "Les cœurs vont dans ", "Los núcleos van en "}},
    {"  (or RetroArch's ", {"  (или RetroArch-ова ", "  (или ядра RetroArch: ", "  (o quelli di RetroArch: ", "  (ou ceux de RetroArch : ", "  (o los de RetroArch: "}},
    {"Systems and folders can be edited in ", {"Платформе и фасцикле се мењају у ", "Платформы и папки настраиваются в ", "Piattaforme e cartelle si modificano in ", "Plateformes et dossiers se modifient dans ", "Plataformas y carpetas se editan en "}},
    {"Platforms", {"Платформе", "Платформы", "Piattaforme", "Plateformes", "Plataformas"}},
    {"Library", {"Библиотека", "Библиотека", "Libreria", "Bibliothèque", "Biblioteca"}},
    {"Gameplay", {"Игра", "Игра", "Gioco", "Jeu", "Juego"}},
    {"Appearance", {"Изглед", "Внешний вид", "Aspetto", "Apparence", "Apariencia"}},
    {"About", {"О апликацији", "О программе", "Info", "À propos", "Acerca de"}},
    {"Use this folder", {"Користи ову фасциклу", "Использовать эту папку", "Usa questa cartella", "Utiliser ce dossier", "Usar esta carpeta"}},
    {"Choose", {"Изабери", "Выбрать", "Scegli", "Valider", "Aceptar"}},
    {"   ·   platforms go in ", {"   ·   платформе иду у ", "   ·   платформы будут в ", "   ·   le piattaforme vanno in ", "   ·   les plateformes vont dans ", "   ·   las plataformas van en "}},
    {"<platform>", {"<платформа>", "<платформа>", "<piattaforma>", "<plateforme>", "<plataforma>"}},
    {"ROMs folder: ", {"Фасцикла са играма: ", "Папка с играми: ", "Cartella dei giochi: ", "Dossier des jeux : ", "Carpeta de juegos: "}},
    {" folder: ", {" фасцикла: ", " — папка: ", " – cartella: ", " – dossier : ", " – carpeta: "}},
    {"Up one folder", {"Ниво изнад", "Наверх", "Cartella superiore", "Dossier parent", "Carpeta superior"}},
    {"No folders here", {"Овде нема фасцикли", "Здесь нет папок", "Nessuna cartella qui", "Aucun dossier ici", "No hay carpetas aquí"}},
    {"Choose the ROMs folder", {"Изабери фасциклу са играма", "Выберите папку с играми", "Scegli la cartella dei giochi", "Choisissez le dossier des jeux", "Elige la carpeta de juegos"}},
    {"Choose the %s folder", {"Изабери фасциклу за %s", "Выберите папку для %s", "Scegli la cartella per %s", "Choisissez le dossier pour %s", "Elige la carpeta de %s"}},
    {"Show this platform", {"Прикажи ову платформу", "Показывать эту платформу", "Mostra questa piattaforma", "Afficher cette plateforme", "Mostrar esta plataforma"}},
    {"Hidden platforms get no tab and are not scanned", {"Скривена платформа нема картицу и игре се не траже", "У скрытой платформы нет вкладки, и игры не ищутся", "Una piattaforma nascosta non ha scheda e i giochi non vengono cercati", "Une plateforme masquée n'a pas d'onglet et ses jeux ne sont pas cherchés", "Una plataforma oculta no tiene pestaña y sus juegos no se buscan"}},
    {"Emulator core", {"Језгро емулатора", "Ядро эмулятора", "Core dell'emulatore", "Cœur d'émulation", "Núcleo del emulador"}},
    {"none configured", {"није подешено", "не задано", "nessuno configurato", "aucun configuré", "ninguno configurado"}},
    {"Not installed - put ", {"Није инсталирано – стави ", "Не установлено — поместите ", "Non installato: metti ", "Non installé : placez ", "No instalado: pon "}},
    {" in ", {" у ", " в ", " in ", " dans ", " en "}},
    {"Жeton core - quitting the game returns here", {"Жeton језгро – по изласку из игре враћаш се овде", "Ядро Жeton — выход из игры возвращает сюда", "Core Жeton: uscendo dal gioco si torna qui", "Cœur Жeton : quitter le jeu ramène ici", "Núcleo Жeton: al salir del juego vuelves aquí"}},
    {"RetroArch core - quitting the game goes to the homebrew menu", {"RetroArch језгро – по изласку из игре одлазиш у homebrew мени", "Ядро RetroArch — выход из игры ведёт в меню homebrew", "Core RetroArch: uscendo dal gioco si va al menu homebrew", "Cœur RetroArch : quitter le jeu mène au menu homebrew", "Núcleo RetroArch: al salir del juego vas al menú homebrew"}},
    {"ROM folder", {"Фасцикла са играма", "Папка с играми", "Cartella dei giochi", "Dossier des jeux", "Carpeta de juegos"}},
    {"ROMs folder", {"Фасцикла са играма", "Папка с играми", "Cartella dei giochi", "Dossier des jeux", "Carpeta de juegos"}},
    {"Default: inside the ROMs folder", {"Подразумевано: у фасцикли са играма", "По умолчанию: в папке с играми", "Predefinita: nella cartella dei giochi", "Par défaut : dans le dossier des jeux", "Predeterminada: en la carpeta de juegos"}},
    {"Custom folder", {"Посебна фасцикла", "Своя папка", "Cartella personalizzata", "Dossier personnalisé", "Carpeta personalizada"}},
    {"File types", {"Типови фајлова", "Типы файлов", "Tipi di file", "Types de fichiers", "Tipos de archivo"}},
    {"Games found", {"Пронађено игара", "Найдено игр", "Giochi trovati", "Jeux trouvés", "Juegos encontrados"}},
    {"Box art source", {"Извор омота", "Источник обложек", "Fonte copertine", "Source des jaquettes", "Fuente de carátulas"}},
    {"none", {"нема", "нет", "nessuna", "aucune", "ninguna"}},
    {"Hidden", {"Скривено", "Скрыто", "Nascosta", "Masquée", "Oculta"}},
    {"Each platform has a subfolder, e.g. ", {"Свака платформа има своју фасциклу, нпр. ", "У каждой платформы своя папка, например ", "Ogni piattaforma ha la sua cartella, es. ", "Chaque plateforme a son dossier, p. ex. ", "Cada plataforma tiene su carpeta, p. ej. "}},
    {"Download box art automatically", {"Аутоматски преузимај омоте", "Загружать обложки автоматически", "Scarica automaticamente le copertine", "Télécharger les jaquettes automatiquement", "Descargar carátulas automáticamente"}},
    {"Looks up missing covers in the background when the library loads", {"Омоти који недостају преузимају се у позадини", "Недостающие обложки загружаются в фоне", "Le copertine mancanti vengono scaricate in background", "Cherche en arrière-plan les jaquettes manquantes", "Las carátulas que faltan se descargan en segundo plano"}},
    {"Download missing box art now", {"Преузми омоте који недостају", "Загрузить недостающие обложки", "Scarica ora le copertine mancanti", "Télécharger les jaquettes manquantes", "Descargar ahora las carátulas que faltan"}},
    {"Working  ", {"У току  ", "Загрузка  ", "In corso  ", "En cours  ", "En curso  "}},
    {"Start", {"Почни", "Начать", "Avvia", "Lancer", "Iniciar"}},
    {"Covers downloaded this session: ", {"Преузето омота од покретања: ", "Загружено обложек: ", "Copertine scaricate: ", "Jaquettes téléchargées : ", "Carátulas descargadas: "}},
    {"Downloading box art", {"Преузимају се омоти", "Загрузка обложек", "Download delle copertine", "Téléchargement des jaquettes", "Descargando carátulas"}},
    {"Retry covers that were not found", {"Поново потражи омоте који нису нађени", "Ещё раз поискать ненайденные обложки", "Cerca di nuovo le copertine non trovate", "Rechercher à nouveau les jaquettes introuvables", "Buscar de nuevo las carátulas no encontradas"}},
    {"Games are skipped after one miss; this clears that list", {"Игре за које омот није нађен се прескачу; ово их враћа у претрагу", "Игры без обложки пропускаются; это вернёт их в поиск", "I giochi senza copertina vengono saltati; così tornano nella ricerca", "Les jeux sans jaquette sont ignorés ; ceci les remet dans la recherche", "Los juegos sin carátula se omiten; así vuelven a buscarse"}},
    {"Retry", {"Понови", "Повторить", "Riprova", "Réessayer", "Reintentar"}},
    {"Retrying: ", {"Поново се тражи: ", "Повторный поиск: ", "Nuova ricerca: ", "Nouvelle recherche : ", "Buscando de nuevo: "}},
    {"Show platforms without games", {"Прикажи платформе без игара", "Показывать платформы без игр", "Mostra piattaforme senza giochi", "Afficher les plateformes sans jeux", "Mostrar plataformas sin juegos"}},
    {"Rescan ROM folders", {"Освежи библиотеку", "Обновить библиотеку", "Aggiorna la libreria", "Actualiser la bibliothèque", "Actualizar la biblioteca"}},
    {"Run this after copying new games to the SD card", {"Покрени кад убациш нове игре на SD картицу", "Нажмите после копирования новых игр на SD-карту", "Usalo dopo aver copiato nuovi giochi sulla scheda SD", "À utiliser après avoir copié de nouveaux jeux sur la carte SD", "Úsalo después de copiar juegos nuevos a la tarjeta SD"}},
    {"Rescan", {"Освежи", "Обновить", "Aggiorna", "Actualiser", "Actualizar"}},
    {"Library rescanned", {"Библиотека је освежена", "Библиотека обновлена", "Libreria aggiornata", "Bibliothèque actualisée", "Biblioteca actualizada"}},
    {"The game could not be started", {"Игра није могла да се покрене", "Не удалось запустить игру", "Impossibile avviare il gioco", "Le jeu n'a pas pu démarrer", "No se pudo iniciar el juego"}},
    {"Game pictures", {"Слике игара", "Картинки игр", "Immagini dei giochi", "Images des jeux", "Imágenes de juegos"}},
    {"Box art", {"Кутија", "Коробка", "Copertina", "Boîte", "Carátula"}},
    {"Title screen", {"Насловни екран", "Титульный экран", "Schermata iniziale", "Écran titre", "Pantalla de título"}},
    {"Screenshot", {"Слика из игре", "Кадр из игры", "Schermata di gioco", "Capture de jeu", "Captura de juego"}},
    {"If a game has none of this kind, another kind is used", {"Ако игра нема ову врсту, користи се друга", "Если такой нет, берётся другая", "Se manca, se ne usa un'altra", "S'il n'y en a pas, une autre est utilisée", "Si no hay, se usa otra"}},
    {"Size", {"Величина", "Размер", "Dimensione", "Taille", "Tamaño"}},
    {"Small", {"Мала", "Маленький", "Piccola", "Petite", "Pequeño"}},
    {"Medium", {"Средња", "Средний", "Media", "Moyenne", "Mediano"}},
    {"Large", {"Велика", "Большой", "Grande", "Grande", "Grande"}},
    {"Sync saves with another Switch", {"Синхронизуј сејвове са другим Switch-ом", "Синхронизация сохранений с другим Switch", "Sincronizza i salvataggi con un altro Switch", "Synchroniser les sauvegardes avec une autre Switch", "Sincronizar partidas con otra Switch"}},
    {"Over the same Wi-Fi, or directly without a router", {"Преко исте Wi-Fi мреже или директно, без рутера", "Через одну Wi-Fi сеть или напрямую, без роутера", "Sulla stessa rete Wi-Fi o direttamente, senza router", "Sur le même Wi-Fi ou en direct, sans routeur", "Por la misma Wi-Fi o directamente, sin router"}},
    {"Save sync", {"Синхронизација сејвова", "Синхронизация сохранений", "Sincronizzazione salvataggi", "Synchronisation des sauvegardes", "Sincronizar partidas"}},
    {"Connection", {"Веза", "Соединение", "Connessione", "Connexion", "Conexión"}},
    {"Switch to Switch, no router needed", {"Од Switch-а до Switch-а, без рутера", "От Switch к Switch, без роутера", "Da Switch a Switch, senza router", "De Switch à Switch, sans routeur", "De Switch a Switch, sin router"}},
    {"Both consoles on the same Wi-Fi", {"Обе конзоле на истој Wi-Fi мрежи", "Обе консоли в одной сети Wi-Fi", "Entrambe le console sulla stessa rete Wi-Fi", "Les deux consoles sur le même Wi-Fi", "Ambas consolas en la misma Wi-Fi"}},
    {"Direct", {"Директно", "Напрямую", "Diretta", "Directe", "Directa"}},
    {"Same Wi-Fi", {"Иста Wi-Fi мрежа", "Одна сеть Wi-Fi", "Stessa rete Wi-Fi", "Même Wi-Fi", "Misma Wi-Fi"}},
    {"Save states too", {"И сачувана стања", "И сохранённые состояния", "Anche gli stati salvati", "Aussi les états sauvegardés", "También los estados guardados"}},
    {"Besides the games' own saves; they take longer", {"Поред сејвова игара; трају дуже", "Вместе с сохранениями игр; это дольше", "Oltre ai salvataggi dei giochi; richiede più tempo", "En plus des sauvegardes des jeux ; plus long", "Además de las partidas de los juegos; tarda más"}},
    {"Wait for the other Switch", {"Чекај други Switch", "Ждать другой Switch", "Attendi l'altro Switch", "Attendre l'autre Switch", "Esperar a la otra Switch"}},
    {"First on one console", {"Прво на једној конзоли", "Сначала на одной консоли", "Prima su una console", "D'abord sur une console", "Primero en una consola"}},
    {"Wait", {"Чекај", "Ждать", "Attendi", "Attendre", "Esperar"}},
    {"Find the other Switch", {"Пронађи други Switch", "Найти другой Switch", "Trova l'altro Switch", "Trouver l'autre Switch", "Buscar la otra Switch"}},
    {"Then on the other one", {"Затим на другој", "Затем на другой", "Poi sull'altra", "Puis sur l'autre", "Después en la otra"}},
    {"Switch 1 then chooses Find", {"Switch 1 затим бира Пронађи", "Затем Switch 1 выбирает «Найти»", "Poi Switch 1 sceglie Trova", "Puis la Switch 1 choisit Trouver", "Después Switch 1 elige Buscar"}},
    {"Switch 2 has to be waiting already", {"Switch 2 већ мора да чека", "Switch 2 уже должен ждать", "Switch 2 deve essere già in attesa", "La Switch 2 doit déjà attendre", "Switch 2 ya debe estar esperando"}},
    {"Find", {"Пронађи", "Найти", "Trova", "Trouver", "Buscar"}},
    {"The saves it replaces are kept in /config/zeton/sync-backup", {"Замењени сејвови се чувају у /config/zeton/sync-backup", "Заменённые сохранения хранятся в /config/zeton/sync-backup", "I salvataggi sostituiti restano in /config/zeton/sync-backup", "Les sauvegardes remplacées sont gardées dans /config/zeton/sync-backup", "Las partidas reemplazadas se guardan en /config/zeton/sync-backup"}},
    {"Switch 2 waits, Switch 1 finds", {"Switch 2 чека, Switch 1 проналази", "Switch 2 ждёт, Switch 1 ищет", "Switch 2 attende, Switch 1 cerca", "La Switch 2 attend, la Switch 1 cherche", "Switch 2 espera, Switch 1 busca"}},
    {"On Switch 1 open Жeton from the album, not through a game, or it can't connect", {"На Switch 1 отвори Жeton из албума, не преко игре, иначе не може да се повеже", "На Switch 1 открой Жeton из альбома, а не через игру, иначе он не подключится", "Su Switch 1 apri Жeton dall'album, non tramite un gioco, o non si collega", "Sur la Switch 1, ouvre Жeton depuis l'album, pas via un jeu, sinon il ne se connecte pas", "En Switch 1 abre Жeton desde el álbum, no a través de un juego, o no se conectará"}},
    {"Both have to be on the same Wi-Fi network", {"Обе морају бити на истој Wi-Fi мрежи", "Обе должны быть в одной сети Wi-Fi", "Devono essere sulla stessa rete Wi-Fi", "Les deux doivent être sur le même Wi-Fi", "Ambas deben estar en la misma Wi-Fi"}},
    {"Shared with RetroArch", {"Заједничко са RetroArch-ом", "Общие с RetroArch", "Condivisi con RetroArch", "Partagées avec RetroArch", "Compartidas con RetroArch"}},
    {"Saves from RetroArch on the same console are synced too", {"Сејвови из RetroArch-а на истој конзоли се такође синхронизују", "Сохранения RetroArch на этой консоли тоже синхронизируются", "Anche i salvataggi di RetroArch sulla stessa console vengono sincronizzati", "Les sauvegardes de RetroArch sur la même console sont aussi synchronisées", "Las partidas de RetroArch en la misma consola también se sincronizan"}},
    {"Not connected to Wi-Fi", {"Ниси повезан на Wi-Fi", "Нет подключения к Wi-Fi", "Non connesso al Wi-Fi", "Pas connecté au Wi-Fi", "Sin conexión Wi-Fi"}},
    {"The direct connection did not work", {"Директна веза није успела", "Прямое соединение не удалось", "La connessione diretta non ha funzionato", "La connexion directe n'a pas marché", "La conexión directa no funcionó"}},
    {"On Switch 1 open Жeton from the album, not through a game", {"На Switch 1 отвори Жeton из албума, не преко игре", "На Switch 1 открой Жeton из альбома, а не через игру", "Su Switch 1 apri Жeton dall'album, non tramite un gioco", "Sur la Switch 1, ouvre Жeton depuis l'album, pas via un jeu", "En Switch 1 abre Жeton desde el álbum, no a través de un juego"}},
    {"The other Switch was not found. Choose Wait on it first", {"Други Switch није пронађен. Прво на њему изабери Чекај", "Другой Switch не найден. Сначала выбери на нём «Ждать»", "L'altro Switch non è stato trovato. Prima scegli Attendi su di esso", "L'autre Switch est introuvable. Choisis d'abord Attendre dessus", "No se encontró la otra Switch. Elige primero Esperar en ella"}},
    {"The connection was lost", {"Веза је прекинута", "Соединение потеряно", "Connessione persa", "La connexion a été perdue", "Se perdió la conexión"}},
    {"The other Switch needs the same Жeton version", {"Други Switch мора имати исту верзију Жeton-а", "На другом Switch нужна та же версия Жeton", "L'altro Switch deve avere la stessa versione di Жeton", "L'autre Switch doit avoir la même version de Жeton", "La otra Switch necesita la misma versión de Жeton"}},
    {"Could not write the save files", {"Сејвови нису могли да се упишу", "Не удалось записать сохранения", "Impossibile scrivere i salvataggi", "Impossible d'écrire les sauvegardes", "No se pudieron escribir las partidas"}},
    {"Sync canceled", {"Синхронизација отказана", "Синхронизация отменена", "Sincronizzazione annullata", "Synchronisation annulée", "Sincronización cancelada"}},
    {"The direct connection works only on the console", {"Директна веза ради само на конзоли", "Прямое соединение работает только на консоли", "La connessione diretta funziona solo sulla console", "La connexion directe ne marche que sur la console", "La conexión directa solo funciona en la consola"}},
    {"the other Switch", {"други Switch", "другой Switch", "l'altro Switch", "l'autre Switch", "la otra Switch"}},
    {"Waiting for the other Switch", {"Чекам други Switch", "Ждём другой Switch", "In attesa dell'altro Switch", "En attente de l'autre Switch", "Esperando a la otra Switch"}},
    {"The direct connection is open", {"Директна веза је отворена", "Прямое соединение открыто", "La connessione diretta è aperta", "La connexion directe est ouverte", "La conexión directa está abierta"}},
    {"On the other Switch choose Find", {"На другом Switch-у изабери Пронађи", "На другом Switch выбери «Найти»", "Sull'altro Switch scegli Trova", "Sur l'autre Switch, choisis Trouver", "En la otra Switch elige Buscar"}},
    {"Looking for the other Switch", {"Тражим други Switch", "Ищем другой Switch", "Cerco l'altro Switch", "Recherche de l'autre Switch", "Buscando la otra Switch"}},
    {"It has to be waiting already", {"Он већ мора да чека", "Он уже должен ждать", "Deve essere già in attesa", "Elle doit déjà attendre", "Ya debe estar esperando"}},
    {"Connecting to %s", {"Повезујем се са %s", "Подключение к %s", "Connessione a %s", "Connexion à %s", "Conectando con %s"}},
    {"Connected to %s", {"Повезан са %s", "Подключено к %s", "Connesso a %s", "Connecté à %s", "Conectado con %s"}},
    {"The other Switch is comparing the saves", {"Други Switch упоређује сејвове", "Другой Switch сравнивает сохранения", "L'altro Switch sta confrontando i salvataggi", "L'autre Switch compare les sauvegardes", "La otra Switch está comparando las partidas"}},
    {"Ready to sync with %s", {"Спремно за синхронизацију са %s", "Готово к синхронизации с %s", "Pronto a sincronizzare con %s", "Prêt à synchroniser avec %s", "Listo para sincronizar con %s"}},
    {"The saves are already the same", {"Сејвови су већ исти", "Сохранения уже одинаковые", "I salvataggi sono già uguali", "Les sauvegardes sont déjà identiques", "Las partidas ya son iguales"}},
    {"Receive: %s", {"Примам: %s", "Получить: %s", "Da ricevere: %s", "À recevoir : %s", "Recibir: %s"}},
    {"Send: %s", {"Шаљем: %s", "Отправить: %s", "Da inviare: %s", "À envoyer : %s", "Enviar: %s"}},
    {"Changed on both, the newer one wins: %s", {"Мењано на обе, новији побеђује: %s", "Изменены на обеих, побеждает новое: %s", "Modificati su entrambe, vince il più recente: %s", "Modifiées des deux côtés, la plus récente l'emporte : %s", "Cambiadas en ambas, gana la más reciente: %s"}},
    {"Syncing with %s", {"Синхронизујем са %s", "Синхронизация с %s", "Sincronizzazione con %s", "Synchronisation avec %s", "Sincronizando con %s"}},
    {"Saves synced", {"Сејвови су синхронизовани", "Сохранения синхронизированы", "Salvataggi sincronizzati", "Sauvegardes synchronisées", "Partidas sincronizadas"}},
    {"Received: %s", {"Примљено: %s", "Получено: %s", "Ricevuti: %s", "Reçues : %s", "Recibidas: %s"}},
    {"Sent: %s", {"Послато: %s", "Отправлено: %s", "Inviati: %s", "Envoyées : %s", "Enviadas: %s"}},
    {"Sync did not work", {"Синхронизација није успела", "Синхронизация не удалась", "La sincronizzazione non è riuscita", "La synchronisation n'a pas marché", "La sincronización no funcionó"}},
    {"Sync", {"Синхронизуј", "Синхронизировать", "Sincronizza", "Synchroniser", "Sincronizar"}},
    {"OK", {"У реду", "OK", "OK", "OK", "OK"}},
    {"Cancel", {"Откажи", "Отмена", "Annulla", "Annuler", "Cancelar"}},
    {"Done", {"Готово", "Готово", "Fatto", "Terminé", "Listo"}},
    {"Move", {"Помери", "Переместить", "Sposta", "Déplacer", "Mover"}},
    {"Arrange", {"Распореди", "Упорядочить", "Disponi", "Organiser", "Organizar"}},
    {"Move with the D-pad or drag", {"Помери D-падом или превуци", "Перемещайте крестовиной или перетаскиванием", "Sposta con la croce o trascina", "Déplacez avec la croix ou glissez", "Mueve con la cruceta o arrastra"}},
    {"Picture size", {"Величина слике", "Размер изображения", "Dimensione immagine", "Taille de l'image", "Tamaño de imagen"}},
    {"Pixel perfect", {"Пиксел по пиксел", "Пиксель в пиксель", "Pixel perfect", "Pixel perfect", "Píxel perfecto"}},
    {"Full height", {"Пуна висина", "Во всю высоту", "Altezza piena", "Pleine hauteur", "Altura completa"}},
    {"Every pixel the same size, the picture may be a little smaller", {"Сви пиксели исте величине, слика може бити мало мања", "Все пиксели одного размера, картинка может быть чуть меньше", "Pixel tutti uguali, l'immagine può essere un po' più piccola", "Pixels tous égaux, l'image peut être un peu plus petite", "Píxeles iguales, la imagen puede ser algo más pequeña"}},
    {"As large as the screen allows, pixels may differ slightly", {"Највећа што екран дозвољава, пиксели могу мало да се разликују", "Максимальный размер, пиксели могут немного различаться", "La più grande possibile, i pixel possono variare un po'", "Aussi grande que possible, les pixels peuvent varier", "Lo más grande posible, los píxeles pueden variar"}},
    {"Show FPS", {"Прикажи FPS", "Показывать FPS", "Mostra FPS", "Afficher les FPS", "Mostrar FPS"}},
    {"Frames per second in the corner while playing", {"Број сличица у секунди у углу током игре", "Кадры в секунду в углу во время игры", "Fotogrammi al secondo nell'angolo durante il gioco", "Images par seconde dans le coin pendant le jeu", "Fotogramas por segundo en la esquina durante el juego"}},
    {"Upscaling", {"Увећање", "Масштабирование", "Upscaling", "Mise à l'échelle", "Escalado"}},
    {"Even pixels", {"Једнаки пиксели", "Ровные пиксели", "Pixel uniformi", "Pixels réguliers", "Píxeles uniformes"}},
    {"All pixels the same size, no shimmer when moving", {"Сви пиксели исте величине, без треперења у покрету", "Все пиксели одного размера, без мерцания в движении", "Pixel tutti uguali, senza sfarfallio in movimento", "Pixels tous de même taille, sans scintillement en mouvement", "Todos los píxeles iguales, sin parpadeo en movimiento"}},
    {"Original resolution", {"Оригинална резолуција", "Исходное разрешение", "Risoluzione originale", "Résolution d'origine", "Resolución original"}},
    {"3D drawn at", {"3D се црта у", "3D рисуется в", "3D disegnato a", "3D affichée en", "3D dibujado a"}},
    {"instead of", {"уместо", "вместо", "invece di", "au lieu de", "en vez de"}},
    {"Recommended", {"Препоручено", "Рекомендуется", "Consigliato", "Recommandé", "Recomendado"}},
    {"Default", {"Подразумевано", "По умолчанию", "Predefinito", "Par défaut", "Predeterminado"}},
    {"View", {"Приказ", "Вид", "Vista", "Vue", "Vista"}},
    {"Game list", {"Листа игара", "Список игр", "Elenco giochi", "Liste des jeux", "Lista de juegos"}},
    {"Horizontal", {"Хоризонтално", "Горизонтально", "Orizzontale", "Horizontale", "Horizontal"}},
    {"Vertical", {"Вертикално", "Вертикально", "Verticale", "Verticale", "Vertical"}},
    {"Games run across the screen", {"Игре иду преко екрана", "Игры идут по горизонтали", "I giochi scorrono in orizzontale", "Les jeux défilent horizontalement", "Los juegos van en horizontal"}},
    {"Games run down the screen", {"Игре иду низ екран", "Игры идут по вертикали", "I giochi scorrono in verticale", "Les jeux défilent verticalement", "Los juegos van en vertical"}},
    {"Opens the game menu. On a lone Joy-Con hold + or −", {"Отвара мени игре. На једном Joy-Con-у држи + или −", "Открывает меню игры. На одном Joy-Con удерживайте + или −", "Apre il menu del gioco. Con un solo Joy-Con tieni premuto + o −", "Ouvre le menu du jeu. Sur un seul Joy-Con, maintenez + ou −", "Abre el menú del juego. Con un solo Joy-Con mantén + o −"}},
    {"Detached Joy-Con", {"Одвојени Joy-Con", "Отсоединённые Joy-Con", "Joy-Con staccati", "Joy-Con détachés", "Joy-Con separados"}},
    {"Automatic", {"Аутоматски", "Автоматически", "Automatico", "Automatique", "Automático"}},
    {"One player", {"Један играч", "Один игрок", "Un giocatore", "Un joueur", "Un jugador"}},
    {"Two players", {"Два играча", "Два игрока", "Due giocatori", "Deux joueurs", "Dos jugadores"}},
    {"Hold one sideways and press SL + SR for two players", {"Окрени један водоравно и притисни SL + SR за два играча", "Поверните один горизонтально и нажмите SL + SR для двух игроков", "Tienine uno in orizzontale e premi SL + SR per due giocatori", "Tenez-en un à l'horizontale et appuyez sur SL + SR pour deux joueurs", "Pon uno en horizontal y pulsa SL + SR para dos jugadores"}},
    {"Two Joy-Con always work as one controller", {"Два Joy-Con-а увек раде као један контролер", "Два Joy-Con всегда работают как один контроллер", "Due Joy-Con funzionano sempre come un controller", "Deux Joy-Con fonctionnent toujours comme une seule manette", "Dos Joy-Con siempre funcionan como un mando"}},
    {"Each Joy-Con is a player, held sideways", {"Сваки Joy-Con је један играч, држи се водоравно", "Каждый Joy-Con — отдельный игрок, держится горизонтально", "Ogni Joy-Con è un giocatore, tenuto in orizzontale", "Chaque Joy-Con est un joueur, tenu à l'horizontale", "Cada Joy-Con es un jugador, en horizontal"}},
    {"Continue where you left off", {"Настави где си стао", "Продолжать с того же места", "Riprendi da dove avevi lasciato", "Reprendre là où vous en étiez", "Continuar donde lo dejaste"}},
    {"Saves the game when you exit and picks up from there next time", {"Игра се чува при изласку и следећи пут наставља одатле", "Игра сохраняется при выходе и продолжится с того же места", "Salva la partita quando esci e la riprende da lì la volta dopo", "Sauvegarde la partie en quittant et la reprend au même endroit", "Guarda la partida al salir y la retoma desde ahí la próxima vez"}},
    {"Press + and − together during a game", {"Притисни + и − заједно током игре", "Нажмите + и − вместе во время игры", "Premi + e − insieme durante il gioco", "Appuyez sur + et − ensemble en jeu", "Pulsa + y − a la vez durante la partida"}},
    {"Press − with ZL or ZR for 2× speed", {"Притисни − и ZL или ZR за двоструку брзину", "Нажмите − и ZL или ZR для ускорения в 2 раза", "Premi − e ZL o ZR per la velocità 2×", "Appuyez sur − et ZL ou ZR pour accélérer ×2", "Pulsa − y ZL o ZR para ir al doble de velocidad"}},
    {"Press − with R to save, hold − with L to load", {"Притисни − и R да сачуваш, држи − и L да учиташ", "Сохраняйте с − и R, загружайте, удерживая − и L", "Premi − e R per salvare, tieni premuti − e L per caricare", "Sauvegardez avec − et R, chargez en maintenant − et L", "Pulsa − y R para guardar, mantén − y L para cargar"}},
    {"Works with Жeton cores", {"Ради са Жeton језгрима", "Работает с ядрами Жeton", "Funziona con i core Жeton", "Fonctionne avec les cœurs Жeton", "Funciona con los núcleos Жeton"}},
    {"RetroArch's own cores keep RetroArch's menu", {"RetroArch језгра задржавају RetroArch мени", "Ядра RetroArch сохраняют меню RetroArch", "I core di RetroArch mantengono il menu di RetroArch", "Les cœurs de RetroArch gardent le menu de RetroArch", "Los núcleos de RetroArch mantienen el menú de RetroArch"}},
    {"Theme", {"Тема", "Тема", "Tema", "Thème", "Tema"}},
    {"System follows the console's own theme setting", {"„Систем“ прати тему конзоле", "«Система» следует теме консоли", "«Sistema» segue il tema della console", "« Système » suit le thème de la console", "«Sistema» sigue el tema de la consola"}},
    {"Light", {"Светла", "Светлая", "Chiaro", "Clair", "Claro"}},
    {"Dark", {"Тамна", "Тёмная", "Scuro", "Sombre", "Oscuro"}},
    {"System", {"Систем", "Система", "Sistema", "Système", "Sistema"}},
    {"Language", {"Језик", "Язык", "Lingua", "Langue", "Idioma"}},
    {"A launcher for RetroArch cores", {"Покретач игара за RetroArch језгра", "Запуск игр на ядрах RetroArch", "Launcher di giochi per i core RetroArch", "Lanceur de jeux pour les cœurs RetroArch", "Lanzador de juegos para núcleos de RetroArch"}},
    {"Version ", {"Верзија ", "Версия ", "Versione ", "Version ", "Versión "}},
    {"ROMs", {"Игре", "Игры", "Giochi", "Jeux", "Juegos"}},
    {"One folder per platform", {"Једна фасцикла по платформи", "Одна папка на платформу", "Una cartella per piattaforma", "Un dossier par plateforme", "Una carpeta por plataforma"}},
    {"Cores", {"Језгра", "Ядра", "Core", "Cœurs", "Núcleos"}},
    {"Жeton cores first, then RetroArch's own", {"Прво Жeton језгра, па RetroArch-ова", "Сначала ядра Жeton, затем RetroArch", "Prima i core Жeton, poi quelli di RetroArch", "D'abord les cœurs Жeton, puis ceux de RetroArch", "Primero los núcleos Жeton, luego los de RetroArch"}},
    {"Settings file", {"Фајл подешавања", "Файл настроек", "File impostazioni", "Fichier de paramètres", "Archivo de ajustes"}},
    {"Box art", {"Омоти", "Обложки", "Copertine", "Jaquettes", "Carátulas"}},
    {"Downloaded from the libretro-thumbnails collection", {"Преузимају се из libretro-thumbnails колекције", "Загружаются из коллекции libretro-thumbnails", "Scaricate dalla raccolta libretro-thumbnails", "Téléchargées depuis la collection libretro-thumbnails", "Descargadas de la colección libretro-thumbnails"}}
};
static const char* tr(const char* en) {
    if (lang == L_EN) return en;
    auto it = TR.find(en);
    return it == TR.end() ? en : it->second[lang - 1];
}
static std::string trf(const char* en, const std::string& arg) {
    std::string f = tr(en);
    size_t p = f.find("%s");
    return p == std::string::npos ? f : f.replace(p, 2, arg);
}
static std::string countGames(size_t n) {
    std::string num = std::to_string(n);
    size_t m10 = n % 10, m100 = n % 100;
    bool one = m10 == 1 && m100 != 11, few = m10 >= 2 && m10 <= 4 && (m100 < 12 || m100 > 14);
    switch (lang) {
    case L_SR: return num + (one ? " игра" : few ? " игре" : " игара");
    case L_RU: return num + (one ? " игра" : few ? " игры" : " игр");
    case L_IT: return num + (n == 1 ? " gioco" : " giochi");
    case L_FR: return num + (n <= 1 ? " jeu" : " jeux");
    case L_ES: return num + (n == 1 ? " juego" : " juegos");
    default:   return num + (n == 1 ? " game" : " games");
    }
}

struct Tab {
    std::string label;
    uint32_t color;
    System* sys;  // null for recent/favorites
    std::vector<Game> games;
    int sel = 0;
};

static Config cfg;
static std::vector<Tab> tabs;
static int tabIdx = 0;
static std::string toast;
static uint32_t toastUntil = 0;
static uint32_t exitHoldFrom = 0;

static void showToast(const std::string& s) {
    toast = s;
    toastUntil = SDL_GetTicks() + 2500;
}

static std::vector<Game> gamesFromPaths(const std::vector<std::string>& paths) {
    std::vector<Game> v;
    for (auto& p : paths) {
        System* s = cfg.systemForPath(p);
        if (!s || !s->enabled || !fileExists(p)) continue;
        v.push_back(makeGame(p, s->id));
    }
    return v;
}

static void buildTabs(const std::string& keepLabel = "") {
    tabs.clear();
    auto rec = gamesFromPaths(cfg.recent);
    if (!rec.empty()) tabs.push_back({"Recent", col::brand, nullptr, rec});
    auto fav = gamesFromPaths(cfg.favorites);
    if (!fav.empty()) tabs.push_back({"Favorites", col::star, nullptr, fav});
    for (auto& s : cfg.systems)
        if (s.enabled && (!s.games.empty() || cfg.showEmpty)) tabs.push_back({s.shortName, s.color, &s, s.games});
    // Favorites first, then Recent, then whatever is there
    std::string want = keepLabel.empty() ? "Favorites" : keepLabel;
    tabIdx = 0;
    for (size_t i = 0; i < tabs.size(); i++)
        if (tabs[i].label == want) tabIdx = (int)i;
}

static const Game* currentGame() {
    if (tabs.empty()) return nullptr;
    Tab& t = tabs[tabIdx];
    if (t.games.empty()) return nullptr;
    return &t.games[t.sel];
}

static void startScraper() {
    if (!cfg.autoScrape) return;
    std::vector<ScrapeJob> jobs;
    for (auto& s : cfg.systems)
        for (auto& g : s.games) jobs.push_back({s.id, s.thumbs, g.path, g.file, g.title, g.dbName});
    scraper::start(jobs);
}

static const int CARD_PX = 256, CARD_R = 18;

// width over height of a system's pictures: boxes differ per system, screens less so
static float artAspect(const std::string& sys) {
    static const std::map<std::string, std::pair<float, float>> a = {
        // box, title/screenshot
        {"nes", {.73f, 1.33f}},  {"snes", {1.38f, 1.33f}}, {"n64", {1.38f, 1.33f}}, {"gb", {.9f, 1.11f}},
        {"gbc", {.9f, 1.11f}},   {"gba", {1.f, 1.5f}},     {"nds", {1.11f, .67f}},  {"md", {.71f, 1.33f}},
        {"sms", {.71f, 1.33f}},  {"gg", {.78f, 1.11f}},    {"pce", {.89f, 1.33f}},  {"psx", {1.f, 1.33f}},
        {"dc", {1.f, 1.33f}},    {"arcade", {.72f, 1.33f}},
    };
    auto it = a.find(sys);
    if (it == a.end()) return 1.f;
    return scraper::getKind() == 0 ? it->second.first : it->second.second;
}

struct Art {
    SDL_Texture* card = nullptr;
    SDL_Texture* back = nullptr;
    bool tried = false;
    uint32_t lastUse = 0;
};
static std::unordered_map<std::string, Art> arts;
static unsigned artVersion = 0;
static int artLoadsLeft = 0;  // per frame, keeps scrolling smooth

static std::string findArt(const Game& g) {
    std::string base = g.file.substr(0, g.file.find_last_of('.'));
    for (const char* ext : {".png", ".jpg"}) {
        std::string cands[2] = {
            scraper::artDir(g.sysId) + "/" + base + ext,
            g.path.substr(0, g.path.find_last_of('.')) + ext,
        };
        for (auto& p : cands)
            if (fileExists(p)) return p;
    }
    return "";
}

static SDL_Surface* coverScale(SDL_Surface* src, int w, int h) {
    SDL_Surface* out = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_ARGB8888);
    float sc = std::max((float)w / src->w, (float)h / src->h);
    float vw = w / sc, vh = h / sc, ox = (src->w - vw) / 2, oy = (src->h - vh) / 2;
    int n = std::max(1, std::min(4, (int)ceilf(1 / sc)));
    for (int y = 0; y < h; y++) {
        uint32_t* row = (uint32_t*)((uint8_t*)out->pixels + y * out->pitch);
        for (int x = 0; x < w; x++) {
            uint32_t acc[4] = {0, 0, 0, 0};
            for (int j = 0; j < n; j++)
                for (int i = 0; i < n; i++) {
                    int sx = std::min(src->w - 1, (int)(ox + (x + (i + .5f) / n) / sc));
                    int sy = std::min(src->h - 1, (int)(oy + (y + (j + .5f) / n) / sc));
                    uint32_t p = ((uint32_t*)((uint8_t*)src->pixels + sy * src->pitch))[sx];
                    uint32_t a = p >> 24;
                    // transparent art goes over white
                    for (int c = 0; c < 3; c++) {
                        uint32_t v = (p >> (c * 8)) & 0xFF;
                        acc[c] += (v * a + 255 * (255 - a)) / 255;
                    }
                }
            int nn = n * n;
            row[x] = 0xFF000000 | (acc[2] / nn) << 16 | (acc[1] / nn) << 8 | (acc[0] / nn);
        }
    }
    return out;
}

static void boxBlur(SDL_Surface* s, int passes) {
    std::vector<uint32_t> tmp(s->w * s->h);
    auto px = [&](int x, int y) -> uint32_t& { return ((uint32_t*)((uint8_t*)s->pixels + y * s->pitch))[x]; };
    for (int p = 0; p < passes; p++)
        for (int dir = 0; dir < 2; dir++) {
            for (int y = 0; y < s->h; y++)
                for (int x = 0; x < s->w; x++) {
                    int sum[3] = {0, 0, 0};
                    for (int k = -2; k <= 2; k++) {
                        int xx = dir ? x : std::max(0, std::min(s->w - 1, x + k));
                        int yy = dir ? std::max(0, std::min(s->h - 1, y + k)) : y;
                        uint32_t v = px(xx, yy);
                        for (int c = 0; c < 3; c++) sum[c] += (v >> (c * 8)) & 0xFF;
                    }
                    tmp[y * s->w + x] = 0xFF000000 | (sum[2] / 5) << 16 | (sum[1] / 5) << 8 | (sum[0] / 5);
                }
            for (int y = 0; y < s->h; y++)
                for (int x = 0; x < s->w; x++) px(x, y) = tmp[y * s->w + x];
        }
}

static SDL_Texture* artTexture(SDL_Surface* sf) {
    SDL_Texture* t = SDL_CreateTextureFromSurface(R, sf);
    SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
    SDL_SetTextureScaleMode(t, SDL_ScaleModeLinear);
    return t;
}

static long mtimeOf(const std::string& p) {
    struct stat st;
    return stat(p.c_str(), &st) == 0 ? (long)st.st_mtime : -1;
}

// the SD card may report no times: then a cached file is trusted
static bool cacheFresh(const std::string& cached, const std::string& src) {
    long c = mtimeOf(cached), s = mtimeOf(src);
    return c >= 0 && (c <= 0 || s <= 0 || c >= s);
}

// scaling a full-size cover takes too long for one frame, so the result is kept on the SD card
static void loadArtInto(Art& a, const Game& g, const std::string& file) {
    std::string base = g.file.substr(0, g.file.find_last_of('.'));
    std::string dir = std::string(ART_CACHE) + "/" + std::to_string(scraper::getKind()) + "/" + g.sysId;
    std::string cardPath = dir + "/" + base + ".card.png", backPath = dir + "/" + base + ".back.png";
    float asp = artAspect(g.sysId);
    int cw = asp < 1 ? (int)(CARD_PX * asp + .5f) : CARD_PX, ch = asp > 1 ? (int)(CARD_PX / asp + .5f) : CARD_PX;
    if (cacheFresh(cardPath, file) && cacheFresh(backPath, file)) {
        SDL_Surface* card = IMG_Load(cardPath.c_str());
        // cut for another shape by an older version
        if (card && (card->w != cw || card->h != ch)) {
            SDL_FreeSurface(card);
            card = nullptr;
        }
        SDL_Surface* back = card ? IMG_Load(backPath.c_str()) : nullptr;
        if (card && back) {
            a.card = artTexture(card);
            a.back = artTexture(back);
        }
        if (card) SDL_FreeSurface(card);
        if (back) SDL_FreeSurface(back);
        if (a.card) return;
    }

    SDL_Surface* raw = IMG_Load(file.c_str());
    if (!raw) return;
    SDL_Surface* src = SDL_ConvertSurfaceFormat(raw, SDL_PIXELFORMAT_ARGB8888, 0);
    SDL_FreeSurface(raw);
    if (!src) return;

    SDL_Surface* card = coverScale(src, cw, ch);
    for (int y = 0; y < ch; y++) {
        uint32_t* row = (uint32_t*)((uint8_t*)card->pixels + y * card->pitch);
        for (int x = 0; x < cw; x++) {
            float sd = roundedSd(x + .5f, y + .5f, cw / 2.f, ch / 2.f, cw / 2.f, ch / 2.f, CARD_R);
            uint32_t al = (uint32_t)(clampf(.5f - sd, 0, 1) * 255 + .5f);
            row[x] = (row[x] & 0xFFFFFF) | al << 24;
        }
    }
    SDL_Surface* back = coverScale(src, 64, 36);
    boxBlur(back, 2);
    SDL_FreeSurface(src);

    a.card = artTexture(card);
    a.back = artTexture(back);
    mkdirs(dir);
    IMG_SavePNG(card, cardPath.c_str());
    IMG_SavePNG(back, backPath.c_str());
    SDL_FreeSurface(card);
    SDL_FreeSurface(back);
}

static Art* getArt(const Game& g) {
    Art& a = arts[g.path];
    a.lastUse = frameNo;
    if (!a.tried && artLoadsLeft > 0) {
        a.tried = true;
        artLoadsLeft--;
        std::string f = findArt(g);
        if (!f.empty()) loadArtInto(a, g, f);
    }
    return &a;
}

static void forgetArt() {
    for (auto& kv : arts) {
        if (kv.second.card) SDL_DestroyTexture(kv.second.card);
        if (kv.second.back) SDL_DestroyTexture(kv.second.back);
    }
    arts.clear();
}

static void artHousekeeping() {
    artLoadsLeft = frameNo < 2 ? 12 : 1;
    if (artVersion != scraper::version) {
        artVersion = scraper::version;
        for (auto& kv : arts)
            if (!kv.second.card) kv.second.tried = false;
    }
    if (arts.size() < 96) return;
    for (auto it = arts.begin(); it != arts.end();) {
        if (frameNo - it->second.lastUse > 240) {
            if (it->second.card) SDL_DestroyTexture(it->second.card);
            if (it->second.back) SDL_DestroyTexture(it->second.back);
            it = arts.erase(it);
        } else ++it;
    }
}

static std::string selfPath = "sdmc:/switch/zeton.nro";

// N64, PS1 and Dreamcast: what "Upscaling" does, in plain words; matches zeton.c in the cores
static std::string upscaleInfo(const System& s) {
    const char* drawn = s.upscale ? "640×480" : nullptr; // PS1: the most its core has
    if (s.id == "dc") { // the Dreamcast itself draws at 640×480
#if defined(ZETON_SWITCH2) || defined(ZETON_PC)
        const char* up = "1440×1080";
#else
        const char* up = appletGetOperationMode() == AppletOperationMode_Console ? "1280×960" : "960×720";
#endif
        if (!s.upscale) return std::string(tr("Original resolution")) + ", 640×480";
        return std::string(tr("3D drawn at")) + " " + up + " " + tr("instead of") + " 640×480";
    }
    if (s.id == "n64") {
#if defined(ZETON_SWITCH2) || defined(ZETON_PC)
        drawn = s.upscale ? "1280×960" : nullptr;
#else
        drawn = !s.upscale ? "640×480" : appletGetOperationMode() == AppletOperationMode_Console ? "1440×1080" : "960×720";
#endif
    }
    if (!drawn) return std::string(tr("Original resolution")) + ", 320×240";
    return std::string(tr("3D drawn at")) + " " + drawn + " " + tr("instead of") + " 320×240";
}

static bool launch(const Game& g) {
    System* s = cfg.systemById(g.sysId);
    if (!s || s->cores.empty()) { showToast(tr("No core configured for this system")); return false; }
    std::string core = cfg.corePath(*s);
    if (!fileExists(core)) { showToast(tr("Core not found: ") + core); return false; }
    if (!envHasNextLoad()) { showToast(tr("This loader does not support launching other NROs")); return false; }

    // our cores read this on exit and relaunch us
    if (cfg.isZetonCore(*s)) {
        if (FILE* f = fopen(RETURN_FILE, "w")) { fprintf(f, "%s\nresume=%d\ninteger=%d\nscale=%d\nfps=%d\njoycon=%d\nlang=%s\n", selfPath.c_str(), cfg.resume ? 1 : 0, s->pixelPerfect ? 1 : 0, s->upscale ? 1 : 0, s->showFps ? 1 : 0, cfg.joycon, cfg.language.c_str()); fclose(f); }
    }
    std::string args = "\"" + core + "\" \"" + g.path + "\"";
    if (R_FAILED(envSetNextLoad(core.c_str(), args.c_str()))) { showToast("envSetNextLoad failed"); return false; }
    cfg.pushRecent(g.path);
#ifdef ZETON_PC
    showToast(tr("PC preview: would launch ") + s->cores[s->coreIdx]);
    return false;
#else
    return true;
#endif
}

static std::string clockStr() {
    char buf[8];
#ifndef ZETON_PC
    // localtime() is UTC on the console
    u64 now = 0;
    TimeCalendarTime cal;
    TimeCalendarAdditionalInfo info;
    if (R_SUCCEEDED(timeGetCurrentTime(TimeType_UserSystemClock, &now)) &&
        R_SUCCEEDED(timeToCalendarTimeWithMyRule(now, &cal, &info))) {
        snprintf(buf, sizeof buf, "%02d:%02d", cal.hour, cal.minute);
        return buf;
    }
#endif
    time_t t = time(nullptr);
    struct tm* lt = localtime(&t);
    strftime(buf, sizeof buf, "%H:%M", lt);
    return buf;
}

static int batteryPct = -1;
static bool charging = false;

static uint32_t onColor(uint32_t c) {
    int lum = ((c >> 16) & 0xFF) * 299 + ((c >> 8) & 0xFF) * 587 + (c & 0xFF) * 114;
    return lum > 160000 ? col::darkInk : 0xFFFFFF;
}

static std::string bgPath, bgPrevPath;
static float bgFade = 1;

// the theme colour, a touch lighter on top, and the Joy-Con red and blue glowing in two corners
static SDL_Texture* glowTexture() {
    static SDL_Texture* t = nullptr;
    if (t) return t;
    const int N = 128;
    SDL_Surface* sf = SDL_CreateRGBSurfaceWithFormat(0, N, N, 32, SDL_PIXELFORMAT_ARGB8888);
    for (int y = 0; y < N; y++) {
        uint32_t* row = (uint32_t*)((uint8_t*)sf->pixels + y * sf->pitch);
        for (int x = 0; x < N; x++) {
            float dx = (x + .5f) / N * 2 - 1, dy = (y + .5f) / N * 2 - 1;
            float d = std::min(1.f, sqrtf(dx * dx + dy * dy)), a = (1 - d) * (1 - d);
            row[x] = ((uint32_t)(a * 255 + .5f) << 24) | 0xFFFFFF;
        }
    }
    t = SDL_CreateTextureFromSurface(R, sf);
    SDL_FreeSurface(sf);
    SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
    SDL_SetTextureScaleMode(t, SDL_ScaleModeLinear);
    return t;
}

static uint32_t bgAt(float y) {
    uint32_t top = darkTheme ? mix(col::bg, 0xFFFFFF, .05f) : mix(col::bg, 0xFFFFFF, .5f);
    uint32_t bottom = darkTheme ? mix(col::bg, 0x000000, .25f) : mix(col::bg, 0x000000, .06f);
    return mix(top, bottom, y / H);
}

static void drawGlows() {
    SDL_Texture* g = glowTexture();
    auto glow = [&](int cx, int cy, int r, uint32_t c, uint8_t a) {
        SDL_SetTextureColorMod(g, c >> 16, (c >> 8) & 0xFF, c & 0xFF);
        SDL_SetTextureAlphaMod(g, a);
        SDL_Rect d{cx - r, cy - r, 2 * r, 2 * r};
        SDL_RenderCopy(R, g, nullptr, &d);
    };
    uint8_t ga = darkTheme ? 46 : 34;
    glow(W + 60, -80, 620, 0x0AB9E6, ga);  // neon blue
    glow(-80, H + 80, 620, 0xFF3C28, ga);  // neon red
}

// one stretched texture per gradient: rows of rects leave seams at odd scales
static SDL_Texture* columnTexture(SDL_Texture*& t, int n, uint32_t (*px)(int i, int n)) {
    if (t) return t;
    SDL_Surface* sf = SDL_CreateRGBSurfaceWithFormat(0, 1, n, 32, SDL_PIXELFORMAT_ARGB8888);
    for (int i = 0; i < n; i++) *(uint32_t*)((uint8_t*)sf->pixels + i * sf->pitch) = px(i, n);
    t = SDL_CreateTextureFromSurface(R, sf);
    SDL_FreeSurface(sf);
    SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
    SDL_SetTextureScaleMode(t, SDL_ScaleModeLinear);
    return t;
}

static SDL_Texture* washTex[2];
static void drawThemeWash() {
    SDL_Texture* t = columnTexture(washTex[darkTheme], 90, [](int i, int n) {
        return ((uint32_t)col::wash << 24) | bgAt(H * (i + .5f) / n);
    });
    SDL_Rect d{0, 0, W, H};
    SDL_RenderCopy(R, t, nullptr, &d);
    drawGlows();
}

// the backdrop is drawn once into a texture: the edges then lay it back over
// whatever scrolled there, fading in, so they match it exactly
static SDL_Texture* bgTarget;

static void drawBackdrop(const Game* g) {
    if (!bgTarget) {
        bgTarget = SDL_CreateTexture(R, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, W, H);
        SDL_SetTextureBlendMode(bgTarget, SDL_BLENDMODE_BLEND);
        SDL_SetTextureScaleMode(bgTarget, SDL_ScaleModeLinear);
    }
    SDL_SetRenderTarget(R, bgTarget);
    setColor(col::bg);
    SDL_RenderClear(R);
    std::string want = g ? g->path : "";
    if (want != bgPath) {
        bgPrevPath = bgPath;
        bgPath = want;
        bgFade = 0;
    }
    bgFade = std::min(1.f, bgFade + dt * 5);
    auto drawBack = [](const std::string& p, float a) {
        auto it = arts.find(p);
        if (p.empty() || it == arts.end() || !it->second.back || a <= 0) return;
        SDL_SetTextureAlphaMod(it->second.back, (uint8_t)(a * 255));
        SDL_Rect d{-40, -24, W + 80, H + 48};  // hide the blurred edge
        SDL_RenderCopy(R, it->second.back, nullptr, &d);
    };
    drawBack(bgPrevPath, 1);
    drawBack(bgPath, bgFade);
    drawThemeWash();
    SDL_SetRenderTarget(R, nullptr);
    SDL_RenderCopy(R, bgTarget, nullptr, nullptr);
}

static int drawPadGlyph(int x, int cy, const char* label) {
    int w = textWidth(label, F_TAB) + 18, h = TAB_H - 8;
    fillRound(x, cy - h / 2, w, h, 9, col::glyph);
    drawText(label, x + w / 2, cy - capMidOf(F_TAB), F_TAB, col::glyphInk, 1);
    return w;
}

static std::string tabShort(const Tab& t) { return t.sys ? t.sys->shortName : tr(t.label.c_str()); }

static float tabSlide = 0;

static void drawSwitcher() {
    const int cy = 61, gap = 10, padX = TAB_PAD, h = TAB_H;
    int n = (int)tabs.size();
    tabSlide *= std::max(0.f, 1 - dt * 12);
    int off = (int)(tabSlide * 46);

    auto chipW = [&](const std::string& l) { return textWidth(l, F_TAB) + padX * 2; };
    std::string cur = tabShort(tabs[tabIdx]);
    int cw = chipW(cur);
    int cx = W / 2 - cw / 2 + off;

    int left = cx, right = cx + cw;
    if (n > 1) {
        Tab& next = tabs[(tabIdx + 1) % n];
        int nw = chipW(tabShort(next));
        fillRound(right + gap, cy - h / 2 + 3, nw, h - 6, (h - 6) / 2, col::card, 150);
        drawText(tabShort(next), right + gap + nw / 2, cy - capMidOf(F_TAB), F_TAB, col::ink2, 1);
        right += gap + nw;
    }
    if (n > 2) {
        Tab& prev = tabs[(tabIdx + n - 1) % n];
        int pw = chipW(tabShort(prev));
        fillRound(left - gap - pw, cy - h / 2 + 3, pw, h - 6, (h - 6) / 2, col::card, 150);
        drawText(tabShort(prev), left - gap - pw / 2, cy - capMidOf(F_TAB), F_TAB, col::ink2, 1);
        left -= gap + pw;
    }

    uint32_t c = tabs[tabIdx].color;
    dropShadow(cx, cy - h / 2, cw, h, h / 2, 8, 50, 3);
    fillRound(cx, cy - h / 2, cw, h, h / 2, c);
    drawText(cur, cx + cw / 2, cy - capMidOf(F_TAB), F_TAB, onColor(c), 1);

    if (n > 1) {
        int gw = textWidth("ZL", F_TAB) + 18;
        drawPadGlyph(left - 14 - gw, cy, "ZL");
        drawPadGlyph(right + 14, cy, "ZR");
    }
}

static std::map<std::pair<int, int>, SDL_Texture*> iconCache;

template <class F> static SDL_Texture* maskTexture(int w, int h, F cover) {
    float sc = scaleQ() / 4.f;
    int tw = (int)ceilf(w * sc), th = (int)ceilf(h * sc);
    SDL_Surface* sf = SDL_CreateRGBSurfaceWithFormat(0, tw, th, 32, SDL_PIXELFORMAT_ARGB8888);
    for (int y = 0; y < th; y++) {
        uint32_t* row = (uint32_t*)((uint8_t*)sf->pixels + y * sf->pitch);
        for (int x = 0; x < tw; x++) {
            float a = 0;
            for (int j = 0; j < 4; j++)
                for (int i = 0; i < 4; i++) a += cover((x + (i + .5f) / 4) / sc, (y + (j + .5f) / 4) / sc);
            row[x] = ((uint32_t)(a / 16 * 255 + .5f) << 24) | 0xFFFFFF;
        }
    }
    SDL_Texture* t = SDL_CreateTextureFromSurface(R, sf);
    SDL_FreeSurface(sf);
    SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
    SDL_SetTextureScaleMode(t, SDL_ScaleModeLinear);
    return t;
}

static void drawMask(SDL_Texture* t, int x, int y, int w, int h, uint32_t c, uint8_t a = 255) {
    SDL_SetTextureColorMod(t, c >> 16, (c >> 8) & 0xFF, c & 0xFF);
    SDL_SetTextureAlphaMod(t, a);
    SDL_Rect d{x, y, w, h};
    SDL_RenderCopy(R, t, nullptr, &d);
}

static int wifiBars = 3;
static bool wifiWired = false;
static bool airplane = false;

static const int WIFI_W = 26, WIFI_H = 20;
// dot and three arcs; level -1 is all of them (drawn faint), 0..3 how many are lit
static SDL_Texture* wifiArcs(int level) {
    SDL_Texture*& t = iconCache[{10 + level + 1, scaleQ()}];
    if (t) return t;
    int n = level < 0 ? 3 : level;
    t = maskTexture(WIFI_W, WIFI_H, [n](float x, float y) {
        float dx = x - WIFI_W / 2.f, dy = y - (WIFI_H - 2.5f);
        float d = sqrtf(dx * dx + dy * dy);
        if (d <= 2.4f) return 1.f;
        if (fabsf(dx) > -dy) return 0.f;
        for (int i = 0; i < n; i++)
            if (fabsf(d - (6.4f + 4.8f * i)) <= 1.3f) return 1.f;
        return 0.f;
    });
    return t;
}

static int drawWifi(int right, int cy) {
    int x = right - WIFI_W, y = cy - WIFI_H / 2 - 1;
    if (airplane) {
        SDL_Texture*& t = iconCache[{21, scaleQ()}];
        if (!t) t = maskTexture(22, 22, [](float px, float py) {
            auto quad = [](float px, float py, const float* v) {
                bool neg = false, pos = false;
                for (int i = 0; i < 4; i++) {
                    float ax = v[i * 2], ay = v[i * 2 + 1], bx = v[(i + 1) % 4 * 2], by = v[(i + 1) % 4 * 2 + 1];
                    float c = (bx - ax) * (py - ay) - (by - ay) * (px - ax);
                    neg |= c < 0; pos |= c > 0;
                }
                return !(neg && pos);
            };
            const float cx = 11;
            float body = fabsf(px - cx);
            if (body <= 1.7f && py >= 2.6f && py <= 20) return 1.f;
            if (hypotf(px - cx, py - 2.8f) <= 1.7f) return 1.f;
            const float wl[] = {cx - 1, 7.5f, cx - 10.5f, 12.8f, cx - 10.5f, 14.8f, cx - 1, 12.2f};
            const float wr[] = {cx + 1, 7.5f, cx + 10.5f, 12.8f, cx + 10.5f, 14.8f, cx + 1, 12.2f};
            const float tl[] = {cx - 1, 16.2f, cx - 5.5f, 19, cx - 5.5f, 20.6f, cx - 1, 19.4f};
            const float tr[] = {cx + 1, 16.2f, cx + 5.5f, 19, cx + 5.5f, 20.6f, cx + 1, 19.4f};
            return (quad(px, py, wl) || quad(px, py, wr) || quad(px, py, tl) || quad(px, py, tr)) ? 1.f : 0.f;
        });
        drawMask(t, right - 22 - 2, cy - 11, 22, 22, col::ink);
        return WIFI_W;
    }
    if (wifiWired) {
        fillRound(x + 6, y + 4, 14, 10, 2, col::ink);
        fillRect(x + 11, y + 14, 4, 4, col::ink);
        return WIFI_W;
    }
    drawMask(wifiArcs(-1), x, y, WIFI_W, WIFI_H, col::ink, 60);
    if (wifiBars >= 0) drawMask(wifiArcs(wifiBars), x, y, WIFI_W, WIFI_H, col::ink);
    return WIFI_W;
}

static int drawBattery(int right, int cy) {
    const int bw = 34, bh = 18;
    int x = right - bw - 3, y = cy - bh / 2;
    fillRound(x, y, bw, bh, 5, col::ink);
    fillRound(x + 2, y + 2, bw - 4, bh - 4, 3, col::bg);
    fillRound(x + bw + 1, y + 5, 3, bh - 10, 1, col::ink);
    int fw = std::max(3, (bw - 8) * std::min(100, batteryPct) / 100);
    uint32_t fill = batteryPct <= 15 && !charging ? col::danger : charging ? 0x2BBF5A : col::ink;
    fillRound(x + 4, y + 4, fw, bh - 8, 2, fill);
    if (charging) {
        SDL_Texture*& t = iconCache[{20, scaleQ()}];
        if (!t) t = maskTexture(14, 20, [](float px, float py) {
            auto tri = [](float px, float py, float ax, float ay, float bx, float by, float cx, float cy) {
                float d1 = (px - bx) * (ay - by) - (ax - bx) * (py - by);
                float d2 = (px - cx) * (by - cy) - (bx - cx) * (py - cy);
                float d3 = (px - ax) * (cy - ay) - (cx - ax) * (py - ay);
                bool neg = d1 < 0 || d2 < 0 || d3 < 0, pos = d1 > 0 || d2 > 0 || d3 > 0;
                return !(neg && pos);
            };
            return (tri(px, py, 9, 0, 1, 12, 8, 12) || tri(px, py, 5, 20, 13, 8, 6, 8)) ? 1.f : 0.f;
        });
        int bx = x + bw / 2 - 7, by = cy - 10;
        drawMask(t, bx - 1, by, 16, 22, col::bg);
        drawMask(t, bx, by + 1, 14, 20, col::ink);
    }
    return bw + 3;
}

static SDL_Texture* starMask(float inset) {
    SDL_Texture*& t = iconCache[{40 + (int)(inset * 10), scaleQ()}];
    if (!t) t = maskTexture(48, 48, [inset](float px, float py) {
        float cx = 24, cy = 25.5f, ro = 23 - inset, ri = ro * .48f;
        float vx[10], vy[10];
        for (int i = 0; i < 10; i++) {
            float a = -1.5707963f + i * 0.62831853f, r = (i & 1) ? ri : ro;
            vx[i] = cx + cosf(a) * r; vy[i] = cy + sinf(a) * r;
        }
        bool in = false;
        for (int i = 0, j = 9; i < 10; j = i++)
            if ((vy[i] > py) != (vy[j] > py) && px < (vx[j] - vx[i]) * (py - vy[i]) / (vy[j] - vy[i]) + vx[i]) in = !in;
        return in ? 1.f : 0.f;
    });
    return t;
}
static void drawStar(int x, int y, int d) {
    drawMask(starMask(0), x, y + 2, d, d, 0x000000, 70);
    drawMask(starMask(0), x, y, d, d, 0xB07800);
    drawMask(starMask(2.2f), x, y, d, d, 0xFFC21A);
    SDL_Rect clip{x, y, d, d * 45 / 100}, old;
    SDL_bool had = SDL_RenderIsClipEnabled(R);
    SDL_RenderGetClipRect(R, &old);
    if (had) SDL_IntersectRect(&clip, &old, &clip);
    SDL_RenderSetClipRect(R, &clip);
    drawMask(starMask(2.2f), x, y, d, d, 0xFFD95A);
    SDL_RenderSetClipRect(R, had ? &old : nullptr);
}

static std::string romfsPath(const char* name) {
#ifdef ZETON_PC
    if (const char* r = getenv("ZETON_ROMFS")) return std::string(r) + "/" + name;
#endif
    return std::string("romfs:/") + name;
}

struct LogoPart {
    SDL_Texture* tex = nullptr;
    int w = 0, h = 0, asc = 0;
};
static LogoPart logoCap, logoRest;
static int logoQ = 0;

static LogoPart makeLogoPart(const char* fontFile, int size, TTF_Font* fallback, const char* str) {
    LogoPart p;
    float sc = logoQ / 4.f;
    std::string path = romfsPath(fontFile);
    TTF_Font* f = TTF_OpenFont(path.c_str(), (int)(size * sc));
    TTF_Font* use = f ? f : fallback;
    if (!f) sc = 1;
    SDL_Surface* sf = TTF_RenderUTF8_Blended(use, str, SDL_Color{255, 255, 255, 255});
    if (sf) {
        p.tex = SDL_CreateTextureFromSurface(R, sf);
        SDL_SetTextureBlendMode(p.tex, SDL_BLENDMODE_BLEND);
        SDL_SetTextureScaleMode(p.tex, SDL_ScaleModeLinear);
        p.w = (int)(sf->w / sc);
        p.h = (int)(sf->h / sc);
        p.asc = (int)(TTF_FontAscent(use) / sc);
        SDL_FreeSurface(sf);
    }
    if (f) TTF_CloseFont(f);
    return p;
}

static void buildLogo() {
    int q = scaleQ();
    if (logoCap.tex && logoQ == q) return;
    for (LogoPart* p : {&logoCap, &logoRest})
        if (p->tex) SDL_DestroyTexture(p->tex);
    logoQ = q;
    logoCap = makeLogoPart("fonts/Montserrat-Black.otf", 24, fonts[F_M], "Ж");
    logoRest = makeLogoPart("fonts/Montserrat-SemiBold.otf", 36, fonts[F_L], "eton");
}

static void drawLogo(int x, int cy) {
    buildLogo();
    if (!logoCap.tex || !logoRest.tex) return;
    const int r = 26;
    uint32_t violet = darkTheme ? mix(col::brand, 0xFFFFFF, .12f) : col::brand;
    int ccx = x + r, ccy = cy;
    dropShadow(ccx - r, ccy - r, 2 * r, 2 * r, r, 6, 70, 2);
    fillCircle(ccx, ccy, r, violet);
    fillCircle(ccx, ccy, r - 4, mix(violet, 0x000000, .22f));
    fillCircle(ccx, ccy, r - 6, violet);
    SDL_SetTextureColorMod(logoCap.tex, 255, 255, 255);
    SDL_Rect a{ccx - logoCap.w / 2, ccy - logoCap.asc + (int)(logoCap.asc * .7f) / 2, logoCap.w, logoCap.h};
    SDL_RenderCopy(R, logoCap.tex, nullptr, &a);
    SDL_SetTextureColorMod(logoRest.tex, col::ink >> 16, (col::ink >> 8) & 0xFF, col::ink & 0xFF);
    int base = ccy + 12;
    SDL_Rect b{x + 2 * r + 6, base - logoRest.asc, logoRest.w, logoRest.h};
    SDL_RenderCopy(R, logoRest.tex, nullptr, &b);
}

static void drawTopBar(Tab* t) {
    drawLogo(56, 60);

    if (t) drawSwitcher();

    int x = W - 56;
    const int iconCy = 60;
    if (batteryPct >= 0) {
        x -= drawBattery(x, iconCy);
        x -= 16;
    }
    x -= drawWifi(x, iconCy);
    x -= 18;
    drawText(clockStr(), x, iconCy - capMidOf(F_CLOCK), F_CLOCK, col::ink, 2);
    if (scraper::running) {
        std::string st = "Box art " + std::to_string(scraper::done.load()) + "/" + std::to_string(scraper::total.load());
        drawText(st, W - 60, 82, F_S, col::ink3, 2);
    }
}

static const int COL_X = 120, BIG = 276, SMALL = 128, GAP = 20, MID_Y = 372;
static float scrollF = 0;
static int lastTabIdx = -1;

static void drawCardRect(const Game& g, int x, int y, int w, int h, float e /*1 = selected*/, bool star = true,
                         int rad = -1, SDL_Texture* pic = nullptr) {
    int bw = (int)(3 + 2 * e);
    int r = rad >= 0 ? rad : std::max(w, h) * CARD_R / CARD_PX;
    dropShadow(x - bw, y - bw, w + 2 * bw, h + 2 * bw, r + bw, (int)(8 + 10 * e), (uint8_t)(45 + 45 * e), (int)(3 + 5 * e));
    fillRound(x - bw, y - bw, w + 2 * bw, h + 2 * bw, r + bw, col::card);
    if (e > 0) focusFrame(x - bw, y - bw, w + 2 * bw, h + 2 * bw, r + bw, (uint8_t)(255 * std::min(1.f, e)));
    if (e > 0) fillRound(x - 1, y - 1, w + 2, h + 2, r + 1, col::card);
    Art* a = getArt(g);
    if (!pic) pic = a->card;
    if (pic) {
        SDL_Rect d{x, y, w, h};
        SDL_SetTextureAlphaMod(pic, 255);
        SDL_RenderCopy(R, pic, nullptr, &d);
    } else {
        System* sys = cfg.systemById(g.sysId);
        uint32_t c = sys ? sys->color : 0x8A93A3;
        fillRound(x, y, w, h, r, c);
        uint32_t tc = onColor(c);
        std::string initial = g.title.empty() ? "?" : g.title.substr(0, 1);
        int f = e > .5f ? F_XL : F_L;
        Text* t = text(initial, f, tc);
        if (t) {
            SDL_Rect d{x + w / 2 - t->w / 2, y + h / 2 - t->h / 2 - (e > .5f ? 14 : 0), t->w, t->h};
            SDL_SetTextureAlphaMod(t->tex, 255);
            SDL_RenderCopy(R, t->tex, nullptr, &d);
        }
        if (e > .5f) drawText(g.title, x + w / 2, y + h - 52, F_S, tc, 1, w - 28, (uint8_t)(255 * (e - .5f) * 2));
    }
    if (star && cfg.isFavorite(g.path)) {
        int d = (int)(26 + 10 * e);
        drawStar(x + w - d - 6, y + 6, d);
    }
}

// the system's picture shape for an s x s slot
static void cardSize(const Game& g, int s, int& w, int& h) {
    float asp = artAspect(g.sysId);
    w = asp < 1 ? (int)(s * asp + .5f) : s, h = asp > 1 ? (int)(s / asp + .5f) : s;
    if (asp > 1.2f) {  // wide boxes (SNES, N64) would look small; give them the area of a square
        float k = sqrtf(asp);
        w = (int)(w * k + .5f);
        h = (int)(h * k + .5f);
    }
}

static void drawCard(const Game& g, int x, int y, int s, float e, bool star = true) {
    int w, h;
    cardSize(g, s, w, h);
    drawCardRect(g, x + (s - w) / 2, y + (s - h) / 2, w, h, e, star);
}

static void drawColumn(Tab& t) {
    int n = (int)t.games.size();
    if (lastTabIdx != tabIdx) { lastTabIdx = tabIdx; scrollF = (float)t.sel; }
    scrollF += (t.sel - scrollF) * std::min(1.f, dt * 14);
    if (fabsf(t.sel - scrollF) < .002f) scrollF = (float)t.sel;
    if (n == 0) return;

    // far cards first, selected on top
    std::vector<std::pair<float, int>> order;
    for (int i = 0; i < n; i++) {
        float d = i - scrollF;
        if (fabsf(d) < 4.5f) order.push_back({-fabsf(d), i});
    }
    std::sort(order.begin(), order.end());
    for (auto& o : order) {
        int i = o.second;
        float d = i - scrollF, ad = fabsf(d);
        float e = std::max(0.f, 1 - ad);
        int s = (int)(SMALL + (BIG - SMALL) * e);
        float cy = MID_Y + d * (SMALL + GAP) + (d < 0 ? -1 : 1) * std::min(ad, 1.f) * (BIG - SMALL) / 2.f;
        drawCard(t.games[i], COL_X, (int)(cy - s / 2.f), s, e);
    }
}

// the horizontal list: the selected game big at the left, the rest following to the right
static const int ROW_Y = 420, ROW_SMALL = 196, ROW_GAP = 26;
static void drawRow(Tab& t) {
    int n = (int)t.games.size();
    if (lastTabIdx != tabIdx) { lastTabIdx = tabIdx; scrollF = (float)t.sel; }
    scrollF += (t.sel - scrollF) * std::min(1.f, dt * 14);
    if (fabsf(t.sel - scrollF) < .002f) scrollF = (float)t.sel;
    if (n == 0) return;
    // cards keep their own widths; the one at scrollF has its left edge at COL_X
    int lo = std::max(0, (int)floorf(scrollF) - 3), hi = std::min(n - 1, (int)floorf(scrollF) + 8);
    std::vector<float> xs(n), ws(n);
    std::vector<int> sz(n), hs(n);
    for (int i = lo; i <= hi; i++) {
        float e = std::max(0.f, 1 - fabsf(i - scrollF));
        sz[i] = (int)(ROW_SMALL + (BIG - ROW_SMALL) * e);
        int w, h;
        cardSize(t.games[i], sz[i], w, h);
        ws[i] = (float)w;
        hs[i] = h;
    }
    int base = std::max(lo, std::min(hi, (int)floorf(scrollF)));
    float frac = scrollF - base;
    xs[base] = COL_X - frac * (ws[base] + ROW_GAP);
    for (int i = base + 1; i <= hi; i++) xs[i] = xs[i - 1] + ws[i - 1] + ROW_GAP;
    for (int i = base - 1; i >= lo; i--) xs[i] = xs[i + 1] - ROW_GAP - ws[i];
    std::vector<std::pair<float, int>> order;
    for (int i = lo; i <= hi; i++)
        if (xs[i] < W && xs[i] + ws[i] > 0) order.push_back({-fabsf(i - scrollF), i});
    std::sort(order.begin(), order.end());
    for (auto& o : order) {
        int i = o.second;
        float e = std::max(0.f, 1 - fabsf(i - scrollF));
        drawCardRect(t.games[i], (int)xs[i], ROW_Y - hs[i] / 2, (int)ws[i], hs[i], e, true);
    }
}

// rows y0..y1 of the backdrop, alpha going from a0 to a1 with a soft curve
static void backdropBand(int y0, int y1, float a0, float a1) {
    const int N = 8;
    SDL_Vertex v[2 * (N + 1)];
    int idx[6 * N];
    for (int i = 0; i <= N; i++) {
        float f = i / (float)N, y = y0 + (y1 - y0) * f;
        uint8_t a = (uint8_t)(255 * (a0 + (a1 - a0) * smoothstep(0, 1, f)) + .5f);
        v[2 * i] = {{0, y}, {255, 255, 255, a}, {0, y / H}};
        v[2 * i + 1] = {{(float)W, y}, {255, 255, 255, a}, {1, y / H}};
    }
    for (int i = 0; i < N; i++) {
        int b = 2 * i, *o = idx + 6 * i;
        o[0] = b; o[1] = b + 1; o[2] = b + 3; o[3] = b; o[4] = b + 3; o[5] = b + 2;
    }
    SDL_RenderGeometry(R, bgTarget, v, 2 * (N + 1), idx, 6 * N);
}

static void drawEdgeFades() {
    if (!bgTarget) return;
    backdropBand(0, 8, 1, 1);
    backdropBand(8, 56, 1, 0);
    backdropBand(H - 104, H - 56, 0, 1);
    backdropBand(H - 56, H, 1, 1);
}

static void drawChip(int& x, int y, const std::string& label, uint32_t bg, uint32_t fg, bool shadow = false) {
    int w = textWidth(label, F_S) + 28;
    if (shadow) dropShadow(x, y, w, 34, 17, 6, 35, 2);
    fillRound(x, y, w, 34, 17, bg);
    drawText(label, x + 14, y + 17 - capMidOf(F_S), F_S, fg);
    x += w + 10;
}

static void drawDetail(Tab& t) {
    const bool below = cfg.rowView;  // the horizontal list: text above the row
    const int x = below ? COL_X : COL_X + BIG + 64, maxW = W - x - 70;
    const Game* g = currentGame();
    if (!g) {
        drawText(tr("No games here yet"), x, MID_Y - 40, F_XL, col::ink);
        if (t.sys) drawText(tr("Put ROMs in ") + t.sys->romDir, x, MID_Y + 16, F_M, col::ink2, 0, maxW);
        return;
    }
    System* s = cfg.systemById(g->sysId);

    int lineH = 56;
    int blockH = 34 + 18 + lineH + (g->tags.empty() ? 0 : 34) + 24 + 34;
    int y = below ? 108 : MID_Y - blockH / 2;

    int cx = x;
    if (s) drawChip(cx, y, s->name, s->color, onColor(s->color));
    bool noCore = s && !s->cores.empty() && !fileExists(cfg.corePath(*s));
    if (below && noCore) drawChip(cx, y, tr("Core not installed"), col::danger, 0xFFFFFF);
    if (below && t.games.size() > 1)
        drawText(std::to_string(t.sel + 1) + " / " + std::to_string(t.games.size()), W - 70, y + 17 - capMidOf(F_S), F_S, col::ink3, 2);
    y += 34 + 18;
    drawMarquee(g->title, x, y, F_TITLE, col::ink, maxW);
    y += lineH;
    if (!g->tags.empty()) { drawText(g->tags, x, y + 6, F_M, col::ink2, 0, maxW); y += 40; }
    if (below) return;  // the card's star already says favorite
    y += 24;

    cx = x;
    if (noCore) drawChip(cx, y, tr("Core not installed"), col::danger, 0xFFFFFF);
    if (cfg.isFavorite(g->path)) drawChip(cx, y, tr("Favorite"), col::star, col::darkInk);
    if (!below && t.games.size() > 1)
        drawText(std::to_string(t.sel + 1) + " / " + std::to_string(t.games.size()), x, y + 52, F_S, col::ink3);
}

static bool boardEdit = false, editMoving = false;  // the menu is open; moving the tile
static bool onBoard();
static bool isGrid(const Tab& t);

static void drawBottomBar() {
    const int cy = H - 42;
    int x = 52;
    std::vector<std::pair<const char*, const char*>> hints;
    if (boardEdit && editMoving) {
        drawText(tr("Move with the D-pad or drag"), x, cy - capMidOf(F_S), F_S, col::ink2);
        hints = {{"B", "Back"}, {"A", "Done"}};
    } else if (boardEdit) {
        hints = {{"B", "Cancel"}, {"A", "Select"}};
    } else {
        x += drawHint(x, cy, "-", "Settings");
        drawExitHint(x, cy);
        if (onBoard()) hints.push_back({"+", "Arrange"});
        else if (!tabs.empty() && !isGrid(tabs[tabIdx])) hints.push_back({"Y", "View"});
        hints.push_back({"X", "Favorite"});
        hints.push_back({"A", "Play"});
    }
    int total = 0;
    for (auto& h : hints) total += hintWidth(h.second);
    x = W - 52 - total + 28;
    for (auto& h : hints) x += drawHint(x, cy, h.first, h.second);
}

// Favorites: a board of small grid units. Every game has a size; its width
// follows the system's picture shape. + or Y opens a menu to resize or move; or drag.
// rows are BU tall, columns a finer CU wide so a tile's width can follow its box
static const int BU = 40, CU = 2, BGAP = 30, BROWS = 12, BOARD_Y = 170;
static const int BVIEW_COLS = (W - 128 + BGAP) / CU, BVIEW_W = BVIEW_COLS * CU - BGAP, BOARD_X = (W - BVIEW_W) / 2;
static const int BOARD_H = BROWS * BU - BGAP;
static const int TILE_ROWS[3] = {4, 6, 12};  // a third, a half, the whole column
static const char* const SIZE_NAMES[3] = {"Small", "Medium", "Large"};

static bool isGrid(const Tab& t) { return t.label == "Favorites"; }

// each tile gets its picture cut at its own size, so every corner is the same
static const int TILE_R = 14;
struct TileArt { SDL_Texture* tex = nullptr; int w = 0, h = 0; unsigned ver = ~0u; };
static std::map<std::string, TileArt> tileArts;

static SDL_Texture* tileArt(const Game& g, int w, int h) {
    TileArt& a = tileArts[g.path];
    if (a.w == w && a.h == h && (a.tex || a.ver == scraper::version)) return a.tex;
    // finished tiles are kept on the SD card: reading one back is quick, so a few go per frame
    std::string file = findArt(g);
    std::string base = g.file.substr(0, g.file.find_last_of('.'));
    std::string dir = std::string(ART_CACHE) + "/" + std::to_string(scraper::getKind()) + "/" + g.sysId;
    std::string tilePath = dir + "/" + base + ".tile" + std::to_string(w) + "x" + std::to_string(h) + ".png";
    static uint32_t cachedFrame = 0;
    static int cachedLeft = 0;
    // the first frame takes them all, so the screen comes back whole
    if (cachedFrame != frameNo) { cachedFrame = frameNo; cachedLeft = frameNo < 2 ? 64 : 6; }
    if (!file.empty() && cachedLeft > 0 && cacheFresh(tilePath, file)) {
        cachedLeft--;
        if (SDL_Surface* sf = IMG_Load(tilePath.c_str())) {
            if (a.tex) SDL_DestroyTexture(a.tex);
            a = TileArt{artTexture(sf), w, h, scraper::version};
            SDL_FreeSurface(sf);
            return a.tex;
        }
    }
    if (artLoadsLeft <= 0) return nullptr;
    artLoadsLeft--;
    if (a.tex) SDL_DestroyTexture(a.tex);
    a = TileArt{nullptr, w, h, scraper::version};
    if (file.empty()) return nullptr;
    SDL_Surface* raw = IMG_Load(file.c_str());
    if (!raw) return nullptr;
    SDL_Surface* src = SDL_ConvertSurfaceFormat(raw, SDL_PIXELFORMAT_ARGB8888, 0);
    SDL_FreeSurface(raw);
    if (!src) return nullptr;
    SDL_Surface* sf = coverScale(src, w, h);
    SDL_FreeSurface(src);
    for (int y = 0; y < h; y++) {
        uint32_t* row = (uint32_t*)((uint8_t*)sf->pixels + y * sf->pitch);
        for (int x = 0; x < w; x++) {
            float sd = roundedSd(x + .5f, y + .5f, w / 2.f, h / 2.f, w / 2.f, h / 2.f, TILE_R);
            uint32_t al = (uint32_t)(clampf(.5f - sd, 0, 1) * 255 + .5f);
            row[x] = (row[x] & 0xFFFFFF) | al << 24;
        }
    }
    a.tex = artTexture(sf);
    mkdirs(dir);
    IMG_SavePNG(sf, tilePath.c_str());
    SDL_FreeSurface(sf);
    return a.tex;
}

static void forgetTileArt() {
    for (auto& kv : tileArts)
        if (kv.second.tex) SDL_DestroyTexture(kv.second.tex);
    tileArts.clear();
}
static bool onBoard() { return !tabs.empty() && isGrid(tabs[tabIdx]) && !tabs[tabIdx].games.empty(); }

struct Spot { int x = -1, y = 0, size = 0; };
struct Placed { int x = 0, y = 0, w = 0, h = 0; };
static std::map<std::string, Spot> boardSpots;
static std::vector<Placed> board;
static std::vector<std::string> boardPaths;
static int boardCols = 0;
static float boardScroll = 0, boardScrollT = 0;
static int editIdx = -1;
static Spot editSpot, editOrig;

#define BOARD_FILE APP_DIR "/favorites-board.txt"

static void loadBoard() {
    boardSpots.clear();
    FILE* f = fopen(BOARD_FILE, "r");
    if (!f) return;
    char line[1200];
    while (fgets(line, sizeof line, f)) {
        if (line[0] == '#') continue;
        Spot s;
        int used = 0;
        if (sscanf(line, "%d %d %d\t%n", &s.x, &s.y, &s.size, &used) < 3 || !used) continue;
        std::string p = line + used;
        while (!p.empty() && (p.back() == '\n' || p.back() == '\r')) p.pop_back();
        s.size = std::max(0, std::min(2, s.size));
        if (!p.empty()) boardSpots[p] = s;
    }
    fclose(f);
}

static void saveBoard() {
    mkdirs(APP_DIR);
    FILE* f = fopen(BOARD_FILE, "w");
    if (!f) return;
    fprintf(f, "#board 2\n");
    for (auto& p : boardPaths) {
        auto it = boardSpots.find(p);
        if (it != boardSpots.end() && it->second.x >= 0)
            fprintf(f, "%d %d %d\t%s\n", it->second.x, it->second.y, it->second.size, p.c_str());
    }
    fclose(f);
}

static Placed spanOf(const Game& g, const Spot& s) {
    int h = TILE_ROWS[s.size], hp = h * BU - BGAP;
    int w = std::max(64 / CU, (int)((hp * artAspect(g.sysId) + BGAP) / CU + .5f));
    return {s.x, s.y, w, h};
}

// tiles keep their order (by where they were put) and stack into columns
static void layoutBoard(const Tab& t) {
    int n = (int)t.games.size();
    board.assign(n, Placed{});
    std::vector<int> order(n);
    for (int i = 0; i < n; i++) order[i] = i;
    auto key = [&](int i) {
        auto it = boardSpots.find(t.games[i].path);
        if (it == boardSpots.end() || it->second.x < 0) return std::make_pair(1 << 30, i);
        return std::make_pair(it->second.x, it->second.y);
    };
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return key(a) < key(b); });
    // first fit: a tile takes the first column with room, so a gap left above
    // a bigger tile is filled by the next one that fits
    struct Col { int w = 0, used = 0; std::vector<int> tiles; };
    std::vector<Col> cols;
    for (int i : order) {
        Placed r = spanOf(t.games[i], boardSpots[t.games[i].path]);
        size_t c = 0;
        while (c < cols.size() && cols[c].used + r.h > BROWS) c++;
        if (c == cols.size()) cols.emplace_back();
        r.y = cols[c].used;
        cols[c].used += r.h;
        cols[c].w = std::max(cols[c].w, r.w);
        cols[c].tiles.push_back(i);
        board[i] = r;
    }
    int colX = 0;
    for (Col& c : cols) {
        for (int i : c.tiles) {
            board[i].x = colX + (c.w - board[i].w) / 2;  // centred in its column
            Spot& s = boardSpots[t.games[i].path];
            s.x = colX;
            s.y = board[i].y;
        }
        colX += c.w;
    }
    boardCols = colX;
    boardPaths.clear();
    for (auto& g : t.games) boardPaths.push_back(g.path);
}

static void ensureBoard(const Tab& t) {
    bool same = boardPaths.size() == t.games.size();
    for (size_t i = 0; same && i < t.games.size(); i++) same = boardPaths[i] == t.games[i].path;
    if (same) return;
    layoutBoard(t);
    saveBoard();
}

static float boardMaxScroll() { return (float)std::max(0, boardCols * CU - BGAP - BVIEW_W); }

static void boardShow(const Placed& r) {
    float l = (float)(r.x * CU), rr = (float)((r.x + r.w) * CU - BGAP);
    if (l < boardScrollT) boardScrollT = l;
    if (rr > boardScrollT + BVIEW_W) boardScrollT = rr - BVIEW_W;
    boardScrollT = clampf(boardScrollT, 0, std::max(boardMaxScroll(), l + 0.f));
}

// the nearest tile that way, a straight line beating a diagonal
static int boardNeighbor(int cur, int dx, int dy) {
    if (cur < 0 || cur >= (int)board.size()) return cur;
    // in pixels: columns and rows are not the same size
    auto box = [](const Placed& r, float& l, float& t, float& rr, float& bb) {
        l = (float)(r.x * CU); rr = (float)((r.x + r.w) * CU - BGAP);
        t = (float)(r.y * BU); bb = (float)((r.y + r.h) * BU - BGAP);
    };
    float al, at, ar, ab;
    box(board[cur], al, at, ar, ab);
    float acx = (al + ar) / 2, acy = (at + ab) / 2;
    int best = cur;
    float bestScore = 1e9f;
    for (int j = 0; j < (int)board.size(); j++) {
        if (j == cur) continue;
        float bl, bt, br, bb;
        box(board[j], bl, bt, br, bb);
        float bcx = (bl + br) / 2, bcy = (bt + bb) / 2, gap, side;
        if (dx) {
            if ((bcx - acx) * dx <= 0) continue;
            gap = std::max(0.f, dx > 0 ? bl - ar : al - br);
            side = std::max(0.f, std::max(at, bt) - std::min(ab, bb));
            side = side * 3 + fabsf(bcy - acy) * .3f;
        } else {
            if ((bcy - acy) * dy <= 0) continue;
            gap = std::max(0.f, dy > 0 ? bt - ab : at - bb);
            side = std::max(0.f, std::max(al, bl) - std::min(ar, br));
            side = side * 3 + fabsf(bcx - acx) * .3f;
        }
        float score = gap + side;
        if (score < bestScore) { bestScore = score; best = j; }
    }
    return best;
}

// coming to Favorites from another tab starts at its first tile
static void boardHome() {
    if (!onBoard()) return;
    Tab& t = tabs[tabIdx];
    ensureBoard(t);
    int best = 0;
    for (int i = 1; i < (int)board.size(); i++)
        if (std::make_pair(board[i].x, board[i].y) < std::make_pair(board[best].x, board[best].y)) best = i;
    t.sel = best;
    boardScrollT = 0;
}

static int menuRow = 0;
// while arranging, the board is laid out live from this order
static std::vector<int> editOrder, startOrder, moveFrom;

static std::vector<int> boardOrder(const Tab& t) {
    std::vector<int> o(t.games.size());
    for (size_t i = 0; i < o.size(); i++) o[i] = (int)i;
    std::stable_sort(o.begin(), o.end(), [&](int a, int b) {
        const Spot& sa = boardSpots[t.games[a].path];
        const Spot& sb = boardSpots[t.games[b].path];
        return std::make_pair(sa.x, sa.y) < std::make_pair(sb.x, sb.y);
    });
    return o;
}

static void applyOrder(const Tab& t, const std::vector<int>& o) {
    for (size_t k = 0; k < o.size(); k++) {
        Spot& s = boardSpots[t.games[o[k]].path];
        s.x = (int)k;
        s.y = 0;
    }
    layoutBoard(t);
}

static void editStart(const Tab& t) {
    if (t.games.empty()) return;
    boardEdit = true;
    editMoving = false;
    menuRow = 0;
    editIdx = t.sel;
    editOrig = boardSpots[t.games[editIdx].path];
    editSpot = editOrig;
    startOrder = editOrder = moveFrom = boardOrder(t);
}

static const Placed& editRect(const Tab&) { return board[editIdx]; }

// a tile of the same size swaps places; any other is pushed along
static void moveTo(const Tab& t, int target) {
    if (target < 0 || target == editIdx || target >= (int)t.games.size()) return;
    int pe = (int)(std::find(editOrder.begin(), editOrder.end(), editIdx) - editOrder.begin());
    int pt = (int)(std::find(editOrder.begin(), editOrder.end(), target) - editOrder.begin());
    if (boardSpots[t.games[target].path].size == editSpot.size) {
        std::swap(editOrder[pe], editOrder[pt]);
    } else {
        editOrder.erase(editOrder.begin() + pe);
        editOrder.insert(editOrder.begin() + pt, editIdx);
    }
    applyOrder(t, editOrder);
    boardShow(board[editIdx]);
}

static void editCommit(const Tab& t) {
    applyOrder(t, editOrder);
    saveBoard();
    boardEdit = false;
    boardShow(board[editIdx]);
}

static void editCancel(const Tab& t) {
    boardEdit = false;
    editSpot = editOrig;
    boardSpots[t.games[editIdx].path].size = editOrig.size;
    applyOrder(t, startOrder);
}

// the small menu beside the tile
static const int MENU_W = 330, MENU_ROW = 54, MENU_PAD = 10, MENU_H = 3 * MENU_ROW + 2 * MENU_PAD;

static void tileOnScreen(const Placed& r, int& x, int& y, int& w, int& h) {
    x = BOARD_X + r.x * CU - (int)boardScroll;
    y = BOARD_Y + r.y * BU;
    w = r.w * CU - BGAP;
    h = r.h * BU - BGAP;
}

static void menuPos(const Tab& t, int& mx, int& my) {
    int x, y, w, h;
    tileOnScreen(editRect(t), x, y, w, h);
    mx = x + w + 24;
    if (mx + MENU_W > W - 24) mx = x - 24 - MENU_W;
    if (mx < 24) mx = std::max(24, std::min(W - 24 - MENU_W, x + w / 2 - MENU_W / 2));
    my = std::max(BOARD_Y - 20, std::min(BOARD_Y + BOARD_H - MENU_H + 20, y + h / 2 - MENU_H / 2));
}

static void menuSize(const Tab& t, int d) {
    editSpot.size = std::max(0, std::min(2, editSpot.size + d));
    boardSpots[t.games[editIdx].path].size = editSpot.size;
    applyOrder(t, editOrder);
    boardShow(editRect(t));
}

static void menuPick(const Tab& t) {
    if (menuRow == 1) {
        editMoving = true;
        moveFrom = editOrder;
    } else {
        editCommit(t);
    }
}

static void drawBoardMenu(const Tab& t) {
    if (!boardEdit || editMoving) return;
    int mx, my;
    menuPos(t, mx, my);
    dropShadow(mx, my, MENU_W, MENU_H, 18, 18, 90, 6);
    fillRound(mx, my, MENU_W, MENU_H, 18, col::card);
    for (int i = 0; i < 3; i++) {
        int ry = my + MENU_PAD + i * MENU_ROW;
        bool on = i == menuRow;
        if (on) fillRound(mx + 8, ry, MENU_W - 16, MENU_ROW, 12, col::sel);
        uint32_t ink = on ? onColor(col::sel) : col::ink;
        int cy = ry + MENU_ROW / 2 - capMidOf(F_M);
        const char* label = i == 0 ? "Size" : i == 1 ? "Move" : "Done";
        drawText(tr(label), mx + 26, cy, F_M, ink);
        if (i == 0) {
            int rx = mx + MENU_W - 26;
            std::string v = tr(SIZE_NAMES[editSpot.size]);
            drawText(editSpot.size < 2 ? "›" : " ", rx, cy, F_M, ink, 2);
            int vw = textWidth(v, F_M);
            drawText(v, rx - 22, cy, F_M, ink, 2);
            drawText(editSpot.size > 0 ? "‹" : " ", rx - 22 - vw - 12, cy, F_M, ink, 2);
        }
    }
}

// touch: tap selects, tap again plays, hold then drag moves, swipe scrolls
struct TouchDrag {
    bool on = false;
    int mode = 0;  // 1 undecided, 2 scrolling, 3 moving a tile
    int sx = 0, sy = 0, x = 0, y = 0, idx = -1, offX = 0, offY = 0;
    uint32_t t0 = 0;
    float scroll0 = 0;
};
static TouchDrag touch;

static int boardHit(int px, int py) {
    for (int i = (int)board.size() - 1; i >= 0; i--) {
        const Placed& r = board[i];
        int x = BOARD_X + r.x * CU - (int)boardScroll, y = BOARD_Y + r.y * BU;
        if (px >= x && px < x + r.w * CU - BGAP && py >= y && py < y + r.h * BU - BGAP) return i;
    }
    return -1;
}

// the finger well inside another tile takes the dragged one there
static void dragSnap(const Tab& t) {
    int i = boardHit(touch.x, touch.y);
    if (i < 0 || i == editIdx) return;
    int x, y, w, h;
    tileOnScreen(board[i], x, y, w, h);
    if (abs(touch.x - (x + w / 2)) < w * .35f && abs(touch.y - (y + h / 2)) < h * .35f) moveTo(t, i);
}

// returns buttons the touch stands for (A when a selected tile is tapped)
static uint64_t boardTouch(Tab& t, uint32_t now) {
    HidTouchScreenState st{};
    bool on = hidGetTouchScreenStates(&st, 1) && st.count > 0;
    // a 1080p touch panel, should one ever report its own pixels
    static float tscale = 1;
    if (on && (st.touches[0].x > (uint32_t)W || st.touches[0].y > (uint32_t)H)) tscale = 720.f / 1080;
    int x = on ? (int)(st.touches[0].x * tscale) : touch.x, y = on ? (int)(st.touches[0].y * tscale) : touch.y;
    uint64_t out = 0;
    if (on && !touch.on) {
        touch = TouchDrag{};
        touch.on = true;
        touch.mode = (y >= BOARD_Y - 20 && y < BOARD_Y + BOARD_H + 20) ? 1 : 0;
        touch.sx = touch.x = x;
        touch.sy = touch.y = y;
        touch.t0 = now;
        touch.idx = boardHit(x, y);
        touch.scroll0 = boardScrollT;
        if (boardEdit && !editMoving) {
            int mx, my;
            menuPos(t, mx, my);
            if (x >= mx && x < mx + MENU_W && y >= my && y < my + MENU_H) {
                touch.mode = 0;
                int row = (y - my - MENU_PAD) / MENU_ROW;
                if (row < 0 || row > 2) return 0;
                menuRow = row;
                if (row == 0) menuSize(t, x > mx + MENU_W / 2 ? 1 : -1);
                else menuPick(t);
                return 0;
            }
        }
        if (boardEdit && touch.idx == editIdx) {
            const Placed& r = editRect(t);
            touch.mode = 3;
            editMoving = true;
            touch.offX = x - (BOARD_X + r.x * CU - (int)boardScroll);
            touch.offY = y - (BOARD_Y + r.y * BU);
        }
        return 0;
    }
    if (!touch.on) return 0;
    touch.x = x;
    touch.y = y;
    int moved = abs(x - touch.sx) + abs(y - touch.sy);
    if (on) {
        if (touch.mode == 1 && moved > 16) touch.mode = boardEdit ? 0 : 2;
        if (touch.mode == 1 && !boardEdit && touch.idx >= 0 && now - touch.t0 > 450) {
            t.sel = touch.idx;
            editStart(t);
            editMoving = true;
            moveFrom = editOrder;
            const Placed& r = board[editIdx];
            touch.mode = 3;
            touch.offX = touch.sx - (BOARD_X + r.x * CU - (int)boardScroll);
            touch.offY = touch.sy - (BOARD_Y + r.y * BU);
        }
        if (touch.mode == 2) boardScrollT = clampf(touch.scroll0 - (x - touch.sx), 0, boardMaxScroll());
        if (touch.mode == 3) {
            if (x > W - 70) boardScrollT += 500 * dt;
            if (x < 70) boardScrollT = std::max(0.f, boardScrollT - 500 * dt);
            dragSnap(t);
        }
        return 0;
    }
    touch.on = false;
    if (touch.mode == 3 && boardEdit) {
        dragSnap(t);
        editCommit(t);
    } else if (touch.mode == 1 && !boardEdit && touch.idx >= 0) {
        if (touch.idx == t.sel) out |= HidNpadButton_A;
        else t.sel = touch.idx;
    }
    return out;
}

static void drawBoard(Tab& t) {
    ensureBoard(t);
    int n = (int)t.games.size();
    if (!n) return;
    if (lastTabIdx != tabIdx) {
        lastTabIdx = tabIdx;
        boardShow(board[t.sel]);
        boardScroll = boardScrollT;
    }
    boardScroll += (boardScrollT - boardScroll) * std::min(1.f, dt * 14);
    static int lastSel = -1;
    static float pop = 0;
    if (t.sel != lastSel) { lastSel = t.sel; pop = 0; }
    pop = std::min(1.f, pop + dt * 8);

    SDL_Rect clip{0, BOARD_Y - 24, W, BOARD_H + 48};
    SDL_RenderSetClipRect(R, &clip);
    // tiles glide to a new place rather than jump
    static std::map<std::string, std::pair<float, float>> glide;
    auto px = [&](int i, int& x, int& y, int& w, int& h) {
        const Placed& r = board[i];
        float tx = (float)(r.x * CU), ty = (float)(r.y * BU);
        auto it = glide.find(t.games[i].path);
        if (it == glide.end()) it = glide.emplace(t.games[i].path, std::make_pair(tx, ty)).first;
        float k = std::min(1.f, dt * 16);
        it->second.first += (tx - it->second.first) * k;
        it->second.second += (ty - it->second.second) * k;
        x = BOARD_X + (int)it->second.first - (int)boardScroll;
        y = BOARD_Y + (int)it->second.second;
        w = r.w * CU - BGAP;
        h = r.h * BU - BGAP;
    };
    for (int pass = 0; pass < 2; pass++)  // selected last, on top
        for (int i = 0; i < n; i++) {
            bool sel = i == t.sel;
            if (sel != (pass == 1) || (boardEdit && i == editIdx)) continue;
            int x, y, w, h;
            px(i, x, y, w, h);
            if (x > W || x + w < 0) continue;
            float e = sel && !boardEdit ? smoothstep(0, 1, pop) : 0;
            int g = (int)(6 * e);
            SDL_Texture* pic = tileArt(t.games[i], w, h);
            drawCardRect(t.games[i], x - g, y - g, w + 2 * g, h + 2 * g, sel && !boardEdit ? std::max(e, .35f) : 0, false,
                         TILE_R, pic);
        }
    if (boardEdit) {
        int x, y, w, h;
        px(editIdx, x, y, w, h);
        float pulse = .5f + .5f * sinf(SDL_GetTicks() / 1000.f * 5.f);
        fillRound(x - 4, y - 4, w + 8, h + 8, TILE_R + 4, col::sel, (uint8_t)(70 + 50 * pulse));
        if (touch.on && touch.mode == 3) {
            x = touch.x - touch.offX;
            y = touch.y - touch.offY;
        }
        drawCardRect(t.games[editIdx], x - 8, y - 8, w + 16, h + 16, 1, false, TILE_R, tileArt(t.games[editIdx], w, h));
    }
    SDL_RenderSetClipRect(R, nullptr);
}

static void drawBoardDots() {
    int pages = (int)ceilf((boardCols * CU - BGAP) / (float)BVIEW_W);
    if (pages < 2) return;
    int cur = (int)(boardScroll / BVIEW_W + .5f);
    if (boardScroll >= boardMaxScroll() - 1) cur = pages - 1;
    int y = BOARD_Y + BOARD_H + 26, w = pages * 18 - 8, x = W / 2 - w / 2;
    for (int i = 0; i < pages; i++)
        fillRound(x + i * 18, y - 5, 10, 10, 5, i == cur ? col::ink : col::ink3, i == cur ? 255 : 140);
}

static void drawGridCaption(Tab& t) {
    const Game* g = currentGame();
    if (!g) return;
    int x = BOARD_X, y = 116;
    if (System* s = cfg.systemById(g->sysId)) drawChip(x, y + capMidOf(F_L) - 17, s->shortName, s->color, onColor(s->color));  // centred on the title
    drawMarquee(g->title, x + 4, y, F_L, col::ink, BOARD_X + BVIEW_W - x - 4);
}

static void drawEmptyState() {
    drawText(tr("No games found"), W / 2, 230, F_XL, col::ink, 1);
    drawText(tr("Copy ROMs to sdmc:/roms/<system>/  e.g. sdmc:/roms/nes, sdmc:/roms/snes, sdmc:/roms/gba"), W / 2, 320,
             F_S, col::ink2, 1);
    drawText(tr("Cores go in ") + std::string(ZETON_CORES) + tr("  (or RetroArch's ") + cfg.coresDir + ")", W / 2, 352, F_S, col::ink2, 1);
    drawText(tr("Systems and folders can be edited in ") + std::string(SYSTEMS_INI), W / 2, 384, F_S, col::ink3, 1);
    int x = W / 2 - (hintWidth("Settings") + hintWidth("Exit") - 28) / 2;
    x += drawHint(x, 470, "-", "Settings");
    drawExitHint(x, 470);
}

static void drawToast() {
    if (toast.empty() || SDL_GetTicks() >= toastUntil) return;
    uint32_t left = toastUntil - SDL_GetTicks();
    uint8_t a = (uint8_t)(255 * std::min(1.f, left / 250.f));
    int tw = std::min(W - 120, textWidth(toast, F_S) + 52);
    int x = W / 2 - tw / 2, y = H - 128;
    dropShadow(x, y, tw, 46, 23, 12, a / 3, 4);
    fillRound(x, y, tw, 46, 23, col::toastBg, a);
    drawText(toast, W / 2, y + 23 - capMidOf(F_S), F_S, col::toastInk, 1, tw - 40, a);
}

enum { SEC_PLATFORMS, SEC_LIBRARY, SEC_GAME, SEC_LOOK, SEC_ABOUT, SEC_COUNT };
static const char* secNames[SEC_COUNT] = {"Platforms", "Library", "Gameplay", "Appearance", "About"};

enum { ROW_NAV, ROW_TOGGLE, ROW_CHOICE, ROW_ACTION, ROW_INFO };
struct SRow {
    std::string title, sub;
    int kind = ROW_INFO;
    std::string value;
    bool on = false;
    uint32_t dot = 0;
    bool warn = false;
    std::function<void(int)> act;  // dir: 0 = A, -1/+1 = left/right
};

// the next row in that direction that can be selected, or row itself
static int nextSelectable(const std::vector<SRow>& rows, int row, int dir) {
    for (int i = row + dir; i >= 0 && i < (int)rows.size(); i += dir)
        if (rows[i].kind != ROW_INFO) return i;
    return row;
}

static int firstSelectable(const std::vector<SRow>& rows) {
    for (int i = 0; i < (int)rows.size(); i++)
        if (rows[i].kind != ROW_INFO) return i;
    return -1;
}

static bool settingsOpen = false;
static float settingsAnim = 0;
static int setSec = 0, setRow = 0, setScroll = 0;
static bool setInContent = false;
static int editSys = -1, editReturnRow = 0;
static bool syncPage = false;  // Gameplay > save sync
static int syncReturnRow = 0;

// folder picker, target -1 = roms root
static bool picking = false;
static int pickTarget = -1, pickReturnRow = 0;
static std::string pickPath;
static std::vector<std::string> pickDirs;

static void pickerOpen(const std::string& path) {
    pickPath = path;
    while (pickPath.size() > 6 && pickPath.back() == '/') pickPath.pop_back();
    pickDirs.clear();
    std::string list = pickPath.back() == '/' ? pickPath : pickPath + "/";
    if (DIR* d = opendir(list.c_str())) {
        while (struct dirent* e = readdir(d)) {
            std::string n = e->d_name;
            if (n.empty() || n[0] == '.') continue;
            struct stat st;
            if (stat((list + n).c_str(), &st) == 0 && S_ISDIR(st.st_mode)) pickDirs.push_back(n);
        }
        closedir(d);
    }
    std::sort(pickDirs.begin(), pickDirs.end(), [](const std::string& a, const std::string& b) {
        return strcasecmp(a.c_str(), b.c_str()) < 0;
    });
    setRow = 0;
    setScroll = 0;
}

static void pickerStart(int target, const std::string& from) {
    pickReturnRow = setRow;
    pickTarget = target;
    picking = true;
    struct stat st;
    pickerOpen(stat(from.c_str(), &st) == 0 && S_ISDIR(st.st_mode) ? from : "sdmc:/");
}

static void pickerClose() {
    picking = false;
    setRow = pickReturnRow;
}

static std::string parentDir(const std::string& p) {
    size_t i = p.find_last_of('/');
    if (i == std::string::npos) return p;
    std::string up = p.substr(0, i);
    return up.back() == ':' ? up + "/" : up;
}

static void rebuildKeepingTab() {
    std::string keep = tabs.empty() ? "" : tabs[tabIdx].label;
    buildTabs(keep);
    lastTabIdx = -1;
}

static void rescanLibrary() {
    std::string keep = tabs.empty() ? "" : tabs[tabIdx].label;
    cfg.scan();
    buildTabs(keep);
    lastTabIdx = -1;
    startScraper();
}

static int forgetMissingArt() {
    int n = 0;
    for (auto& sys : cfg.systems) {
        std::string dir = scraper::artDir(sys.id);
        DIR* d = opendir(dir.c_str());
        if (!d) continue;
        std::vector<std::string> gone;
        while (struct dirent* e = readdir(d)) {
            std::string f = e->d_name;
            if ((f.size() > 5 && f.compare(f.size() - 5, 5, ".miss") == 0) || (f.size() > 3 && f.compare(f.size() - 3, 3, ".nf") == 0))
                gone.push_back(dir + "/" + f);
        }
        closedir(d);
        for (auto& f : gone) n += remove(f.c_str()) == 0;
    }
    return n;
}

static void applyThemeSetting() {
    bool dark = cfg.theme == "dark";
    if (cfg.theme == "system") {
        ColorSetId cs = ColorSetId_Light;
        if (R_SUCCEEDED(setsysInitialize())) {
            setsysGetColorSetId(&cs);
            setsysExit();
        }
        dark = cs == ColorSetId_Dark;
    }
    applyTheme(dark);
}

struct SNote { std::string title, text; };
static std::vector<SNote> settingsNotes() {
    if (setSec != SEC_GAME || editSys >= 0) return {};
    if (syncPage) {
        std::vector<SNote> n;
        if (cfg.syncDirect)
            n.push_back({tr("Switch 2 waits, Switch 1 finds"),
                         tr("On Switch 1 open Жeton from the album, not through a game, or it can't connect")});
        else n.push_back({tr("Shared with RetroArch"), tr("Saves from RetroArch on the same console are synced too")});
        return n;
    }
    return {{tr("Press + and − together during a game"), tr("Opens the game menu. On a lone Joy-Con hold + or −")},
            {tr("Press − with R to save, hold − with L to load"), tr("Press − with ZL or ZR for 2× speed")},
            {tr("Works with Жeton cores"), tr("RetroArch's own cores keep RetroArch's menu")}};
}

static std::vector<SRow> settingsRows() {
    std::vector<SRow> rows;
    if (picking) {
        SRow r{tr("Use this folder"), "", ROW_ACTION};
        r.sub = pickPath;
        if (pickTarget < 0) r.sub += tr("   ·   platforms go in ") + (pickPath.back() == '/' ? pickPath : pickPath + "/") + tr("<platform>");
        r.value = tr("Choose");
        r.act = [](int dir) {
            if (dir) return;
            if (pickTarget < 0) {
                cfg.setRomsRoot(pickPath);
                showToast(tr("ROMs folder: ") + cfg.romsRoot);
            } else {
                System& s = cfg.systems[pickTarget];
                s.romDir = pickPath;
                showToast(s.shortName + tr(" folder: ") + s.romDir);
            }
            cfg.save();
            pickerClose();
            rescanLibrary();
        };
        rows.push_back(r);
        if (pickPath != "sdmc:/") {
            r = SRow{"..", tr("Up one folder"), ROW_NAV};
            r.act = [](int) { pickerOpen(parentDir(pickPath)); };
            rows.push_back(r);
        }
        for (auto& d : pickDirs) {
            r = SRow{d, "", ROW_NAV};
            std::string next = (pickPath.back() == '/' ? pickPath : pickPath + "/") + d;
            r.act = [next](int) { pickerOpen(next); };
            rows.push_back(r);
        }
        if (pickDirs.empty()) rows.push_back(SRow{tr("No folders here"), "", ROW_INFO});
        return rows;
    }
    if (setSec == SEC_GAME && syncPage) {
        SRow r{tr("Connection"), tr(cfg.syncDirect ? "Switch to Switch, no router needed" : "Both consoles on the same Wi-Fi"),
               ROW_CHOICE};
        r.value = tr(cfg.syncDirect ? "Direct" : "Same Wi-Fi");
        r.act = [](int) { cfg.syncDirect = !cfg.syncDirect; cfg.save(); };
        rows.push_back(r);
        r = SRow{tr("Save states too"), tr("Besides the games' own saves; they take longer"), ROW_TOGGLE};
        r.on = cfg.syncStates;
        r.act = [](int) { cfg.syncStates = !cfg.syncStates; cfg.save(); };
        rows.push_back(r);
        // direct works only with Switch 2 waiting and Switch 1 finding
#ifdef ZETON_SWITCH2
        const bool showWait = true, showFind = !cfg.syncDirect;
        const char* waitSub = cfg.syncDirect ? "Switch 1 then chooses Find" : "First on one console";
#else
        const bool showWait = !cfg.syncDirect, showFind = true;
        const char* waitSub = "First on one console";
#endif
        const char* findSub = cfg.syncDirect ? "Switch 2 has to be waiting already" : "Then on the other one";
        if (showWait) {
            r = SRow{tr("Wait for the other Switch"), tr(waitSub), ROW_ACTION};
            r.value = tr("Wait");
            r.act = [](int dir) { if (!dir) savesync::host(cfg.syncDirect, cfg.syncStates); };
            rows.push_back(r);
        }
        if (showFind) {
            r = SRow{tr("Find the other Switch"), tr(findSub), ROW_ACTION};
            r.value = tr("Find");
            r.act = [](int dir) { if (!dir) savesync::find(cfg.syncDirect, cfg.syncStates); };
            rows.push_back(r);
        }
        return rows;
    }
    if (setSec == SEC_PLATFORMS && editSys >= 0) {
        System& s = cfg.systems[editSys];
        SRow r;
        r = SRow{tr("Show this platform"), tr("Hidden platforms get no tab and are not scanned"), ROW_TOGGLE};
        r.on = s.enabled;
        r.act = [&s](int) { s.enabled = !s.enabled; cfg.save(); rescanLibrary(); };
        rows.push_back(r);
        r = SRow{tr("Emulator core"), "", ROW_CHOICE};
        if (s.cores.empty()) { r.value = tr("none configured"); r.warn = true; }
        else {
            bool ok = fileExists(cfg.corePath(s));
            r.value = s.cores[s.coreIdx];
            if (!ok) r.sub = tr("Not installed - put ") + s.cores[s.coreIdx] + "_libretro_libnx.nro" + tr(" in ") + ZETON_CORES;
            else if (cfg.isZetonCore(s)) r.sub = tr("Жeton core - quitting the game returns here");
            else r.sub = tr("RetroArch core - quitting the game goes to the homebrew menu");
            r.warn = !ok;
            r.act = [&s](int dir) {
                int n = (int)s.cores.size();
                if (n < 2) return;
                s.coreIdx = (s.coreIdx + (dir < 0 ? n - 1 : 1)) % n;
                cfg.save();
            };
        }
        rows.push_back(r);
        r = SRow{tr("Picture size"), tr(s.pixelPerfect ? "Every pixel the same size, the picture may be a little smaller" : "As large as the screen allows, pixels may differ slightly"), ROW_CHOICE};
        r.value = tr(s.pixelPerfect ? "Pixel perfect" : "Full height");
        r.act = [&s](int) { s.pixelPerfect = !s.pixelPerfect; cfg.save(); };
        rows.push_back(r);
        if (s.id == "n64" || s.id == "psx" || s.id == "dc") {
            r = SRow{tr("Upscaling"), upscaleInfo(s), ROW_CHOICE};
            r.value = tr(s.upscale ? "Recommended" : "Default");
        } else { // 2D: the sharp shader, the resolution stays
            r = SRow{tr("Even pixels"), tr("All pixels the same size, no shimmer when moving"), ROW_TOGGLE};
            r.on = s.upscale;
        }
        r.act = [&s](int) { s.upscale = !s.upscale; cfg.save(); };
        rows.push_back(r);
        r = SRow{tr("Show FPS"), tr("Frames per second in the corner while playing"), ROW_TOGGLE};
        r.on = s.showFps;
        r.act = [&s](int) { s.showFps = !s.showFps; cfg.save(); };
        rows.push_back(r);
        r = SRow{tr("ROM folder"), s.romDir == cfg.romsRoot + "/" + s.id ? tr("Default: inside the ROMs folder") : tr("Custom folder"),
                 ROW_NAV};
        r.value = s.romDir;
        {
            int idx = editSys;
            r.act = [idx](int) { pickerStart(idx, cfg.systems[idx].romDir); };
        }
        rows.push_back(r);
        std::string ex;
        for (auto& e : s.exts) ex += (ex.empty() ? "." : "  .") + e;
        r = SRow{tr("File types"), "", ROW_INFO}; r.value = ex; rows.push_back(r);
        r = SRow{tr("Games found"), "", ROW_INFO}; r.value = std::to_string(s.games.size()); rows.push_back(r);
        r = SRow{tr("Box art source"), "libretro-thumbnails", ROW_INFO}; r.value = s.thumbs.empty() ? tr("none") : s.thumbs;
        rows.push_back(r);
        return rows;
    }
    switch (setSec) {
    case SEC_PLATFORMS:
        for (size_t i = 0; i < cfg.systems.size(); i++) {
            System& s = cfg.systems[i];
            SRow r{s.shortName + "  -  " + s.name, "", ROW_NAV};
            r.sub = s.enabled ? s.romDir + "   ·   " + countGames(s.games.size()) : tr("Hidden");
            r.dot = s.enabled ? s.color : col::ink3;
            if (!s.cores.empty()) {
                r.value = s.cores[s.coreIdx];
                r.warn = s.enabled && !fileExists(cfg.corePath(s));
            }
            r.act = [i](int dir) {
                if (dir) return;
                editReturnRow = setRow;
                editSys = (int)i;
                setRow = 0;
                setScroll = 0;
            };
            rows.push_back(r);
        }
        break;
    case SEC_LIBRARY: {
        SRow r{tr("ROMs folder"), tr("Each platform has a subfolder, e.g. ") + cfg.romsRoot + "/nes", ROW_NAV};
        r.value = cfg.romsRoot;
        r.act = [](int) { pickerStart(-1, cfg.romsRoot); };
        rows.push_back(r);
        r = SRow{tr("Download box art automatically"), tr("Looks up missing covers in the background when the library loads"), ROW_TOGGLE};
        r.on = cfg.autoScrape;
        r.act = [](int) {
            cfg.autoScrape = !cfg.autoScrape;
            cfg.save();
            if (cfg.autoScrape) startScraper(); else scraper::stop();
        };
        rows.push_back(r);
        {
            static const char* kinds[3] = {"Box art", "Title screen", "Screenshot"};
            r = SRow{tr("Game pictures"), tr("If a game has none of this kind, another kind is used"), ROW_CHOICE};
            r.value = tr(kinds[cfg.artKind]);
            r.act = [](int dir) {
                cfg.artKind = (cfg.artKind + (dir < 0 ? 2 : 1)) % 3;
                cfg.save();
                scraper::stop();
                scraper::setKind(cfg.artKind);
                forgetArt();
                forgetTileArt();
                startScraper();
            };
            rows.push_back(r);
        }
        r = SRow{tr("Download missing box art now"), "", ROW_ACTION};
        if (scraper::running)
            r.value = tr("Working  ") + std::to_string(scraper::done.load()) + " / " + std::to_string(scraper::total.load());
        else r.value = tr("Start");
        r.sub = tr("Covers downloaded this session: ") + std::to_string(scraper::found.load());
        r.act = [](int dir) {
            if (dir) return;
            bool was = cfg.autoScrape;
            cfg.autoScrape = true;
            startScraper();
            cfg.autoScrape = was;
            showToast(tr("Downloading box art"));
        };
        rows.push_back(r);
        r = SRow{tr("Retry covers that were not found"), tr("Games are skipped after one miss; this clears that list"), ROW_ACTION};
        r.value = tr("Retry");
        r.act = [](int dir) {
            if (dir) return;
            int n = forgetMissingArt();
            bool was = cfg.autoScrape;
            cfg.autoScrape = true;
            startScraper();
            cfg.autoScrape = was;
            showToast(tr("Retrying: ") + countGames(n));
        };
        rows.push_back(r);
        r = SRow{tr("Show platforms without games"), "", ROW_TOGGLE};
        r.on = cfg.showEmpty;
        r.act = [](int) { cfg.showEmpty = !cfg.showEmpty; cfg.save(); rebuildKeepingTab(); };
        rows.push_back(r);
        r = SRow{tr("Rescan ROM folders"), tr("Run this after copying new games to the SD card"), ROW_ACTION};
        r.value = tr("Rescan");
        r.act = [](int dir) { if (!dir) { rescanLibrary(); showToast(tr("Library rescanned")); } };
        rows.push_back(r);
        break;
    }
    case SEC_GAME: {
        SRow r{tr("Continue where you left off"), tr("Saves the game when you exit and picks up from there next time"), ROW_TOGGLE};
        r.on = cfg.resume;
        r.act = [](int) { cfg.resume = !cfg.resume; cfg.save(); };
        rows.push_back(r);
        static const char* const jcName[] = {"Automatic", "One player", "Two players"};
        static const char* const jcSub[] = {"Hold one sideways and press SL + SR for two players",
                                            "Two Joy-Con always work as one controller",
                                            "Each Joy-Con is a player, held sideways"};
        r = SRow{tr("Detached Joy-Con"), tr(jcSub[cfg.joycon]), ROW_CHOICE};
        r.value = tr(jcName[cfg.joycon]);
        r.act = [](int dir) { cfg.joycon = (cfg.joycon + (dir < 0 ? 2 : 1)) % 3; cfg.save(); };
        rows.push_back(r);
        r = SRow{tr("Sync saves with another Switch"), tr("Over the same Wi-Fi, or directly without a router"), ROW_NAV};
        r.act = [](int) { syncPage = true; syncReturnRow = setRow; setRow = 0; setScroll = 0; };
        rows.push_back(r);
        break;
    }
    case SEC_LOOK: {
        SRow r{tr("Language"), "", ROW_CHOICE};
        r.value = LANG_NAMES[lang];
        r.act = [](int dir) {
            lang = (lang + (dir < 0 ? L_COUNT - 1 : 1)) % L_COUNT;
            cfg.language = LANG_CODES[lang];
            cfg.save();
        };
        rows.push_back(r);
        r = SRow{tr("Theme"), tr("System follows the console's own theme setting"), ROW_CHOICE};
        r.value = tr(cfg.theme == "light" ? "Light" : cfg.theme == "dark" ? "Dark" : "System");
        r.act = [](int dir) {
            static const char* order[3] = {"system", "light", "dark"};
            int i = cfg.theme == "light" ? 1 : cfg.theme == "dark" ? 2 : 0;
            i = (i + (dir < 0 ? 2 : 1)) % 3;
            cfg.theme = order[i];
            cfg.save();
            applyThemeSetting();
        };
        rows.push_back(r);
        r = SRow{tr("Game list"), tr(cfg.rowView ? "Games run across the screen" : "Games run down the screen"), ROW_CHOICE};
        r.value = tr(cfg.rowView ? "Horizontal" : "Vertical");
        r.act = [](int) { cfg.rowView = !cfg.rowView; cfg.save(); };
        rows.push_back(r);
        break;
    }
    case SEC_ABOUT: {
        SRow r{"Жeton", tr("A launcher for RetroArch cores"), ROW_INFO};
        r.value = std::string(tr("Version ")) + ZETON_VERSION;
        rows.push_back(r);
        r = SRow{tr("ROMs"), tr("One folder per platform"), ROW_INFO}; r.value = cfg.romsRoot + "/" + tr("<platform>"); rows.push_back(r);
        r = SRow{tr("Cores"), tr("Жeton cores first, then RetroArch's own"), ROW_INFO};
        r.value = std::string(ZETON_CORES) + "  ·  " + cfg.coresDir;
        rows.push_back(r);
        r = SRow{tr("Settings file"), "", ROW_INFO}; r.value = SYSTEMS_INI; rows.push_back(r);
        r = SRow{tr("Box art"), tr("Downloaded from the libretro-thumbnails collection"), ROW_INFO};
        r.value = BOXART_DIR;
        rows.push_back(r);
        break;
    }
    }
    return rows;
}

static void drawToggle(int x, int cy, bool on) {
    const int w = 52, h = 30;
    fillRound(x, cy - h / 2, w, h, h / 2, on ? col::sel : col::ink3, on ? 255 : 120);
    int kx = on ? x + w - h / 2 : x + h / 2;
    dropShadow(kx - 12, cy - 12, 24, 24, 12, 4, 60, 1);
    fillCircle(kx, cy, 12, 0xFFFFFF);
}

static const int PANEL_X = 70, PANEL_Y = 104, PANEL_W = W - 140, PANEL_H = H - 104 - 86;
static const int SIDE_W = 270, ROW_H = 76;

static int visibleRows() { return (PANEL_H - 96) / ROW_H; }

static void drawSettings() {
    if (settingsAnim <= 0.01f) return;
    float e = settingsAnim;
    fillRect(0, 0, W, H, 0x000000, (uint8_t)(130 * e));
    int py = PANEL_Y + (int)((1 - e) * 40);
    uint32_t panel = darkTheme ? 0x3A3A3A : 0xFFFFFF;
    uint32_t hi = mix(panel, col::ink, darkTheme ? .12f : .06f);
    dropShadow(PANEL_X, py, PANEL_W, PANEL_H, 26, 24, 120, 8);
    fillRound(PANEL_X, py, PANEL_W, PANEL_H, 26, panel);

    int sx = PANEL_X + 24, sy = py + 28;
    drawText(tr("Settings"), sx + 18, sy, F_L, col::ink);
    sy += 62;
    for (int i = 0; i < SEC_COUNT; i++) {
        bool cur = i == setSec;
        int y = sy + i * 62;
        if (cur && !setInContent) {
            focusFrame(sx - 4, y - 4, SIDE_W + 8, 54 + 8, 18);
            fillRound(sx, y, SIDE_W, 54, 14, hi);
        } else if (cur) fillRound(sx, y, SIDE_W, 54, 14, hi);
        drawText(tr(secNames[i]), sx + 20, y + 27 - capMidOf(F_M), F_M, cur ? col::ink : col::ink2);
    }
    fillRect(PANEL_X + SIDE_W + 48, py + 28, 1, PANEL_H - 56, col::ink3, 70);

    int cx = PANEL_X + SIDE_W + 76, cw = PANEL_X + PANEL_W - 32 - cx, cy = py + 28;
    if (picking) {
        drawText(pickTarget < 0 ? std::string(tr("Choose the ROMs folder")) : trf("Choose the %s folder", cfg.systems[pickTarget].shortName),
                 cx, cy, F_L, col::ink, 0, cw);
    } else if (setSec == SEC_PLATFORMS && editSys >= 0) {
        System& s = cfg.systems[editSys];
        fillCircle(cx + 9, cy + 20, 9, s.color);
        drawText(s.name, cx + 28, cy, F_L, col::ink, 0, cw - 28);
    } else if (setSec == SEC_GAME && syncPage) drawText(tr("Save sync"), cx, cy, F_L, col::ink);
    else drawText(tr(secNames[setSec]), cx, cy, F_L, col::ink);
    cy += 68;

    auto rows = settingsRows();
    int vis = visibleRows();
    if (setRow >= (int)rows.size()) setRow = std::max(0, (int)rows.size() - 1);
    if (setRow < setScroll) setScroll = setRow;
    if (setRow >= setScroll + vis) setScroll = setRow - vis + 1;
    // info rows can't be selected, so show the ones past the last row that can
    if (nextSelectable(rows, setRow, 1) == setRow) setScroll = std::max(setScroll, (int)rows.size() - vis);
    if (nextSelectable(rows, setRow, -1) == setRow) setScroll = std::min(setScroll, setRow);
    setScroll = std::max(0, std::min(setScroll, (int)rows.size() - vis));

    // a platform's facts sit in a box, so they don't read as buttons
    if (editSys >= 0 && !picking) {
        int end = std::min((int)rows.size(), setScroll + vis);
        for (int a = setScroll; a < end;) {
            if (rows[a].kind != ROW_INFO) { a++; continue; }
            int b = a;
            while (b < end && rows[b].kind == ROW_INFO) b++;
            int ny = cy + (a - setScroll) * ROW_H + 4, nh = (b - a) * ROW_H - 10;
            fillRound(cx - 16, ny, cw + 24, nh, 16, mix(panel, col::ink, darkTheme ? .22f : .14f));
            fillRound(cx - 14, ny + 2, cw + 20, nh - 4, 14, mix(panel, col::ink, darkTheme ? .05f : .025f));
            for (int k = a + 1; k < b; k++) fillRect(cx, cy + (k - setScroll) * ROW_H - 2, cw - 8, 1, col::ink3, 60);
            a = b;
        }
    }
    for (int i = setScroll; i < (int)rows.size() && i < setScroll + vis; i++) {
        SRow& r = rows[i];
        int y = cy + (i - setScroll) * ROW_H;
        bool cur = setInContent && i == setRow && r.kind != ROW_INFO;
        if (cur) {
            focusFrame(cx - 16, y - 2, cw + 24, ROW_H - 6, 16);
            fillRound(cx - 13, y + 1, cw + 18, ROW_H - 12, 14, hi);
        }
        int mid = y + (ROW_H - 10) / 2;
        int tx = cx;
        if (r.dot) { fillCircle(tx + 7, mid - (r.sub.empty() ? 0 : 11), 7, r.dot); tx += 24; }

        int right = cx + cw - 8, used = 0;
        uint32_t vc = r.warn ? col::danger : col::ink2;
        if (r.kind == ROW_TOGGLE) { drawToggle(right - 52, mid, r.on); used = 52; }
        else if (r.kind == ROW_CHOICE) {
            int vw = drawText(r.value, right - 22, mid - capMidOf(F_RT), F_RT, r.warn ? col::danger : col::ink, 2, 300);
            drawText("‹", right - 22 - vw - 26, mid - capMidOf(F_RT) - 2, F_RT, col::ink3);
            drawText("›", right - 8, mid - capMidOf(F_RT) - 2, F_RT, col::ink3);
            used = vw + 52;
        } else if (r.kind == ROW_ACTION) {
            int bw = textWidth(r.value, F_RS) + 32;
            fillRound(right - bw, mid - 18, bw, 36, 18, cur ? col::sel : hi);
            drawText(r.value, right - bw / 2, mid - capMidOf(F_RS), F_RS, cur ? 0xFFFFFF : col::ink, 1);
            used = bw;
        } else if (r.kind == ROW_NAV) {
            drawText("›", right, mid - capMidOf(F_L) - 2, F_L, col::ink3, 2);
            used = 22;
            if (!r.value.empty()) used += 12 + drawText(r.value, right - 30, mid - capMidOf(F_RS), F_RS, vc, 2, 220);
        } else if (!r.value.empty()) {
            used = drawText(r.value, right, mid - capMidOf(F_RS), F_RS, vc, 2, cw / 2);
        }
        int tw = right - used - 24 - tx;
        if (r.sub.empty()) drawText(r.title, tx, mid - capMidOf(F_RT), F_RT, col::ink, 0, tw);
        else {
            drawText(r.title, tx, mid - 11 - capMidOf(F_RT), F_RT, col::ink, 0, tw);
            drawText(r.sub, tx, mid + 14 - capMidOf(F_RS), F_RS, r.warn && r.kind == ROW_CHOICE ? col::danger : col::ink2, 0, tw);
        }
    }
    auto notes = settingsNotes();
    if (!notes.empty()) {
        int shown = std::min((int)rows.size() - setScroll, vis);
        int ny = cy + shown * ROW_H + 6, nx = cx - 12, nw = cw + 16;
        const int pad = 18, line = 60;
        int nh = pad * 2 + (int)notes.size() * line - 14;
        fillRound(nx, ny, nw, nh, 16, mix(panel, col::ink, darkTheme ? .22f : .14f));
        fillRound(nx + 2, ny + 2, nw - 4, nh - 4, 14, mix(panel, col::ink, darkTheme ? .05f : .025f));
        int ix = nx + pad + 13, tx = ix + 13 + 18, tw = nx + nw - pad - tx;
        fillCircle(ix, ny + pad + 13, 13, col::ink3);
        drawText("i", ix, ny + pad + 13 - capMidOf(F_RS), F_RS, panel, 1);
        for (size_t i = 0; i < notes.size(); i++) {
            int y = ny + pad + (int)i * line;
            if (i) fillRect(tx, y - 12, tw, 1, col::ink3, 60);
            drawText(notes[i].title, tx, y + 13 - capMidOf(F_RT), F_RT, col::ink, 0, tw);
            drawText(notes[i].text, tx, y + 36 - capMidOf(F_RS), F_RS, col::ink2, 0, tw);
        }
    }
    if ((int)rows.size() > vis) {
        int trackY = cy, trackH = vis * ROW_H - 10;
        int barH = std::max(30, trackH * vis / (int)rows.size());
        int barY = trackY + (trackH - barH) * setScroll / std::max(1, (int)rows.size() - vis);
        fillRound(PANEL_X + PANEL_W - 16, barY, 5, barH, 2, col::ink3, 150);
    }
}

static void drawSettingsHints() {
    const int cy = H - 42;
    bool back = setInContent || editSys >= 0 || picking || syncPage;
    int x = 52;
    x += drawHint(x, cy, "B", back ? "Back" : "Close");
    if (setInContent || firstSelectable(settingsRows()) >= 0) {
        x = W - 52 - hintWidth("Select") + 28;
        drawHint(x, cy, "A", "Select");
    }
}

static bool settingsInput(uint64_t down, int move) {
    auto rows = settingsRows();
    int n = (int)rows.size();
    if (down & HidNpadButton_Minus) { picking = false; settingsOpen = false; return true; }
    if (down & HidNpadButton_B) {
        if (picking) pickerClose();
        else if (editSys >= 0) { editSys = -1; setRow = editReturnRow; }
        else if (syncPage) { syncPage = false; setRow = syncReturnRow; setScroll = 0; }
        else if (setInContent) setInContent = false;
        else settingsOpen = false;
        return true;
    }
    if (!setInContent) {
        if (move) { setSec = (setSec + move + SEC_COUNT) % SEC_COUNT; setRow = 0; setScroll = 0; editSys = -1; picking = false; syncPage = false; }
        if ((down & (HidNpadButton_A | HidNpadButton_AnyRight)) && firstSelectable(rows) >= 0) {
            setInContent = true;
            setRow = firstSelectable(rows);
        }
        return true;
    }
    if (setRow >= n || rows[setRow].kind == ROW_INFO) setRow = firstSelectable(rows);
    if (setRow < 0) { setRow = 0; setInContent = false; return true; }
    if (move) setRow = nextSelectable(rows, setRow, move);
    SRow& r = rows[setRow];
    if (down & HidNpadButton_A) { if (r.act) r.act(0); }
    else if (down & HidNpadButton_AnyRight) { if (r.kind == ROW_CHOICE && r.act) r.act(1); else if (r.kind == ROW_NAV && r.act) r.act(0); }
    else if (down & HidNpadButton_AnyLeft) {
        if (r.kind == ROW_CHOICE && r.act) r.act(-1);
        else if (picking) { if (pickPath != "sdmc:/") pickerOpen(parentDir(pickPath)); }
        else if (editSys >= 0) { editSys = -1; setRow = editReturnRow; }
        else if (syncPage) { syncPage = false; setRow = syncReturnRow; setScroll = 0; }
        else setInContent = false;
    }
    return true;
}

// ---- save sync, over everything while it runs ----

static std::string syncError(const savesync::Status& s) {
    using namespace savesync;
    char code[32];
    snprintf(code, sizeof code, " (%04d-%04d)", 2000 + (int)(s.rc & 0x1FF), (int)((s.rc >> 9) & 0x1FFF));
    switch (s.error) {
        case E_NO_WIFI: return tr("Not connected to Wi-Fi");
        case E_LDN: return tr("The direct connection did not work") + std::string(code);
        case E_LDN_TITLE: return tr("On Switch 1 open Жeton from the album, not through a game");
        case E_NOT_FOUND: return tr("The other Switch was not found. Choose Wait on it first");
        case E_LOST: return tr("The connection was lost");
        case E_VERSION: return tr("The other Switch needs the same Жeton version");
        case E_FILES: return tr("Could not write the save files");
        case E_CANCELED: return tr("Sync canceled");
        case E_NOT_HERE: return tr("The direct connection works only on the console");
        default: return "";
    }
}

static void drawSync() {
    using namespace savesync;
    Status s = status();
    if (s.phase == IDLE) return;
    fillRect(0, 0, W, H, 0x000000, 170);
    const int cw = 980, ch = 470, x = (W - cw) / 2, y = (H - ch) / 2;
    uint32_t panel = darkTheme ? 0x3A3A3A : 0xFFFFFF;
    uint32_t hi = mix(panel, col::ink, darkTheme ? .12f : .06f);
    dropShadow(x, y, cw, ch, 26, 24, 120, 8);
    fillRound(x, y, cw, ch, 26, panel);
    int tx = x + 56, tw = cw - 112, ty = y + 52;
    std::string peer = s.peer.empty() ? tr("the other Switch") : s.peer;
    std::string title, lines[4];
    const char* dots[] = {"", ".", "..", "..."};
    std::string anim = dots[(SDL_GetTicks() / 400) % 4];
    bool canGo = false, ended = false, bar = false;
    switch (s.phase) {
        case WAITING:
            title = tr("Waiting for the other Switch") + anim;
            lines[0] = tr(cfg.syncDirect ? "The direct connection is open" : "Both have to be on the same Wi-Fi network");
            lines[1] = tr("On the other Switch choose Find");
            break;
        case SEARCHING:
            title = tr("Looking for the other Switch") + anim;
            lines[0] = tr("It has to be waiting already");
            break;
        case CONNECTING: title = trf("Connecting to %s", peer) + anim; break;
        case PLANNED:
            if (!s.finder) {
                title = trf("Connected to %s", peer);
                lines[0] = tr("The other Switch is comparing the saves") + anim;
                break;
            }
            title = trf("Ready to sync with %s", peer);
            canGo = true;
            if (s.get + s.put == 0) lines[0] = tr("The saves are already the same");
            else {
                lines[0] = trf("Receive: %s", std::to_string(s.get));
                lines[1] = trf("Send: %s", std::to_string(s.put));
                if (s.conflicts) lines[2] = trf("Changed on both, the newer one wins: %s", std::to_string(s.conflicts));
                lines[3] = tr("The saves it replaces are kept in /config/zeton/sync-backup");
            }
            break;
        case WORKING:
            title = trf("Syncing with %s", peer);
            lines[0] = s.file.substr(s.file.find_last_of('/') + 1);
            bar = true;
            break;
        case DONE:
            title = tr("Saves synced");
            lines[0] = trf("Received: %s", std::to_string(s.get));
            lines[1] = trf("Sent: %s", std::to_string(s.put));
            ended = true;
            break;
        case FAILED:
            title = tr(s.error == E_CANCELED ? "Sync canceled" : "Sync did not work");
            if (s.error != E_CANCELED) lines[0] = syncError(s);
            ended = true;
            break;
        default: break;
    }
    drawText(title, tx, ty, F_L, col::ink, 0, tw);
    ty += 84;
    for (auto& l : lines)
        if (!l.empty()) { drawText(l, tx, ty, F_M, col::ink2, 0, tw); ty += 48; }
    if (bar) {
        int by = y + ch - 150;
        float f = s.total ? (float)s.done / s.total : 0;
        fillRound(tx, by, tw, 14, 7, hi);
        if (f > 0) fillRound(tx, by, std::max(14, (int)(tw * f)), 14, 7, col::sel);
        drawText(std::to_string(s.done) + " / " + std::to_string(s.total), tx + tw, by + 34, F_S, col::ink2, 2);
    }
    int hy = y + ch - 50;
    if (ended) drawHint(x + cw - 56 - hintWidth("OK") + 28, hy, "A", "OK");
    else {
        drawHint(tx, hy, "B", "Cancel");
        if (canGo) drawHint(x + cw - 56 - hintWidth(s.get + s.put ? "Sync" : "OK") + 28, hy, "A", s.get + s.put ? "Sync" : "OK");
    }
}

static void syncInput(uint64_t down) {
    using namespace savesync;
    Status s = status();
    if (s.phase == DONE || s.phase == FAILED) {
        if (down & (HidNpadButton_A | HidNpadButton_B)) close();
        return;
    }
    if (down & HidNpadButton_B) { cancel(); close(); showToast(tr("Sync canceled")); }
    else if ((down & HidNpadButton_A) && s.phase == PLANNED && s.finder) confirm();
}

static void drawFrame() {
    artHousekeeping();
    const Game* g = currentGame();
    static std::string prioritized;
    if (g && g->path != prioritized) { prioritized = g->path; scraper::prioritize(g->path); }
    if (g) getArt(*g);

    drawBackdrop(g);
    if (tabs.empty()) {
        drawTopBar(nullptr);
        drawEmptyState();
    } else {
        Tab& t = tabs[tabIdx];
        if (isGrid(t)) {
            drawBoard(t);
            drawEdgeFades();
            drawBoardDots();
            drawGridCaption(t);
            drawBoardMenu(t);
        } else {
            if (cfg.rowView) drawRow(t);
            else drawColumn(t);
            drawEdgeFades();
            drawDetail(t);
        }
        drawTopBar(&t);
        if (settingsAnim < .5f && savesync::status().phase == savesync::IDLE) drawBottomBar();
    }
    settingsAnim += ((settingsOpen ? 1.f : 0.f) - settingsAnim) * std::min(1.f, dt * 14);
    drawSettings();
    if (settingsAnim >= .5f) drawSettingsHints();
    drawSync();
    drawToast();
#ifdef ZETON_PC
    if (const char* eh = getenv("ZETON_EXIT_HOLD")) { exitHoldPreview = (float)atof(eh); showToast(tr("Hold B to exit")); }
    // ZETON_SCREENSHOT=file.bmp: save frame 30 and quit
    static const char* shot = getenv("ZETON_SCREENSHOT");
    if (shot && frameNo == 30) {
        int ow, oh;
        SDL_GetRendererOutputSize(R, &ow, &oh);
        SDL_Surface* sf = SDL_CreateRGBSurfaceWithFormat(0, ow, oh, 32, SDL_PIXELFORMAT_ARGB8888);
        SDL_RenderReadPixels(R, nullptr, SDL_PIXELFORMAT_ARGB8888, sf->pixels, sf->pitch);
        SDL_SaveBMP(sf, shot);
        SDL_FreeSurface(sf);
        pcQuit() = true;
    }
#endif
    SDL_RenderPresent(R);
}

// The in-game menu (RetroArch) draws the logo and A/B from pictures we make here,
// so they look like ours. Raw files: width, height, then ARGB pixels.
static const PlFontData* plFont = nullptr;

static TTF_Font* openFontAt(int size) {
    TTF_Font* f = plFont ? TTF_OpenFontRW(SDL_RWFromConstMem(plFont->address, plFont->size), 1, size) : nullptr;
    if (!f) f = TTF_OpenFont("romfs:/font.ttf", size);
    return f;
}

// straight-alpha "over" of a white text surface tinted c, ink centred on (cx, cy)
static void stampText(std::vector<uint32_t>& px, int S, TTF_Font* f, const char* str, uint32_t c, float cx, float cy,
                      bool inkCentre) {
    SDL_Surface* raw = TTF_RenderUTF8_Blended(f, str, SDL_Color{255, 255, 255, 255});
    if (!raw) return;
    SDL_Surface* t = SDL_ConvertSurfaceFormat(raw, SDL_PIXELFORMAT_ARGB8888, 0);
    SDL_FreeSurface(raw);
    if (!t) return;
    // the ink's box, from the pixels themselves
    int x0 = t->w, y0 = t->h, x1 = -1, y1 = -1;
    for (int y = 0; y < t->h; y++)
        for (int x = 0; x < t->w; x++)
            if ((((uint32_t*)((uint8_t*)t->pixels + y * t->pitch))[x] >> 24) > 8) {
                x0 = std::min(x0, x); x1 = std::max(x1, x);
                y0 = std::min(y0, y); y1 = std::max(y1, y);
            }
    if (x1 < 0 || !inkCentre) { x0 = 0; y0 = 0; x1 = t->w - 1; y1 = t->h - 1; }
    int ox = (int)lroundf(cx - (x0 + x1 + 1) / 2.f), oy = (int)lroundf(cy - (y0 + y1 + 1) / 2.f);
    for (int y = 0; y < t->h; y++)
        for (int x = 0; x < t->w; x++) {
            int dx = x + ox, dy = y + oy;
            if (dx < 0 || dy < 0 || dx >= S || dy >= S) continue;
            float a = (((uint32_t*)((uint8_t*)t->pixels + y * t->pitch))[x] >> 24) / 255.f;
            if (a <= 0) continue;
            uint32_t& d = px[dy * S + dx];
            float da = (d >> 24) / 255.f, oa = a + da * (1 - a);
            auto ch = [&](int sh) {
                float sv = ((c >> sh) & 0xFF), dv = ((d >> sh) & 0xFF);
                return (uint32_t)lroundf((sv * a + dv * da * (1 - a)) / std::max(oa, 1e-6f)) << sh;
            };
            d = (uint32_t)lroundf(oa * 255) << 24 | ch(16) | ch(8) | ch(0);
        }
    SDL_FreeSurface(t);
}

static void stampCircle(std::vector<uint32_t>& px, int S, float r, uint32_t c) {
    float m = S / 2.f;
    for (int y = 0; y < S; y++)
        for (int x = 0; x < S; x++) {
            float a = clampf(r - hypotf(x + .5f - m, y + .5f - m) + .5f, 0, 1);
            if (a <= 0) continue;
            uint32_t& d = px[y * S + x];
            float da = (d >> 24) / 255.f, oa = a + da * (1 - a);
            auto ch = [&](int sh) {
                float sv = ((c >> sh) & 0xFF), dv = ((d >> sh) & 0xFF);
                return (uint32_t)lroundf((sv * a + dv * da * (1 - a)) / oa) << sh;
            };
            d = (uint32_t)lroundf(oa * 255) << 24 | ch(16) | ch(8) | ch(0);
        }
}

static void writeArt(const std::string& name, const std::vector<uint32_t>& px, int S) {
    std::string path = std::string(APP_DIR "/menu/") + name + ".argb";
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) return;
    uint32_t hdr[2] = {(uint32_t)S, (uint32_t)S};
    fwrite(hdr, sizeof hdr, 1, f);
    fwrite(px.data(), 4, px.size(), f);
    fclose(f);
}

static void exportMenuArt() {
    const int S = 128;
    const float k = S / 2.f / 26;  // the logo's circle is 26 across its radius
    mkdirs(APP_DIR "/menu");
    std::string capPath = romfsPath("fonts/Montserrat-Black.otf");
    TTF_Font* cap = TTF_OpenFont(capPath.c_str(), (int)lroundf(24 * k));
    TTF_Font* btn = openFontAt((int)lroundf(fontSizes[F_S] * S / 2.f / GLYPH_R));
    for (int dark = 0; dark < 2; dark++) {
        const char* th = dark ? "dark" : "light";
        uint32_t violet = dark ? mix(col::brand, 0xFFFFFF, .12f) : col::brand;
        std::vector<uint32_t> px(S * S, 0);
        stampCircle(px, S, S / 2.f, violet);
        stampCircle(px, S, S / 2.f - 4 * k, mix(violet, 0x000000, .22f));
        stampCircle(px, S, S / 2.f - 6 * k, violet);
        if (cap) stampText(px, S, cap, "Ж", 0xFFFFFF, S / 2.f, S / 2.f, true);
        writeArt(std::string("logo-") + th, px, S);
        uint32_t glyph = dark ? 0xFFFFFF : 0x2D2D2D, glyphInk = dark ? 0x2D2D2D : 0xFFFFFF;
        for (const char* b : {"A", "B"}) {
            std::fill(px.begin(), px.end(), 0);
            stampCircle(px, S, S / 2.f, glyph);
            if (btn) stampText(px, S, btn, b, glyphInk, S / 2.f, S / 2.f, true);
            writeArt(std::string(b == std::string("A") ? "a-" : "b-") + th, px, S);
        }
    }
    if (cap) TTF_CloseFont(cap);
    if (btn) TTF_CloseFont(btn);
}

static bool openFonts() {
    static PlFontData pf;
    bool havePl = R_SUCCEEDED(plInitialize(PlServiceType_User)) &&
                  R_SUCCEEDED(plGetSharedFontByType(&pf, PlSharedFontType_Standard));
    if (havePl) plFont = &pf;
    for (int i = 0; i < F_COUNT; i++) {
        if (havePl) fonts[i] = TTF_OpenFontRW(SDL_RWFromConstMem(pf.address, pf.size), 1, fontSizes[i]);
        if (!fonts[i]) fonts[i] = TTF_OpenFont("romfs:/font.ttf", fontSizes[i]);
        if (!fonts[i]) fonts[i] = TTF_OpenFont(APP_DIR "/font.ttf", fontSizes[i]);
        if (!fonts[i]) return false;
        if (fontBold[i]) TTF_SetFontStyle(fonts[i], TTF_STYLE_BOLD);
    }
    return true;
}

int main(int argc, char** argv) {
#ifdef ZETON_PC
    const char* sd = getenv("ZETON_SDCARD");
    if (sd && chdir(sd) != 0) fprintf(stderr, "cannot chdir to %s\n", sd);
#endif
    romfsInit();
    psmInitialize();
    nifmInitialize(NifmServiceType_User);
#ifdef __SWITCH__
    socketInitializeDefault();
#endif
    curl_global_init(CURL_GLOBAL_DEFAULT);

    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
#ifndef ZETON_PC
    // a two-player game leaves the Joy-Con split
    for (int i = 0; i < 8; i++) hidSetNpadJoyAssignmentModeDual((HidNpadIdType)i);
    hidMergeSingleJoyAsDualJoy(HidNpadIdType_No1, HidNpadIdType_No2);
#endif
    PadState pad;
    padInitializeDefault(&pad);

    SDL_Init(SDL_INIT_VIDEO);
    TTF_Init();
    IMG_Init(IMG_INIT_PNG | IMG_INIT_JPG);
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "1");
#ifdef ZETON_PC
    int winW = W, winH = H;  // ZETON_WINDOW=WxH
    if (const char* ws = getenv("ZETON_WINDOW")) sscanf(ws, "%dx%d", &winW, &winH);
    SDL_Window* win = SDL_CreateWindow("Жeton (PC preview)", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, winW, winH,
                                       SDL_WINDOW_RESIZABLE);
#else
    SDL_Window* win = SDL_CreateWindow("Жeton", 0, 0, W, H, 0);
#endif
    R = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    SDL_SetRenderDrawBlendMode(R, SDL_BLENDMODE_BLEND);
    SDL_RenderSetLogicalSize(R, W, H);

    if (!openFonts()) {
        SDL_Quit();
        consoleInit(NULL);
        printf("zeton: could not load a font (pl service / romfs:/font.ttf).\nPress B to exit.\n");
        while (appletMainLoop()) {
            padUpdate(&pad);
            if (padGetButtonsDown(&pad) & HidNpadButton_B) break;
            consoleUpdate(NULL);
        }
        consoleExit(NULL);
        return 0;
    }
    exportMenuArt();

    {
        // old name, move settings over once
        struct stat st;
        if (stat(APP_DIR, &st) != 0 && stat("sdmc:/config/arkada", &st) == 0) rename("sdmc:/config/arkada", APP_DIR);
        remove(RETURN_FILE);  // stale if a game crashed
        if (argc > 0 && argv[0] && strstr(argv[0], ".nro")) selfPath = argv[0];
    }
    cfg.load();
    lang = langFromCode(cfg.language);
    {
        bool dark = cfg.theme == "dark";
        if (cfg.theme == "system") {
            ColorSetId cs = ColorSetId_Light;
            if (R_SUCCEEDED(setsysInitialize())) {
                setsysGetColorSetId(&cs);
                setsysExit();
            }
            dark = cs == ColorSetId_Dark;
        }
        applyTheme(dark);
    }
    cfg.scan();
    buildTabs();
    loadBoard();
    // back where the last game was started from
    bool back = false;
    if (FILE* f = fopen(LAST_FILE, "r")) {
        char a[512] = "", b[1024] = "";
        if (fgets(a, sizeof a, f) && fgets(b, sizeof b, f)) {
            std::string label = a, path = b;
            while (!label.empty() && (label.back() == '\n' || label.back() == '\r')) label.pop_back();
            while (!path.empty() && (path.back() == '\n' || path.back() == '\r')) path.pop_back();
            for (size_t i = 0; i < tabs.size(); i++) {
                if (tabs[i].label != label) continue;
                for (size_t k = 0; k < tabs[i].games.size(); k++)
                    if (tabs[i].games[k].path == path) { tabIdx = (int)i; tabs[i].sel = (int)k; back = true; }
            }
        }
        fclose(f);
        remove(LAST_FILE);  // only for coming back from a game
    }
    if (!back) boardHome();
    if (fileExists(ERROR_FILE)) {
        remove(ERROR_FILE);
        showToast(tr("The game could not be started"));
    }
    scraper::setKind(cfg.artKind);
    startScraper();

#ifdef ZETON_PC
    // ZETON_SETTINGS=<section>[r<row>|e<sys>|p|s] for screenshots
    if (const char* st = getenv("ZETON_SETTINGS")) {
        settingsOpen = true;
        settingsAnim = 1;
        setSec = std::max(0, std::min(SEC_COUNT - 1, atoi(st)));
        if (const char* e = strchr(st, 'e')) { setInContent = true; editSys = atoi(e + 1); setRow = 1; }
        if (const char* r = strchr(st, 'r')) { setInContent = true; setRow = atoi(r + 1); }
        if (strchr(st, 'p')) { setInContent = true; pickerStart(-1, "sdmc:/"); }
        if (strchr(st, 's')) syncPage = true;
    }
    // ZETON_SYNC=wait|find: start a save sync (find goes ahead on its own)
    if (const char* sy = getenv("ZETON_SYNC")) {
        if (!strcmp(sy, "wait")) savesync::host(false, cfg.syncStates);
        else savesync::find(false, cfg.syncStates);
    }
    // ZETON_ARRANGE=1: the arrange menu open on Favorites
    if (getenv("ZETON_ARRANGE") && onBoard()) { ensureBoard(tabs[tabIdx]); editStart(tabs[tabIdx]); }
#endif
    uint64_t heldSince = 0, lastRepeat = 0, hHeldSince = 0, hLastRepeat = 0;
    hidInitializeTouchScreen();
    uint32_t lastTicks = SDL_GetTicks();
    bool running = true;
    while (running && appletMainLoop()) {
        frameNo++;
        uint32_t now = SDL_GetTicks();
        dt = clampf((now - lastTicks) / 1000.f, 0.001f, 0.1f);
        lastTicks = now;
        padUpdate(&pad);
        uint64_t down = padGetButtonsDown(&pad);
        uint64_t held = padGetButtons(&pad);

        const uint64_t UP = HidNpadButton_AnyUp, DOWN = HidNpadButton_AnyDown;
        const uint64_t LEFT = HidNpadButton_AnyLeft, RIGHT = HidNpadButton_AnyRight;
        int move = 0, hmove = 0;
        if (down & (UP | DOWN)) { heldSince = now; lastRepeat = now; move = (down & UP) ? -1 : 1; }
        else if (held & (UP | DOWN)) {
            if (now - heldSince > 350 && now - lastRepeat > 90) { lastRepeat = now; move = (held & UP) ? -1 : 1; }
        }
        if (down & (LEFT | RIGHT)) { hHeldSince = now; hLastRepeat = now; hmove = (down & LEFT) ? -1 : 1; }
        else if (held & (LEFT | RIGHT)) {
            if (now - hHeldSince > 350 && now - hLastRepeat > 90) { hLastRepeat = now; hmove = (held & LEFT) ? -1 : 1; }
        }

#ifdef ZETON_PC
        if (getenv("ZETON_SYNC") && savesync::status().phase == savesync::PLANNED && savesync::status().finder) {
            static bool once = false;
            if (!once) { once = true; printf("[sync] plan get=%d put=%d conflicts=%d same=%d\n", savesync::status().get,
                                             savesync::status().put, savesync::status().conflicts, savesync::status().same); }
            savesync::confirm();
        }
        if (getenv("ZETON_SYNC")) {
            static int last = -1;
            auto ss = savesync::status();
            if (ss.phase != last) { last = ss.phase; printf("[sync] phase %d err %d peer %s get %d put %d\n", ss.phase, ss.error, ss.peer.c_str(), ss.get, ss.put); fflush(stdout); }
        }
#endif
        if (savesync::status().phase != savesync::IDLE) {
            syncInput(down);
        } else if (settingsOpen) {
            if (!settingsInput(down, move)) running = false;
        } else if (boardEdit) {
            Tab& t = tabs[tabIdx];
            boardTouch(t, now);
            if (boardEdit && editMoving && !(touch.on && touch.mode == 3)) {
                if (hmove) moveTo(t, boardNeighbor(editIdx, hmove, 0));
                else if (move) moveTo(t, boardNeighbor(editIdx, 0, move));
                if (down & (HidNpadButton_A | HidNpadButton_Plus)) editCommit(t);
                else if (down & HidNpadButton_B) {
                    editOrder = moveFrom;
                    applyOrder(t, editOrder);
                    editMoving = false;
                }
            } else if (boardEdit && !editMoving) {
                if (move) menuRow = (menuRow + move + 3) % 3;
                if (hmove && menuRow == 0) menuSize(t, hmove);
                if (down & (HidNpadButton_L | HidNpadButton_ZL)) menuSize(t, -1);
                if (down & (HidNpadButton_R | HidNpadButton_ZR)) menuSize(t, 1);
                if (down & HidNpadButton_A) menuPick(t);
                else if (down & HidNpadButton_Plus) editCommit(t);
                else if (down & HidNpadButton_B) editCancel(t);
            }
        } else {
        // + (or Y) on Favorites arranges the board; leaving is holding B
        if ((down & (HidNpadButton_Plus | HidNpadButton_Y)) && onBoard()) editStart(tabs[tabIdx]);
        // Y on a system list: the other way round, remembered
        else if ((down & HidNpadButton_Y) && !tabs.empty() && !isGrid(tabs[tabIdx])) {
            cfg.rowView = !cfg.rowView;
            cfg.save();
            lastTabIdx = -1;
            showToast(tr(cfg.rowView ? "Horizontal" : "Vertical"));
        }
        // B has to be pressed here, not held over from settings
        if (down & HidNpadButton_B) { exitHoldFrom = now; showToast(tr("Hold B to exit")); }
        if (exitHoldFrom && (held & HidNpadButton_B)) {
            exitHold = std::min(1.f, (now - exitHoldFrom) / (float)EXIT_HOLD_MS);
            if (exitHold >= 1) running = false;
        } else {
            exitHoldFrom = 0;
            exitHold = std::max(0.f, exitHold - 0.12f);
        }
        if (down & HidNpadButton_Minus) {
            settingsOpen = true;
            setInContent = false;
            editSys = -1;
            picking = false;
            syncPage = false;
            setRow = setScroll = 0;
        }

        if (!tabs.empty()) {
            Tab& t = tabs[tabIdx];
            int n = (int)t.games.size();
            if (isGrid(t) && n) {
                ensureBoard(t);
                int was = t.sel;
                down |= boardTouch(t, now);
                if (move) t.sel = boardNeighbor(t.sel, 0, move);
                if (hmove) t.sel = boardNeighbor(t.sel, hmove, 0);
                if (t.sel != was) boardShow(board[t.sel]);
            } else {
                // along the list one game at a time, across it five
                int along = cfg.rowView ? hmove : move, jump = cfg.rowView ? move : hmove;
                if (along && n) t.sel = cfg.rowView ? std::max(0, std::min(n - 1, t.sel + along)) : (t.sel + along + n) % n;
                if (jump > 0 && n) t.sel = std::min(n - 1, t.sel + 5);
                if (jump < 0 && n) t.sel = std::max(0, t.sel - 5);
            }
            if (tabs.size() > 1 && (down & (HidNpadButton_R | HidNpadButton_ZR))) {
                tabIdx = (tabIdx + 1) % tabs.size();
                tabSlide = 1;
                boardHome();
            }
            if (tabs.size() > 1 && (down & (HidNpadButton_L | HidNpadButton_ZL))) {
                tabIdx = (tabIdx + tabs.size() - 1) % tabs.size();
                tabSlide = -1;
                boardHome();
            }

            const Game* g = currentGame();
            if ((down & HidNpadButton_A) && g) {
                std::string label = tabs[tabIdx].label, path = g->path;
                if (launch(*g)) {
                    if (FILE* f = fopen(LAST_FILE, "w")) { fprintf(f, "%s\n%s\n", label.c_str(), path.c_str()); fclose(f); }
                    scraper::stop();
                    running = false;
                }
            }
            if ((down & HidNpadButton_X) && g) {
                std::string label = tabs[tabIdx].label;
                std::string path = g->path;
                cfg.toggleFavorite(path);
                showToast(tr(cfg.isFavorite(path) ? "Added to favorites" : "Removed from favorites"));
                int sel = tabs[tabIdx].sel;
                buildTabs(label);
                lastTabIdx = tabIdx;
                if (tabs[tabIdx].label == label)
                    tabs[tabIdx].sel = std::min(sel, std::max(0, (int)tabs[tabIdx].games.size() - 1));
            }
        }
        }

        if (frameNo % 120 == 1) {
            NifmInternetConnectionType ctype;
            uint32_t strength = 0;
            NifmInternetConnectionStatus cst;
            bool wireless = true;
            airplane = R_SUCCEEDED(nifmIsWirelessCommunicationEnabled(&wireless)) && !wireless;
            if (R_SUCCEEDED(nifmGetInternetConnectionStatus(&ctype, &strength, &cst))) {
                wifiWired = ctype == NifmInternetConnectionType_Ethernet;
                wifiBars = std::min<int>(3, (int)strength);
            } else {
                wifiWired = false;
                wifiBars = -1;
            }
            uint32_t pct;
            if (R_SUCCEEDED(psmGetBatteryChargePercentage(&pct))) batteryPct = (int)pct;
            PsmChargerType ct;
            if (R_SUCCEEDED(psmGetChargerType(&ct))) charging = ct != PsmChargerType_Unconnected;
        }

        drawFrame();
        gcText();
    }

    scraper::stop();
    savesync::cancel();
    curl_global_cleanup();
    for (auto& kv : arts) {
        if (kv.second.card) SDL_DestroyTexture(kv.second.card);
        if (kv.second.back) SDL_DestroyTexture(kv.second.back);
    }
    for (auto& kv : nineCache) SDL_DestroyTexture(kv.second.tex);
    for (auto& kv : circleCache) SDL_DestroyTexture(kv.second);
    for (auto& kv : ringCache) SDL_DestroyTexture(kv.second);
    for (auto& kv : iconCache) SDL_DestroyTexture(kv.second);
    for (LogoPart* p : {&logoCap, &logoRest})
        if (p->tex) SDL_DestroyTexture(p->tex);
    for (auto& kv : textCache) SDL_DestroyTexture(kv.second.tex);
    for (auto* f : fonts) if (f) TTF_CloseFont(f);
    // a romfs file still open after romfsExit crashes the exit, and with it starting a game
    for (auto* f : fallbackFonts) if (f) TTF_CloseFont(f);
    SDL_DestroyRenderer(R);
    SDL_DestroyWindow(win);
    IMG_Quit();
    TTF_Quit();
    SDL_Quit();
    plExit();
#ifdef __SWITCH__
    socketExit();
#endif
    nifmExit();
    psmExit();
    romfsExit();
    return 0;
}
