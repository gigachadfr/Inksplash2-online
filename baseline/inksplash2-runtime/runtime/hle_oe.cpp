#include <string>
#include <cstring>
#include <cstdlib>
// HLE: nn::oe (applet / operation environment). We present a docked console in boost performance mode, in focus,
// language en-US, with no pending notification messages. Setters stay default stubs (logged, return 0).
#include "hle.h"
#include <thread>

// Desired language: INKSPLASH_LANG=<language code> (ja, en-US, en-GB, fr, fr-CA, de, it, es, es-419, nl, ru, ...); default from the
// host locale (LANG / LC_ALL: fr_* -> fr, de_* -> de, ...), else en-US.
static u64 desired_language() {
    static const u64 v = [] {
        const char* e = getenv("INKSPLASH_LANG");
        std::string code = e && *e ? e : "";
        if (code.empty()) {
            const char* l = getenv("LC_ALL"); if (!l || !*l) l = getenv("LANG");
            std::string h = l ? l : "";
            static const struct { const char* pre; const char* code; } m[] = {
                {"fr_CA", "fr-CA"}, {"fr", "fr"}, {"de", "de"}, {"it", "it"}, {"es_ES", "es"}, {"es", "es-419"}, {"nl", "nl"},
                {"ru", "ru"}, {"ja", "ja"}, {"en_GB", "en-GB"}, {"pt_BR", "pt-BR"}, {"pt", "pt"}, {"ko", "ko"}};
            for (const auto& x : m) if (h.rfind(x.pre, 0) == 0) { code = x.code; break; }
            if (code.empty()) code = "en-US";
        }
        u64 r = 0; memcpy(&r, code.c_str(), code.size() < 8 ? code.size() : 7);
        fprintf(stderr, "[oe] desired language %s\n", code.c_str());
        return r;
    }();
    return v;
}
HLE_AS(oe_GetDesiredLanguage, "_ZN2nn2oe18GetDesiredLanguageEv") {   // nn::settings::LanguageCode = char[8] by value
    c->x[0] = desired_language();
}
// nn::settings::LanguageCode::Make(Language) / operator==(LanguageCode, LanguageCode) (Splatoon 2 5.x matches its languages
// with them; stubbed they returned 0 / false and the game fell back to Japanese). Language enum = libnx SetLanguage order.
HLE_AS(settings_LanguageCode_Make, "_ZN2nn8settings12LanguageCode4MakeENS0_8LanguageE") {
    static const char* const codes[] = {"ja", "en-US", "fr", "de", "it", "es", "zh-CN", "ko", "nl", "pt", "ru", "zh-TW",
                                        "en-GB", "fr-CA", "es-419", "zh-Hans", "zh-Hant", "pt-BR"};
    u32 l = (u32)c->x[0];
    u64 r = 0;
    if (l < sizeof codes / sizeof codes[0]) memcpy(&r, codes[l], strlen(codes[l]));
    c->x[0] = r;
}
HLE_AS(settings_LanguageCode_eq, "_ZN2nn8settingseqERKNS0_12LanguageCodeES3_") {
    c->x[0] = (c->x[0] && c->x[1] && memcmp((const void*)c->x[0], (const void*)c->x[1], 8) == 0) ? 1 : 0;
}
// INKSPLASH_HANDHELD=1: report handheld mode (normal performance) instead: the game then renders at its handheld resolution (1280x720
// at most instead of 1600x900) with its handheld settings, the mode for a 1280x800 screen such as the Steam Deck's.
static bool oe_handheld() {
    static const bool h = [] { const char* e = getenv("INKSPLASH_HANDHELD"); bool v = e && *e && strcmp(e, "0") != 0;
                               if (v) fprintf(stderr, "[oe] handheld mode (INKSPLASH_HANDHELD)\n"); return v; }();
    return h;
}
HLE_AS(oe_GetOperationMode, "_ZN2nn2oe16GetOperationModeEv") { c->x[0] = oe_handheld() ? 0 : 1; }      // 0 handheld, 1 console
HLE_AS(oe_GetPerformanceMode, "_ZN2nn2oe18GetPerformanceModeEv") { c->x[0] = oe_handheld() ? 0 : 1; }  // 0 normal, 1 boost
HLE_AS(oe_GetCurrentFocusState, "_ZN2nn2oe20GetCurrentFocusStateEv") { c->x[0] = 1; }  // 1 in focus
HLE_AS(oe_GetExpectedVolumeBalance, "_ZN2nn2oe24GetExpectedVolumeBalanceEPfS1_") { *(float*)c->x[0] = 1.0f; *(float*)c->x[1] = 1.0f; }
HLE_AS(oe_GetProgramTotalActiveTime, "_ZN2nn2oe25GetProgramTotalActiveTimeEv") { c->x[0] = 0; }
HLE_AS(oe_TryPopNotificationMessage, "_ZN2nn2oe25TryPopNotificationMessageEPj") { c->x[0] = 0; }
HLE_AS(oe_PopNotificationMessage, "_ZN2nn2oe22PopNotificationMessageEv") {   // blocks on the real system: never returns a message
    for (;;) std::this_thread::sleep_for(std::chrono::hours(1));
}
