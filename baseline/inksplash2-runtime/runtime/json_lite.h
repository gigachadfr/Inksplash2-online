// A small JSON reader (hle_chat.cpp): what our server and KLIPY answer. Never throws, at most 32 levels deep; a broken text gives null.
#pragma once
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

struct Json {
    enum Kind { Null, Bool, Num, Str, Arr, Obj } kind = Null;
    double num = 0;               // (Bool: 0 or 1)
    std::string str;              // the text; for Num as it was written
    std::vector<Json> arr;
    std::vector<std::string> key; // an object: its names, and their values
    std::vector<Json> val;

    const Json& operator[](const char* k) const {
        for (size_t n = 0; n < key.size(); n++) if (key[n] == k) return val[n];
        return none();
    }
    long long i() const { return kind == Num ? strtoll(str.c_str(), nullptr, 10) : kind == Bool ? (long long)num : 0; }
    uint64_t u() const { return kind == Num ? strtoull(str.c_str(), nullptr, 10) : 0; }
    bool b() const { return num != 0; }
    static const Json& none() { static const Json n; return n; }

    static Json parse(const std::string& s) {
        const char *p = s.data(), *e = p + s.size();
        Json j;
        if (!value(p, e, j, 0)) return {};
        skip(p, e);
        return p == e ? std::move(j) : Json{};
    }
    static std::string quote(const std::string& s) {
        static const char* hex = "0123456789abcdef";
        std::string o = "\"";
        for (unsigned char c : s) {
            if (c == '"' || c == '\\') { o += '\\'; o += (char)c; }
            else if (c < 0x20) { o += "\\u00"; o += hex[c >> 4]; o += hex[c & 15]; }
            else o += (char)c;
        }
        return o + "\"";
    }

private:
    static void skip(const char*& p, const char* e) { while (p < e && (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t')) p++; }
    static bool hex4(const char*& p, const char* e, uint32_t& v) {
        if (e - p < 4) return false;
        v = 0;
        for (int k = 0; k < 4; k++, p++) {
            const char c = *p;
            const int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
            if (d < 0) return false;
            v = v << 4 | (uint32_t)d;
        }
        return true;
    }
    static bool text(const char*& p, const char* e, std::string& o) {   // *p is the opening quote
        for (p++; p < e;) {
            const char c = *p++;
            if (c == '"') return true;
            if (c != '\\') { o += c; continue; }
            if (p >= e) return false;
            const char x = *p++;
            switch (x) {
            case 'n': o += '\n'; break;
            case 't': o += '\t'; break;
            case 'r': o += '\r'; break;
            case 'b': o += '\b'; break;
            case 'f': o += '\f'; break;
            case 'u': {
                uint32_t v, w;
                if (!hex4(p, e, v)) return false;
                if (v >= 0xd800 && v < 0xdc00 && e - p >= 6 && p[0] == '\\' && p[1] == 'u') {
                    const char* q = p + 2;
                    if (hex4(q, e, w) && w >= 0xdc00 && w < 0xe000) { v = 0x10000 + ((v - 0xd800) << 10) + (w - 0xdc00); p = q; }
                }
                if (v >= 0xd800 && v < 0xe000) v = 0xfffd;
                if (v < 0x80) o += (char)v;
                else if (v < 0x800) { o += (char)(0xc0 | v >> 6); o += (char)(0x80 | (v & 63)); }
                else if (v < 0x10000) { o += (char)(0xe0 | v >> 12); o += (char)(0x80 | (v >> 6 & 63)); o += (char)(0x80 | (v & 63)); }
                else { o += (char)(0xf0 | v >> 18); o += (char)(0x80 | (v >> 12 & 63)); o += (char)(0x80 | (v >> 6 & 63)); o += (char)(0x80 | (v & 63)); }
                break;
            }
            case '"': case '\\': case '/': o += x; break;
            default: return false;
            }
        }
        return false;
    }
    static bool value(const char*& p, const char* e, Json& j, int deep) {
        skip(p, e);
        if (p >= e || deep > 32) return false;
        const char c = *p;
        if (c == '"') { j.kind = Str; return text(p, e, j.str); }
        if (c == '{' || c == '[') {
            const char end = c == '{' ? '}' : ']';
            j.kind = c == '{' ? Obj : Arr;
            skip(++p, e);
            if (p < e && *p == end) { p++; return true; }
            for (;;) {
                Json v;
                std::string k;
                if (c == '{') {
                    skip(p, e);
                    if (p >= e || *p != '"' || !text(p, e, k)) return false;
                    skip(p, e);
                    if (p >= e || *p++ != ':') return false;
                }
                if (!value(p, e, v, deep + 1)) return false;
                if (c == '{') { j.key.push_back(std::move(k)); j.val.push_back(std::move(v)); } else j.arr.push_back(std::move(v));
                skip(p, e);
                if (p >= e) return false;
                const char d = *p++;
                if (d == end) return true;
                if (d != ',') return false;
            }
        }
        auto word = [&](const char* w) { const size_t n = strlen(w); if ((size_t)(e - p) < n || memcmp(p, w, n)) return false; p += n; return true; };
        if (word("true")) { j.kind = Bool; j.num = 1; return true; }
        if (word("false")) { j.kind = Bool; return true; }
        if (word("null")) return true;
        const char* a = p;
        while (p < e && ((*p >= '0' && *p <= '9') || *p == '-' || *p == '+' || *p == '.' || *p == 'e' || *p == 'E')) p++;
        if (p == a) return false;
        j.kind = Num;
        j.str.assign(a, p);
        j.num = strtod(j.str.c_str(), nullptr);
        return true;
    }
};
