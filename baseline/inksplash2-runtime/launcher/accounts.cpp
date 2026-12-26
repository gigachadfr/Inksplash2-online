// The accounts signed in on this PC. The first one uses userdata/ (the save) and online/ (the sign-in) of the state folder,
// as every launcher before did; the others have accounts/<id>/userdata and accounts/<id>/online. accounts.json holds the
// list (names and pictures only: the credentials stay in the online folders, written by inksplash2-login).
#include "shell.h"

#include <algorithm>
#include <fstream>
#include <random>

namespace {
vector<Acct> g_all;
std::atomic<bool> g_login{false};
string list_path() { return state("accounts.json"); }
void save_list() {
    string o = "[";
    for (auto& a : g_all)
        o += string(o.size() > 1 ? ",\n " : "\n ") + "{\"id\":" + json_quote(a.id) + ",\"name\":" + json_quote(a.name) + ",\"pid\":" + std::to_string(a.pid) + ",\"avatar\":" + json_quote(a.avatar) + "}";
    write_file(list_path(), o + "\n]\n");
}
Acct* find(const string& id) {
    for (auto& a : g_all)
        if (a.id == id) return &a;
    return nullptr;
}
string name_in(const string& dir) {   // online/account.txt: name=... (the token in it is never shown)
    std::ifstream f(u8path(dir + "/online/account.txt"));
    string l;
    while (std::getline(f, l))
        if (starts_with(l, "name=")) return trim(l.substr(5));
    return "";
}
string nsa_in(const string& dir) {
    std::ifstream f(u8path(dir + "/online/account.txt"));
    string l;
    while (std::getline(f, l))
        if (starts_with(l, "nsa_id=")) return trim(l.substr(7));
    return "";
}
bool in_dir(const string& dir) {
    std::error_code ec;
    return fs::exists(u8path(dir + "/online/credential"), ec);
}
void refresh_list() {
    for (auto& a : g_all) {
        a.in = in_dir(account_dir(a.id));
        if (string n = name_in(account_dir(a.id)); a.in && !n.empty()) a.name = n;
    }
}
}  // namespace

string account_dir(const string& id) { return id.empty() ? state("") : state("accounts/" + id); }
string online_dir() { return account_dir(account().id) + "/online"; }
string userdata_dir() { return account_dir(account().id) + "/userdata"; }
const vector<Acct>& accounts() { return g_all; }
const Acct& account() {
    static const Acct first;
    Acct* a = find(C.get("account"));
    if (!a) a = find("");
    return a ? *a : first;
}
string account_name() { return account().in ? account().name : ""; }
bool signed_in() { return account().in; }

void accounts_load() {
    g_all.clear();
    J j = json_parse(read_file(list_path()));
    for (size_t i = 0; i < j.size(); i++) {
        const J& x = j.at(i);
        string id = x["id"].str();
        if (id.find_first_not_of("0123456789abcdef") != string::npos || find(id)) continue;
        g_all.push_back({id, x["name"].str(), x["avatar"].str(), x["pid"].u(), false});
    }
    if (!find("")) g_all.insert(g_all.begin(), Acct{});
    refresh_list();
}

void account_use(const string& id) {
    if (id == account().id || !find(id)) return;
    if (G.running || G.starting) { toast(TK_INFO, T("acct.not_now")); return; }
    C.set("account", id);
    C.save();
    lg("account: %s", id.empty() ? "first" : id.c_str());
    net::start();
    cloud_account_changed();
    go(route().page == PG_REPLAY ? PG_PROFILE : route().page);
    toast(TK_OK, TF("acct.now", account().name.empty() ? T("acc.unknown") : account().name.c_str()));
}
void account_seen(const string& name, uint64_t pid, const string& avatar) {
    Acct* a = find(account().id);
    if (!a || (a->name == name && a->pid == pid && a->avatar == avatar)) return;
    if (!name.empty()) a->name = name;
    a->pid = pid;
    a->avatar = avatar;
    save_list();
}

bool login_running() { return g_login; }
// inksplash2-login into dir; then, on the main thread, done(ok)
static void login_into(const string& dir, bool relogin, const char* title, std::function<void(bool)> done) {
    if (g_job.running) { toast(TK_INFO, T("job.busy")); return; }
    std::error_code ec;
    fs::create_directories(u8path(dir + "/online"), ec);
    g_login = true;
    bool ok = job_start(T(title), [dir, relogin](Job& j) -> int {
        vector<string> a = {ipath(I.login), "-server", I.server, "-state", dir + "/online"};
        if (relogin) a.push_back("-relogin");
        if (getenv("INKSPLASH_INSECURE")) a.push_back("-insecure");
        return job_run(j, a);
    }, [done](Job& j) {
        bool good = j.status == 0;
        plat::on_main([good, done] {
            g_login = false;
            if (good) g_job.done = false;   // (nothing to read: the account shows it)
            done(good);
        });
    });
    if (!ok) g_login = false;
}
void start_login(bool relogin) {
    login_into(account_dir(account().id), relogin, relogin ? "job.relogin" : "job.login", [](bool ok) {
        refresh_list();
        save_list();
        if (!ok) return;
        net::start();
        cloud_account_changed();
        show_window();
        toast(TK_OK, TF("home.signed_in", account().name.c_str()));
    });
}
void account_add() {
    if (G.running || G.starting) { toast(TK_INFO, T("acct.not_now")); return; }
    if (!account().in) { start_login(false); return; }
    std::random_device rd;
    char id[17];
    snprintf(id, sizeof id, "%08x%08x", (unsigned)rd(), (unsigned)rd());
    string nid = id, dir = account_dir(nid);
    login_into(dir, true, "job.add_account", [nid, dir](bool ok) {
        std::error_code ec;
        string nsa = nsa_in(dir);
        const Acct* same = nullptr;
        for (auto& a : g_all)
            if (ok && !nsa.empty() && nsa_in(account_dir(a.id)) == nsa) same = &a;
        if (!ok || same) {   // (not signed in, or an account already here: the new, still empty folder goes)
            string use = same ? same->id : "";
            fs::remove_all(u8path(dir), ec);
            if (!same) return;
            show_window();
            toast(TK_INFO, T("acct.same"));
            account_use(use);
            return;
        }
        g_all.push_back({nid, name_in(dir), "", 0, true});
        save_list();
        show_window();
        account_use(nid);
    });
}
void account_sign_out(const string& id) {
    std::error_code ec;
    for (const char* f : {"credential", "account.txt", "online.env"}) fs::remove(u8path(account_dir(id) + "/online/" + f), ec);
    refresh_list();
    save_list();
    lg("signed out");
    if (id == account().id) {
        net::start();
        cloud_account_changed();
    }
}
void account_forget(const string& id) {   // (its save stays on the disk, in accounts/<id>)
    if (id.empty()) return;
    if (id == account().id) account_use("");
    account_sign_out(id);
    g_all.erase(std::remove_if(g_all.begin(), g_all.end(), [&](const Acct& a) { return a.id == id; }), g_all.end());
    save_list();
}
