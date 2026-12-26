// The desktop around the launcher, on Windows and Linux: a child program talked to by pipes, one launcher at a time, the
// icon next to the clock, desktop notifications.
#include "common.h"
#include "embed.h"
#include "stb_image.h"

#include <cstddef>
#include <cstring>
#include <memory>
#include <thread>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#else
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <poll.h>
#include <sys/file.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace plat {
namespace {
std::mutex g_mu;
std::deque<std::function<void()>> g_calls;   // (clicks, run by desktop_pump on the main thread)
void later(std::function<void()> f) { on_main(std::move(f)); }
}  // namespace
void on_main(std::function<void()> f) {
    if (!f) return;
    {
        std::lock_guard<std::mutex> l(g_mu);
        g_calls.push_back(std::move(f));
    }
    SDL_Event e{};
    e.type = SDL_EVENT_USER;
    SDL_PushEvent(&e);
}
static uint32_t name_hash(const string& s) {
    uint32_t h = 2166136261u;
    for (unsigned char c : s) h = (h ^ c) * 16777619u;
    return h;
}
// complete lines of what was read; what is left stays in part
static void take_lines(string& part, const char* b, size_t n, const std::function<void(const string&)>& f) {
    size_t from = part.size();
    part.append(b, n);
    size_t s = 0;
    for (size_t e; (e = part.find('\n', std::max(from, s))) != string::npos; s = from = e + 1) {
        size_t z = e;
        while (z > s && part[z - 1] == '\r') z--;
        if (z > s) f(part.substr(s, z - s));
    }
    part.erase(0, s);
}

void desktop_pump() {
#ifdef _WIN32
    // (the icon's messages come through SDL's own message loop: nothing to do here)
#endif
    for (;;) {
        std::function<void()> f;
        {
            std::lock_guard<std::mutex> l(g_mu);
            if (g_calls.empty()) return;
            f = std::move(g_calls.front());
            g_calls.pop_front();
        }
        f();
    }
}

#ifdef _WIN32
static std::wstring W(const string& s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w((size_t)n, 0);
    if (n) MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n);
    return w;
}
static std::wstring quoted(const std::wstring& a) {
    std::wstring o = L"\"";
    size_t bs = 0;
    for (wchar_t c : a) {
        if (c == L'\\') { bs++; continue; }
        o.append(c == L'"' ? bs * 2 + 1 : bs, L'\\');
        bs = 0;
        o += c;
    }
    o.append(bs * 2, L'\\');
    return o + L"\"";
}

// ---------------------------------------------------------------- a program talked to by pipes
struct Child::Impl {
    HANDLE proc = nullptr, job = nullptr, in = nullptr, out = nullptr;
    std::thread reader;
    std::mutex mu;
};
bool Child::start(const vector<string>& argv, std::function<void(const string&)> on_line) {
    stop();
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
    HANDLE or_ = nullptr, ow = nullptr, ir = nullptr, iw = nullptr;
    std::unique_lock<std::mutex> spawning(spawn_lock());
    if (!CreatePipe(&or_, &ow, &sa, 1 << 16) || !CreatePipe(&ir, &iw, &sa, 1 << 16)) return false;
    SetHandleInformation(or_, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(iw, HANDLE_FLAG_INHERIT, 0);
    HANDLE nul = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
    STARTUPINFOW si{};
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = ir; si.hStdOutput = ow; si.hStdError = nul;
    std::wstring cmd;
    for (auto& a : argv) cmd += (cmd.empty() ? L"" : L" ") + quoted(W(a));
    PROCESS_INFORMATION pi{};
    BOOL ok = CreateProcessW(nullptr, &cmd[0], nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, nullptr, &si, &pi);
    CloseHandle(ow); CloseHandle(ir); CloseHandle(nul);
    spawning.unlock();
    if (!ok) { CloseHandle(or_); CloseHandle(iw); return false; }
    d = new Impl;
    d->job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION li{};
    li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(d->job, JobObjectExtendedLimitInformation, &li, sizeof li);
    AssignProcessToJobObject(d->job, pi.hProcess);
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    d->proc = pi.hProcess; d->in = iw; d->out = or_;
    HANDLE out = or_;
    d->reader = std::thread([out, on_line] {
        vector<char> b(1 << 16);
        DWORD n;
        string part;
        while (ReadFile(out, b.data(), (DWORD)b.size(), &n, nullptr) && n) take_lines(part, b.data(), n, on_line);
    });
    return true;
}
bool Child::write(const string& s) {
    if (!d) return false;
    std::lock_guard<std::mutex> l(d->mu);
    size_t at = 0;
    while (at < s.size()) {
        DWORD n = 0;
        if (!WriteFile(d->in, s.data() + at, (DWORD)(s.size() - at), &n, nullptr) || !n) return false;
        at += n;
    }
    return true;
}
bool Child::alive() const { return d && WaitForSingleObject(d->proc, 0) == WAIT_TIMEOUT; }
void Child::stop() {
    if (!d) return;
    CloseHandle(d->in);
    if (WaitForSingleObject(d->proc, 1500) == WAIT_TIMEOUT) TerminateJobObject(d->job, 1);
    WaitForSingleObject(d->proc, 1000);
    if (d->reader.joinable()) d->reader.join();
    CloseHandle(d->out); CloseHandle(d->proc); CloseHandle(d->job);
    delete d;
    d = nullptr;
}

// ---------------------------------------------------------------- one launcher at a time (a named pipe)
static HANDLE g_mutex;
static std::wstring pipe_name() { return L"\\\\.\\pipe\\inksplash2-launcher-" + std::to_wstring(name_hash(state_dir())); }
bool single_instance(const string& msg, std::function<void(const string&)> on_message) {
    g_mutex = CreateMutexW(nullptr, TRUE, (L"Local\\inksplash2-launcher-" + std::to_wstring(name_hash(state_dir()))).c_str());
    if (g_mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(g_mutex);
        g_mutex = nullptr;
        for (int i = 0; i < 20; i++) {
            HANDLE p = CreateFileW(pipe_name().c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
            if (p != INVALID_HANDLE_VALUE) {
                AllowSetForegroundWindow(ASFW_ANY);   // (the other one may come to the front)
                DWORD n;
                string s = msg + "\n";
                WriteFile(p, s.data(), (DWORD)s.size(), &n, nullptr);
                CloseHandle(p);
                return false;
            }
            Sleep(100);
        }
        return true;   // (it does not answer: better two than none)
    }
    std::thread([on_message] {
        for (;;) {
            HANDLE p = CreateNamedPipeW(pipe_name().c_str(), PIPE_ACCESS_INBOUND, PIPE_TYPE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 0, 4096, 0, nullptr);
            if (p == INVALID_HANDLE_VALUE) return;
            if (ConnectNamedPipe(p, nullptr) || GetLastError() == ERROR_PIPE_CONNECTED) {
                char b[4096];
                DWORD n;
                string part;
                while (ReadFile(p, b, sizeof b, &n, nullptr) && n) take_lines(part, b, n, on_message);
            }
            CloseHandle(p);
        }
    }).detach();
    return true;
}
void single_instance_end() {
    if (g_mutex) { ReleaseMutex(g_mutex); CloseHandle(g_mutex); }
    g_mutex = nullptr;
}

// ---------------------------------------------------------------- the icon next to the clock (and its balloons)
static HWND g_tray_wnd;
static NOTIFYICONDATAW g_nid;
static bool g_tray_on;
static UINT g_taskbar_msg;
static std::function<void()> g_on_open, g_on_balloon;
static vector<TrayItem> g_items;
static LRESULT CALLBACK tray_proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    if (m == WM_APP + 1) {
        if (lp == WM_LBUTTONUP || lp == WM_LBUTTONDBLCLK) later(g_on_open);
        else if (lp == NIN_BALLOONUSERCLICK) later(g_on_balloon ? g_on_balloon : g_on_open);
        else if (lp == WM_RBUTTONUP) {
            HMENU mn = CreatePopupMenu();
            for (size_t i = 0; i < g_items.size(); i++) {
                if (g_items[i].label.empty()) AppendMenuW(mn, MF_SEPARATOR, 0, nullptr);
                else AppendMenuW(mn, MF_STRING, i + 1, W(g_items[i].label).c_str());
            }
            POINT p;
            GetCursorPos(&p);
            SetForegroundWindow(w);
            int k = TrackPopupMenu(mn, TPM_RETURNCMD | TPM_NONOTIFY, p.x, p.y, 0, w, nullptr);
            DestroyMenu(mn);
            if (k > 0 && k <= (int)g_items.size()) later(g_items[(size_t)k - 1].run);
        }
        return 0;
    }
    if (g_taskbar_msg && m == g_taskbar_msg && g_tray_on) Shell_NotifyIconW(NIM_ADD, &g_nid);   // (Explorer started again)
    return DefWindowProcW(w, m, wp, lp);
}
bool tray_show(const string& tooltip, std::function<void()> on_open, const vector<TrayItem>& items) {
    g_on_open = std::move(on_open);
    g_items = items;
    if (!g_tray_wnd) {
        WNDCLASSW c{};
        c.lpfnWndProc = tray_proc;
        c.hInstance = GetModuleHandleW(nullptr);
        c.lpszClassName = L"Inksplash2Tray";
        RegisterClassW(&c);
        g_taskbar_msg = RegisterWindowMessageW(L"TaskbarCreated");
        g_tray_wnd = CreateWindowW(c.lpszClassName, L"Inksplash2", 0, 0, 0, 0, 0, nullptr, nullptr, c.hInstance, nullptr);
        if (!g_tray_wnd) return false;
    }
    if (g_tray_on) return true;
    g_nid = {};
    g_nid.cbSize = sizeof g_nid;
    g_nid.hWnd = g_tray_wnd;
    g_nid.uID = 1;
    g_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    g_nid.uCallbackMessage = WM_APP + 1;
    g_nid.hIcon = (HICON)LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);
    if (!g_nid.hIcon) g_nid.hIcon = LoadIconW(nullptr, (LPCWSTR)IDI_APPLICATION);
    lstrcpynW(g_nid.szTip, W(tooltip).c_str(), 128);
    g_tray_on = Shell_NotifyIconW(NIM_ADD, &g_nid);
    return g_tray_on;
}
bool tray_visible() { return g_tray_on; }
void tray_hide() {
    if (g_tray_on) Shell_NotifyIconW(NIM_DELETE, &g_nid);
    g_tray_on = false;
}
void notify(const string& title, const string& text, const string&, std::function<void()> on_click) {
    if (!g_tray_on) return;
    g_on_balloon = std::move(on_click);
    NOTIFYICONDATAW n = g_nid;
    n.uFlags = NIF_INFO;
    n.dwInfoFlags = NIIF_USER | NIIF_LARGE_ICON | NIIF_RESPECT_QUIET_TIME;
    lstrcpynW(n.szInfoTitle, W(title).c_str(), 64);
    lstrcpynW(n.szInfo, W(text).c_str(), 256);
    Shell_NotifyIconW(NIM_MODIFY, &n);
}

#else  // ---------------------------------------------------------------- Linux

struct Child::Impl {
    pid_t pid = 0;
    int in = -1, out = -1;
    bool ended = false;
    std::thread reader;
    std::mutex mu;
};
bool Child::start(const vector<string>& argv, std::function<void(const string&)> on_line) {
    stop();
    int o[2], i[2];
    if (pipe2(o, O_CLOEXEC) != 0) return false;
    if (pipe2(i, O_CLOEXEC) != 0) { close(o[0]); close(o[1]); return false; }
    vector<char*> a;
    for (auto& s : argv) a.push_back(const_cast<char*>(s.c_str()));
    a.push_back(nullptr);
    pid_t me = getpid(), pid = fork();
    if (pid == 0) {
        prctl(PR_SET_PDEATHSIG, SIGTERM);
        if (getppid() != me) _exit(127);
        setpgid(0, 0);
        dup2(i[0], 0); dup2(o[1], 1);
        int nul = open("/dev/null", O_WRONLY);
        if (nul >= 0) dup2(nul, 2);
        execvp(a[0], a.data());
        _exit(127);
    }
    close(o[1]); close(i[0]);
    if (pid < 0) { close(o[0]); close(i[1]); return false; }
    signal(SIGPIPE, SIG_IGN);   // (a program that left: write() says so)
    d = new Impl;
    d->pid = pid; d->in = i[1]; d->out = o[0];
    int out = o[0];
    d->reader = std::thread([out, on_line] {
        vector<char> b(1 << 16);
        string part;
        for (ssize_t n; (n = read(out, b.data(), b.size())) > 0 || (n < 0 && errno == EINTR);)
            if (n > 0) take_lines(part, b.data(), (size_t)n, on_line);
    });
    return true;
}
bool Child::write(const string& s) {
    if (!d) return false;
    std::lock_guard<std::mutex> l(d->mu);
    for (size_t at = 0; at < s.size();) {
        ssize_t n = ::write(d->in, s.data() + at, s.size() - at);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        at += (size_t)n;
    }
    return true;
}
bool Child::alive() const {
    if (!d || d->ended) return false;
    if (waitpid(d->pid, nullptr, WNOHANG) != 0) d->ended = true;
    return !d->ended;
}
void Child::stop() {
    if (!d) return;
    close(d->in);
    for (int i = 0; alive() && i < 150; i++) SDL_Delay(10);
    if (alive()) ::kill(d->pid, SIGKILL), waitpid(d->pid, nullptr, 0);
    if (d->reader.joinable()) d->reader.join();
    close(d->out);
    delete d;
    d = nullptr;
}

static int g_lock = -1, g_sock = -1;
static string sock_path() { return "inksplash2-launcher-" + std::to_string(getuid()) + "-" + std::to_string(name_hash(state_dir())); }
static socklen_t sock_addr(sockaddr_un& a) {   // (an abstract name: nothing left on disk)
    a = {};
    a.sun_family = AF_UNIX;
    string n = sock_path();
    memcpy(a.sun_path + 1, n.data(), n.size());
    return (socklen_t)(offsetof(sockaddr_un, sun_path) + 1 + n.size());
}
bool single_instance(const string& msg, std::function<void(const string&)> on_message) {
    std::error_code ec;
    fs::create_directories(u8path(state_dir()), ec);
    g_lock = open((state_dir() + "/launcher.lock").c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0600);
    sockaddr_un a;
    socklen_t n = sock_addr(a);
    if (g_lock >= 0 && flock(g_lock, LOCK_EX | LOCK_NB) != 0) {
        close(g_lock);
        g_lock = -1;
        for (int i = 0; i < 20; i++) {
            int s = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
            if (s >= 0 && connect(s, (sockaddr*)&a, n) == 0) {
                string m = msg + "\n";
                const char* tok = getenv("XDG_ACTIVATION_TOKEN");   // (Wayland: the right to come to the front)
                if (tok && *tok) m = "token " + string(tok) + "\n" + m;
                bool ok = ::write(s, m.data(), m.size()) == (ssize_t)m.size();
                close(s);
                if (ok) return false;
            }
            if (s >= 0) close(s);
            SDL_Delay(100);
        }
        return true;
    }
    g_sock = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (g_sock < 0 || bind(g_sock, (sockaddr*)&a, n) != 0 || listen(g_sock, 4) != 0) return true;
    int ls = g_sock;
    std::thread([ls, on_message] {
        for (;;) {
            int s = accept4(ls, nullptr, nullptr, SOCK_CLOEXEC);
            if (s < 0) {
                if (errno == EINTR) continue;
                return;
            }
            char b[4096];
            string part;
            for (ssize_t k; (k = read(s, b, sizeof b)) > 0;) take_lines(part, b, (size_t)k, on_message);
            close(s);
        }
    }).detach();
    return true;
}
void single_instance_end() {
    if (g_sock >= 0) shutdown(g_sock, SHUT_RDWR), close(g_sock);
    if (g_lock >= 0) close(g_lock);
    g_sock = g_lock = -1;
}

static SDL_Tray* g_tray;
static Uint64 g_tray_next;   // (when to look again whether this desktop shows icons)
static vector<std::unique_ptr<TrayItem>> g_tray_items;
static bool tray_host() {   // does this desktop show such icons at all? (GNOME alone does not: the launcher would be lost there)
    string out;
    run({"dbus-send", "--session", "--print-reply", "--reply-timeout=1000", "--dest=org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus.NameHasOwner",
         "string:org.kde.StatusNotifierWatcher"}, {}, "", [&](const string& l) { out += l; });
    return out.find("boolean true") != string::npos;
}
bool tray_show(const string& tooltip, std::function<void()> on_open, const vector<TrayItem>& items) {
    if (g_tray) return true;
    if (SDL_GetTicks() < g_tray_next) return false;   // (asked every frame: looked at once a minute)
    g_tray_next = SDL_GetTicks() + 60000;
    if (!tray_host()) {
        lg("tray: not shown by this desktop");
        return false;
    }
    int w, h, n;
    unsigned char* px = stbi_load_from_memory(k_icon_png, (int)k_icon_png_len, &w, &h, &n, 4);
    SDL_Surface* s = px ? SDL_CreateSurfaceFrom(w, h, SDL_PIXELFORMAT_ABGR8888, px, w * 4) : nullptr;
    g_tray = SDL_CreateTray(s, tooltip.c_str());
    if (s) SDL_DestroySurface(s);
    stbi_image_free(px);
    if (!g_tray) {
        lg("tray: %s", SDL_GetError());
        return false;
    }
    SDL_TrayMenu* m = SDL_CreateTrayMenu(g_tray);
    g_tray_items.clear();
    (void)on_open;   // (here a click opens the menu, whose first line opens the window)
    for (auto& it : items) {
        if (it.label.empty()) { SDL_InsertTrayEntryAt(m, -1, nullptr, 0); continue; }
        g_tray_items.push_back(std::make_unique<TrayItem>(it));
        SDL_TrayEntry* e = SDL_InsertTrayEntryAt(m, -1, it.label.c_str(), SDL_TRAYENTRY_BUTTON);
        if (e) SDL_SetTrayEntryCallback(e, [](void* u, SDL_TrayEntry*) { later(((TrayItem*)u)->run); }, g_tray_items.back().get());
    }
    return true;
}
bool tray_visible() { return g_tray != nullptr; }
void tray_hide() {
    if (g_tray) SDL_DestroyTray(g_tray), g_tray_next = 0;
    g_tray = nullptr;
    g_tray_items.clear();
}
void notify(const string& title, const string& text, const string& icon, std::function<void()> on_click) {
    std::thread([=] {   // (notify-send waits for a click when it is given an action)
        string got;
        int rc = run({"notify-send", "-a", "Inksplash2", "-i", icon, "-A", "default=" + string(T("tray.open")), "--", title, text}, {}, "",
                     [&](const string& l) { got = trim(l); });
        if (got == "default") later(on_click);
        else if (rc != 0) run({"notify-send", "-a", "Inksplash2", "-i", icon, "--", title, text}, {}, "", nullptr);   // (an older one: no actions)
    }).detach();
}
#endif
}  // namespace plat
