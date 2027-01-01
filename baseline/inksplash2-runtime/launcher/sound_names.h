// Clear English names for the game's sounds (their own are STRM_Versus01, Bomber_Walk03...), and the search in both.
#pragma once
#include <string>
#include <vector>

const std::string& sound_title(const std::string& name);   // "Inkoming! - Wet Floor (battle music)"; main thread
struct SoundSearch {   // every word of the query, in the given name or in the game's, spaces or not
    explicit SoundSearch(const std::string& query);
    bool empty() const { return words.empty(); }
    bool operator()(const std::string& name) const;
private:
    std::vector<std::string> words;
};
