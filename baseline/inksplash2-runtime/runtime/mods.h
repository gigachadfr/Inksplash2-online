// The mods while the game runs: sounds replaced as they are played (hle_mods.cpp), used by the audio renderer and by the menu.
#pragma once
#include "modpack.h"
#include <memory>
#include <mutex>

namespace mods {
struct Loaded { ModPack pack; std::vector<uint8_t> data; };          // a mod that is on, in memory
struct Play {                                                         // one voice of the game (one channel of a sound)
    bool fresh = true;                       // nothing played yet
    int sound[4] = {-1, -1, -1, -1}; // what it is (the game has some recordings under several names)
    int ch = 0, of = 1;                      // its channel, of how many (1: ours is mixed down)
    bool loop = false; uint32_t end = 0;     // the original
    uint64_t heard = 0, held = 0;            // samples of the original gone by; output samples past its end
    std::shared_ptr<Loaded> mod; const ModSound* what = nullptr;   // what replaces it now
    qoa::Reader r;
    double pos = 0, base = 0; float mix = 0;     // base: the pitch it began with
    float share = 1, shared = -1;            // its part among the tracks of a song (hle_audio.cpp: share_tracks)
    uint32_t gen = 0;
};
extern std::mutex& audio_lock();             // (hle_audio.cpp) held by the callers of these three
void begin(Play& p, const void* data, size_t size);                   // the first buffer of a voice
void render(Play& p, float* out, int n, double pitch, int rate);      // out: the original, n samples at `rate`
bool holds(const Play& p);                   // the original is over, ours is not: the game must not stop the voice yet

void start();                                // once: reads the folder, then watches it
// for the menu
struct Info { std::string id, name, author; int sounds; bool on; };
std::vector<Info> list(bool* all_on);
void set(const std::string& id, bool on);    // "": all of them
uint32_t generation();                       // changes with the list
}
