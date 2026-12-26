// Controllers: which button does what. Shared by the game (hle_hid.cpp, after the pads are read) and the launcher (its
// Controls page). INKSPLASH_PAD_KEYS holds what the player changed: "shoot=r sub=zr,l3 special=" (an action left out keeps
// its default button, an empty one has none), and sticks=swap (movement on the right stick, aim on the left one).
// The buttons are the Switch's, by position: a = right face button, b = bottom, x = top, y = left.
#pragma once
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

struct PadButton { const char* id; uint64_t bit; };   // bit: nn::hid
static const PadButton kPadButtons[] = {
    {"a", 1u << 0}, {"b", 1u << 1}, {"x", 1u << 2}, {"y", 1u << 3}, {"ls", 1u << 4}, {"rs", 1u << 5}, {"l", 1u << 6}, {"r", 1u << 7},
    {"zl", 1u << 8}, {"zr", 1u << 9}, {"plus", 1u << 10}, {"minus", 1u << 11}, {"left", 1u << 12}, {"up", 1u << 13}, {"right", 1u << 14}, {"down", 1u << 15},
};
static const int kPadButtonCount = (int)(sizeof kPadButtons / sizeof *kPadButtons);
struct PadAction { const char* id; uint64_t button; const char* def; };   // button: what the game receives
static const PadAction kPadActions[] = {
    {"shoot", 1u << 9, "zr"}, {"sub", 1u << 7, "r"}, {"special", 1u << 5, "rs"}, {"squid", 1u << 8, "zl"}, {"jump", 1u << 1, "b"},
    {"camera", 1u << 3, "y"}, {"map", 1u << 2, "x"}, {"confirm", 1u << 0, "a"}, {"l", 1u << 6, "l"}, {"ls", 1u << 4, "ls"},
    {"plus", 1u << 10, "plus"}, {"minus", 1u << 11, "minus"},
    {"dup", 1u << 13, "up"}, {"ddown", 1u << 15, "down"}, {"dleft", 1u << 12, "left"}, {"dright", 1u << 14, "right"},
};
static const int kPadActionCount = (int)(sizeof kPadActions / sizeof *kPadActions);
static const int kPadSlots = 2;   // buttons per action

struct PadBindings {
    std::vector<std::vector<int>> on;   // per action, in the order of kPadActions: indices in kPadButtons
    bool swap_sticks = false;
};
static inline int pad_button_index(const char* p, size_t n) {
    for (int i = 0; i < kPadButtonCount; i++)
        if (strlen(kPadButtons[i].id) == n && !memcmp(kPadButtons[i].id, p, n)) return i;
    return -1;
}
static inline std::vector<int> pad_parse_list(const char* p, const char* end) {
    std::vector<int> v;
    while (p < end) {
        const char* e = p;
        while (e < end && *e != ',') e++;
        int b = pad_button_index(p, (size_t)(e - p));
        if (b >= 0 && (int)v.size() < kPadSlots) v.push_back(b);
        p = e + 1;
    }
    return v;
}
static inline std::string pad_list(const std::vector<int>& v) {
    std::string s;
    for (int b : v) s += (s.empty() ? "" : ",") + std::string(kPadButtons[b].id);
    return s;
}
static inline PadBindings pad_bindings(const char* changed) {
    PadBindings r;
    for (auto& a : kPadActions) r.on.push_back(pad_parse_list(a.def, a.def + strlen(a.def)));
    for (const char* p = changed ? changed : ""; *p;) {
        while (*p == ' ') p++;
        const char* end = p;
        while (*end && *end != ' ') end++;
        const char* eq = (const char*)memchr(p, '=', (size_t)(end - p));
        if (eq) {
            size_t n = (size_t)(eq - p);
            if (n == 6 && !memcmp(p, "sticks", 6)) r.swap_sticks = end - eq == 5 && !memcmp(eq + 1, "swap", 4);
            for (int i = 0; i < kPadActionCount; i++)
                if (strlen(kPadActions[i].id) == n && !memcmp(kPadActions[i].id, p, n)) r.on[(size_t)i] = pad_parse_list(eq + 1, end);
        }
        p = end;
    }
    return r;
}
// INKSPLASH_PAD_KEYS for these buttons: only what differs from the defaults
static inline std::string pad_changed(const PadBindings& b) {
    std::string s;
    for (int i = 0; i < kPadActionCount; i++)
        if (pad_list(b.on[(size_t)i]) != kPadActions[i].def) s += (s.empty() ? "" : " ") + std::string(kPadActions[i].id) + "=" + pad_list(b.on[(size_t)i]);
    if (b.swap_sticks) s += std::string(s.empty() ? "" : " ") + "sticks=swap";
    return s;
}
// what the game receives for the buttons held on the pad. Both sticks pressed (the Graphics menu) always get through.
static inline uint64_t pad_remap(const PadBindings& b, uint64_t held) {
    uint64_t out = 0;
    for (int i = 0; i < kPadActionCount; i++)
        for (int k : b.on[(size_t)i])
            if (held & kPadButtons[k].bit) out |= kPadActions[i].button;
    const uint64_t both = (1u << 4) | (1u << 5);
    if ((held & both) == both) out |= both;
    return out;
}
