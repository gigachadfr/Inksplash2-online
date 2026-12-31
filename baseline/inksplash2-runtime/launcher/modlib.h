// The player's mods without their page: what is installed (../runtime/modpack.h, the folder the game watches), the game's sounds
// (../runtime/sound_index.h), sound files read and turned into a mod's, sounds played by the launcher. Main thread, unless said.
#pragma once
#include "common.h"
#include "net.h"
#include "../runtime/modpack.h"
#include "../runtime/sound_index.h"

#include <memory>

string mods_dir();
struct LocalMod {
    ModPack p;            // (p.sounds[i].at: in the file)
    bool on = false;
    int64_t size = 0, stamp = 0;
    int lost = 0;         // sounds another mod before this one replaces already
    string lost_to;       // its name
};
struct ModFolder { bool on = true; vector<LocalMod> mods; };   // the first one wins
const ModFolder& mods_local();            // read again when the folder changed (the game's menu writes there too)
const LocalMod* mod_local(const string& id);
void mods_set_all(bool on);
void mod_set(const string& id, bool on);
void mod_move(const string& id, int d);   // -1: before the one above
void mod_remove(const string& id);
bool mod_mine(const string& id);          // made here
void mod_mine_add(const string& id);
string mod_add(const string& file, bool on, string* id = nullptr);   // a copy of file into the folder; "" or why not (a text's key)
string mod_new_id();
SDL_Texture* mod_icon(const LocalMod& m, int side);
Bitmap bitmap_from_memory(const void* d, size_t n);
vector<uint8_t> bitmap_png(const Bitmap& b);

// ---- sounds
struct Pcm { vector<int16_t> s; int ch = 0, rate = 0; uint32_t samples() const { return ch ? (uint32_t)(s.size() / (size_t)ch) : 0; } };
using PcmRef = std::shared_ptr<const Pcm>;
const SoundIndex* game_sounds();          // null until it is read (on another thread; asked for by the first call), or without the game's files
bool game_sounds_none();                  // they are not there
const vector<std::pair<int, string>>& sounds_heard();   // (times, name) in the last game, the last one first
Pcm pcm_of_game(const SoundIndex& ix, const SndInfo& s);       // (any thread)
Pcm pcm_from_file(const string& path, string& error);          // WAV, MP3, FLAC, OGG (any thread); error: a text's key
Pcm pcm_from_qoa(const uint8_t* d, size_t n);                  // (any thread)
double pcm_loudness(const Pcm& p);                             // of its loud parts, 0..1 (any thread)
void background(std::function<std::function<void()>()> work);  // work on a thread, then what it gives on the main one

// one sound at a time; key: which one (its button shows it)
void sound_play(const string& key, PcmRef p, float gain);
void sound_play_later(const string& key, std::function<Pcm()> make, float gain);   // (made on a thread first)
void sound_stop();
bool sound_is(const string& key);         // playing, or about to
float sound_at(const string& key);        // 0..1
void sound_frame();
