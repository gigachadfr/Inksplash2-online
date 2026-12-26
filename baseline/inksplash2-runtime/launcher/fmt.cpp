// Times and numbers as people write them, in the interface's language.
#include "shell.h"

#include <cmath>
#include <ctime>

int64_t now_s() { return (int64_t)time(nullptr); }
static tm local(int64_t t) {
    time_t x = (time_t)t;
    tm r{};
#ifdef _WIN32
    localtime_s(&r, &x);
#else
    localtime_r(&x, &r);
#endif
    return r;
}
static string base() { return ui_lang_info(g_lang).base; }
string fmt_left(int64_t s) {
    if (s < 0) s = 0;
    int64_t d = s / 86400, h = s / 3600 % 24, m = s / 60 % 60;
    string D = T("unit.day"), H = T("unit.hour"), M = T("unit.min"), sp = base() == "ja" ? "" : " ";
    auto n = [&](int64_t v, const string& u) { return std::to_string(v) + sp + u; };
    if (d > 0) return n(d, D) + (h ? " " + n(h, H) : "");
    if (h > 0) return n(h, H) + (m ? " " + n(m, M) : "");
    return n(std::max<int64_t>(m, s > 0 ? 1 : 0), M);
}
string fmt_clock(int64_t t) {
    tm l = local(t);
    char b[16];
    if (g_lang == "en-US") snprintf(b, sizeof b, "%d:%02d %s", l.tm_hour % 12 ? l.tm_hour % 12 : 12, l.tm_min, l.tm_hour < 12 ? "AM" : "PM");
    else snprintf(b, sizeof b, "%02d:%02d", l.tm_hour, l.tm_min);
    return b;
}
string fmt_day(int64_t t) {
    tm l = local(t), n = local(now_s());
    string months = T("fmt.months"), m;   // (twelve, separated by commas)
    size_t a = 0;
    for (int i = 0; i < l.tm_mon && a != string::npos; i++) a = months.find(',', a) == string::npos ? string::npos : months.find(',', a) + 1;
    if (a != string::npos) m = trim(months.substr(a, months.find(',', a) == string::npos ? string::npos : months.find(',', a) - a));
    string d = std::to_string(l.tm_mday), y = l.tm_year != n.tm_year ? std::to_string(l.tm_year + 1900) : "", b = base();
    if (b == "ja") return (y.empty() ? "" : y + "年") + std::to_string(l.tm_mon + 1) + "月" + d + "日";
    if (g_lang == "en-US") return m + " " + d + (y.empty() ? "" : ", " + y);
    if (b == "de") d += ".";
    return d + " " + m + (y.empty() ? "" : " " + y);
}
string fmt_when(int64_t t) {
    tm l = local(t), n = local(now_s()), y = local(now_s() - 86400);
    auto same = [](const tm& a, const tm& b) { return a.tm_yday == b.tm_yday && a.tm_year == b.tm_year; };
    string day = same(l, n) ? T("fmt.today") : same(l, y) ? T("fmt.yesterday") : fmt_day(t);
    return TF("fmt.at", day.c_str(), fmt_clock(t).c_str());
}
string capital(string s) {   // (a date that starts a line: "Aujourd'hui à 09:00"; Latin and Russian small letters)
    if (s.empty()) return s;
    unsigned char a = (unsigned char)s[0], b = s.size() > 1 ? (unsigned char)s[1] : 0;
    if (a >= 'a' && a <= 'z') s[0] = (char)(a - 32);
    else if (a == 0xD0 && b >= 0xB0 && b <= 0xBF) s[1] = (char)(b - 0x20);
    else if (a == 0xD1 && b >= 0x80 && b <= 0x8F) s[0] = (char)0xD0, s[1] = (char)(b + 0x20);
    return s;
}
string fmt_ago(int64_t t) {
    int64_t s = now_s() - t;
    if (t <= 0) return "";
    if (s < 60) return T("fmt.just_now");
    if (s < 3600 * 12) return TF("fmt.ago", fmt_left(s < 3600 ? s : s / 3600 * 3600).c_str());
    return fmt_when(t);
}
string fmt_num(int64_t n) {
    string d = std::to_string(n < 0 ? -n : n), o, b = base(), sep = b == "en" || b == "ja" ? "," : b == "fr" || b == "ru" ? "\xC2\xA0" : ".";
    for (size_t i = 0; i < d.size(); i++) {
        if (i && (d.size() - i) % 3 == 0) o += sep;
        o += d[i];
    }
    return (n < 0 ? "-" : "") + o;
}
string fmt_dec(double v, int digits) {
    char b[48];
    snprintf(b, sizeof b, "%.*f", digits, v);
    string s = b, l = base();
    if (l != "en" && l != "ja")
        for (auto& c : s)
            if (c == '.') c = ',';
    return s;
}
