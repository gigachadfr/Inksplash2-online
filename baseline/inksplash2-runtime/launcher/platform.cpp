// Everything the launcher does differently on Windows and Linux: paths, child processes, shortcuts.
#include "common.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <tlhelp32.h>
#include <shobjidl.h>
#include <objbase.h>
#else
#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/wait.h>
#include <unistd.h>
#if defined(__linux__)
#include <sys/prctl.h>
#endif
extern char** environ;
#endif

namespace plat {

#ifdef _WIN32
static std::wstring W(const string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n);
    return w;
}
static string U(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    string s(n, 0);
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), &s[0], n, nullptr, nullptr);
    return s;
}
static string known_folder(REFKNOWNFOLDERID id) {
    PWSTR p = nullptr;
    string r;
    if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &p))) r = U(p);
    if (p) CoTaskMemFree(p);
    return r;
}
#endif

bool is_windows() {
#ifdef _WIN32
    return true;
#else
    return false;
#endif
}

string exe_name(const string& base) { return is_windows() ? base + ".exe" : base; }
bool runs(const string& base) {
#ifdef _WIN32
    HANDLE h = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (h == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W e = {};
    e.dwSize = sizeof e;
    const std::wstring want = W(exe_name(base));
    bool found = false;
    for (BOOL ok = Process32FirstW(h, &e); ok && !found; ok = Process32NextW(h, &e)) found = _wcsicmp(e.szExeFile, want.c_str()) == 0;
    CloseHandle(h);
    return found;
#else
    std::error_code ec;
    for (auto& d : fs::directory_iterator("/proc", ec)) {
        const string n = d.path().filename().string();
        if (n.empty() || !isdigit((unsigned char)n[0])) continue;
        string c = read_file("/proc/" + n + "/comm");
        while (!c.empty() && c.back() == '\n') c.pop_back();
        if (c == base.substr(0, 15)) return true;
    }
    return false;
#endif
}

string exe_path() {
#ifdef _WIN32
    wchar_t b[32768];
    DWORD n = GetModuleFileNameW(nullptr, b, 32768);
    return U(std::wstring(b, n));
#else
    char b[4096];
    ssize_t n = readlink("/proc/self/exe", b, sizeof b - 1);
    return n > 0 ? string(b, n) : "";
#endif
}
string exe_dir() { return path_str(u8path(exe_path()).parent_path()); }

string home_dir() {
#ifdef _WIN32
    return known_folder(FOLDERID_Profile);
#else
    const char* h = getenv("HOME");
    return h && *h ? h : "/tmp";
#endif
}

string state_dir() {
#ifdef _WIN32
    string a = known_folder(FOLDERID_RoamingAppData);
    return (a.empty() ? home_dir() : a) + "\\Inksplash2";
#else
    if (const char* s = getenv("INKSPLASH_STATE"); s && *s) return s;
    const char* x = getenv("XDG_DATA_HOME");
    return (x && *x ? string(x) : home_dir() + "/.local/share") + "/inksplash2";
#endif
}

string desktop_dir() {
#ifdef _WIN32
    return known_folder(FOLDERID_Desktop);
#else
    // xdg-user-dirs (a "Bureau" folder on a French desktop), else ~/Desktop
    string cfg = getenv("XDG_CONFIG_HOME") && *getenv("XDG_CONFIG_HOME") ? getenv("XDG_CONFIG_HOME") : home_dir() + "/.config";
    string f = read_file(cfg + "/user-dirs.dirs", 1 << 16);
    size_t p = f.find("XDG_DESKTOP_DIR=\"");
    if (p != string::npos) {
        size_t a = p + 17, b = f.find('"', a);
        string d = f.substr(a, b - a);
        if (starts_with(d, "$HOME")) d = home_dir() + d.substr(5);
        if (!d.empty()) return d;
    }
    return home_dir() + "/Desktop";
#endif
}

string default_install_dir() {
#ifdef _WIN32
    // (the build tools want a path without spaces or accents: the user's profile folder may have both)
    wchar_t sys[MAX_PATH];
    GetSystemDirectoryW(sys, MAX_PATH);
    return U(std::wstring(sys, 3)) + "Inksplash2";   // "C:\Inksplash2"
#else
    return home_dir() + "/Games/Inksplash2";
#endif
}

uint64_t free_bytes(const string& path) {
    fs::path p = u8path(path);
    std::error_code ec;
    while (!p.empty() && !fs::exists(p, ec)) p = p.parent_path();
    if (p.empty()) return 0;
    auto sp = fs::space(p, ec);
    return ec ? 0 : sp.available;
}

uint64_t ram_bytes() {
#ifdef _WIN32
    MEMORYSTATUSEX m{};
    m.dwLength = sizeof m;
    GlobalMemoryStatusEx(&m);
    return m.ullTotalPhys;
#else
    return (uint64_t)sysconf(_SC_PAGE_SIZE) * (uint64_t)sysconf(_SC_PHYS_PAGES);
#endif
}

void set_executable(const string& path) {
#ifndef _WIN32
    struct stat st;
    if (stat(path.c_str(), &st) == 0) chmod(path.c_str(), st.st_mode | 0111);
#else
    (void)path;
#endif
}

// ---------------------------------------------------------------- child processes
static void split_lines(string& part, const char* b, size_t n, const std::function<void(const string&)>& on_line) {
    part.append(b, n);
    size_t s = 0;
    for (;;) {
        size_t e = part.find_first_of("\r\n", s);
        if (e == string::npos) break;
        if (e > s && on_line) on_line(part.substr(s, e - s));
        s = e + 1;
    }
    part.erase(0, s);
}

#ifdef _WIN32
static std::wstring quote_arg(const std::wstring& a) {
    if (!a.empty() && a.find_first_of(L" \t\"") == std::wstring::npos) return a;
    std::wstring o = L"\"";
    size_t bs = 0;
    for (wchar_t c : a) {
        if (c == L'\\') { bs++; continue; }
        if (c == L'"') { o.append(bs * 2 + 1, L'\\'); bs = 0; o += c; continue; }
        o.append(bs, L'\\'); bs = 0; o += c;
    }
    o.append(bs * 2, L'\\');
    return o + L"\"";
}
static std::wstring env_block(const Env& env) {
    std::map<std::wstring, std::wstring> m;   // (Windows names are case-insensitive: keyed upper-case, original kept)
    std::map<std::wstring, std::wstring> orig;
    wchar_t* e = GetEnvironmentStringsW();
    for (wchar_t* p = e; *p; p += wcslen(p) + 1) {
        std::wstring kv = p;
        size_t q = kv.find(L'=', 1);
        if (q == std::wstring::npos) continue;
        std::wstring k = kv.substr(0, q), K = k;
        for (auto& c : K) c = towupper(c);
        m[K] = kv.substr(q + 1); orig[K] = k;
    }
    FreeEnvironmentStringsW(e);
    for (auto& [k, v] : env) {   // ("-NAME": NAME removed)
        bool del = !k.empty() && k[0] == '-';
        std::wstring wk = W(del ? k.substr(1) : k), K = wk;
        for (auto& c : K) c = towupper(c);
        if (del) { m.erase(K); orig.erase(K); continue; }
        m[K] = W(v); orig[K] = wk;
    }
    std::wstring b;
    for (auto& [K, v] : m) { b += orig[K] + L"=" + v; b.push_back(0); }
    b.push_back(0);
    return b;
}
#endif

std::mutex& spawn_lock() {
    static std::mutex m;
    return m;
}

int run(const vector<string>& argv, const Env& env, const string& cwd, const std::function<void(const string&)>& on_line,
        std::atomic<intptr_t>* pid_out, bool kill_tree_on_exit) {
    if (argv.empty()) return -1;
#ifdef _WIN32
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
    HANDLE rd = nullptr, wr = nullptr;
    std::unique_lock<std::mutex> spawning(spawn_lock());
    if (!CreatePipe(&rd, &wr, &sa, 0)) return -1;
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    HANDLE nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
    STARTUPINFOW si{};
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = wr; si.hStdError = wr; si.hStdInput = nul;
    std::wstring cmd;
    for (size_t i = 0; i < argv.size(); i++) cmd += (i ? L" " : L"") + quote_arg(W(argv[i]));
    std::wstring envb = env_block(env), wcwd = W(cwd);
    PROCESS_INFORMATION pi{};
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    if (job) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION li{};
        if (kill_tree_on_exit) li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        else li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_BREAKAWAY_OK;
        SetInformationJobObject(job, JobObjectExtendedLimitInformation, &li, sizeof li);
    }
    BOOL ok = CreateProcessW(nullptr, &cmd[0], nullptr, nullptr, TRUE, CREATE_UNICODE_ENVIRONMENT | CREATE_NO_WINDOW | CREATE_SUSPENDED,
                             envb.data(), cwd.empty() ? nullptr : wcwd.c_str(), &si, &pi);
    DWORD err = ok ? 0 : GetLastError();
    CloseHandle(wr);
    if (nul != INVALID_HANDLE_VALUE) CloseHandle(nul);
    spawning.unlock();
    if (!ok) {
        CloseHandle(rd);
        if (job) CloseHandle(job);
        if (on_line) on_line(TF("c.cant_start", argv[0].c_str(), std::to_string(err).c_str()));
        return -1;
    }
    if (job) AssignProcessToJobObject(job, pi.hProcess);
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    if (pid_out) *pid_out = (intptr_t)job;
    char b[4096];
    DWORD n;
    string part;
    while (ReadFile(rd, b, sizeof b, &n, nullptr) && n) split_lines(part, b, n, on_line);
    if (!part.empty() && on_line) on_line(part);
    CloseHandle(rd);
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 0;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    if (pid_out) *pid_out = 0;
    if (job) CloseHandle(job);
    return (int)code;
#else
    int fds[2];
    if (pipe2(fds, O_CLOEXEC) != 0) return -1;   // (a program another thread starts now must not keep our end open)
    pid_t parent = getpid();
    // (the message is made before fork, split around the error's place: the child only writes it)
    string cant = TF("c.cant_start", argv[0].c_str(), "\x01");
    size_t cut = cant.find('\x01');
    string cant_pre = cant.substr(0, cut), cant_post = cut == string::npos ? "" : cant.substr(cut + 1);
    pid_t pid = fork();
    if (pid == 0) {
        setpgid(0, 0);
#if defined(__linux__)
        if (kill_tree_on_exit) prctl(PR_SET_PDEATHSIG, SIGTERM);
        if (getppid() != parent) _exit(127);
#endif
        int nul = open("/dev/null", O_RDONLY);
        if (nul >= 0) dup2(nul, 0);
        dup2(fds[1], 1); dup2(fds[1], 2); close(fds[0]); close(fds[1]);
        for (auto& [k, v] : env) {
            if (!k.empty() && k[0] == '-') unsetenv(k.c_str() + 1);
            else setenv(k.c_str(), v.c_str(), 1);
        }
        if (!cwd.empty() && chdir(cwd.c_str()) != 0) _exit(126);
        vector<char*> a;
        for (auto& s : argv) a.push_back(const_cast<char*>(s.c_str()));
        a.push_back(nullptr);
        execvp(a[0], a.data());
        fprintf(stderr, "%s%s%s\n", cant_pre.c_str(), strerror(errno), cant_post.c_str());
        _exit(127);
    }
    close(fds[1]);
    if (pid < 0) { close(fds[0]); return -1; }
    if (pid_out) *pid_out = pid;
    char b[4096];
    ssize_t n;
    string part;
    while ((n = read(fds[0], b, sizeof b)) > 0 || (n < 0 && errno == EINTR))
        if (n > 0) split_lines(part, b, (size_t)n, on_line);
    if (!part.empty() && on_line) on_line(part);
    close(fds[0]);
    int st = 0;
    while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
    if (pid_out) *pid_out = 0;
    return WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st);
#endif
}

void kill(intptr_t pid) {
    if (!pid) return;
#ifdef _WIN32
    TerminateJobObject((HANDLE)pid, 1);
#else
    ::kill(-(pid_t)pid, SIGTERM);
#endif
}

bool spawn_detached(const vector<string>& argv) {
    if (argv.empty()) return false;
#ifdef _WIN32
    std::wstring cmd;
    for (size_t i = 0; i < argv.size(); i++) cmd += (i ? L" " : L"") + quote_arg(W(argv[i]));
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, &cmd[0], nullptr, nullptr, FALSE, DETACHED_PROCESS, nullptr, nullptr, &si, &pi)) return false;
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    return true;
#else
    pid_t pid = fork();
    if (pid == 0) {
        setsid();
        if (fork() == 0) {
            vector<char*> a;
            for (auto& s : argv) a.push_back(const_cast<char*>(s.c_str()));
            a.push_back(nullptr);
            execvp(a[0], a.data());
            _exit(127);
        }
        _exit(0);
    }
    if (pid > 0) waitpid(pid, nullptr, 0);
    return pid > 0;
#endif
}

void open_url(const string& url) { SDL_OpenURL(url.c_str()); }

void open_path(const string& path) {
#ifdef _WIN32
    ShellExecuteW(nullptr, L"open", W(path).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#else
    spawn_detached({"xdg-open", path});
#endif
}

// ---------------------------------------------------------------- shortcuts
#ifdef _WIN32
static bool make_lnk(const string& lnk, const string& target, const string& dir) {
    IShellLinkW* sl = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW, (void**)&sl))) return false;
    sl->SetPath(W(target).c_str());
    sl->SetWorkingDirectory(W(dir).c_str());
    sl->SetDescription(L"Splatoon 2 (Inksplash2)");
    sl->SetIconLocation(W(target).c_str(), 0);
    IPersistFile* pf = nullptr;
    bool ok = false;
    if (SUCCEEDED(sl->QueryInterface(IID_IPersistFile, (void**)&pf))) {
        ok = SUCCEEDED(pf->Save(W(lnk).c_str(), TRUE));
        pf->Release();
    }
    sl->Release();
    return ok;
}
#endif

string make_shortcuts(const string& target, bool desktop, bool menu, const string& icon_png) {
    string err;
#ifdef _WIN32
    (void)icon_png;
    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    string dir = path_str(u8path(target).parent_path());
    if (desktop) {
        string d = desktop_dir();
        if (d.empty() || !make_lnk(d + "\\Inksplash2.lnk", target, dir)) err += string(T("sc.desktop_fail")) + " ";
    }
    if (menu) {
        string m = known_folder(FOLDERID_Programs);
        if (m.empty() || !make_lnk(m + "\\Inksplash2.lnk", target, dir)) err += string(T("sc.menu_fail")) + " ";
    }
    if (SUCCEEDED(hr)) CoUninitialize();
#else
    string xdg = getenv("XDG_DATA_HOME") && *getenv("XDG_DATA_HOME") ? getenv("XDG_DATA_HOME") : home_dir() + "/.local/share";
    string entry = "[Desktop Entry]\nType=Application\nName=Inksplash2\nGenericName=Splatoon 2\nComment=Splatoon 2 (Inksplash2)\n"
                   "Exec=\"" + target + "\"\nPath=" + path_str(u8path(target).parent_path()) + "\nIcon=" + icon_png +
                   "\nStartupWMClass=inksplash2-launcher\nCategories=Game;\nTerminal=false\n";
    if (menu) {
        std::error_code ec;
        fs::create_directories(xdg + "/applications", ec);
        string p = xdg + "/applications/inksplash2-launcher.desktop";
        if (!write_file(p, entry)) err += string(T("sc.menu_fail")) + " ";
        else set_executable(p);
        spawn_detached({"update-desktop-database", xdg + "/applications"});
    }
    if (desktop) {
        string d = desktop_dir();
        std::error_code ec;
        fs::create_directories(d, ec);
        string p = d + "/inksplash2.desktop";
        if (!write_file(p, entry)) err += string(T("sc.desktop_fail")) + " ";
        else {
            set_executable(p);
            // (GNOME: a launcher on the desktop must be marked trusted, else it shows as a text file)
            spawn_detached({"gio", "set", p, "metadata::trusted", "true"});
        }
    }
#endif
    return err;
}

void shortcuts_to(const string& target, bool& desktop, bool& menu) {
    auto same = [&](const string& p) {
        std::error_code ec;
        return !p.empty() && fs::equivalent(u8path(p), u8path(target), ec) && !ec;
    };
#ifdef _WIN32
    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    auto starts = [](const string& lnk) -> string {
        IShellLinkW* sl = nullptr;
        if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW, (void**)&sl))) return "";
        IPersistFile* pf = nullptr;
        wchar_t b[MAX_PATH] = L"";
        if (SUCCEEDED(sl->QueryInterface(IID_IPersistFile, (void**)&pf))) {
            if (SUCCEEDED(pf->Load(W(lnk).c_str(), STGM_READ))) sl->GetPath(b, MAX_PATH, nullptr, SLGP_RAWPATH);
            pf->Release();
        }
        sl->Release();
        return U(b);
    };
    desktop = same(starts(desktop_dir() + "\\Inksplash2.lnk"));
    menu = same(starts(known_folder(FOLDERID_Programs) + "\\Inksplash2.lnk"));
    if (SUCCEEDED(hr)) CoUninitialize();
#else
    auto starts = [](const string& entry) -> string {   // Exec="..."
        string f = read_file(entry, 1 << 16);
        size_t a = f.find("\nExec=\"");
        return a == string::npos ? "" : f.substr(a + 7, f.find('"', a + 7) - a - 7);
    };
    string xdg = getenv("XDG_DATA_HOME") && *getenv("XDG_DATA_HOME") ? getenv("XDG_DATA_HOME") : home_dir() + "/.local/share";
    desktop = same(starts(desktop_dir() + "/inksplash2.desktop"));
    menu = same(starts(xdg + "/applications/inksplash2-launcher.desktop"));
#endif
}

// ---------------------------------------------------------------- an install that moves (move.cpp)
static fs::path nearest(const string& p) {   // the path, or its closest parent that exists
    std::error_code ec;
    fs::path d = u8path(p);
    while (!fs::exists(d, ec) && d.has_relative_path()) d = d.parent_path();
    return d;
}
bool same_volume(const string& a, const string& b) {
#ifdef _WIN32
    auto vol = [](const string& p) {
        wchar_t v[MAX_PATH + 1] = L"";
        GetVolumePathNameW(nearest(p).c_str(), v, MAX_PATH + 1);
        return std::wstring(v);
    };
    std::wstring x = vol(a), y = vol(b);
    return !x.empty() && _wcsicmp(x.c_str(), y.c_str()) == 0;
#else
    struct stat x, y;
    return stat(nearest(a).c_str(), &x) == 0 && stat(nearest(b).c_str(), &y) == 0 && x.st_dev == y.st_dev;
#endif
}
bool is_dir_link(const string& path) {
#ifdef _WIN32
    DWORD a = GetFileAttributesW(W(path).c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) && (a & FILE_ATTRIBUTE_REPARSE_POINT);
#else
    (void)path;
    return false;
#endif
}
#ifdef _WIN32
static DWORD CALLBACK copy_progress(LARGE_INTEGER, LARGE_INTEGER done, LARGE_INTEGER, LARGE_INTEGER, DWORD, DWORD, HANDLE, HANDLE, LPVOID fn) {
    auto* f = (const std::function<bool(int64_t)>*)fn;
    return *f && !(*f)(done.QuadPart) ? PROGRESS_CANCEL : PROGRESS_CONTINUE;
}
#endif
string copy_file(const string& from, const string& to, const std::function<bool(int64_t)>& on_bytes) {
#ifdef _WIN32
    if (CopyFileExW(W(from).c_str(), W(to).c_str(), copy_progress, (void*)&on_bytes, nullptr, 0)) return "";   // (keeps the date)
    return std::error_code((int)GetLastError(), std::system_category()).message();
#else
    int in = open(from.c_str(), O_RDONLY | O_CLOEXEC);
    if (in < 0) return strerror(errno);
    struct stat st;
    string err;
    int out = fstat(in, &st) == 0 ? open(to.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600) : -1;
    if (out < 0) err = strerror(errno);
    static thread_local vector<char> b(4 << 20);
    int64_t done = 0;
    while (err.empty()) {
        ssize_t n = read(in, b.data(), b.size());
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) err = strerror(errno);
        if (n <= 0) break;
        for (ssize_t o = 0; o < n && err.empty();) {
            ssize_t w = write(out, b.data() + o, (size_t)(n - o));
            if (w < 0 && errno != EINTR) err = strerror(errno);
            if (w > 0) o += w;
        }
        done += n;
        if (err.empty() && on_bytes && !on_bytes(done)) err = strerror(ECANCELED);
    }
    close(in);
    if (out < 0) return err;
    if (err.empty()) {
        fchmod(out, st.st_mode & 07777);   // (a FAT disk has no rights: not an error)
        struct timespec t[2] = {st.st_atim, st.st_mtim};   // (the date tells ninja what is already compiled)
        futimens(out, t);
    }
    if (close(out) != 0 && err.empty()) err = strerror(errno);
    return err;
#endif
}
void flush_disk(const string& path) {
#if defined(__linux__)
    int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return;
    syncfs(fd);
    close(fd);
#else
    (void)path;
#endif
}

// ---- .inkshaders files (2026-12-06): shown with the launcher's icon, opened by it (--open FILE: imported). For this user
// only, no admin rights: HKCU\Software\Classes on Windows; on Linux a MIME type (~/.local/share/mime), its icon and a
// hidden .desktop entry that handles it. Rewritten only when something differs (the install may have moved).
#ifdef _WIN32
static string reg_get(const wchar_t* key, const wchar_t* name) {
    wchar_t buf[2048];
    DWORD n = sizeof buf;
    if (RegGetValueW(HKEY_CURRENT_USER, key, name, RRF_RT_REG_SZ, nullptr, buf, &n) != ERROR_SUCCESS) return "";
    int len = WideCharToMultiByte(CP_UTF8, 0, buf, -1, nullptr, 0, nullptr, nullptr);
    string s(len > 0 ? len - 1 : 0, '\0');
    if (len > 1) WideCharToMultiByte(CP_UTF8, 0, buf, -1, &s[0], len, nullptr, nullptr);
    return s;
}
static bool reg_set(const wchar_t* key, const wchar_t* name, const string& v) {
    if (reg_get(key, name) == v) return false;
    std::wstring w = W(v);
    RegSetKeyValueW(HKEY_CURRENT_USER, key, name, REG_SZ, w.c_str(), (DWORD)((w.size() + 1) * sizeof(wchar_t)));
    return true;
}
#endif

void register_file_type(const string& launcher, const string& icon_png, const string& type_name) {
#ifdef _WIN32
    (void)icon_png;
    string q = "\"" + launcher + "\"";
    bool changed = false;
    changed |= reg_set(L"Software\\Classes\\.inkshaders", nullptr, "Inksplash2.Shaders");
    changed |= reg_set(L"Software\\Classes\\Inksplash2.Shaders", nullptr, type_name);
    changed |= reg_set(L"Software\\Classes\\Inksplash2.Shaders\\DefaultIcon", nullptr, q + ",0");
    changed |= reg_set(L"Software\\Classes\\Inksplash2.Shaders\\shell\\open\\command", nullptr, q + " --open \"%1\"");
    if (changed) SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);   // (Explorer redraws the icons)
#else
    string xdg = getenv("XDG_DATA_HOME") && *getenv("XDG_DATA_HOME") ? getenv("XDG_DATA_HOME") : home_dir() + "/.local/share";
    const string mime = "application/x-inksplash2-shaders", icon_name = "application-x-inksplash2-shaders";
    std::error_code ec;
    auto update = [](const string& p, const string& data) {   // true when written (it differed)
        if (read_file(p, 1 << 22) == data) return false;
        std::error_code e;
        fs::create_directories(u8path(p).parent_path(), e);
        return write_file(p, data);
    };
    string xml = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                 "<mime-info xmlns=\"http://www.freedesktop.org/standards/shared-mime-info\">\n"
                 "  <mime-type type=\"" + mime + "\">\n    <comment>" + type_name + "</comment>\n"
                 "    <icon name=\"" + icon_name + "\"/>\n    <glob pattern=\"*.inkshaders\"/>\n  </mime-type>\n</mime-info>\n";
    if (update(xdg + "/mime/packages/inksplash2.xml", xml)) spawn_detached({"update-mime-database", xdg + "/mime"});
    string icon = read_file(icon_png, 1 << 22);
    if (!icon.empty() && update(xdg + "/icons/hicolor/256x256/mimetypes/" + icon_name + ".png", icon))
        spawn_detached({"gtk-update-icon-cache", "-f", "-t", xdg + "/icons/hicolor"});
    string entry = "[Desktop Entry]\nType=Application\nName=Inksplash2\nComment=" + type_name + "\nExec=\"" + launcher +
                   "\" --open %f\nIcon=" + icon_png + "\nMimeType=" + mime + ";\nNoDisplay=true\nTerminal=false\n";
    if (update(xdg + "/applications/inksplash2-shaders.desktop", entry)) {
        spawn_detached({"update-desktop-database", xdg + "/applications"});
        spawn_detached({"xdg-mime", "default", "inksplash2-shaders.desktop", mime});
    }
    (void)ec;
#endif
}

}  // namespace plat
