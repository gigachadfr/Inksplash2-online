// The game's sounds, by name: where each one is in the player's own files, and how to know it when it is played (hle_mods.cpp).
// Sound/Resource/*.bars hold the short ones (FWAV), Sound/Resource/Stream/*.bfstm the music and the ambiences; the add-on content has the
// same folders. All are DSP-ADPCM, one voice a channel. A voice starts at the first byte of its channel: the first 256 bytes tell which
// sound it is (checked on a whole match: 1918 voices of 1918).
// Made from the player's files in some seconds and kept in a text file: name, w|s, file, channels, rate, loop, loop start, end, then
// for each channel hash:size:place in the file:its 16 coefficients' place.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <unordered_map>
#include <vector>

struct SndChannel { uint64_t hash = 0; uint32_t size = 0, at = 0, coef = 0; };
struct SndInfo {
    std::string name, file;    // file: relative to a sound folder
    int root = 0;              // which one (sound_roots)
    bool stream = false, loop = false;
    uint32_t rate = 0, loop_start = 0, end = 0;   // in samples
    uint32_t blocks = 1, stride = 0;   // a stream's channel: blocks of 0x2000 bytes, one every `stride`
    std::vector<SndChannel> ch;
};
inline std::filesystem::path snd_path(const std::string& s) { return std::filesystem::u8path(s); }
inline std::string snd_u8(const std::filesystem::path& p) { const auto s = p.u8string(); return std::string((const char*)s.data(), s.size()); }   // (C++17 and 20)
inline uint64_t snd_hash(const uint8_t* p, size_t n) {
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < n && i < 256; i++) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}

class SoundIndex {
public:
    std::vector<SndInfo> all;                       // by name
    std::vector<std::string> roots;                 // the sound folders (.../Sound/Resource/)

    // romfs: the game's; aoc: the folder of the add-on contents (may be empty)
    static std::vector<std::string> sound_roots(const std::string& romfs, const std::string& aoc) {
        std::vector<std::string> r;
        std::error_code ec;
        const auto add = [&](const std::filesystem::path& p) { if (std::filesystem::is_directory(p, ec)) r.push_back(snd_u8(p) + "/"); };
        if (!romfs.empty()) add(snd_path(romfs) / "Sound" / "Resource");
        std::vector<std::filesystem::path> more;
        if (!aoc.empty())
            for (std::filesystem::directory_iterator d(snd_path(aoc), ec), e; !ec && d != e; d.increment(ec)) more.push_back(d->path() / "romfs" / "Sound" / "Resource");
        std::sort(more.begin(), more.end());
        for (auto& p : more) add(p);
        return r;
    }
    int find(const std::string& name) const {
        auto it = std::lower_bound(all.begin(), all.end(), name, [](const SndInfo& a, const std::string& b) { return a.name < b; });
        return it != all.end() && it->name == name ? (int)(it - all.begin()) : -1;
    }
    // The sounds whose channel starts like this one (several when the game has the same recording under several names)
    struct Hit { int sound, ch; uint32_t size; };
    const std::vector<Hit>* which(const uint8_t* p, size_t size) const {
        auto it = by_hash.find(snd_hash(p, size));
        return it == by_hash.end() ? nullptr : &it->second;
    }

    // From the kept file, or made again when the folders are not the ones it was made from.
    bool open(const std::string& cache, const std::vector<std::string>& folders) {
        roots = folders;
        if (roots.empty()) return false;
        const std::string head = stamp();
        if (load(cache, head)) return true;
        make();
        if (all.empty()) return false;
        save(cache, head);
        return true;
    }

private:
    std::unordered_map<uint64_t, std::vector<Hit>> by_hash;

    std::string stamp() const {   // how many files there are: enough to see an add-on content that came later
        std::string s = "inksplash2 sounds 1";
        for (auto& r : roots) {
            std::error_code ec;
            int n = 0;
            for (const char* sub : {"", "Stream"}) for (std::filesystem::directory_iterator d(snd_path(r + sub), ec), e; !ec && d != e; d.increment(ec)) n++;
            s += " " + std::to_string(n);
        }
        return s;
    }
    struct File {   // reads small pieces
        std::ifstream f; uint64_t size = 0;
        explicit File(const std::string& p) : f(snd_path(p), std::ios::binary) { if (f) { f.seekg(0, std::ios::end); size = (uint64_t)f.tellg(); } }
        std::vector<uint8_t> get(uint64_t at, size_t n) {
            std::vector<uint8_t> b(at < size ? (size_t)std::min<uint64_t>(n, size - at) : 0);
            if (!b.empty()) { f.clear(); f.seekg((std::streamoff)at); f.read((char*)b.data(), (std::streamsize)b.size()); if ((size_t)f.gcount() != b.size()) b.clear(); }
            return b;
        }
    };
    static uint32_t u32(const std::vector<uint8_t>& b, uint64_t o) { uint32_t v = 0; if (o + 4 <= b.size()) memcpy(&v, &b[(size_t)o], 4); return v; }
    static uint16_t u16(const std::vector<uint8_t>& b, uint64_t o) { uint16_t v = 0; if (o + 2 <= b.size()) memcpy(&v, &b[(size_t)o], 2); return v; }
    static uint32_t bytes_of(uint32_t samples) { return (samples + 13) / 14 * 8; }

    void make() {
        all.clear();
        for (int r = 0; r < (int)roots.size(); r++) {
            std::vector<std::string> bars, streams;
            std::error_code ec;
            for (std::filesystem::directory_iterator d(snd_path(roots[(size_t)r]), ec), e; !ec && d != e; d.increment(ec)) if (d->path().extension() == ".bars") bars.push_back(snd_u8(d->path().filename()));
            for (std::filesystem::directory_iterator d(snd_path(roots[(size_t)r] + "Stream"), ec), e; !ec && d != e; d.increment(ec)) if (d->path().extension() == ".bfstm") streams.push_back(snd_u8(d->path().filename()));
            std::sort(bars.begin(), bars.end());
            std::sort(streams.begin(), streams.end());
            for (auto& f : bars) from_bars(r, f);
            for (auto& f : streams) from_stream(r, f);
        }
        finish();
    }
    void from_bars(int root, const std::string& file) {
        File f(roots[(size_t)root] + file);
        const auto h = f.get(0, 16);
        if (h.size() < 16 || memcmp(h.data(), "BARS", 4)) return;
        const uint32_t n = u32(h, 12);
        if (n > 20000) return;
        const auto t = f.get(16 + 4 * (uint64_t)n, 8 * (size_t)n);
        for (uint32_t i = 0; i < n; i++) {
            const int32_t meta = (int32_t)u32(t, 8 * i), wave = (int32_t)u32(t, 8 * i + 4);
            if (meta <= 0 || wave <= 0) continue;
            const auto a = f.get((uint64_t)meta, 28);
            if (a.size() < 28 || memcmp(a.data(), "AMTA", 4)) continue;
            const auto s = f.get((uint64_t)meta + u32(a, 24) + 8, 128);
            SndInfo x;
            for (uint8_t c : s) { if (!c) break; x.name += (char)c; }
            const auto w = f.get((uint64_t)wave, 1024);
            if (x.name.empty() || w.size() < 64 || memcmp(w.data(), "FWAV", 4)) continue;   // (FSTP: the start of a stream, found in Stream/)
            uint32_t info = 0, data = 0;
            for (uint32_t k = 0; k < u16(w, 16) && k < 8; k++) (u16(w, 20 + 12 * k) == 0x7000 ? info : data) = u32(w, 24 + 12 * k);
            const uint32_t nch = u32(w, info + 0x1c);
            if (!info || !data || w.size() <= info + 0x20 || w[info + 8] != 2 || !nch || nch > 2) continue;
            x.root = root; x.file = file; x.loop = w[info + 9] != 0;
            x.rate = u32(w, info + 12); x.loop_start = u32(w, info + 16); x.end = u32(w, info + 20);
            for (uint32_t c = 0; c < nch; c++) {
                const uint32_t ci = info + 0x1c + u32(w, info + 0x20 + 8 * c + 4);
                SndChannel k;
                k.size = bytes_of(x.end);
                k.at = (uint32_t)wave + data + 8 + u32(w, ci + 4);
                k.coef = (uint32_t)wave + ci + u32(w, ci + 12);
                const auto d = f.get(k.at, std::min<uint32_t>(k.size, 256));
                k.hash = snd_hash(d.data(), d.size());
                x.ch.push_back(k);
            }
            all.push_back(std::move(x));
        }
    }
    void from_stream(int root, const std::string& file) {
        File f(roots[(size_t)root] + "Stream/" + file);
        const auto w = f.get(0, 4096);
        if (w.size() < 256 || memcmp(w.data(), "FSTM", 4)) return;
        uint32_t info = 0, data = 0;
        for (uint32_t k = 0; k < u16(w, 16) && k < 8; k++) { const uint32_t id = u16(w, 20 + 12 * k), o = u32(w, 24 + 12 * k); if (id == 0x4000) info = o; if (id == 0x4002) data = o; }
        if (!info || !data) return;
        const uint32_t b = info + 8, s = b + u32(w, b + 4), chs = b + u32(w, b + 20);   // three references: the stream, its tracks, its channels
        SndInfo x;
        x.name = file.substr(0, file.size() - 6);
        x.file = "Stream/" + file; x.root = root; x.stream = true;
        if (s + 0x24 > w.size() || w[s] != 2) return;
        x.loop = w[s + 1] != 0;
        const uint32_t nch = w[s + 2];
        x.rate = u32(w, s + 4); x.loop_start = u32(w, s + 8); x.end = u32(w, s + 12); x.blocks = u32(w, s + 16);
        const uint32_t block = u32(w, s + 20);
        if (!nch || nch > 16 || block != 0x2000) return;
        x.stride = block * nch;
        for (uint32_t c = 0; c < nch; c++) {
            SndChannel k;
            k.size = std::min<uint32_t>(bytes_of(x.end), block);
            const uint32_t one = x.blocks == 1 ? u32(w, s + 40) : block;   // (a single block: as long as the last one)
            k.at = data + 0x20 + c * one;
            const uint32_t ci = chs + u32(w, chs + 4 + 8 * c + 4);         // a channel: a reference to its codec's numbers
            k.coef = ci + u32(w, ci + 4);
            const auto d = f.get(k.at, std::min<uint32_t>(k.size, 256));
            k.hash = snd_hash(d.data(), d.size());
            x.ch.push_back(k);
        }
        all.push_back(std::move(x));
    }
    void finish() {
        std::stable_sort(all.begin(), all.end(), [](const SndInfo& a, const SndInfo& b) { return a.name < b.name; });
        std::vector<SndInfo> once;   // (the same sound is in several archives; add-on content may have another one under a known name)
        for (auto& x : all) {
            bool known = false;
            for (size_t i = once.size(); i-- > 0 && once[i].name == x.name;) known = known || once[i].ch[0].hash == x.ch[0].hash;
            if (!known) once.push_back(std::move(x));
        }
        all.swap(once);
        by_hash.clear();
        for (int i = 0; i < (int)all.size(); i++) for (int c = 0; c < (int)all[(size_t)i].ch.size(); c++) by_hash[all[(size_t)i].ch[(size_t)c].hash].push_back({i, c, all[(size_t)i].ch[(size_t)c].size});
    }
    void save(const std::string& path, const std::string& head) const {
        std::string o = head + "\n";
        char b[256];
        for (auto& x : all) {
            snprintf(b, sizeof b, "\t%c%d\t", x.stream ? 's' : 'w', x.root);
            o += x.name + b + x.file;
            snprintf(b, sizeof b, "\t%u\t%d\t%u\t%u\t%u\t%u", x.rate, (int)x.loop, x.loop_start, x.end, x.blocks, x.stride);
            o += b;
            for (auto& c : x.ch) { snprintf(b, sizeof b, "\t%016llx:%u:%u:%u", (unsigned long long)c.hash, c.size, c.at, c.coef); o += b; }
            o += "\n";
        }
        std::error_code ec;
        std::filesystem::create_directories(snd_path(path).parent_path(), ec);
        const std::string t = path + ".new";
        { std::ofstream f(snd_path(t), std::ios::binary); f << o; if (!f) return; }
        std::filesystem::rename(snd_path(t), snd_path(path), ec);
    }
    bool load(const std::string& path, const std::string& head) {
        std::ifstream f(snd_path(path), std::ios::binary);
        std::string l;
        if (!f || !std::getline(f, l) || l != head) return false;
        all.clear();
        while (std::getline(f, l)) {
            std::vector<std::string> p;
            for (size_t a = 0, b; a <= l.size(); a = b + 1) { b = std::min(l.find('\t', a), l.size()); p.push_back(l.substr(a, b - a)); }
            if (p.size() < 10 || p[1].size() < 2) { all.clear(); return false; }
            SndInfo x;
            x.name = p[0]; x.stream = p[1][0] == 's'; x.root = atoi(p[1].c_str() + 1); x.file = p[2];
            const auto n = [&](size_t i) { return (uint32_t)strtoul(p[i].c_str(), nullptr, 10); };
            x.rate = n(3); x.loop = n(4) != 0; x.loop_start = n(5); x.end = n(6); x.blocks = n(7); x.stride = n(8);
            for (size_t i = 9; i < p.size(); i++) {
                SndChannel c; unsigned long long h = 0;
                if (sscanf(p[i].c_str(), "%llx:%u:%u:%u", &h, &c.size, &c.at, &c.coef) != 4) { all.clear(); return false; }
                c.hash = h; x.ch.push_back(c);
            }
            if (x.root < 0 || x.root >= (int)roots.size()) { all.clear(); return false; }
            all.push_back(std::move(x));
        }
        finish();
        return !all.empty();
    }
};

// One of the game's sounds as 16-bit samples, two channels at most, interleaved (the launcher lets the player hear it).
inline std::vector<int16_t> snd_decode(const SoundIndex& ix, const SndInfo& s, int* channels) {
    const int nch = std::min<int>(2, (int)s.ch.size());
    *channels = nch;
    std::vector<int16_t> out;
    std::ifstream f(snd_path(ix.roots[(size_t)s.root] + s.file), std::ios::binary);
    if (!f || !nch || s.end > 48000u * 60 * 20) return out;
    out.resize((size_t)s.end * nch);
    for (int c = 0; c < nch; c++) {
        int16_t coef[16];
        f.clear(); f.seekg(s.ch[(size_t)c].coef); f.read((char*)coef, 32);
        std::vector<uint8_t> d((s.end + 13) / 14 * 8);
        if (!s.stream || s.blocks <= 1) { f.seekg(s.ch[(size_t)c].at); f.read((char*)d.data(), (std::streamsize)d.size()); }
        else for (uint32_t b = 0; b < s.blocks; b++) {   // (the last block of each channel is shorter, and they follow each other: padded to 32 bytes)
            const size_t from = (size_t)b * 0x2000, n = std::min<size_t>(0x2000, d.size() - std::min(d.size(), from)), pad = (n + 31) / 32 * 32;
            f.clear();
            f.seekg((std::streamoff)s.ch[0].at + (std::streamoff)b * s.stride + (std::streamoff)(b + 1 < s.blocks ? 0x2000 : pad) * c);
            f.read((char*)d.data() + from, (std::streamsize)n);
        }
        int h1 = 0, h2 = 0;
        for (uint32_t i = 0; i < s.end; i++) {
            const uint8_t* fr = &d[i / 14 * 8];
            const int k = (int)(i % 14), p = (fr[0] >> 4) & 7;
            int nib = k & 1 ? fr[1 + k / 2] & 15 : fr[1 + k / 2] >> 4;
            if (nib > 7) nib -= 16;
            int v = (((nib * (1 << (fr[0] & 15))) << 11) + 1024 + coef[p * 2] * h1 + coef[p * 2 + 1] * h2) >> 11;
            v = v < -32768 ? -32768 : v > 32767 ? 32767 : v;
            h2 = h1; h1 = v;
            out[(size_t)i * nch + c] = (int16_t)v;
        }
    }
    return out;
}
