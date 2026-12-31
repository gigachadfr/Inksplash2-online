// The player's mods without their page (modlib.h).
#include "modlib.h"
#include "shell.h"
#include "stb_image.h"
#include "stb_image_write.h"

#include <opus_multistream.h>

#include <algorithm>
#include <cmath>
#include <random>
#include <thread>

#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wall"
#pragma GCC diagnostic ignored "-Wextra"
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#define DR_WAV_IMPLEMENTATION
#define DR_WAV_NO_STDIO
#include "dr_wav.h"
#define DR_MP3_IMPLEMENTATION
#define DR_MP3_NO_STDIO
#include "dr_mp3.h"
#define DR_FLAC_IMPLEMENTATION
#define DR_FLAC_NO_STDIO
#include "dr_flac.h"
#define STB_VORBIS_NO_STDIO
#define STB_VORBIS_NO_PUSHDATA_API
#include "stb_vorbis.c"
#undef C
#undef L
#undef R
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

string mods_dir() {
    const char* e = getenv("INKSPLASH_MODS_DIR");   // (tests)
    return e && *e ? e : state("mods");
}

// ---------------------------------------------------------------- the folder
namespace {
ModFolder g_mods;
string g_stamp = "?";
double g_looked = -10;
std::map<string, LocalMod> g_read;   // by id: as long as the file has the same date and size

string folder_stamp() {
    string s;
    std::error_code ec, e2;
    for (auto it = fs::directory_iterator(u8path(mods_dir()), ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
        const string n = path_str(it->path().filename());
        if (it->path().extension() == ".inkmod" || n == "mods.txt") s += n + " " + std::to_string((long long)it->last_write_time(e2).time_since_epoch().count()) + " " + std::to_string((long long)it->file_size(e2)) + "\n";
    }
    return s;
}
void look() {
    const string now = folder_stamp();
    g_looked = anim::now();
    if (now == g_stamp) return;
    g_stamp = now;
    ModList l;
    l.load(mods_dir());
    g_mods.on = l.on;
    g_mods.mods.clear();
    for (auto& m : l.mods) {
        std::error_code ec;
        const string f = ModList::file(mods_dir(), m.id);
        const int64_t size = (int64_t)fs::file_size(u8path(f), ec), stamp = (int64_t)fs::last_write_time(u8path(f), ec).time_since_epoch().count();
        LocalMod& r = g_read[m.id];
        if (r.size != size || r.stamp != stamp) {
            r = LocalMod();
            r.size = size, r.stamp = stamp;
            if (!r.p.open(f) || r.p.id != m.id) { lg("mods: %s: %s", m.id.c_str(), r.p.error.c_str()); r.p = ModPack(); }
        }
        if (r.p.id.empty()) continue;   // (not a mod: left alone)
        LocalMod x = r;
        x.on = m.on;
        g_mods.mods.push_back(x);
    }
    std::map<string, const LocalMod*> taken;
    for (auto& m : g_mods.mods) {
        if (!m.on) continue;
        for (auto& s : m.p.sounds) {
            auto [it, fresh] = taken.emplace(s.name, &m);
            if (!fresh) { if (!m.lost++) m.lost_to = it->second->p.name; }
        }
    }
}
void save(const std::function<void(ModList&)>& change) {
    ModList l;
    l.load(mods_dir());   // (as it is now: the game's menu may have changed it)
    change(l);
    if (!l.save(mods_dir())) toast(TK_BAD, TF("dl.write_fail", (mods_dir() + "/mods.txt").c_str()));
    look();
}
ModList::Item* item(ModList& l, const string& id) { for (auto& m : l.mods) if (m.id == id) return &m; return nullptr; }
}  // namespace

const ModFolder& mods_local() {
    if (anim::now() - g_looked > 0.7) look();
    return g_mods;
}
const LocalMod* mod_local(const string& id) {
    for (auto& m : mods_local().mods) if (m.p.id == id) return &m;
    return nullptr;
}
void mods_set_all(bool on) { save([&](ModList& l) { l.on = on; }); }
void mod_set(const string& id, bool on) { save([&](ModList& l) { if (auto* m = item(l, id)) m->on = on; }); }
void mod_move(const string& id, int d) {
    save([&](ModList& l) {
        for (size_t i = 0; i < l.mods.size(); i++)
            if (l.mods[i].id == id) { const size_t to = (size_t)((int)i + d); if (to < l.mods.size()) std::swap(l.mods[i], l.mods[to]); return; }
    });
}
void mod_remove(const string& id) {
    if (!ModPack::id_ok(id)) return;
    std::error_code ec;
    fs::remove(u8path(ModList::file(mods_dir(), id)), ec);
    save([](ModList&) {});
}
bool mod_mine(const string& id) { return !id.empty() && C.get("mods_mine").find(id) != string::npos; }
void mod_mine_add(const string& id) { if (!mod_mine(id)) C.set("mods_mine", trim(C.get("mods_mine") + " " + id)); }
string mod_add(const string& file, bool on, string* id) {
    ModPack p;
    if (!p.open(file)) return p.error == "newer" ? "mods.err_newer" : "mods.err_file";
    std::error_code ec;
    const bool known = mod_local(p.id) != nullptr;
    const string to = ModList::file(mods_dir(), p.id), t = to + ".new";
    fs::create_directories(u8path(mods_dir()), ec);
    if (!plat::copy_file(file, t, nullptr).empty()) { fs::remove(u8path(t), ec); return "mods.err_write"; }
    fs::rename(u8path(t), u8path(to), ec);
    if (ec) return "mods.err_write";
    g_stamp = "?";
    save([&](ModList& l) {
        for (size_t i = 0; i < l.mods.size(); i++)
            if (l.mods[i].id == p.id) {
                ModList::Item x{p.id, l.mods[i].on || on};
                if (known) { l.mods[i] = x; return; }
                l.mods.erase(l.mods.begin() + (long)i);   // (a new one goes first: it was asked for last)
                l.mods.insert(l.mods.begin(), x);
                return;
            }
    });
    if (id) *id = p.id;
    return "";
}
string mod_new_id() {
    std::random_device r;
    char b[20];
    snprintf(b, sizeof b, "%08x%08x", (unsigned)r(), (unsigned)r());
    return b;
}

// ---------------------------------------------------------------- pictures
Bitmap bitmap_from_memory(const void* d, size_t size) {
    Bitmap b;
    int n;
    if (!size || size > 32u << 20 || !stbi_info_from_memory((const stbi_uc*)d, (int)size, &b.w, &b.h, &n) || b.w > 8192 || b.h > 8192) return Bitmap();
    unsigned char* p = stbi_load_from_memory((const stbi_uc*)d, (int)size, &b.w, &b.h, &n, 4);
    if (!p) return Bitmap();
    b.px.assign(p, p + (size_t)b.w * (size_t)b.h * 4);
    stbi_image_free(p);
    return b;
}
vector<uint8_t> bitmap_png(const Bitmap& b) {
    vector<uint8_t> o;
    if (b.w > 0) stbi_write_png_to_func([](void* c, void* d, int n) { auto* v = (vector<uint8_t>*)c; v->insert(v->end(), (uint8_t*)d, (uint8_t*)d + n); }, &o, b.w, b.h, 4, b.px.data(), b.w * 4);
    return o;
}
SDL_Texture* mod_icon(const LocalMod& m, int side) {
    if (!m.p.icon_size) return nullptr;
    const string f = ModList::file(mods_dir(), m.p.id);
    const size_t at = m.p.icon_at, n = m.p.icon_size;
    return tex_get("mod:" + m.p.id + "/" + std::to_string(m.stamp) + "@" + std::to_string(side), [=] {
        const auto d = ModPack::load(f);
        return at + n <= d.size() ? bitmap_shrink(bitmap_from_memory(d.data() + at, n), side) : Bitmap();
    });
}

// ---------------------------------------------------------------- the game's sounds
void background(std::function<std::function<void()>()> work) {
    std::thread([work] { auto then = work(); if (then) plat::on_main(then); }).detach();
}
namespace {
SoundIndex g_index;
int g_index_state;   // 0 not asked, 1 being read, 2 there, 3 none
vector<std::pair<int, string>> g_heard;
}  // namespace
const SoundIndex* game_sounds() {
    if (!g_index_state) {
        g_index_state = 1;
        const char* e = getenv("INKSPLASH_TEST_GAMEDATA");   // (tests: another folder than the install's)
        const string data = e && *e ? e : ipath(I.game) + "/data", dir = mods_dir();
        background([data, dir]() -> std::function<void()> {
            auto ix = std::make_shared<SoundIndex>();
            std::error_code ec;
            fs::create_directories(u8path(dir), ec);
            const bool ok = ix->open(dir + "/sounds.idx", SoundIndex::sound_roots(data + "/romfs", data + "/aoc"));
            return [ix, ok] { if (ok) g_index = std::move(*ix); g_index_state = ok ? 2 : 3; lg("mods: %d sounds of the game", (int)g_index.all.size()); };
        });
    }
    return g_index_state == 2 ? &g_index : nullptr;
}
bool game_sounds_none() { return g_index_state == 3; }
const vector<std::pair<int, string>>& sounds_heard() {
    static double at = -100;
    if (anim::now() - at > 3) {
        at = anim::now();
        g_heard.clear();
        const string t = read_file(mods_dir() + "/heard.txt");
        for (size_t i = 0; i < t.size();) {
            const size_t e = std::min(t.find('\n', i), t.size()), sp = t.find(' ', i);
            if (sp < e) g_heard.push_back({atoi(t.c_str() + i), t.substr(sp + 1, e - sp - 1)});
            i = e + 1;
        }
    }
    return g_heard;
}

// ---------------------------------------------------------------- sound files
Pcm pcm_of_game(const SoundIndex& ix, const SndInfo& s) {
    Pcm p;
    p.s = snd_decode(ix, s, &p.ch);
    p.rate = (int)s.rate;
    return p;
}
Pcm pcm_from_qoa(const uint8_t* d, size_t n) {
    Pcm p;
    qoa::Reader r;
    if (!r.open(d, n)) return p;
    p.ch = r.ch, p.rate = r.rate;
    p.s.resize((size_t)r.samples * (size_t)r.ch);
    for (uint32_t f = 0; f * qoa::kFrame < r.samples; f++) {
        r.decode(f);
        const size_t at = (size_t)f * qoa::kFrame * (size_t)r.ch;
        std::copy_n(r.pcm.begin(), std::min(r.pcm.size(), p.s.size() - at), p.s.begin() + (long)at);
    }
    return p;
}
// more than two channels, in the order of Vorbis and Opus: two
static void vorbis_to_stereo(Pcm& p) {
    static const char* const order[] = {"LCR", "LRlr", "LCRlr", "LCRlrE", "LCRlrbE", "LCRlrlrE"};
    if (p.ch < 3 || p.ch > 8) return;
    const char* o = order[p.ch - 3];
    float l[8], r[8], sum = 0;
    for (int i = 0; i < p.ch; i++) {
        l[i] = o[i] == 'L' ? 1 : o[i] == 'C' || o[i] == 'l' ? 0.7f : o[i] == 'b' ? 0.5f : 0;
        r[i] = o[i] == 'R' ? 1 : o[i] == 'C' || o[i] == 'r' ? 0.7f : o[i] == 'b' ? 0.5f : 0;
        sum += l[i];
    }
    const size_t n = p.samples();
    for (size_t k = 0; k < n; k++) {
        float a = 0, b = 0;
        for (int i = 0; i < p.ch; i++) { const float v = p.s[k * (size_t)p.ch + (size_t)i]; a += v * l[i], b += v * r[i]; }
        p.s[k * 2] = (int16_t)(a / sum), p.s[k * 2 + 1] = (int16_t)(b / sum);
    }
    p.s.resize(n * 2);
    p.ch = 2;
}
// Ogg with Opus inside (most .ogg files of today: Discord, phones, sites), RFC 7845; false: something else
static bool ogg_opus(const string& d, Pcm& p, size_t most) {
    const auto* b = (const uint8_t*)d.data();
    const auto u32 = [&](size_t i) { return (uint32_t)b[i] | (uint32_t)b[i + 1] << 8 | (uint32_t)b[i + 2] << 16 | (uint32_t)b[i + 3] << 24; };
    std::unique_ptr<OpusMSDecoder, void (*)(OpusMSDecoder*)> dec(nullptr, opus_multistream_decoder_destroy);
    bool found = false, whole = true;
    uint32_t serial = 0;
    int ch = 0, packets = 0;
    size_t skip = 0;
    bool placed = false;
    int64_t first = 0, last = 0;   // the place of the end of a page, counted by its author
    vector<uint8_t> packet;
    vector<int16_t> out;
    for (size_t at = 0; at + 27 <= d.size();) {
        if (memcmp(b + at, "OggS", 4)) { at++; continue; }   // (a damaged part: up to the next page)
        const size_t n = b[at + 26], body = at + 27 + n;
        if (body > d.size()) break;
        size_t len = 0;
        for (size_t i = 0; i < n; i++) len += b[at + 27 + i];
        if (body + len > d.size()) break;
        const int64_t granule = (int64_t)((uint64_t)u32(at + 6) | (uint64_t)u32(at + 10) << 32);
        const uint32_t who = u32(at + 14);
        if (!found && len >= 19 && !memcmp(b + body, "OpusHead", 8)) {
            const uint8_t* h = b + body;
            ch = h[9];
            skip = (size_t)(h[10] | h[11] << 8);
            uint8_t map[255] = {0, 1};
            int streams = 1, coupled = ch - 1;
            if (h[18]) {   // (more than two channels)
                if (len < 21u + (size_t)ch) return false;
                streams = h[19], coupled = h[20];
                memcpy(map, h + 21, (size_t)ch);
            }
            if (ch < 1 || ch > 8 || (!h[18] && ch > 2)) return false;
            int err = 0;
            dec.reset(opus_multistream_decoder_create(48000, ch, streams, coupled, map, &err));
            if (!dec || err) return false;
            opus_multistream_decoder_ctl(dec.get(), OPUS_SET_GAIN((int16_t)(h[16] | h[17] << 8)));
            out.resize((size_t)(5760 * ch));
            found = true, serial = who, packets = 1;
        } else if (found && who == serial) {
            if (!(b[at + 5] & 1) && !packet.empty()) packet.clear();   // (its end is lost)
            const size_t before = p.s.size() / (size_t)ch;
            size_t q = body;
            for (size_t i = 0; i < n; i++) {
                const size_t k = b[at + 27 + i];
                packet.insert(packet.end(), b + q, b + q + k);
                q += k;
                if (k == 255) continue;
                if (packets++ >= 2 && !packet.empty()) {   // (the second one: the tags)
                    const int got = opus_multistream_decode(dec.get(), packet.data(), (opus_int32)packet.size(), out.data(), 5760, 0);
                    if (got > 0) p.s.insert(p.s.end(), out.begin(), out.begin() + got * ch);
                }
                packet.clear();
            }
            const size_t now = p.s.size() / (size_t)ch;
            if (granule >= 0 && now > before) {
                if (!placed) first = granule - (int64_t)now, placed = true;   // (a piece cut out of a longer one does not start at 0)
                if (!before && (b[at + 5] & 4)) first = std::max<int64_t>(first, 0);   // (a single page: what is too much is at its end)
                last = granule;
            }
            if (now > most * 48000 + skip) { whole = false; break; }
        }
        at = body + len;
    }
    if (!found) return false;
    size_t n = p.s.size() / (size_t)ch;
    if (whole && last > first && (size_t)(last - first) < n) n = (size_t)(last - first);   // (the last packet's silence)
    n = std::min(n, most * 48000 + skip);
    p.s.resize(n * (size_t)ch);
    p.s.erase(p.s.begin(), p.s.begin() + (long)(std::min(skip, n) * (size_t)ch));
    p.ch = ch, p.rate = 48000;
    return true;
}
Pcm pcm_from_file(const string& path, string& error) {
    Pcm p;
    std::error_code ec;
    const auto size = fs::file_size(u8path(path), ec);
    if (ec || !size || size > 600u << 20) { error = "mods.err_read"; return p; }
    const string d = read_file(path, (size_t)size + 1);
    const size_t most = 15 * 60;   // seconds
    drwav wav;
    drmp3 mp3;
    const auto take = [&](uint64_t frames, unsigned ch, unsigned rate) {   // room for that many
        if (!ch || ch > 8 || rate < 1000 || rate > 384000 || !frames) return false;
        p.ch = (int)ch, p.rate = (int)rate;
        p.s.resize((size_t)std::min<uint64_t>(frames, (uint64_t)most * rate) * ch);
        return true;
    };
    if (d.size() >= 12 && (!d.compare(0, 4, "RIFF") || !d.compare(0, 4, "RIFX") || !d.compare(0, 4, "RF64") || !d.compare(0, 4, "FORM")) && drwav_init_memory(&wav, d.data(), d.size(), nullptr)) {
        if (take(wav.totalPCMFrameCount, wav.channels, wav.sampleRate)) p.s.resize((size_t)drwav_read_pcm_frames_s16(&wav, p.samples(), p.s.data()) * (size_t)p.ch);
        drwav_uninit(&wav);
    } else if (!d.compare(0, 4, "fLaC")) {
        if (drflac* f = drflac_open_memory(d.data(), d.size(), nullptr)) {
            if (take(f->totalPCMFrameCount ? f->totalPCMFrameCount : (uint64_t)most * f->sampleRate, f->channels, f->sampleRate)) p.s.resize((size_t)drflac_read_pcm_frames_s16(f, p.samples(), p.s.data()) * (size_t)p.ch);
            drflac_close(f);
        }
    } else if (!d.compare(0, 4, "OggS") && ogg_opus(d, p, most)) {
        vorbis_to_stereo(p);
    } else if (!d.compare(0, 4, "OggS")) {
        int err = 0;
        if (stb_vorbis* v = stb_vorbis_open_memory((const unsigned char*)d.data(), (int)d.size(), &err, nullptr)) {
            const stb_vorbis_info i = stb_vorbis_get_info(v);
            if (take(stb_vorbis_stream_length_in_samples(v), (unsigned)i.channels, i.sample_rate)) {
                size_t got = 0;
                while (got < p.s.size()) { const int n = stb_vorbis_get_samples_short_interleaved(v, p.ch, p.s.data() + got, (int)std::min<size_t>(p.s.size() - got, 1 << 20)); if (n <= 0) break; got += (size_t)n * (size_t)p.ch; }
                p.s.resize(got);
                vorbis_to_stereo(p);
            }
            stb_vorbis_close(v);
        }
    } else if (drmp3_init_memory(&mp3, d.data(), d.size(), nullptr)) {
        const unsigned ch = mp3.channels, rate = mp3.sampleRate;
        if (ch && rate) {
            p.ch = (int)ch, p.rate = (int)rate;
            vector<int16_t> part(ch * 48000);
            while (p.samples() < most * rate) {
                const drmp3_uint64 n = drmp3_read_pcm_frames_s16(&mp3, 48000, part.data());
                if (!n) break;
                p.s.insert(p.s.end(), part.begin(), part.begin() + (long)(n * ch));
            }
        }
        drmp3_uninit(&mp3);
        if (p.samples() < 1152) p.s.clear();   // (some bytes that look like a frame)
    }
    if (p.samples() < 32) { error = "mods.err_format"; return Pcm(); }
    const int ch = std::min(p.ch, 2), rate = std::clamp(p.rate, 16000, 48000);
    if (ch != p.ch || rate != p.rate) {
        const SDL_AudioSpec a{SDL_AUDIO_S16, p.ch, p.rate}, b{SDL_AUDIO_S16, ch, rate};
        Uint8* o = nullptr;
        int n = 0;
        if (p.s.size() * 2 > INT32_MAX || !SDL_ConvertAudioSamples(&a, (const Uint8*)p.s.data(), (int)(p.s.size() * 2), &b, &o, &n)) { error = "mods.err_format"; return Pcm(); }
        p.s.assign((int16_t*)o, (int16_t*)o + n / 2);
        p.ch = ch, p.rate = rate;
        SDL_free(o);
    }
    return p;
}
double pcm_loudness(const Pcm& p) {
    if (!p.samples()) return 0;
    const size_t win = std::max<size_t>(1, (size_t)p.rate / 20) * (size_t)p.ch;   // 50 ms
    vector<double> v;
    for (size_t i = 0; i < p.s.size(); i += win) {
        double e = 0;
        const size_t n = std::min(win, p.s.size() - i);
        for (size_t k = 0; k < n; k++) { const double x = p.s[i + k] / 32768.0; e += x * x; }
        v.push_back(e / (double)n);
    }
    const double top = *std::max_element(v.begin(), v.end());
    double sum = 0;
    int n = 0;
    for (double e : v) if (e >= top / 100) sum += e, n++;   // (within 20 dB of the loudest)
    return n ? std::sqrt(sum / n) : 0;
}

// ---------------------------------------------------------------- playing
namespace {
SDL_AudioStream* g_out;
string g_key;
bool g_making;
unsigned g_turn;
size_t g_total;
}  // namespace
void sound_stop() {
    g_turn++;
    if (g_out) SDL_DestroyAudioStream(g_out);
    g_out = nullptr;
    g_key.clear();
    g_making = false;
}
void sound_play(const string& key, PcmRef p, float gain) {
    sound_stop();
    if (!p || p->s.empty()) { toast(TK_BAD, T("mods.err_play")); return; }
    if (g_shot_page >= 0) { g_key = key; g_total = 1; return; }   // (tests: nothing is heard)
    const SDL_AudioSpec a{SDL_AUDIO_S16, p->ch, p->rate};
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO) || !(g_out = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &a, nullptr, nullptr))) {
        lg("mods: no sound: %s", SDL_GetError());
        toast(TK_BAD, T("mods.err_play"));
        return;
    }
    g_key = key;
    g_total = std::min<size_t>(p->s.size() * 2, INT32_MAX / 2);
    SDL_SetAudioStreamGain(g_out, std::clamp(gain, 0.f, 4.f));
    SDL_PutAudioStreamData(g_out, p->s.data(), (int)g_total);
    SDL_FlushAudioStream(g_out);
    SDL_ResumeAudioStreamDevice(g_out);
}
void sound_play_later(const string& key, std::function<Pcm()> make, float gain) {
    sound_stop();
    g_key = key;
    g_making = true;
    const unsigned turn = g_turn;
    background([=]() -> std::function<void()> {
        auto p = std::make_shared<const Pcm>(make());
        return [=] { if (turn == g_turn) sound_play(key, p, gain); };
    });
}
bool sound_is(const string& key) { return !g_key.empty() && g_key == key; }
float sound_at(const string& key) {
    if (!sound_is(key) || !g_out || !g_total) return 0;
    return 1 - std::clamp((float)SDL_GetAudioStreamQueued(g_out) / (float)g_total, 0.f, 1.f);
}
void sound_frame() {
    if (g_out && SDL_GetAudioStreamQueued(g_out) <= 0) sound_stop();
    if (g_out || g_making) anim::wake(0.1f);
}
