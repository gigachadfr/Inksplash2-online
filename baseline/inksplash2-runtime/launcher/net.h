// The Inksplash2 server, seen from the launcher: a child program (inksplash2-login -agent) holds the account's
// credential and the connection, compresses, and keeps what it received on disk; the launcher asks it line by line.
// Everything here is for the main thread; answers arrive in net::pump().
#pragma once
#include "common.h"

// ---------------------------------------------------------------- JSON
struct J {
    enum Kind : uint8_t { NUL, BOOL, NUM, STR, ARR, OBJ } k = NUL;
    string s;   // STR; NUM as written; BOOL "1" / ""
    vector<J> a;
    vector<std::pair<string, J>> o;
    const J& operator[](const char* key) const;
    const J& operator[](const string& key) const { return (*this)[key.c_str()]; }
    const J& at(size_t i) const;
    size_t size() const { return k == ARR ? a.size() : o.size(); }
    explicit operator bool() const { return k != NUL; }
    string str(const char* other = "") const { return k == STR || k == NUM ? s : other; }
    double num(double other = 0) const { return k == NUM ? atof(s.c_str()) : other; }
    int64_t i(int64_t other = 0) const { return k == NUM ? atoll(s.c_str()) : other; }
    uint64_t u(uint64_t other = 0) const { return k == NUM ? strtoull(s.c_str(), nullptr, 10) : other; }
    bool b(bool other = false) const { return k == BOOL ? !s.empty() : other; }
};
J json_parse(const string& text, bool* ok = nullptr);
string json_quote(const string& s);
int64_t iso_time(const string& s);   // "2026-12-26T12:00:00Z" (or with an offset) -> seconds since 1970, 0 when none

// ---------------------------------------------------------------- pictures (textures.cpp)
struct Bitmap {
    int w = 0, h = 0;
    vector<uint8_t> px;   // RGBA
};
Bitmap bitmap_from_file(const string& path);          // PNG, JPEG
Bitmap bitmap_shrink(const Bitmap& b, int max_side);   // (averaged: no sparkling when a big picture is shown small)
// the picture called key: made by load on another thread the first time, null until it is there (or when load gave
// nothing); freed when it has not been shown for a while
SDL_Texture* tex_get(const string& key, const std::function<Bitmap()>& load);
bool tex_failed(const string& key);
void tex_forget(const string& key_prefix);
void tex_pump();
void tex_stop();

namespace net {
struct Res {
    J j;
    int status = -1;        // -1: no answer yet; 0: the server could not be reached; else the HTTP status of the last answer
    bool loading = false;
    string error;           // (the server's own words, for a refused request)
    double at = -1e9;       // when it was asked (seconds)
    unsigned rev = 0;       // goes up when j changed
    bool have() const { return (bool)j; }
};
void start();     // (again after a change of account)
void stop();
bool available();   // the child program is there and running
bool online();      // the last request reached the server
void pump();
// what path says now, asked again when older than max_age seconds; the last known answer meanwhile (from disk at first)
const Res& get(const string& path, double max_age = 60);
void refresh(const string& prefix);   // what starts with prefix is asked again the next time it is shown
void call(const string& method, const string& path, const string& body, std::function<void(const Res&)> done);
void file(const string& path, const string& to, std::function<void(int status)> done);
void upload(const string& path, const string& from, const string& headers, std::function<void(const Res&)> done);
// a picture of the server, kept on disk under name (which changes when the picture does)
SDL_Texture* image(const string& path, const string& name, int max_side = 0);
SDL_Texture* avatar(uint64_t pid, const string& version);
}
