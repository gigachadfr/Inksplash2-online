// HLE: nn::nifm (network connection) + nn::socket / nnsocket* (BSD sockets) on host sockets, for Splatoon 2 online
// (Inksplash2 server: NEX login/matchmaking over TLS, Pia peer-to-peer over UDP).
//
// The Switch socket ABI mixes FreeBSD (sockaddr with a length byte, socket option levels/names, msg flags, addrinfo
// field order) and Linux (errno numbers, fcntl O_NONBLOCK 0x800). Guest socket descriptors are the host descriptors.
//
// Online is off unless INKSPLASH_SERVER_IP is set (nifm then reports a connected network). Host names under
// nintendo.net / nintendo.com resolve to INKSPLASH_SERVER_IP, the second NAT-check host (nncs2-*) to INKSPLASH_NAT_IP
// (default: the server address; the NAT check compares two vantage points, so a real deployment gives a second one),
// the first one (nncs1-*) to INKSPLASH_NCS_IP when set (when INKSPLASH_SERVER_IP is a host name).
// INKSPLASH_NATCHECK=local (server behind an HTTP-only tunnel, no UDP): the NAT check is answered here, see below.
// Other names resolve normally unless INKSPLASH_NET_STRICT=1 (then they fail). INKSPLASH_NET_LOG=1 logs every call.
#include "hle.h"
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <string>
#include <vector>
#include <mutex>
#include <chrono>
#include <atomic>
#include <unordered_set>
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <mstcpip.h>
#include <windows.h>
#ifndef SIO_UDP_CONNRESET
#define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12)
#endif
#ifndef SIO_UDP_NETRESET
#define SIO_UDP_NETRESET _WSAIOW(IOC_VENDOR, 15)
#endif
typedef SOCKET HSock;
#define MSG_NOSIGNAL 0
static HSock hs(int fd) { return (HSock)(uintptr_t)(unsigned)fd; }
static void net_init() {
    static std::once_flag once;
    std::call_once(once, [] { WSADATA d; WSAStartup(MAKEWORD(2, 2), &d); });
}
// Winsock error -> the Linux numbers the game expects
static int host_errno() {
    switch (WSAGetLastError()) {
    case WSAEWOULDBLOCK: return 11; case WSAEINTR: return 4; case WSAEBADF: return 9; case WSAEACCES: return 13;
    case WSAEFAULT: return 14; case WSAEINVAL: return 22; case WSAEMFILE: return 24; case WSAEINPROGRESS: return 115;
    case WSAEALREADY: return 114; case WSAENOTSOCK: return 88; case WSAEDESTADDRREQ: return 89; case WSAEMSGSIZE: return 90;
    case WSAEPROTOTYPE: return 91; case WSAENOPROTOOPT: return 92; case WSAEPROTONOSUPPORT: return 93; case WSAEOPNOTSUPP: return 95;
    case WSAEAFNOSUPPORT: return 97; case WSAEADDRINUSE: return 98; case WSAEADDRNOTAVAIL: return 99; case WSAENETDOWN: return 100;
    case WSAENETUNREACH: return 101; case WSAENETRESET: return 102; case WSAECONNABORTED: return 103; case WSAECONNRESET: return 104;
    case WSAENOBUFS: return 105; case WSAEISCONN: return 106; case WSAENOTCONN: return 107; case WSAETIMEDOUT: return 110;
    case WSAECONNREFUSED: return 111; case WSAEHOSTDOWN: return 112; case WSAEHOSTUNREACH: return 113;
    default: return 5;   // EIO
    }
}
static int sock_close(int fd) { return closesocket(hs(fd)); }
static std::mutex g_nb_m;
static std::unordered_set<int> g_nonblock;   // (Winsock cannot report O_NONBLOCK back)
static bool is_nonblock(int fd) { std::lock_guard<std::mutex> l(g_nb_m); return g_nonblock.count(fd) != 0; }
static int set_nonblock(int fd, bool on) {
    u_long v = on ? 1 : 0;
    int r = ioctlsocket(hs(fd), FIONBIO, &v);
    if (r == 0) { std::lock_guard<std::mutex> l(g_nb_m); if (on) g_nonblock.insert(fd); else g_nonblock.erase(fd); }
    return r;
}
// MSG_DONTWAIT does not exist on Windows: check readiness first
static bool would_block(int fd, short ev) {
    if (is_nonblock(fd)) return false;
    WSAPOLLFD p{hs(fd), ev, 0};
    return WSAPoll(&p, 1, 0) == 0;
}
#else
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <poll.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <ifaddrs.h>
#include <net/if.h>
typedef int HSock;
static HSock hs(int fd) { return fd; }
static void net_init() {}
static int host_errno() { return errno; }   // (Linux numbers: what nn::socket uses)
static int sock_close(int fd) { return close(fd); }
#endif

static const char* env_s(const char* n) { const char* e = getenv(n); return e && *e ? e : nullptr; }
static bool net_online() { static const bool on = env_s("INKSPLASH_SERVER_IP") != nullptr; return on; }
static bool net_log() { static const bool on = getenv("INKSPLASH_NET_LOG") && atoi(getenv("INKSPLASH_NET_LOG")); return on; }
#define NLOG(...) do { if (net_log()) printf(__VA_ARGS__); } while (0)
// send / recv lines (INKSPLASH_NET_LOG=1): the game polls its UDP sockets non-stop, so "would block" results are not
// logged and the others thin out after 5000 lines (a lobby run wrote 80 GB of recvfrom lines in under 10 minutes).
// The host error is saved around the printf: the caller reads it afterwards (ret_or_fail).
#ifdef _WIN32
static int io_err_save() { return WSAGetLastError(); }
static void io_err_restore(int e) { WSASetLastError(e); }
#else
static int io_err_save() { return errno; }
static void io_err_restore(int e) { errno = e; }
#endif
static bool io_log_ok(long r) {
    if (!net_log()) return false;
    if (r < 0 && host_errno() == 11) return false;
    static std::atomic<unsigned long long> n{0};
    unsigned long long k = n++;
    return k < 5000 || k % 1000 == 0;
}
#define NLOG_IO(r, ...) do { if (io_log_ok(r)) { int se_ = io_err_save(); printf(__VA_ARGS__); io_err_restore(se_); } } while (0)

// ---------------------------------------------------------------- errno
// nn::socket::Errno uses the Linux numbers (EAGAIN 11, EINPROGRESS 115, ECONNRESET 104...): Pia's errno table
// (main+0x2522060) treats 4/11/12/16 as "retry" and 100/104/107/110 as connection loss. On a Linux host: unchanged.
// (Socket option levels/names, msg flags and sockaddr are FreeBSD's; fcntl flags are Linux's, O_NONBLOCK 0x800.)
static thread_local int t_errno;
extern thread_local const char* t_hle_cur;   // (rt_main.cpp: the import running on this thread)
// Every failed socket call is logged (not "would block" / "in progress" / "already"), at most 200 lines, without
// INKSPLASH_NET_LOG: a joiner's 2618-0007 (Pia 0x10c07) right after GetSessionURLs left no trace (2026-11-28).
static int fail() {
    t_errno = host_errno();
    if (t_errno != 11 && t_errno != 115 && t_errno != 114) {
        static std::atomic<int> n{0};
        if (n++ < 200) printf("[net] %s failed: errno %d\n", t_hle_cur ? t_hle_cur : "socket call", t_errno);
    }
    return -1;
}
static long ret_or_fail(long r) { if (r < 0) return fail(); return r; }

// ---------------------------------------------------------------- sockaddr (BSD <-> Linux)
struct BsdSockaddrIn { u8 len, family; u16 port; u32 addr; u8 zero[8]; };
static bool to_host_addr(const void* g, u32 glen, sockaddr_in* h) {
    memset(h, 0, sizeof *h);
    if (!g || glen < 8) return false;
    const BsdSockaddrIn* b = (const BsdSockaddrIn*)g;
    h->sin_family = b->family == 2 ? AF_INET : b->family;
    h->sin_port = b->port;
    h->sin_addr.s_addr = b->addr;
    return true;
}
static void to_guest_addr(const sockaddr_storage* h, void* g, u32* glen) {
    if (!g || !glen) return;
    BsdSockaddrIn b{};
    b.len = sizeof b; b.family = 2;
    if (h->ss_family == AF_INET) { const sockaddr_in* s = (const sockaddr_in*)h; b.port = s->sin_port; b.addr = s->sin_addr.s_addr; }
    u32 n = *glen < sizeof b ? *glen : (u32)sizeof b;
    memcpy(g, &b, n);
    *glen = sizeof b;
}
static std::string addr_str(const sockaddr_in& a) {
    char b[64]; snprintf(b, sizeof b, "%s:%u", inet_ntoa(a.sin_addr), ntohs(a.sin_port)); return b;
}

// ---------------------------------------------------------------- flags / options
static int msg_flags(int f) {
    int r = MSG_NOSIGNAL;
    if (f & 0x1) r |= MSG_OOB;
    if (f & 0x2) r |= MSG_PEEK;
    if (f & 0x4) r |= MSG_DONTROUTE;
    if (f & 0x40) r |= MSG_WAITALL;
#ifndef _WIN32
    if (f & 0x80) r |= MSG_DONTWAIT;   // (Windows: would_block() before the call)
#endif
    return r;
}
// (level, name) BSD -> Linux; false: unknown (accepted and ignored)
static bool map_sockopt(int lvl, int name, int* hl, int* hn) {
    if (lvl == 0xffff) {
        *hl = SOL_SOCKET;
        switch (name) {
        case 0x1: *hn = SO_DEBUG; return true; case 0x4: *hn = SO_REUSEADDR; return true; case 0x8: *hn = SO_KEEPALIVE; return true;
        case 0x10: *hn = SO_DONTROUTE; return true; case 0x20: *hn = SO_BROADCAST; return true; case 0x80: *hn = SO_LINGER; return true;
        case 0x100: *hn = SO_OOBINLINE; return true;
#ifdef SO_REUSEPORT
        case 0x200: *hn = SO_REUSEPORT; return true;
#endif
        case 0x1001: *hn = SO_SNDBUF; return true;
        case 0x1002: *hn = SO_RCVBUF; return true; case 0x1003: *hn = SO_SNDLOWAT; return true; case 0x1004: *hn = SO_RCVLOWAT; return true;
        case 0x1005: *hn = SO_SNDTIMEO; return true; case 0x1006: *hn = SO_RCVTIMEO; return true; case 0x1007: *hn = SO_ERROR; return true;
        case 0x1008: *hn = SO_TYPE; return true; case 0x2: *hn = SO_ACCEPTCONN; return true;
        default: return false;
        }
    }
    if (lvl == 0) {   // IPPROTO_IP
        *hl = IPPROTO_IP;
        switch (name) {
        case 2: *hn = IP_HDRINCL; return true; case 3: *hn = IP_TOS; return true; case 4: *hn = IP_TTL; return true;
        case 9: *hn = IP_MULTICAST_IF; return true; case 10: *hn = IP_MULTICAST_TTL; return true; case 11: *hn = IP_MULTICAST_LOOP; return true;
        case 12: *hn = IP_ADD_MEMBERSHIP; return true; case 13: *hn = IP_DROP_MEMBERSHIP; return true;
        default: return false;
        }
    }
    if (lvl == 6) { *hl = IPPROTO_TCP; *hn = name; return name == 1 || name == 2; }   // TCP_NODELAY, TCP_MAXSEG
    return false;
}

// ---------------------------------------------------------------- local NAT check (INKSPLASH_NATCHECK=local)
// The NAT check servers (nncs1 / nncs2, 16-byte {type, external port, external ip, server ip} on 10025 / 10125;
// 33334 / 33335 only receive) need UDP, which an HTTP tunnel does not carry. Here nncs1/nncs2 resolve to TEST-NET
// addresses that never leave the machine: a message sent to them is answered by a loopback helper socket standing
// for the right server address/port (same, other port, other address: like the real server), so the reply goes
// through the kernel (Poll sees it) and RecvFrom rewrites its source. The external address reported is
// INKSPLASH_PUBLIC_IP (what our server saw, from inksplash2-login) with the socket's own port: an endpoint-
// independent, port-preserving NAT, which is what most home routers are.
static constexpr u32 kFakeNcs1 = 0xC0000201, kFakeNcs2 = 0xC0000202;   // 192.0.2.1 / 192.0.2.2

// The real external address of a socket (user 2026-11-28: P2P between two homes never connected, every traversal
// failed with 2618-0513): a router that does not keep the local port made the peers probe the wrong port. Before the
// first local NAT check answer for a port, the game's own socket asks two public STUN servers (RFC 5389 Binding,
// INKSPLASH_STUN="host:port,host:port", "off" = none; default Google's) for its mapped address. The answers replace
// INKSPLASH_PUBLIC_IP + local port; the second server's port stands for the NAT check "other address" replies, so a
// symmetric NAT shows as one. No answer: the old guess. Cached per local port.
struct StunMap { u32 ip = 0; u16 port = 0, port2 = 0; bool done = false; };
static std::mutex g_stun_m;
static std::vector<std::pair<u16, StunMap>> g_stun;
static bool stun_query(HSock h, const sockaddr_in& srv, u32* ip, u16* port) {
    u8 req[20] = {0, 1, 0, 0, 0x21, 0x12, 0xA4, 0x42};
    for (int i = 8; i < 20; i++) req[i] = (u8)(rand() ^ (i * 37));
    for (int attempt = 0; attempt < 3; attempt++) {
        sendto(h, (const char*)req, 20, 0, (const sockaddr*)&srv, sizeof srv);
        auto t0 = std::chrono::steady_clock::now();
        for (;;) {
            int left = 400 - (int)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
            if (left <= 0) break;
#ifdef _WIN32
            WSAPOLLFD pf{h, POLLRDNORM, 0};
            if (WSAPoll(&pf, 1, left) <= 0) break;
#else
            pollfd pf{h, POLLIN, 0};
            if (poll(&pf, 1, left) <= 0) break;
#endif
            u8 b[512]; sockaddr_in from{}; socklen_t fl = sizeof from;
            long n = recvfrom(h, (char*)b, sizeof b, 0, (sockaddr*)&from, &fl);
            if (n < 20) {
#ifdef _WIN32
                if (n < 0 && WSAGetLastError() != WSAECONNRESET && WSAGetLastError() != WSAENETRESET) break;
#else
                if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != ECONNREFUSED) break;
#endif
                continue;
            }
            if (b[0] != 1 || b[1] != 1 || memcmp(b + 4, req + 4, 16) != 0) continue;   // (not our Binding success)
            size_t len = (size_t)b[2] << 8 | b[3], o = 20;
            if (len + 20 > (size_t)n) len = (size_t)n - 20;
            while (o + 4 <= 20 + len) {
                u16 at = (u16)(b[o] << 8 | b[o + 1]), al = (u16)(b[o + 2] << 8 | b[o + 3]);
                const u8* v = b + o + 4;
                if (o + 4 + al > 20 + len) break;
                if ((at == 0x0020 || at == 0x0001) && al >= 8 && v[1] == 1) {
                    u16 pp = (u16)(v[2] << 8 | v[3]);
                    u32 aa = (u32)v[4] << 24 | (u32)v[5] << 16 | (u32)v[6] << 8 | v[7];
                    if (at == 0x0020) { pp ^= 0x2112; aa ^= 0x2112A442u; }
                    *ip = aa; *port = pp;
                    if (at == 0x0020) return true;
                }
                o += 4 + ((al + 3) & ~3u);
            }
            if (*port) return true;
        }
    }
    return false;
}
static StunMap stun_for(int fd) {
    sockaddr_in me{}; socklen_t ml = sizeof me;
    if (getsockname(hs(fd), (sockaddr*)&me, &ml) != 0) return {};
    u16 lport = ntohs(me.sin_port);
    {
        std::lock_guard<std::mutex> l(g_stun_m);
        for (auto& e : g_stun) if (e.first == lport) return e.second;
    }
    StunMap m; m.done = true;
    std::string list = env_s("INKSPLASH_STUN") ? env_s("INKSPLASH_STUN") : "stun.l.google.com:19302,stun1.l.google.com:19302";
    if (list != "off" && list != "0") {
        int got = 0;
        size_t pos = 0;
        while (pos < list.size() && got < 2) {
            size_t comma = list.find(',', pos);
            std::string item = list.substr(pos, comma == std::string::npos ? std::string::npos : comma - pos);
            pos = comma == std::string::npos ? list.size() : comma + 1;
            size_t colon = item.rfind(':');
            std::string host = item.substr(0, colon), sport = colon == std::string::npos ? "3478" : item.substr(colon + 1);
            addrinfo hints{}, *res = nullptr;
            hints.ai_family = AF_INET; hints.ai_socktype = SOCK_DGRAM;
            if (getaddrinfo(host.c_str(), sport.c_str(), &hints, &res) != 0 || !res) { printf("[net] stun: %s not found\n", host.c_str()); continue; }
            sockaddr_in srv = *(sockaddr_in*)res->ai_addr;
            freeaddrinfo(res);
            u32 ip = 0; u16 port = 0;
            if (!stun_query(hs(fd), srv, &ip, &port)) { printf("[net] stun: no answer from %s\n", item.c_str()); continue; }
            if (got == 0) { m.ip = ip; m.port = port; m.port2 = port; }
            else m.port2 = port;
            got++;
        }
        if (m.port) {
            in_addr a; a.s_addr = htonl(m.ip);
            char ipb[32]; inet_ntop(AF_INET, &a, ipb, sizeof ipb);
            printf("[net] stun: local port %u -> public %s:%u%s\n", lport, ipb, m.port,
                   m.port2 != m.port ? " (other server sees another port: symmetric NAT, P2P will likely fail)" :
                   m.port != lport ? " (the router changes the port)" : "");
        }
    }
    std::lock_guard<std::mutex> l(g_stun_m);
    g_stun.push_back({lport, m});
    return m;
}
static bool natcheck_local() {
    static const bool on = env_s("INKSPLASH_NATCHECK") && !strcmp(env_s("INKSPLASH_NATCHECK"), "local");
    return on;
}
struct FakeNcs { u32 ip; u16 port; u32 bind_ip; HSock h; u16 hport; };
static std::mutex g_fake_m;
static std::vector<FakeNcs> g_fake;
static u16 nat_alt_port(u16 p) { return p == 10025 ? 10125 : p == 10125 ? 10025 : p == 33334 ? 33335 : p == 33335 ? 33334 : p; }
static FakeNcs* fake_helper(u32 ip, u16 port, u32 bind_ip) {   // (g_fake_m held)
    for (auto& f : g_fake) if (f.ip == ip && f.port == port && f.bind_ip == bind_ip) return &f;
    HSock h = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    sockaddr_in a{}; a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(bind_ip);
    socklen_t l = sizeof a;
    if (bind(h, (sockaddr*)&a, sizeof a) != 0 || getsockname(h, (sockaddr*)&a, &l) != 0) return nullptr;
    g_fake.push_back({ip, port, bind_ip, h, ntohs(a.sin_port)});
    return &g_fake.back();
}
static bool is_fake_ncs(const sockaddr_in& a) {
    u32 ip = ntohl(a.sin_addr.s_addr);
    return natcheck_local() && a.sin_family == AF_INET && (ip == kFakeNcs1 || ip == kFakeNcs2);
}
// a message to a fake NAT check server: answer it (nothing goes on the network); returns the "sent" length
static long natcheck_send(int fd, const u8* b, size_t n, const sockaddr_in& to) {
    u32 ip = ntohl(to.sin_addr.s_addr); u16 port = ntohs(to.sin_port);
    if (port == 33334 || port == 33335 || n != 16) { NLOG("[net] natcheck: %zu bytes to %s (no reply)\n", n, addr_str(to).c_str()); return (long)n; }
    sockaddr_in me{}; socklen_t ml = sizeof me;
    if (getsockname(hs(fd), (sockaddr*)&me, &ml) != 0) return (long)n;
    u32 typ = (u32)b[0] << 24 | (u32)b[1] << 16 | (u32)b[2] << 8 | b[3];
    u32 src_ip = ip; u16 src_port = port;
    if (typ == 2) { src_ip = ip == kFakeNcs1 ? kFakeNcs2 : kFakeNcs1; src_port = nat_alt_port(port); }
    else if (typ == 3 || typ == 102) src_port = nat_alt_port(port);
    u8 out[16];
    memcpy(out, b, 4);
    u32 ext = 0;
    if (const char* p = env_s("INKSPLASH_PUBLIC_IP")) { in_addr a; if (inet_pton(AF_INET, p, &a) == 1) ext = ntohl(a.s_addr); }
    u16 eport = ntohs(me.sin_port);
    StunMap sm = stun_for(fd);   // (the real mapping, when a STUN server answered)
    if (sm.port) { ext = sm.ip; eport = (ip == kFakeNcs2 || typ == 2) ? sm.port2 : sm.port; }
    u8 tail[12] = {0, 0, (u8)(eport >> 8), (u8)eport, (u8)(ext >> 24), (u8)(ext >> 16), (u8)(ext >> 8), (u8)ext,
                   (u8)(kFakeNcs1 >> 24), (u8)(kFakeNcs1 >> 16), (u8)(kFakeNcs1 >> 8), (u8)kFakeNcs1};
    memcpy(out + 4, tail, 12);
    u32 dst_ip = ntohl(me.sin_addr.s_addr) ? ntohl(me.sin_addr.s_addr) : 0x7f000001;
    std::lock_guard<std::mutex> l(g_fake_m);
    FakeNcs* f = fake_helper(src_ip, src_port, dst_ip);
    if (!f) return (long)n;
    sockaddr_in d{}; d.sin_family = AF_INET; d.sin_addr.s_addr = htonl(dst_ip); d.sin_port = me.sin_port;
    sendto(f->h, (const char*)out, 16, 0, (sockaddr*)&d, sizeof d);
    sockaddr_in from{}; from.sin_family = AF_INET; from.sin_addr.s_addr = htonl(src_ip); from.sin_port = htons(src_port);
    printf("[net] natcheck (local): type %u to %s, reply from %s\n", typ, addr_str(to).c_str(), addr_str(from).c_str());
    return (long)n;
}
// RecvFrom: a reply from a helper socket comes "from" the NAT check server it stands for
static void natcheck_source(sockaddr_storage* st) {
    if (!natcheck_local() || st->ss_family != AF_INET) return;
    sockaddr_in* a = (sockaddr_in*)st;
    u32 ip = ntohl(a->sin_addr.s_addr); u16 port = ntohs(a->sin_port);
    std::lock_guard<std::mutex> l(g_fake_m);
    for (auto& f : g_fake)
        if (f.hport == port && f.bind_ip == ip) { a->sin_addr.s_addr = htonl(f.ip); a->sin_port = htons(f.port); return; }
}

// ---------------------------------------------------------------- name resolution (with the server redirect)
static bool ends_with(const std::string& s, const char* suf) { size_t n = strlen(suf); return s.size() >= n && s.compare(s.size() - n, n, suf) == 0; }
static bool redirect_ip(const char* name, in_addr* out) {
    if (!name || !net_online()) return false;
    std::string n = name;
    for (auto& ch : n) ch = (char)tolower((unsigned char)ch);
    if (!ends_with(n, ".nintendo.net") && !ends_with(n, ".nintendo.com") && n != "nintendo.net") return false;
    if (natcheck_local() && (n.rfind("nncs1-", 0) == 0 || n.rfind("nncs2-", 0) == 0)) {
        out->s_addr = htonl(n[4] == '1' ? kFakeNcs1 : kFakeNcs2);
        return true;
    }
    const char* ip = env_s("INKSPLASH_SERVER_IP");
    if (n.rfind("nncs1-", 0) == 0 && env_s("INKSPLASH_NCS_IP")) ip = env_s("INKSPLASH_NCS_IP");
    if (n.rfind("nncs2-", 0) == 0 && env_s("INKSPLASH_NAT_IP")) ip = env_s("INKSPLASH_NAT_IP");
    if (inet_pton(AF_INET, ip, out) != 1) {   // a host name: resolve it once
        addrinfo hints{}, *res = nullptr; hints.ai_family = AF_INET;
        if (getaddrinfo(ip, nullptr, &hints, &res) != 0 || !res) return false;
        *out = ((sockaddr_in*)res->ai_addr)->sin_addr; freeaddrinfo(res);
    }
    static std::mutex m; static std::vector<std::string> seen;
    std::lock_guard<std::mutex> l(m);
    bool first = true; for (auto& s : seen) if (s == n) first = false;
    if (first) { seen.push_back(n); printf("[net] resolve %s -> %s (Inksplash2 server)\n", name, inet_ntoa(*out)); }
    return true;
}
static int resolve(const char* name, in_addr* out) {   // 0 ok, else BSD EAI_* code
    net_init();
    if (redirect_ip(name, out)) return 0;
    if (!net_online() || (getenv("INKSPLASH_NET_STRICT") && atoi(getenv("INKSPLASH_NET_STRICT")))) {
        if (name && inet_pton(AF_INET, name, out) == 1) return 0;
        printf("[net] resolve %s: refused (offline / strict)\n", name ? name : "(null)");
        return 8;   // EAI_NONAME
    }
    addrinfo hints{}, *res = nullptr; hints.ai_family = AF_INET;
    int r = getaddrinfo(name, nullptr, &hints, &res);
    if (r != 0 || !res) { printf("[net] resolve %s: failed (%s)\n", name, gai_strerror(r)); return 8; }
    *out = ((sockaddr_in*)res->ai_addr)->sin_addr; freeaddrinfo(res);
    printf("[net] resolve %s -> %s\n", name, inet_ntoa(*out));
    return 0;
}
// BSD addrinfo (guest layout)
struct BsdAddrinfo { s32 flags, family, socktype, protocol; u32 addrlen; u32 pad; char* canonname; BsdSockaddrIn* addr; BsdAddrinfo* next; };

// ---------------------------------------------------------------- nifm
HLE_AS(nifm_Initialize, "_ZN2nn4nifm10InitializeEv") { c->x[0] = 0; }
HLE_AS(nifm_SetLocalNetworkMode, "_ZN2nn4nifm19SetLocalNetworkModeEb") { NLOG("[net] nifm local network mode %d\n", (int)(c->x[0] & 1)); }
HLE_AS(nifm_SubmitNetworkRequestAndWait, "_ZN2nn4nifm27SubmitNetworkRequestAndWaitEv") {
    static int n; if (n++ < 4) printf("[net] nifm network request: %s\n", net_online() ? "available" : "offline (no INKSPLASH_SERVER_IP)");
}
HLE_AS(nifm_IsNetworkAvailable, "_ZN2nn4nifm18IsNetworkAvailableEv") { c->x[0] = net_online() ? 1 : 0; }
HLE_AS(nifm_HandleNetworkRequestResult, "_ZN2nn4nifm26HandleNetworkRequestResultEv") {
    c->x[0] = net_online() ? 0 : 0x10a6e;   // (nifm "network not available" style failure when offline)
}
static u32 local_ip() {
    static const u32 ip = [] {
        net_init();
        u32 r = htonl(INADDR_LOOPBACK);
        HSock t = socket(AF_INET, SOCK_DGRAM, 0);
        sockaddr_in to{}; to.sin_family = AF_INET; to.sin_port = htons(53); inet_pton(AF_INET, "192.0.2.1", &to.sin_addr);
        if (connect(t, (sockaddr*)&to, sizeof to) == 0) {
            sockaddr_in me{}; socklen_t l = sizeof me;
            if (getsockname(t, (sockaddr*)&me, &l) == 0 && me.sin_addr.s_addr) r = me.sin_addr.s_addr;
        }
#ifdef _WIN32
        closesocket(t);
#else
        close(t);
#endif
        return r;
    }();
    return ip;
}
HLE_AS(nifm_GetCurrentPrimaryIpAddress, "_ZN2nn4nifm26GetCurrentPrimaryIpAddressEP7in_addr") {
    if (c->x[0]) *(u32*)c->x[0] = local_ip();
    c->x[0] = net_online() ? 0 : 0x10a6e;
}
HLE_AS(nifm_GetCurrentIpConfigInfo, "_ZN2nn4nifm22GetCurrentIpConfigInfoEP7in_addrS2_S2_S2_S2_") {
    u32 ip = local_ip();
    u32 v[5] = {ip, htonl(0xFFFFFF00u), (ip & htonl(0xFFFFFF00u)) | htonl(1), htonl(0x08080808u), htonl(0x01010101u)};
    for (int i = 0; i < 5; i++) if (c->x[i]) *(u32*)c->x[i] = v[i];
    c->x[0] = net_online() ? 0 : 0x10a6e;
}
HLE_AS(nifm_GetCurrentProxySetting, "_ZN2nn4nifm22GetCurrentProxySettingEPNS0_12ProxySettingE") {
    if (c->x[0]) memset((void*)c->x[0], 0, 0xAA);   // (ProxySetting: enabled = false; size per sdk ~0xAA, all zero)
    c->x[0] = 0;
}

// ---------------------------------------------------------------- socket API (C++ nn::socket:: and C nnsocket*)
static void s_initialize(Ctx* c) { net_init(); NLOG("[net] socket Initialize\n"); c->x[0] = 0; }
HLE_AS(sock_Initialize, "_ZN2nn6socket10InitializeEPvmmi") { s_initialize(c); }
HLE_AS(sock_Finalize, "_ZN2nn6socket8FinalizeEv") { c->x[0] = 0; }
static void s_socket(Ctx* c) {
    int dom = (int)c->x[0], type = (int)c->x[1] & 0xFF, proto = (int)c->x[2];
    net_init();
    HSock h = socket(dom == 2 ? AF_INET : dom, type, proto);
#ifdef _WIN32
    int fd = h == INVALID_SOCKET ? -1 : (int)h;
    if (fd >= 0 && type == SOCK_DGRAM) {   // (no WSAECONNRESET on UDP after an ICMP "port unreachable", no WSAENETRESET
        BOOL no = FALSE; DWORD ret = 0;     // after an ICMP "TTL expired": Pia drops the session on either, 2618-0006)
        WSAIoctl(h, SIO_UDP_CONNRESET, &no, sizeof no, nullptr, 0, &ret, nullptr, nullptr);
        WSAIoctl(h, SIO_UDP_NETRESET, &no, sizeof no, nullptr, 0, &ret, nullptr, nullptr);
    }
#else
    int fd = h;
#endif
    if (fd >= 0) { int one = 1; setsockopt(hs(fd), SOL_SOCKET, SO_REUSEADDR, (const char*)&one, sizeof one); }
    NLOG("[net] socket(%d, %d, %d) = %d\n", dom, type, proto, fd);
    c->x[0] = (u64)(s64)(fd < 0 ? fail() : fd);
}
HLE_AS(sock_Socket, "_ZN2nn6socket6SocketEiii") { s_socket(c); }
HLE_AS(nnsock_Socket, "nnsocketSocket") { s_socket(c); }
static void s_close(Ctx* c) {
    int fd = (int)c->x[0]; NLOG("[net] close(%d)\n", fd);
#ifdef _WIN32
    { std::lock_guard<std::mutex> l(g_nb_m); g_nonblock.erase(fd); }
#endif
    c->x[0] = (u64)(s64)ret_or_fail(sock_close(fd));
}
HLE_AS(sock_Close, "_ZN2nn6socket5CloseEi") { s_close(c); }
HLE_AS(nnsock_Close, "nnsocketClose") { s_close(c); }
static void s_bind(Ctx* c) {
    sockaddr_in a; to_host_addr((const void*)c->x[1], (u32)c->x[2], &a);
    long r = bind(hs((int)c->x[0]), (sockaddr*)&a, sizeof a);
    NLOG("[net] bind(%d, %s) = %ld\n", (int)c->x[0], addr_str(a).c_str(), r);
    c->x[0] = (u64)(s64)ret_or_fail(r);
}
HLE_AS(sock_Bind, "_ZN2nn6socket4BindEiPK8sockaddrj") { s_bind(c); }
HLE_AS(nnsock_Bind, "nnsocketBind") { s_bind(c); }
// INKSPLASH_PORT_MAP=443=8443,... : remote port remap (a local test server cannot listen on privileged ports)
static u16 map_port(u16 port_be) {
    static std::vector<std::pair<u16, u16>> m; static std::once_flag once;
    std::call_once(once, [] {
        const char* e = env_s("INKSPLASH_PORT_MAP");
        for (const char* p = e; p && *p;) {
            unsigned a = 0, b = 0; int n = 0;
            if (sscanf(p, "%u=%u%n", &a, &b, &n) == 2) m.push_back({(u16)a, (u16)b});
            const char* q = strchr(p, ','); p = q ? q + 1 : nullptr;
        }
    });
    for (auto& kv : m) if (kv.first == ntohs(port_be)) return htons(kv.second);
    return port_be;
}
static void s_connect(Ctx* c) {
    sockaddr_in a; to_host_addr((const void*)c->x[1], (u32)c->x[2], &a);
    a.sin_port = map_port(a.sin_port);
    long r = connect(hs((int)c->x[0]), (sockaddr*)&a, sizeof a);
    int e = r < 0 ? host_errno() : 0;
    if (e == 11) e = 115;   // (Winsock: a non-blocking connect reports WOULDBLOCK, POSIX EINPROGRESS)
    printf("[net] connect(%d, %s) = %ld%s\n", (int)c->x[0], addr_str(a).c_str(), r, r < 0 && e == 115 ? " (in progress)" : "");
    if (r < 0) t_errno = e;
    c->x[0] = (u64)(s64)r;
}
HLE_AS(sock_Connect, "_ZN2nn6socket7ConnectEiPK8sockaddrj") { s_connect(c); }
HLE_AS(nnsock_Connect, "nnsocketConnect") { s_connect(c); }
HLE_AS(sock_Listen, "_ZN2nn6socket6ListenEii") { c->x[0] = (u64)(s64)ret_or_fail(listen(hs((int)c->x[0]), (int)c->x[1])); }
HLE_AS(sock_Accept, "_ZN2nn6socket6AcceptEiP8sockaddrPj") {
    sockaddr_storage a{}; socklen_t l = sizeof a;
    HSock h = accept(hs((int)c->x[0]), (sockaddr*)&a, &l);
#ifdef _WIN32
    int fd = h == INVALID_SOCKET ? -1 : (int)h;
#else
    int fd = h;
#endif
    if (fd >= 0) to_guest_addr(&a, (void*)c->x[1], (u32*)c->x[2]);
    c->x[0] = (u64)(s64)(fd < 0 ? fail() : fd);
}
static void s_name(Ctx* c, bool peer) {
    sockaddr_storage a{}; socklen_t l = sizeof a;
    int r = peer ? getpeername(hs((int)c->x[0]), (sockaddr*)&a, &l) : getsockname(hs((int)c->x[0]), (sockaddr*)&a, &l);
    if (r == 0) to_guest_addr(&a, (void*)c->x[1], (u32*)c->x[2]);
    c->x[0] = (u64)(s64)ret_or_fail(r);
}
HLE_AS(sock_GetPeerName, "_ZN2nn6socket11GetPeerNameEiP8sockaddrPj") { s_name(c, true); }
HLE_AS(nnsock_GetPeerName, "nnsocketGetPeerName") { s_name(c, true); }
HLE_AS(sock_GetSockName, "_ZN2nn6socket11GetSockNameEiP8sockaddrPj") { s_name(c, false); }
HLE_AS(nnsock_GetSockName, "nnsocketGetSockName") { s_name(c, false); }
#ifdef _WIN32
#define DONTWAIT_CHECK(fd, flags, ev) if (((flags) & 0x80) && would_block(fd, ev)) { t_errno = 11; c->x[0] = (u64)(s64)-1; return; }
#else
#define DONTWAIT_CHECK(fd, flags, ev)
#endif
static void s_send(Ctx* c) {
    DONTWAIT_CHECK((int)c->x[0], (int)c->x[3], POLLWRNORM)
    long r = send(hs((int)c->x[0]), (const char*)c->x[1], (int)c->x[2], msg_flags((int)c->x[3]));
    NLOG_IO(r, "[net] send(%d, %llu) = %ld\n", (int)c->x[0], (unsigned long long)c->x[2], r);
    c->x[0] = (u64)(s64)ret_or_fail(r);
}
HLE_AS(sock_Send, "_ZN2nn6socket4SendEiPKvmi") { s_send(c); }
HLE_AS(nnsock_Send, "nnsocketSend") { s_send(c); }
static void s_recv(Ctx* c) {
    DONTWAIT_CHECK((int)c->x[0], (int)c->x[3], POLLRDNORM)
    long r = recv(hs((int)c->x[0]), (char*)c->x[1], (int)c->x[2], msg_flags((int)c->x[3]) & ~MSG_NOSIGNAL);
    NLOG_IO(r, "[net] recv(%d, %llu) = %ld\n", (int)c->x[0], (unsigned long long)c->x[2], r);
    c->x[0] = (u64)(s64)ret_or_fail(r);
}
HLE_AS(sock_Recv, "_ZN2nn6socket4RecvEiPvmi") { s_recv(c); }
HLE_AS(nnsock_Recv, "nnsocketRecv") { s_recv(c); }
HLE_AS(sock_SendTo, "_ZN2nn6socket6SendToEiPKvmiPK8sockaddrj") {
    sockaddr_in a; bool has = to_host_addr((const void*)c->x[4], (u32)c->x[5], &a);
    if (has && is_fake_ncs(a)) { c->x[0] = (u64)natcheck_send((int)c->x[0], (const u8*)c->x[1], (size_t)c->x[2], a); return; }
    DONTWAIT_CHECK((int)c->x[0], (int)c->x[3], POLLWRNORM)
    long r = sendto(hs((int)c->x[0]), (const char*)c->x[1], (int)c->x[2], msg_flags((int)c->x[3]), has ? (sockaddr*)&a : nullptr, has ? sizeof a : 0);
    NLOG_IO(r, "[net] sendto(%d, %llu, %s) = %ld\n", (int)c->x[0], (unsigned long long)c->x[2], has ? addr_str(a).c_str() : "-", r);
    c->x[0] = (u64)(s64)ret_or_fail(r);
}
HLE_AS(sock_RecvFrom, "_ZN2nn6socket8RecvFromEiPvmiP8sockaddrPj") {
    sockaddr_storage a{}; socklen_t l = sizeof a;
    DONTWAIT_CHECK((int)c->x[0], (int)c->x[3], POLLRDNORM)
    long r = recvfrom(hs((int)c->x[0]), (char*)c->x[1], (int)c->x[2], msg_flags((int)c->x[3]) & ~MSG_NOSIGNAL, (sockaddr*)&a, &l);
#ifdef _WIN32
    // an ICMP error for an earlier datagram (unreachable / TTL expired) surfaces here as WSAECONNRESET / WSAENETRESET
    // on a UDP socket, where POSIX stacks ignore it: skip it and read on (the call then blocks or says EWOULDBLOCK)
    for (int k = 0; r < 0 && k < 64 && (WSAGetLastError() == WSAECONNRESET || WSAGetLastError() == WSAENETRESET); k++) {
        static int nlog;
        if (nlog++ < 5) printf("[net] recvfrom(%d): ICMP error %d for an earlier datagram, ignored\n", (int)c->x[0], WSAGetLastError());
        l = sizeof a;
        r = recvfrom(hs((int)c->x[0]), (char*)c->x[1], (int)c->x[2], msg_flags((int)c->x[3]) & ~MSG_NOSIGNAL, (sockaddr*)&a, &l);
    }
    if (r < 0 && WSAGetLastError() == WSAEMSGSIZE) r = (long)c->x[2];   // (truncated datagram: POSIX returns the cut length)
#endif
    if (r >= 0) { natcheck_source(&a); to_guest_addr(&a, (void*)c->x[4], (u32*)c->x[5]); }
    NLOG_IO(r, "[net] recvfrom(%d, %llu) = %ld\n", (int)c->x[0], (unsigned long long)c->x[2], r);
    c->x[0] = (u64)(s64)ret_or_fail(r);
}
HLE_AS(sock_Shutdown, "_ZN2nn6socket8ShutdownEii") { c->x[0] = (u64)(s64)ret_or_fail(shutdown(hs((int)c->x[0]), (int)c->x[1])); }
struct GuestPollfd { s32 fd; s16 events, revents; };
static void s_poll(Ctx* c) {
    GuestPollfd* p = (GuestPollfd*)c->x[0];
    unsigned long n = c->x[1];
    int timeout = (int)c->x[2];
#ifdef _WIN32
    if (n == 0) { if (timeout > 0) Sleep(timeout); c->x[0] = 0; return; }   // (WSAPoll rejects an empty set)
    // The guest's poll bits are the Linux ones (IN 0x1, PRI 0x2, OUT 0x4, ERR 0x8, HUP 0x10, NVAL 0x20, RDNORM 0x40,
    // RDBAND 0x80, WRNORM 0x100, WRBAND 0x200: the game's curl asks 0xc3 to read, 0x104 to write); Winsock's differ
    // (RDNORM 0x100, WRNORM 0x10, ERR 0x1...): translate both ways. WSAPoll fails (WSAEINVAL) on any flag it does not
    // take in events (POLLPRI, POLLWRBAND...): only POLLRDNORM / POLLWRNORM go in. (Tester logs: 0x100 was sent as
    // POLLWRBAND, every poll failed, curl gave up after 20 s = error 2306-0502.)
    std::vector<WSAPOLLFD> w(n);
    for (unsigned long i = 0; i < n; i++) {
        short g = p[i].events, e = 0;
        if (g & (0x1 | 0x40 | 0x80)) e |= POLLRDNORM;
        if (g & (0x4 | 0x100 | 0x200)) e |= POLLWRNORM;
        w[i] = WSAPOLLFD{hs(p[i].fd), e, 0};
    }
    long r = WSAPoll(w.data(), n, timeout);
    for (unsigned long i = 0; i < n; i++) {
        short h = w[i].revents, g = 0, want = p[i].events;
        if (h & (POLLRDNORM | POLLRDBAND)) g |= want & (0x1 | 0x40) ? (short)(want & (0x1 | 0x40)) : (short)0x1;
        if (h & POLLWRNORM) g |= want & (0x4 | 0x100) ? (short)(want & (0x4 | 0x100)) : (short)0x4;
        if (h & POLLERR) g |= 0x8;
        if (h & POLLHUP) g |= 0x10;
        if (h & POLLNVAL) g |= 0x20;
        p[i].revents = g;
    }
    if (r < 0) { static int nlog; if (nlog++ < 8) printf("[net] poll failed (WSA error %d)\n", WSAGetLastError()); }
#else
    for (unsigned long i = 0; i < n; i++) p[i].events &= (POLLIN | POLLPRI | POLLOUT | POLLRDNORM | POLLRDBAND | POLLWRNORM | POLLWRBAND);
    long r = poll((pollfd*)p, n, timeout);   // (same layout: int fd, short events, short revents)
#endif
    c->x[0] = (u64)(s64)ret_or_fail(r);
}
HLE_AS(sock_Poll, "_ZN2nn6socket4PollEP6pollfdmi") { s_poll(c); }
HLE_AS(nnsock_Poll, "nnsocketPoll") { s_poll(c); }
static void s_fcntl(Ctx* c) {
    int fd = (int)c->x[0], cmd = (int)c->x[1], arg = (int)c->x[2];
    long r;
#ifdef _WIN32
    if (cmd == 3) r = (is_nonblock(fd) ? 0x800 : 0) | 2;                 // F_GETFL (O_RDWR)
    else if (cmd == 4) r = set_nonblock(fd, (arg & 0x800) != 0);          // F_SETFL (O_NONBLOCK = 0x800)
    else r = 0;
#else
    if (cmd == 3) {        // F_GETFL
        int fl = fcntl(fd, F_GETFL);
        r = fl < 0 ? -1 : (fl & (O_NONBLOCK | O_ACCMODE));
    } else if (cmd == 4) { // F_SETFL (O_NONBLOCK = 0x800, as on Linux)
        int fl = fcntl(fd, F_GETFL);
        r = fl < 0 ? -1 : fcntl(fd, F_SETFL, (arg & 0x800) ? (fl | O_NONBLOCK) : (fl & ~O_NONBLOCK));
    } else r = 0;
#endif
    NLOG("[net] fcntl(%d, %d, %#x) = %ld\n", fd, cmd, arg, r);
    c->x[0] = (u64)(s64)ret_or_fail(r);
}
HLE_AS(sock_Fcntl, "_ZN2nn6socket5FcntlEiiz") { s_fcntl(c); }
HLE_AS(nnsock_Fcntl, "nnsocketFcntl") { s_fcntl(c); }
static void s_setsockopt(Ctx* c) {
    int hl, hn;
    if (!map_sockopt((int)c->x[1], (int)c->x[2], &hl, &hn)) {
        static int n; if (n++ < 16) printf("[net] setsockopt(%d, level %#x, opt %#x): ignored\n", (int)c->x[0], (int)c->x[1], (int)c->x[2]);
        c->x[0] = 0; return;
    }
#ifdef _WIN32
    if (hn == SO_RCVTIMEO || hn == SO_SNDTIMEO) {   // guest timeval {s64 sec, s64 usec} -> Winsock DWORD milliseconds
        const s64* tv = (const s64*)c->x[3];
        DWORD ms = tv ? (DWORD)(tv[0] * 1000 + tv[1] / 1000) : 0;
        c->x[0] = (u64)(s64)ret_or_fail(setsockopt(hs((int)c->x[0]), hl, hn, (const char*)&ms, sizeof ms));
        return;
    }
#endif
    long r = setsockopt(hs((int)c->x[0]), hl, hn, (const char*)c->x[3], (socklen_t)c->x[4]);
    c->x[0] = (u64)(s64)ret_or_fail(r);
}
HLE_AS(sock_SetSockOpt, "_ZN2nn6socket10SetSockOptEiiiPKvj") { s_setsockopt(c); }
HLE_AS(nnsock_SetSockOpt, "nnsocketSetSockOpt") { s_setsockopt(c); }
static void s_getsockopt(Ctx* c) {
    int hl, hn;
    if (!map_sockopt((int)c->x[1], (int)c->x[2], &hl, &hn)) {
        if (c->x[3] && c->x[4] && *(u32*)c->x[4] >= 4) *(u32*)c->x[3] = 0;
        c->x[0] = 0; return;
    }
    socklen_t l = c->x[4] ? *(u32*)c->x[4] : 0;
    long r = getsockopt(hs((int)c->x[0]), hl, hn, (char*)c->x[3], &l);
#ifdef _WIN32
    if (r == 0 && hn == SO_ERROR && c->x[3] && *(int*)c->x[3]) { WSASetLastError(*(int*)c->x[3]); *(int*)c->x[3] = host_errno(); }
#endif
    if (c->x[4]) *(u32*)c->x[4] = l;
    c->x[0] = (u64)(s64)ret_or_fail(r);
}
HLE_AS(sock_GetSockOpt, "_ZN2nn6socket10GetSockOptEiiiPvPj") { s_getsockopt(c); }
HLE_AS(nnsock_GetSockOpt, "nnsocketGetSockOpt") { s_getsockopt(c); }
HLE_AS(sock_GetLastErrno, "_ZN2nn6socket12GetLastErrnoEv") { c->x[0] = (u64)(s64)t_errno; }
HLE_AS(nnsock_GetLastErrno, "nnsocketGetLastErrno") { c->x[0] = (u64)(s64)t_errno; }
HLE_AS(nnsock_SetLastErrno, "nnsocketSetLastErrno") { t_errno = (int)c->x[0]; }
HLE_AS(nnsock_Cancel, "nnsocketCancel") { c->x[0] = 0; }
HLE_AS(nnsock_RequestCancelHandle, "nnsocketRequestCancelHandle") { c->x[0] = 1; }

// byte order / text helpers
HLE_AS(sock_InetHtonl, "_ZN2nn6socket9InetHtonlEj") { c->x[0] = htonl((u32)c->x[0]); }
HLE_AS(sock_InetNtohl, "_ZN2nn6socket9InetNtohlEj") { c->x[0] = ntohl((u32)c->x[0]); }
HLE_AS(sock_InetHtons, "_ZN2nn6socket9InetHtonsEt") { c->x[0] = htons((u16)c->x[0]); }
HLE_AS(sock_InetNtohs, "_ZN2nn6socket9InetNtohsEt") { c->x[0] = ntohs((u16)c->x[0]); }
HLE_AS(nnsock_InetHtons, "nnsocketInetHtons") { c->x[0] = htons((u16)c->x[0]); }
HLE_AS(nnsock_InetNtohs, "nnsocketInetNtohs") { c->x[0] = ntohs((u16)c->x[0]); }
HLE_AS(sock_InetNtoa, "_ZN2nn6socket8InetNtoaE7in_addr") {
    static thread_local char b[16]; in_addr a; a.s_addr = (u32)c->x[0];
    snprintf(b, sizeof b, "%s", inet_ntoa(a)); c->x[0] = (u64)b;
}
HLE_AS(sock_InetAton, "_ZN2nn6socket8InetAtonEPKcP7in_addr") { c->x[0] = (u64)(inet_pton(AF_INET, (const char*)c->x[0], (in_addr*)c->x[1]) == 1); }
HLE_AS(sock_InetPton, "_ZN2nn6socket8InetPtonEiPKcPv") {
    int af = (int)c->x[0] == 2 ? AF_INET : (int)c->x[0] == 28 ? AF_INET6 : (int)c->x[0];
    c->x[0] = (u64)(s64)inet_pton(af, (const char*)c->x[1], (void*)c->x[2]);
}
HLE_AS(sock_InetNtop, "_ZN2nn6socket8InetNtopEiPKvPcj") {
    int af = (int)c->x[0] == 2 ? AF_INET : (int)c->x[0] == 28 ? AF_INET6 : (int)c->x[0];
    c->x[0] = (u64)inet_ntop(af, (const void*)c->x[1], (char*)c->x[2], (socklen_t)c->x[3]);
}
HLE_AS(sock_GAIStrError, "_ZN2nn6socket11GAIStrErrorEi") { c->x[0] = (u64)"name resolution failed"; }

HLE_AS(sock_GetAddrInfo, "_ZN2nn6socket11GetAddrInfoEPKcS2_PK8addrinfoPPS3_") {
    const char* node = (const char*)c->x[0]; const char* svc = (const char*)c->x[1];
    const BsdAddrinfo* hints = (const BsdAddrinfo*)c->x[2];
    BsdAddrinfo** out = (BsdAddrinfo**)c->x[3];
    in_addr ip{};
    int r = node ? resolve(node, &ip) : (ip.s_addr = htonl(INADDR_ANY), 0);
    if (r) { if (out) *out = nullptr; c->x[0] = (u64)(s64)r; return; }
    BsdAddrinfo* ai = (BsdAddrinfo*)calloc(1, sizeof(BsdAddrinfo) + sizeof(BsdSockaddrIn));
    BsdSockaddrIn* sa = (BsdSockaddrIn*)(ai + 1);
    sa->len = sizeof *sa; sa->family = 2; sa->addr = ip.s_addr;
    sa->port = svc ? htons((u16)atoi(svc)) : 0;
    ai->family = 2; ai->socktype = hints ? hints->socktype : 1; ai->protocol = hints ? hints->protocol : 0;
    ai->addrlen = sizeof *sa; ai->addr = sa;
    if (out) *out = ai;
    c->x[0] = 0;
}
HLE_AS(sock_FreeAddrInfo, "_ZN2nn6socket12FreeAddrInfoEP8addrinfo") {
    for (BsdAddrinfo* a = (BsdAddrinfo*)c->x[0]; a;) { BsdAddrinfo* n = a->next; free(a); a = n; }
}
static void s_gethostbyname(Ctx* c) {
    struct GuestHostent { char* h_name; char** h_aliases; s32 h_addrtype, h_length; char** h_addr_list; };   // (BSD layout)
    struct HostentStore { GuestHostent h; char* list[2]; char* aliases[1]; in_addr a; char name[256]; };
    static thread_local HostentStore s;
    in_addr ip{};
    if (resolve((const char*)c->x[0], &ip) != 0) { c->x[0] = 0; return; }
    memset(&s, 0, sizeof s);
    snprintf(s.name, sizeof s.name, "%s", (const char*)c->x[0]);
    s.a = ip; s.list[0] = (char*)&s.a; s.list[1] = nullptr; s.aliases[0] = nullptr;
    s.h.h_name = s.name; s.h.h_aliases = s.aliases; s.h.h_addrtype = 2; s.h.h_length = 4; s.h.h_addr_list = s.list;
    c->x[0] = (u64)&s.h;
}
HLE_AS(sock_GetHostByName, "_ZN2nn6socket13GetHostByNameEPKc") { s_gethostbyname(c); }
// (libcurl's resolver) hostent* nnsocketGetHostByNameCancel(const char* name, int cancelHandle)
HLE_AS(nnsock_GetHostByNameCancel_impl, "nnsocketGetHostByNameCancel") { s_gethostbyname(c); }
