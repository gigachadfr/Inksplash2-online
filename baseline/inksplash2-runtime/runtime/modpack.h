// The player's mods (sounds only for now), read by the game (hle_mods.cpp) and by the launcher (page_mods.cpp).
// A mod is one file, ID.inkmod: a zip whose files are stored as they are (nothing to unpack): mod.json, icon.png (or .jpg) and the sounds
// (qoa.h). mod.json: {"format":1,"kind":"audio","id":"16 hex digits","name","author","version","description","sounds":[{"name":"STRM_Lobby",
// "file":"sounds/0.qoa","gain":1,"loop_start":0,"loop_end":0}]}; name: the game's own name of the sound (sound_index.h).
// The mods are in one folder with mods.txt: "on" or "off" (all of them), then a line "1 ID" or "0 ID" for each, the first one wins when two
// change the same sound. The game reads it again when it changes: a mod goes on or off at once, in the middle of a song.
#pragma once
#include "json_lite.h"
#include "qoa.h"
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

inline std::string path_u8(const std::filesystem::path& p) { const auto s = p.u8string(); return std::string((const char*)s.data(), s.size()); }   // (C++17 and 20)

struct ModSound {
    std::string name;
    size_t at = 0, size = 0;                    // its QOA in the file
    float gain = 1;
    uint32_t loop_start = 0, loop_end = 0;      // in samples (0, 0: all of it)
};
struct ModPack {
    enum { kMaxFile = 64 << 20, kMaxSounds = 400 };
    std::string id, name, author, version, about, path;
    size_t icon_at = 0, icon_size = 0;
    std::vector<ModSound> sounds;
    std::string error;                          // why it is refused

    static bool id_ok(const std::string& s) {
        if (s.size() != 16) return false;
        for (char c : s) if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
        return true;
    }
    static std::string clean(const std::string& s, size_t most, bool lines) {   // what is shown: no control characters, not endless
        std::string o;
        for (unsigned char c : s) if (c >= 0x20 && c != 0x7f) o += (char)c; else if (c == '\n' && lines) o += '\n';
        if (o.size() > most) { o.resize(most); while (!o.empty() && ((unsigned char)o.back() & 0xc0) == 0x80) o.pop_back(); if (!o.empty() && (unsigned char)o.back() >= 0xc0) o.pop_back(); }
        return o;
    }
    // d: the whole file. Everything is checked against its size: it may come from anybody.
    bool read(const uint8_t* d, size_t n) {
        const auto no = [&](const char* why) { error = why; return false; };
        const auto r16 = [&](size_t o) { return (uint32_t)(d[o] | d[o + 1] << 8); };
        const auto r32 = [&](size_t o) { return r16(o) | r16(o + 2) << 16; };
        if (n < 22 || n > kMaxFile) return no("size");
        size_t end = n - 22;
        while (r32(end) != 0x06054b50) if (!end-- || n - end > 22 + 1024) return no("not a mod");
        struct Item { std::string name; size_t at, size; };
        std::vector<Item> items;
        size_t p = r32(end + 16);
        for (uint32_t k = r16(end + 10); k; k--) {
            if (p + 46 > end || r32(p) != 0x02014b50 || items.size() > kMaxSounds + 8) return no("damaged");
            const uint32_t how = r16(p + 10), packed = r32(p + 20), size = r32(p + 24), nl = r16(p + 28), xl = r16(p + 30), cl = r16(p + 32), at = r32(p + 42);
            if (p + 46 + nl + xl + cl > end || how != 0 || packed != size) return no("packed");
            if ((size_t)at + 30 > n || r32(at) != 0x04034b50) return no("damaged");
            const size_t from = (size_t)at + 30 + r16(at + 26) + r16(at + 28);
            if (from > n || size > n - from) return no("damaged");
            items.push_back({std::string((const char*)d + p + 46, nl), from, size});
            p += 46 + nl + xl + cl;
        }
        const auto get = [&](const std::string& f) -> const Item* { for (auto& i : items) if (i.name == f) return &i; return nullptr; };
        const Item* m = get("mod.json");
        if (!m || m->size > 256 << 10) return no("no mod.json");
        const Json j = Json::parse(std::string((const char*)d + m->at, m->size));
        if (j["format"].i() != 1 || j["kind"].str != "audio") return no("newer");
        id = j["id"].str;
        name = clean(j["name"].str, 60, false); author = clean(j["author"].str, 40, false); version = clean(j["version"].str, 16, false); about = clean(j["description"].str, 2000, true);
        if (!id_ok(id) || name.empty()) return no("mod.json");
        for (const char* f : {"icon.png", "icon.jpg"}) if (const Item* i = get(f)) if (i->size <= 1 << 20) { icon_at = i->at; icon_size = i->size; break; }
        for (auto& s : j["sounds"].arr) {
            const Item* i = get(s["file"].str);
            ModSound x;
            x.name = s["name"].str;
            qoa::Reader r;
            if (!i || x.name.empty() || x.name.size() > 100 || !r.open(d + i->at, i->size)) return no("sound");
            x.at = i->at; x.size = i->size;
            const double g = s["gain"].kind == Json::Num ? s["gain"].num : 1;
            x.gain = (float)(g >= 0 && g <= 4 ? g : 1);
            x.loop_start = (uint32_t)std::clamp<long long>(s["loop_start"].i(), 0, r.samples - 1);
            x.loop_end = (uint32_t)std::clamp<long long>(s["loop_end"].i(), 0, r.samples);
            if (x.loop_end < x.loop_start + 32) x.loop_start = 0, x.loop_end = r.samples;
            sounds.push_back(x);
            if (sounds.size() > kMaxSounds) return no("too many sounds");
        }
        if (sounds.empty()) return no("no sound");
        error.clear();
        return true;
    }
    static std::vector<uint8_t> load(const std::string& path) {
        std::vector<uint8_t> b;
        std::ifstream f(std::filesystem::u8path(path), std::ios::binary | std::ios::ate);
        const auto n = f ? (long long)f.tellg() : 0;
        if (n <= 0 || n > kMaxFile) return b;
        b.resize((size_t)n);
        f.seekg(0); f.read((char*)b.data(), n);
        if (f.gcount() != n) b.clear();
        return b;
    }
    bool open(const std::string& file) { path = file; const auto b = load(file); return read(b.data(), b.size()); }

    // The file for these pieces ("mod.json" first)
    static std::vector<uint8_t> write(const std::vector<std::pair<std::string, std::vector<uint8_t>>>& files) {
        static const std::vector<uint32_t> crc = [] { std::vector<uint32_t> t(256); for (uint32_t i = 0; i < 256; i++) { uint32_t c = i; for (int k = 0; k < 8; k++) c = c & 1 ? 0xedb88320u ^ c >> 1 : c >> 1; t[i] = c; } return t; }();
        std::vector<uint8_t> o, dir;
        const auto p16 = [](std::vector<uint8_t>& b, uint32_t v) { b.push_back((uint8_t)v); b.push_back((uint8_t)(v >> 8)); };
        const auto p32 = [&](std::vector<uint8_t>& b, uint32_t v) { p16(b, v); p16(b, v >> 16); };
        for (auto& file : files) {
            const auto& name = file.first;
            const auto& d = file.second;
            uint32_t c = ~0u;
            for (uint8_t x : d) c = crc[(c ^ x) & 255] ^ c >> 8;
            c = ~c;
            const uint32_t at = (uint32_t)o.size(), n = (uint32_t)d.size();
            const auto common = [&](std::vector<uint8_t>& b) { p16(b, 20); p16(b, 0x800); p16(b, 0); p16(b, 0); p16(b, 0x21); p32(b, c); p32(b, n); p32(b, n); p16(b, (uint32_t)name.size()); p16(b, 0); };
            p32(o, 0x04034b50); common(o); o.insert(o.end(), name.begin(), name.end()); o.insert(o.end(), d.begin(), d.end());
            p32(dir, 0x02014b50); p16(dir, 20); common(dir); p16(dir, 0); p16(dir, 0); p16(dir, 0); p32(dir, 0); p32(dir, at); dir.insert(dir.end(), name.begin(), name.end());
        }
        const uint32_t at = (uint32_t)o.size(), n = (uint32_t)dir.size(), k = (uint32_t)files.size();
        o.insert(o.end(), dir.begin(), dir.end());
        p32(o, 0x06054b50); p16(o, 0); p16(o, 0); p16(o, k); p16(o, k); p32(o, n); p32(o, at); p16(o, 0);
        return o;
    }
};

struct ModList {
    bool on = true;                                    // all of them
    struct Item { std::string id; bool on; };
    std::vector<Item> mods;                            // the first one wins

    static std::string file(const std::string& dir, const std::string& id) { return dir + "/" + id + ".inkmod"; }
    // mods.txt, and what is in the folder: a file it does not name comes last, off
    void load(const std::string& dir) {
        on = true; mods.clear();
        std::vector<std::string> there;
        std::error_code ec;
        for (std::filesystem::directory_iterator d(std::filesystem::u8path(dir), ec), e; !ec && d != e; d.increment(ec))
            if (d->path().extension() == ".inkmod" && ModPack::id_ok(path_u8(d->path().stem()))) there.push_back(path_u8(d->path().stem()));
        std::sort(there.begin(), there.end());
        std::ifstream f(std::filesystem::u8path(dir + "/mods.txt"));
        std::string l;
        while (std::getline(f, l)) {
            while (!l.empty() && (l.back() == '\r' || l.back() == ' ')) l.pop_back();
            if (l == "off") on = false;
            if (l.size() != 18 || l[1] != ' ') continue;
            auto it = std::find(there.begin(), there.end(), l.substr(2));
            if (it == there.end()) continue;           // (taken away)
            mods.push_back({*it, l[0] == '1'});
            there.erase(it);
        }
        for (auto& id : there) mods.push_back({id, false});
    }
    bool save(const std::string& dir) const {
        std::error_code ec;
        const auto p = std::filesystem::u8path(dir + "/mods.txt"), t = std::filesystem::u8path(dir + "/mods.txt.new");
        std::filesystem::create_directories(p.parent_path(), ec);
        { std::ofstream f(t); f << (on ? "on\n" : "off\n"); for (auto& m : mods) f << (m.on ? "1 " : "0 ") << m.id << "\n"; f.close(); if (!f) return false; }
        std::filesystem::rename(t, p, ec);
        return !ec;
    }
};
