// Keyboard / mouse play: the actions, the game button of each and its default keys. Shared by the game (hle_kbm.inc) and the
// launcher (its "Keys" page). INKSPLASH_KEYS holds the actions the player changed: "shoot=m1 jump=44,42 special=" (an
// action left out keeps its default, an empty one has no key). A key is a USB HID usage (= SDL scancode: a physical position,
// W A S D = Z Q S D on a French keyboard); m1 left, m2 middle, m3 right, m4 / m5 side buttons, m6 / m7 wheel up / down.
#pragma once
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

struct KbmAction { const char* id; uint64_t button; const char* def; };   // button: nn::hid bits, 0 = handled apart
static const KbmAction kKbmActions[] = {
    {"up", 0, "26"}, {"down", 0, "22"}, {"left", 0, "4"}, {"right", 0, "7"},   // left stick
    {"walk", 0, "224"},                    // half speed while held
    {"shoot", 1u << 9, "m1"},              // ZR
    {"sub", 1u << 7, "m3,9"},              // R
    {"special", 1u << 5, "m2,20"},         // right stick click
    {"squid", 1u << 8, "225"},             // ZL
    {"jump", 1u << 1, "44,42"},            // B (back in menus)
    {"camera", 1u << 3, "21"},             // Y
    {"map", 1u << 2, "43,27"},             // X
    {"confirm", 1u << 0, "8,40"},          // A
    {"l", 1u << 6, "6"},                   // L
    {"plus", 1u << 10, "41"}, {"minus", 1u << 11, "23"},
    {"dup", 1u << 13, "82"}, {"ddown", 1u << 15, "81"}, {"dleft", 1u << 12, "80"}, {"dright", 1u << 14, "79"},
    {"free", 0, "65"},                     // the mouse becomes the touch screen, and back
    {"chat", 0, "28"},                     // opens the text chat (hle_chat.cpp; also without keyboard / mouse play)
};
static const int kKbmActionCount = (int)(sizeof kKbmActions / sizeof *kKbmActions);
static const int kKbmSlots = 2;            // keys per action
static const int kKbmMouse = 512;          // code of mouse button b: kKbmMouse + b
static const int kKbmMouseMax = 7;

// The window's and the runtime's own keys: F2, F3, F9, F10 (free since the menu is on Shift+Tab), F11.
static inline bool kbm_reserved(int code) { return code == 59 || code == 60 || code == 66 || code == 67 || code == 68; }
static inline bool kbm_valid(int code) { return (code > 3 && code < 256 && !kbm_reserved(code)) || (code > kKbmMouse && code <= kKbmMouse + kKbmMouseMax); }

static inline std::vector<int> kbm_parse_list(const char* p, const char* end) {
    std::vector<int> v;
    while (p < end) {
        const char* e = p;
        while (e < end && *e != ',') e++;
        int code = e == p ? 0 : *p == 'm' ? kKbmMouse + atoi(p + 1) : atoi(p);
        if (kbm_valid(code) && (int)v.size() < kKbmSlots) v.push_back(code);
        p = e + 1;
    }
    return v;
}
static inline std::string kbm_list(const std::vector<int>& v) {
    std::string s;
    for (int c : v) s += (s.empty() ? "" : ",") + (c > kKbmMouse ? "m" + std::to_string(c - kKbmMouse) : std::to_string(c));
    return s;
}
// one list of keys per action, in the order of kKbmActions
static inline std::vector<std::vector<int>> kbm_bindings(const char* changed) {
    std::vector<std::vector<int>> all;
    for (auto& a : kKbmActions) all.push_back(kbm_parse_list(a.def, a.def + strlen(a.def)));
    for (const char* p = changed ? changed : ""; *p;) {
        while (*p == ' ') p++;
        const char* end = p;
        while (*end && *end != ' ') end++;
        const char* eq = (const char*)memchr(p, '=', (size_t)(end - p));
        if (eq)
            for (int i = 0; i < kKbmActionCount; i++)
                if (strlen(kKbmActions[i].id) == (size_t)(eq - p) && !memcmp(kKbmActions[i].id, p, (size_t)(eq - p))) all[(size_t)i] = kbm_parse_list(eq + 1, end);
        p = end;
    }
    return all;
}
// INKSPLASH_KEYS for these keys: only what differs from the defaults
static inline std::string kbm_changed(const std::vector<std::vector<int>>& all) {
    std::string s;
    for (int i = 0; i < kKbmActionCount; i++)
        if (kbm_list(all[(size_t)i]) != kKbmActions[i].def) s += (s.empty() ? "" : " ") + std::string(kKbmActions[i].id) + "=" + kbm_list(all[(size_t)i]);
    return s;
}
