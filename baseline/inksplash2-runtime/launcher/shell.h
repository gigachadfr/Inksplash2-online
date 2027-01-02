// The launcher's frame: side bar, top bar, pages and their history, task strip, messages; and what the pages share.
#pragma once
#include "common.h"
#include "net.h"
#include "widgets.h"

enum Page { PG_PLAY, PG_ROTATIONS, PG_FESTIVAL, PG_PROFILE, PG_FRIENDS, PG_RANKINGS, PG_PLAZA, PG_ALBUM, PG_SETTINGS, PG_STATUS, PG_REPLAY, PG_MODS, PG_COUNT };
struct Route {
    Page page = PG_PLAY;
    uint64_t id = 0;      // a player (0: me), a replay
    string tab;           // a settings category, a profile tab
    bool operator==(const Route& r) const { return page == r.page && id == r.id && tab == r.tab; }
};
void go(Page p, uint64_t id = 0, const string& tab = "");
void go_back();
const Route& route();
bool page_opened();   // true during the first frame of a page

void page_play();
void page_rotations();
void page_festival();
void page_profile();
void page_friends();
void page_rankings();
void page_plaza();
void page_album();
void page_settings();
void page_status();
void page_replay();
void page_mods();                    // page_mods.cpp
void mods_import(const string& file);   // an .inkmod file: into the folder, on
void mods_leave();                   // (its sound stops)
void sound_frame();                  // modlib.cpp
string mods_dir();
bool replay_event(const SDL_Event& e);   // (the replay's keys)
void replay_leave();
bool replay_is_shift();

enum ToastKind { TK_INFO, TK_OK, TK_BAD };
void toast(ToastKind k, const string& text, const char* icon = nullptr, ImVec4 colour = ImVec4(0, 0, 0, 0));
void show_window();          // back from the task bar, the clock's icon or behind another window
void window_to_front();      // the same, over every other window until it has been seen
void quit_launcher();
bool window_in_use();        // shown and in front

// ---------------------------------------------------------------- times (fmt.cpp), in the interface's language
int64_t now_s();
string fmt_left(int64_t seconds);     // "1 h 25 min"
string fmt_ago(int64_t t);            // "il y a 5 min", "hier à 21:04"
string fmt_clock(int64_t t);          // "14:00"
string fmt_day(int64_t t);            // "26 déc."
string fmt_when(int64_t t);           // "26 déc. à 14:00"
string capital(string s);             // its first letter in capitals, for the start of a line
string fmt_num(int64_t n);            // 12 345
string fmt_dec(double v, int digits); // 45,3

// ---------------------------------------------------------------- updates.cpp
extern std::atomic<int> g_upd;       // 0 unknown, 1 checking, 2 up to date, 3 available, 4 failed
extern std::atomic<bool> g_relaunch; // an update or a repair finished: this launcher gives way to the new one
void check_updates();
void start_rebuild(bool update);
void start_move(const string& to);
extern std::atomic<bool> g_moving;
void updates_frame();                // the hourly check, a build to resume, the restart after an update
bool rebuild_paused();
void rebuild_pause_for_game(bool online);   // Play during a build: stops it, starts the game, resumes afterwards
bool job_is_rebuild();
void paused_for_game(const char* what);     // (prepare.cpp: its task has just been stopped for the game)
const char* paused_what();

// ---------------------------------------------------------------- prepare.cpp: the game's shaders, built before playing
void prep_start();
void prep_pause(bool online);        // stops it, starts the game; it goes on afterwards
void prep_frame();                   // goes on by itself: after a game, an update, a new graphics driver
bool prep_missing();                 // not ready and not asked for: the game would build them while it is played
bool prep_offer();                   // to propose on the Play page: never answered
void prep_card();                    // (tools page)

// ---------------------------------------------------------------- phone.cpp: the Android version of the player's game, sent to their phone
bool phone_making();                 // it is being compiled: gives way like the shaders
void phone_pause(bool online);
void phone_frame();                  // takes it up again; no sending while the player is in a game
void phone_leave();
void phone_card();                   // (tools page)

// ---------------------------------------------------------------- dlc.cpp: the DLC added after the install
void dlc_card();                     // (tools page)

// ---------------------------------------------------------------- accounts.cpp
struct Acct {
    string id;            // "": the first one (userdata/ and online/), else accounts/<id>/
    string name, avatar;
    uint64_t pid = 0;
    bool in = false;      // signed in
    string nsa;           // whose folder it is (kept after signing out: someone else does not get that save)
};
const vector<Acct>& accounts();
const Acct& account();               // the one in use
void accounts_load();
void account_use(const string& id);  // its save, its friends... from now on
void account_add();                  // a new sign-in, next to the others
void account_sign_out(const string& id);
void account_forget(const string& id);   // out of the list; its folder stays
void account_seen(const string& name, uint64_t pid, const string& avatar);   // (from the server's answers)
void start_login(bool relogin);
bool login_running();
string account_dir(const string& id);

// ---------------------------------------------------------------- cloud.cpp: the save on the server
enum CloudState { CL_OFF, CL_SIGNED_OUT, CL_UNKNOWN, CL_BUSY, CL_OK, CL_WAITING, CL_CONFLICT, CL_ERROR };
CloudState cloud_state();
string cloud_text();
bool cloud_before_game();            // (game thread) brings the newest save; false: the player has to choose first
void cloud_after_game();
void cloud_frame();                  // sends what is waiting, shows the choice between two saves
void cloud_enable(bool on);
void cloud_account_changed();
const J& cloud_versions();
void cloud_restore(const string& version);
void cloud_sync_now();
void cloud_erase();                  // the copies on the server
void cloud_dialog();                 // two saves that both moved: the player chooses
void cloud_play_after(bool online);  // the start put off until that choice

// ---------------------------------------------------------------- notify.cpp
struct Note {
    string id, type, title, text;
    int64_t at = 0;
    bool read = false;
    Page page = PG_PLAY;
    uint64_t arg = 0;
    string tab, who;       // who: the account it is for ("": everyone)
};
int notes_unread();
void notes_read_all();
void note_add(const string& type, const string& id, const string& title, const string& text, Page page, uint64_t arg = 0, const string& tab = "");
void notes_clear();
void notify_frame();                 // the server's feed; what became of friends, orders, Splatfests
const J& feed();                     // the last one received
struct NoteType { const char* type; const char* icon; bool def; };
const vector<NoteType>& note_types();
void notes_panel(ImVec2 anchor);     // (opened by the bell)
extern bool g_notes_open;

// ---------------------------------------------------------------- assets.cpp: the game's own pictures
SDL_Texture* game_weapon(int64_t id);
SDL_Texture* game_gear(int kind, int64_t id);      // 0 head, 1 clothes, 2 shoes
SDL_Texture* game_ability(int64_t id);
SDL_Texture* game_sub(int64_t id);
SDL_Texture* game_special(int64_t id);
SDL_Texture* game_stage(int64_t id);
const J& names();                                  // the server's table of names, in this language
string name_of(const char* table, int64_t id, const char* other = nullptr);

// ---------------------------------------------------------------- shared by pages
void page_need_account();            // the panel shown to someone who is not signed in
void page_no_data(const net::Res& r);   // while the first answer is on its way, or when the server cannot be reached
void friend_op(const char* op, uint64_t pid, const string& code = "");   // request, accept, decline, remove: says what came of it
void copy_text(const string& s);
void drawings_grid(const J& posts);   // drawings of the Plaza; a click shows one large
void player_row_avatar(const J& player, float r, bool dot = true);   // picture and presence, at the cursor
ImVec4 presence_colour(const string& status);
string presence_text(const J& player);
bool stage_card(int64_t stage, float w, float h, const string& name);
void pages_free();
void telemetry_after_game();
void telemetry_ask();                // the question, once
// questions.cpp
void questions_init();
void questions_frame();              // keyboard and mouse opponents (once), the shaders before a game
void name_ask(const string& name, const string& discord, bool own, int most);   // the window to change one's nickname
void play_game(bool online);              // the Play button: that question first when it is due
bool play_asks();                    // the game waits for its answer
void crash_seen();                   // the game has just crashed: its report leaves by itself, or the question in front of everything
void report_done(bool ok);           // (game.cpp: the report has left, or not)
bool report_can();                   // someone is signed in to a server
void settings_category(const string& id);

// ---------------------------------------------------------------- settings.cpp, controls.cpp, tools.cpp
void set_card(const char* id, const char* title, const ImVec4& c);   // (card_end() closes it)
void set_row(const string& label, const string& help, float width, const std::function<void(float)>& control, float height = 40);   // width: of the control, on screen
bool set_toggle(const string& label, const string& help, bool* v);
void setting_row(const char* key);
string setting_get(const char* key);
void setting_set(const char* key, const string& v);
string gpu_name();                   // from the game's last log
string log_value(const char* mark);  // what follows mark on its line in that log
void controls_page();
bool controls_event(const SDL_Event& e);   // (a key or button being chosen)
void tools_page();
string backup_saves(const string& why);   // where the copy is; "" nothing to copy; "!..." why it failed
void telemetry_page();
void diagnostics_page();
