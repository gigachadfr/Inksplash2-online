// Inksplash2 launcher (Windows and Linux): one program, two modes.
//   - install wizard: no install.json next to the program (the downloaded Inksplash2-Setup); it asks for the install folder
//     and the player's game files, downloads Python and the project, runs tools/install/setup.py (which builds the game and
//     copies this program into the install folder as Inksplash2(.exe)), then makes the shortcuts;
//   - launcher: install.json next to the program; account (Discord through inksplash2-login), settings, updates, Play.
// SDL3 + Dear ImGui (SDL renderer). Everything the OS does differently is in platform.cpp.
#pragma once
#include <SDL3/SDL.h>
#include "imgui.h"

#include <atomic>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace fs = std::filesystem;
using std::string;
using std::vector;
using Env = vector<std::pair<string, string>>;

extern const char* kVersion;
extern const bool kDevBuild;   // build_launcher.sh dev: leaves the desktop alone (file type, shortcuts, one at a time)
extern int g_shot_page;   // --shot --page N (tests): the page to show, else -1
extern bool g_shot_lang_menu;   // --lang-menu (tests): the language menu open
extern uint64_t g_shot_id;      // --id N, --tab NAME (tests): what the page shows
extern string g_shot_tab, g_shot_menu;

// ---------------------------------------------------------------- helpers (ui.cpp)
string trim(string s);
string read_file(const string& p, size_t max = 1 << 20);
bool write_file(const string& p, const string& data);   // (via a temporary file, then renamed)
string human(double bytes, double k = 1024);   // (k = 1000: as phones count)
string fmt_dec(double v, int digits);   // 45,3 (fmt.cpp)
string now_stamp(const char* fmt = "%Y%m%d-%H%M%S");
bool starts_with(const string& s, const string& p);
string lower(string s);
string json_str(const string& json, const string& key);   // first "key": "value" (flat files: install.json, manifest)
void lg(const char* fmt, ...);
string sha256_file(const string& path);
fs::path u8path(const string& s);
string path_str(const fs::path& p);   // UTF-8

// ---------------------------------------------------------------- languages (i18n.cpp, texts in i18n.txt)
struct UiLang {
    const char *code, *name, *flag, *base;   // base: the i18n.txt column
};
extern string g_lang;   // the interface's language (a UiLang code)
const vector<UiLang>& ui_langs();
const UiLang& ui_lang_info(const string& code);
const char* T(const char* key);        // the text of key in g_lang (key itself when it is not one: literals pass through)
string TF(const char* key, ...);       // T(key) with its %s / %d filled
string system_lang();
void i18n_init();                      // after C.load: ui_lang, else the system's language
void set_ui_lang(const string& code);
void draw_flag(ImDrawList* dl, ImVec2 pos, ImVec2 size, const char* flag);
bool lang_button(bool with_name, float width = 0);   // the flag button and its menu; true when the language changed

// ---------------------------------------------------------------- platform.cpp
namespace plat {
string exe_path();
string exe_dir();
string state_dir();        // saves, logs, account: %APPDATA%\Inksplash2 / ~/.local/share/inksplash2
string home_dir();
string desktop_dir();
string default_install_dir();
uint64_t free_bytes(const string& path);
uint64_t ram_bytes();
bool is_windows();
// Runs a program and waits; each output line (stdout + stderr) goes to on_line. pid_out (optional) receives a handle for
// kill(). kill_tree_on_exit: the child and its children die with this program (installs), not for the game.
// Windows gives a new program every inheritable handle of the moment: two programs started at once would each keep the
// other's output open, and its reader would wait for both. Held from the pipe's making to the closing of the child's ends.
std::mutex& spawn_lock();
int run(const vector<string>& argv, const Env& env, const string& cwd, const std::function<void(const string&)>& on_line,
        std::atomic<intptr_t>* pid_out = nullptr, bool kill_tree_on_exit = true);
void kill(intptr_t pid);
// Starts a program and returns at once (opening a file browser...)
bool spawn_detached(const vector<string>& argv);
void open_path(const string& path);   // a folder or file in the file manager
void open_url(const string& url);
// shortcuts to target (the launcher): desktop and/or the start menu / applications menu; icon_png: the app icon (Linux)
string make_shortcuts(const string& target, bool desktop, bool menu, const string& icon_png);
// which of those shortcuts start target (the launcher of an install about to move)
void shortcuts_to(const string& target, bool& desktop, bool& menu);
// for an install that moves (move.cpp): are the two folders on one disk (b may not exist yet)
bool same_volume(const string& a, const string& b);
bool is_dir_link(const string& path);   // Windows: a folder that is a junction or a link
// one file with its date and rights; on_bytes(copied so far) may be null, false stops. "" when done, else why not
string copy_file(const string& from, const string& to, const std::function<bool(int64_t)>& on_bytes);
void flush_disk(const string& path);   // what was written near path is really on its disk
// .inkshaders files: the launcher's icon, opened by it (--open FILE); for this user only (platform.cpp)
void register_file_type(const string& launcher, const string& icon_png, const string& type_name);
string exe_name(const string& base);  // base + ".exe" on Windows
bool runs(const string& base);       // is a program of this name running, started by anyone
void set_executable(const string& path);

// ---- desktop.cpp
// a program that stays and is talked to line by line (inksplash2-login -agent); it ends with this one
class Child {
public:
    ~Child() { stop(); }
    bool start(const vector<string>& argv, std::function<void(const string&)> on_line);   // (on_line: from a thread)
    bool write(const string& text);
    bool alive() const;
    void stop();   // (its input is closed, then it is ended if it does not leave)
private:
    struct Impl;
    Impl* d = nullptr;
};
// one launcher at a time: false when another one is running, which gets message (a line: "show", "open FILE");
// on_message: what the next ones send (from a thread)
bool single_instance(const string& message, std::function<void(const string&)> on_message);
void single_instance_end();
// the icon next to the clock and its menu; false when this system has none. on_open: a click on it
struct TrayItem { string label; std::function<void()> run; };
bool tray_show(const string& tooltip, std::function<void()> on_open, const vector<TrayItem>& items);
bool tray_visible();
void tray_hide();
void notify(const string& title, const string& text, const string& icon_png, std::function<void()> on_click);   // on the desktop (on_click: main thread)
void desktop_pump();   // (main thread, often: clicks on the icon and on notifications)
void on_main(std::function<void()> f);   // f run by the next desktop_pump, from any thread
}

// ---------------------------------------------------------------- jobs (ui.cpp): one long task at a time, output kept
struct Job {
    string title;
    std::atomic<bool> running{false}, done{false}, cancelled{false};
    std::atomic<int> status{0};
    std::atomic<intptr_t> pid{0};
    std::mutex mu;
    std::deque<string> lines;
    string step_text, error_text;     // from "@@step" / "@@error" lines
    std::atomic<int> step{0}, steps{0};
    std::atomic<int64_t> prog_done{0}, prog_total{0};
    string link;                       // an https link printed by the task (Discord sign-in)
    vector<string> machine;            // other "@@..." lines, without the @@ ("file ...", "update ...")
    void push(const string& l);
    void reset(const string& t);
    vector<string> tail(size_t n);
};
extern Job g_job;
extern bool g_job_echo;   // job output also printed (--install without a window)
// run a function on a thread as the current job; returns false when one is already running. A job that yields (the preparation of the
// shaders) is stopped by the next one asked for, which starts right after it; its on_done then sees the status JOB_GAVE_WAY
enum { JOB_GAVE_WAY = -1000 };
bool job_start(const string& title, std::function<int(Job&)> fn, std::function<void(Job&)> on_done = nullptr, bool yields = false);
bool job_yields();   // the current one gives way
bool job_busy();     // a job runs that the player has to wait for
int job_run(Job& j, const vector<string>& argv, const Env& env = {}, const string& cwd = "");   // one program inside a job
void job_cancel();

// ---------------------------------------------------------------- downloads (ui.cpp)
string manifest();                                    // tools/install/manifest.json (embedded; INKSPLASH_MANIFEST=file)
string json_obj(const string& json, const string& key);   // the {...} after "key" (strings and nesting respected)
bool mf_file(const string& key, string& url, string& sha);   // files.<key> of this system; url built from release_base
string sys_tool(const string& name);                  // curl / tar: the ones of Windows (System32), or of the PATH
// url -> dst (sha256-checked when sha is not empty; a matching dst is kept). INKSPLASH_DEV_RELEASE=folder: a file of
// that name there is copied instead (tests before a release is published). 0 = ok
int download(Job& j, const string& url, const string& sha, const string& dst);

// ---------------------------------------------------------------- config (launcher.ini in the state folder)
struct Config {
    std::map<string, string> kv;
    string path;
    bool dirty = false;
    string get(const string& k, const string& d = "") const;
    bool on(const string& k, bool d = false) const;
    void set(const string& k, const string& v);
    void load(const string& p);
    void save();
};
extern Config C;

// ---------------------------------------------------------------- UI (ui.cpp; the look and the controls: widgets.h)
extern SDL_Window* g_win;
extern SDL_Renderer* g_ren;
extern float g_scale;
extern const ImVec4 COL_INK, COL_PINK, COL_PURPLE, COL_WARN, COL_BAD, COL_OK, COL_DIM;
void style();
void load_fonts();
void text_col(const ImVec4& c, const char* fmt, ...);
void heading(const char* t, const char* sub = nullptr);
void job_panel(float height);   // progress bar + the last output lines of g_job
float job_progress(string* label = nullptr);   // 0..1 over all its steps, -1 when it cannot be known; label: the step
void confirm(const string& text, std::function<void()> yes);
void draw_confirm();
// file dialogs (SDL3: native on Windows, the desktop portal on Linux); the result arrives on a later frame
void pick_file(const string& id, const char* filter_name, const char* patterns, bool many, const string& start);
void pick_folder(const string& id, const string& start);
void pick_save(const string& id, const char* filter_name, const char* patterns, const string& start);   // (save dialog)
bool picked(const string& id, vector<string>& out);   // true once, when the dialog for id returned something
SDL_Texture* icon_texture(int* w, int* h);

// ---------------------------------------------------------------- the two modes
struct Install {
    string dir;         // the install folder (where install.json is)
    string source, python, game, exe, login, server, repo, language, built;
    bool ok = false;
};
extern Install I;
bool load_install(const string& dir);
// tools.cpp: copies an older install's shader cache (found from a folder of it) into game_dir/cache; the message
// to show ("" when quiet and nothing was found)
string import_shader_cache(const string& from, const string& game_dir, bool quiet);
int shader_file_cli(bool export_, const string& file);   // the cache to / from one .inkshaders file, without a window
extern string g_open_file;   // (main.cpp: --open FILE / a .inkshaders file given: imported once the launcher is up)
string ipath(const string& rel);   // a path of install.json made absolute
string state(const string& rel);   // plat::state_dir() + "/" + rel

// game.cpp: the game, started the way Play.bat / inksplash2.sh do
struct Game {
    std::atomic<bool> starting{false}, running{false}, ended{false}, crashed{false}, stopped{false};
    std::atomic<intptr_t> pid{0};
    std::atomic<int> code{0};
    std::mutex mu;
    std::atomic<int> report{0};       // the crash report: REPORT_...
    string status, link, short_log;   // link: the Discord sign-in page while inksplash2-login waits
    vector<string> lines;             // inksplash2-login's output
};
extern Game G;
void game_start(bool online);
void game_stop();
enum { REPORT_NONE, REPORT_SENDING, REPORT_SENT, REPORT_FAILED };
void send_report(bool last_crash);   // the logs kept when the game crashed, else those of the last game as they are now
string account_name();   // online/account.txt name= (never the token)
bool signed_in();
void settings_env(Env& env);   // settings.cpp: the launcher's settings as environment variables
Env game_env();                // what the game is started with (without the account's part)
void env_set(Env& e, const string& k, const string& v);

// move.cpp: the install to another folder
string move_target(const string& picked, string& problem);   // the folder it would get; problem: "" when it can go there
int move_run(Job& j, const string& to);
bool rename_patient(const fs::path& a, const fs::path& b, std::error_code& ec);
int dlc_cli(const vector<string>& files, const string& keys);   // dlc.cpp
bool move_finish();     // at the launcher's start: deletes the old folder of a move that just ended; true when there was one
string move_note();     // what to show about it

void wizard_init();
void wizard_frame();
bool wizard_finished(string& launcher_path);
int wizard_headless(const vector<string>& args);   // --install DIR ...: the install without a window   // true when the user asked to open the launcher

void launcher_init();
bool launcher_start_hidden();
void launcher_go(int page, uint64_t id, const string& tab);   // (the tests: main.cpp --script)
void launcher_frame();
bool launcher_event(const SDL_Event& e);  // true: taken (a key being chosen in the settings, the replay's keys), not for the interface
void launcher_quit_request(bool& quit);   // closing the window: out of the way, or leaving (the player's choice)
void launcher_frame_hidden(bool& quit);   // instead of launcher_frame while the window is hidden
void launcher_message(const string& m);   // from another launcher just started: "show", "open FILE"
string launcher_relaunch_target();        // after an update / a repair: the launcher to start on exit, else ""
void launcher_end();
void rebuild_leave();   // the launcher closes: an unfinished build goes on at the next start
extern string g_move_to;                  // (updates.cpp: where the install was just moved)
void start_shader_import_file(const string& from);   // tools.cpp
void settings_init();                     // settings.cpp
void settings_save();
void settings_frame();   // takes over what the game's own menu changed
string online_dir();                      // accounts.cpp: the account in use: its sign-in files...
string userdata_dir();                    // ...and its save
