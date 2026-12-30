// HLE: nn::ssl (TLS client) on host OpenSSL, plus nn::nsd::ResolveEx (FQDN '%' expansion), for Splatoon 2 online.
//
// The game's libcurl (Siglo TLS backend) drives the nnssl C API: a Context per connection, a Connection created on
// a socket it already connected (guest descriptor = host descriptor, see hle_net.cpp), non-blocking I/O mode, and it
// expects "would block" (ssl module 123, description 204) to retry. The socket stays owned by curl (option
// DoNotCloseSocket), so a Connection never closes it.
//
// Certificate policy (the game's own Nintendo CA list is irrelevant for our server):
//   INKSPLASH_TLS_PIN=<hex>   the server key must have this SHA-256 (of its SubjectPublicKeyInfo); inksplash2-login
//                             writes it after checking the server over HTTPS with the system's certificate store
//   INKSPLASH_CA=<pem file>   verify the server against this CA (chain + host name = the name the game asked for)
//   (neither)                 no verification (local tests with a self-signed server certificate)
//   INKSPLASH_SERVER_HOST=<name>  the server sits behind an HTTPS proxy (Cloudflare tunnel): connections to Nintendo
//                             host names use this name instead (TLS SNI, certificate check against the system's
//                             certificate store, and the HTTP Host header), so the proxy routes them to our server
// INKSPLASH_NET_LOG=1 logs every TLS call.
#include "hle.h"
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#define strcasecmp _stricmp
#define strncasecmp _strnicmp
static void sock_nonblock(int fd) { u_long v = 1; ioctlsocket((SOCKET)(uintptr_t)(unsigned)fd, FIONBIO, &v); }
static void sock_wait(int fd, bool read, int ms) { WSAPOLLFD p{(SOCKET)(uintptr_t)(unsigned)fd, (short)(read ? POLLRDNORM : POLLWRNORM), 0}; WSAPoll(&p, 1, ms); }
#else
#include <poll.h>
#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>
#include <strings.h>
#include <arpa/inet.h>
static void sock_nonblock(int fd) { int fl = fcntl(fd, F_GETFL, 0); if (fl >= 0) fcntl(fd, F_SETFL, fl | O_NONBLOCK); }
static void sock_wait(int fd, bool read, int ms) { pollfd p{fd, (short)(read ? POLLIN : POLLOUT), 0}; poll(&p, 1, ms); }
#endif
#include <openssl/ssl.h>
#include <openssl/err.h>
#include <openssl/x509v3.h>
#include <openssl/evp.h>
#ifdef _WIN32
#include <wincrypt.h>
#endif
#include <chrono>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <string>
#include <map>
#include <mutex>

static bool ssl_log() { static const bool on = getenv("INKSPLASH_NET_LOG") && atoi(getenv("INKSPLASH_NET_LOG")); return on; }
#define SLOG(...) do { if (ssl_log()) printf(__VA_ARGS__); } while (0)

// nn::Result values (module 123 = ssl)
static constexpr u32 kSslOk = 0;
static constexpr u32 kSslWouldBlock = (204u << 9) | 123;     // 0x1987b: curl retries (CURLE_AGAIN)
static constexpr u32 kSslVerifyFailed = (207u << 9) | 123;   // 0x19e7b: curl reports a certificate failure
static constexpr u32 kSslFailure = (201u << 9) | 123;        // anything else: connection error
static constexpr u32 kSslBadHandle = (102u << 9) | 123;

namespace {
struct SslCtx { u64 id; };
struct SslConn {
    u64 id = 0, ctx = 0;
    int fd = -1;
    int io_mode = 1;                  // 1 blocking, 2 non-blocking
    std::string host;
    bool proxied = false;             // Nintendo host name sent to INKSPLASH_SERVER_HOST (SNI + Host header)
    SSL* ssl = nullptr;
    bool done = false;                // handshake finished
    u32 verify_err = 0;
};
std::mutex g_m;
u64 g_next = 1;
std::map<u64, SslCtx> g_ctx;
std::map<u64, SslConn> g_conn;
SSL_CTX* g_sslctx;
bool g_verify;
}

static const char* server_host() { const char* e = getenv("INKSPLASH_SERVER_HOST"); return e && *e ? e : nullptr; }
static bool nintendo_host(const std::string& h) {
    std::string n = h; for (auto& ch : n) ch = (char)tolower((unsigned char)ch);
    auto ends = [&](const char* suf) { size_t l = strlen(suf); return n.size() >= l && n.compare(n.size() - l, l, suf) == 0; };
    return ends(".nintendo.net") || ends(".nintendo.com") || n == "nintendo.net";
}
static void load_system_roots(SSL_CTX* ctx) {
#ifdef _WIN32
    // (a static OpenSSL does not know the Windows store: copy its trusted roots)
    X509_STORE* st = SSL_CTX_get_cert_store(ctx);
    int n = 0;
    if (HCERTSTORE hs = CertOpenSystemStoreW(0, L"ROOT")) {
        for (PCCERT_CONTEXT pc = nullptr; (pc = CertEnumCertificatesInStore(hs, pc));) {
            const unsigned char* p = pc->pbCertEncoded;
            if (X509* x = d2i_X509(nullptr, &p, (long)pc->cbCertEncoded)) { if (X509_STORE_add_cert(st, x) == 1) n++; X509_free(x); }
        }
        CertCloseStore(hs, 0);
    }
    printf("[ssl] %d root certificates from the Windows store\n", n);
#elif defined(__ANDROID__)
    // One file for each, named by the old hash OpenSSL no longer looks for (X509_NAME_hash_old): all read, once.
    X509_STORE* store = SSL_CTX_get_cert_store(ctx);
    int n = 0;
    for (const char* dir : {"/apex/com.android.conscrypt/cacerts", "/system/etc/security/cacerts"}) {
        DIR* d = n ? nullptr : opendir(dir);
        if (!d) continue;
        while (dirent* e = readdir(d)) {
            FILE* f = e->d_name[0] == '.' ? nullptr : fopen((std::string(dir) + "/" + e->d_name).c_str(), "r");
            if (!f) continue;
            if (X509* x = PEM_read_X509(f, nullptr, nullptr, nullptr)) { n += X509_STORE_add_cert(store, x) == 1; X509_free(x); }
            fclose(f);
        }
        closedir(d);
    }
    ERR_clear_error();
    printf("[ssl] %d root certificates of the phone\n", n);
#else
    // OpenSSL's own default paths are the ones it was built with: the static OpenSSL of the Linux kit points into the
    // build machine (no certificates there: every server certificate was rejected). The distributions' CA bundles
    // instead (SSL_CERT_FILE / SSL_CERT_DIR, when set, still come first through the default paths).
    SSL_CTX_set_default_verify_paths(ctx);
    ERR_clear_error();
    static const char* bundles[] = {
        "/etc/ssl/certs/ca-certificates.crt",                 // Debian, Ubuntu, Arch, Gentoo, SteamOS
        "/etc/pki/tls/certs/ca-bundle.crt",                   // Fedora, RHEL
        "/etc/pki/ca-trust/extracted/pem/tls-ca-bundle.pem",  // Fedora, RHEL (newer)
        "/etc/ssl/ca-bundle.pem",                             // openSUSE
        "/etc/ssl/cert.pem",                                  // Alpine, Arch, Void
        "/var/lib/ca-certificates/ca-bundle.pem",             // openSUSE (older)
    };
    const char* used = nullptr;
    for (const char* b : bundles)
        if (access(b, R_OK) == 0 && SSL_CTX_load_verify_locations(ctx, b, nullptr) == 1) { used = b; break; }
    if (!used && access("/etc/ssl/certs", R_OK) == 0 && SSL_CTX_load_verify_locations(ctx, nullptr, "/etc/ssl/certs") == 1)
        used = "/etc/ssl/certs";
    ERR_clear_error();
    printf("[ssl] root certificates: %s\n", used ? used : "none found (set SSL_CERT_FILE)");
#endif
}

static SSL_CTX* host_ctx() {
    if (g_sslctx) return g_sslctx;
    OPENSSL_init_ssl(0, nullptr);
    g_sslctx = SSL_CTX_new(TLS_client_method());
    SSL_CTX_set_min_proto_version(g_sslctx, TLS1_2_VERSION);
    SSL_CTX_set_mode(g_sslctx, SSL_MODE_ACCEPT_MOVING_WRITE_BUFFER);   // (Write may retry from a rewritten copy)
    const char* ca = getenv("INKSPLASH_CA");
    if (server_host()) {
        load_system_roots(g_sslctx);
        g_verify = true;
        SSL_CTX_set_verify(g_sslctx, SSL_VERIFY_PEER, nullptr);
        printf("[ssl] server behind a proxy: %s, system certificate store\n", server_host());
    } else if (ca && *ca) {
        if (SSL_CTX_load_verify_locations(g_sslctx, ca, nullptr) == 1) {
            g_verify = true;
            SSL_CTX_set_verify(g_sslctx, SSL_VERIFY_PEER, nullptr);
            printf("[ssl] server certificates verified against %s\n", ca);
        } else printf("[ssl] INKSPLASH_CA=%s: unreadable, certificates NOT verified\n", ca);
    } else if (getenv("INKSPLASH_TLS_PIN") && *getenv("INKSPLASH_TLS_PIN")) printf("[ssl] server key pinned (INKSPLASH_TLS_PIN)\n");
    else printf("[ssl] no INKSPLASH_CA / INKSPLASH_TLS_PIN: server certificates not verified (local tests only)\n");
    return g_sslctx;
}

// Guest layouts: nn::ssl::Context and nnsslConnection start with their 64-bit id (the SDK's own layout).
static u64 conn_id(u64 guest) { return guest ? *(u64*)guest : 0; }

// ---------------------------------------------------------------- library / context
HLE_AS(ssl_Initialize, "nnsslInitialize") { SLOG("[ssl] Initialize\n"); c->x[0] = kSslOk; }
HLE_AS(ssl_InitializeCpp, "_ZN2nn3ssl10InitializeEv") { c->x[0] = kSslOk; }
HLE_AS(ssl_InitializeCpp2, "_ZN2nn3ssl10InitializeEj") { c->x[0] = kSslOk; }
HLE_AS(ssl_Finalize, "nnsslFinalize") { c->x[0] = kSslOk; }
HLE_AS(ssl_FinalizeCpp, "_ZN2nn3ssl8FinalizeEv") { c->x[0] = kSslOk; }

static void ctx_create(Ctx* c) {
    std::lock_guard<std::mutex> l(g_m);
    host_ctx();
    u64 id = g_next++;
    g_ctx[id] = SslCtx{id};
    *(u64*)c->x[0] = id;
    SLOG("[ssl] Context::Create(version %u) -> %llu\n", (u32)c->x[1], (unsigned long long)id);
    c->x[0] = kSslOk;
}
HLE_AS(ssl_ContextCreate, "_ZN2nn3ssl7Context6CreateENS1_10SslVersionE") { ctx_create(c); }
HLE_AS(ssl_ContextCtor, "_ZN2nn3ssl7ContextC1Ev") { *(u64*)c->x[0] = 0; }
HLE_AS(ssl_ContextDestroyCpp, "_ZN2nn3ssl7Context7DestroyEv") {
    std::lock_guard<std::mutex> l(g_m); g_ctx.erase(*(u64*)c->x[0]); *(u64*)c->x[0] = 0; c->x[0] = kSslOk;
}
// ImportServerPki(u64* outCertId, const char* cert, u32 size, CertificateFormat): the game's Nintendo CAs; not
// used for our server (see INKSPLASH_CA), accepted so the game goes on.
HLE_AS(ssl_ImportServerPki, "_ZN2nn3ssl7Context15ImportServerPkiEPmPKcjNS0_17CertificateFormatE") {
    static u64 n = 1;
    if (c->x[1]) *(u64*)c->x[1] = n++;
    SLOG("[ssl] ImportServerPki(%u bytes, format %u)\n", (u32)c->x[3], (u32)c->x[4]);
    c->x[0] = kSslOk;
}
HLE_AS(ssl_ContextGetContextId, "nnsslContextGetContextId") {
    u64 id = c->x[0] ? *(u64*)c->x[0] : 0;
    if (c->x[1]) *(u64*)c->x[1] = id;
    c->x[0] = kSslOk;
}
HLE_AS(ssl_ContextDestroy, "nnsslContextDestroy") {
    std::lock_guard<std::mutex> l(g_m);
    if (c->x[0]) { g_ctx.erase(*(u64*)c->x[0]); *(u64*)c->x[0] = 0; }
    c->x[0] = kSslOk;
}

// ---------------------------------------------------------------- connection
static SslConn* find(u64 guest) {
    auto it = g_conn.find(conn_id(guest));
    return it == g_conn.end() ? nullptr : &it->second;
}
HLE_AS(ssl_ConnectionCreate, "nnsslConnectionCreate") {
    std::lock_guard<std::mutex> l(g_m);
    u64 id = g_next++;
    SslConn& k = g_conn[id];
    k.id = id; k.ctx = c->x[1] ? *(u64*)c->x[1] : 0;
    *(u64*)c->x[0] = id;
    ((u64*)c->x[0])[1] = k.ctx;
    SLOG("[ssl] ConnectionCreate -> %llu\n", (unsigned long long)id);
    c->x[0] = kSslOk;
}
HLE_AS(ssl_ConnectionDestroy, "nnsslConnectionDestroy") {
    std::lock_guard<std::mutex> l(g_m);
    if (SslConn* k = find(c->x[0])) {
        SLOG("[ssl] ConnectionDestroy %llu (%s)\n", (unsigned long long)k->id, k->host.c_str());
        if (k->ssl) SSL_free(k->ssl);   // (no shutdown alert: curl owns and closes the socket)
        g_conn.erase(k->id);
        *(u64*)c->x[0] = 0;
    }
    c->x[0] = kSslOk;
}
HLE_AS(ssl_ConnectionGetConnectionId, "nnsslConnectionGetConnectionId") {
    std::lock_guard<std::mutex> l(g_m);
    SslConn* k = find(c->x[0]);
    if (c->x[1]) *(u64*)c->x[1] = k ? k->id : 0;
    c->x[0] = k ? kSslOk : kSslBadHandle;
}
HLE_AS(ssl_ConnectionSetOption, "nnsslConnectionSetOption") {
    SLOG("[ssl] SetOption(%u, %u)\n", (u32)c->x[1], (u32)c->x[2]);   // 0 = DoNotCloseSocket (always true here)
    c->x[0] = kSslOk;
}
HLE_AS(ssl_ConnectionSetSocketDescriptor, "nnsslConnectionSetSocketDescriptor") {
    std::lock_guard<std::mutex> l(g_m);
    SslConn* k = find(c->x[0]);
    if (k) {
        k->fd = (int)c->x[1];
        // The game hands over a socket it made blocking (the console's ssl service owns the I/O from then on) and
        // picks blocking or not per connection with SetIoMode: our side always works non-blocking on the descriptor
        // and waits itself in blocking mode (ssl_io).
        sock_nonblock(k->fd);
    }
    c->x[0] = k ? kSslOk : kSslBadHandle;
}
HLE_AS(ssl_ConnectionSetHostName, "nnsslConnectionSetHostName") {
    std::lock_guard<std::mutex> l(g_m);
    SslConn* k = find(c->x[0]);
    if (k && c->x[1]) k->host.assign((const char*)c->x[1], strnlen((const char*)c->x[1], (u32)c->x[2]));
    c->x[0] = k ? kSslOk : kSslBadHandle;
}
HLE_AS(ssl_ConnectionSetVerifyOption, "nnsslConnectionSetVerifyOption") { c->x[0] = kSslOk; }
HLE_AS(ssl_ConnectionSetSessionCacheMode, "nnsslConnectionSetSessionCacheMode") { c->x[0] = kSslOk; }
HLE_AS(ssl_ConnectionSetIoMode, "nnsslConnectionSetIoMode") {
    std::lock_guard<std::mutex> l(g_m);
    SslConn* k = find(c->x[0]);
    if (k) k->io_mode = (int)c->x[1];
    SLOG("[ssl] SetIoMode(%u)\n", (u32)c->x[1]);
    c->x[0] = k ? kSslOk : kSslBadHandle;
}

// One OpenSSL call; in blocking mode wait on the socket and retry. Returns the nn::Result.
template <class F> static u32 ssl_io(SslConn* k, F op, int* out) {
    for (;;) {
        ERR_clear_error();
        int r = op();
        if (r > 0) { if (out) *out = r; return kSslOk; }
        int e = SSL_get_error(k->ssl, r);
        if (e == SSL_ERROR_ZERO_RETURN) { if (out) *out = 0; return kSslOk; }   // closed by the peer
        if (e == SSL_ERROR_WANT_READ || e == SSL_ERROR_WANT_WRITE) {
            if (k->io_mode != 1) return kSslWouldBlock;
            sock_wait(k->fd, e == SSL_ERROR_WANT_READ, 1000);
            continue;
        }
        if (e == SSL_ERROR_SYSCALL && r == 0) { if (out) *out = 0; return kSslOk; }   // EOF without close_notify
        unsigned long ee = ERR_peek_error();
        printf("[ssl] %s: error %d (%s)\n", k->host.c_str(), e, ee ? ERR_error_string(ee, nullptr) : "socket");
        return kSslFailure;
    }
}

static bool pin_ok(SSL* ssl) {
    const char* pin = getenv("INKSPLASH_TLS_PIN");
    if (!pin || !*pin) return true;
    X509* cert = SSL_get1_peer_certificate(ssl);
    if (!cert) return false;
    unsigned char* der = nullptr;
    int n = i2d_X509_PUBKEY(X509_get_X509_PUBKEY(cert), &der);
    X509_free(cert);
    if (n <= 0) return false;
    unsigned char h[32]; unsigned hl = 0;
    EVP_Digest(der, (size_t)n, h, &hl, EVP_sha256(), nullptr);
    OPENSSL_free(der);
    char hex[65];
    for (int i = 0; i < 32; i++) snprintf(hex + 2 * i, 3, "%02x", h[i]);
    return strcasecmp(hex, pin) == 0;
}

// DoHandshakeWithCertBuffer(conn, u32* outCertBufferSize, u32* outCertCount)
static void handshake(Ctx* c) {
    std::lock_guard<std::mutex> l(g_m);
    SslConn* k = find(c->x[0]);
    if (c->x[1]) *(u32*)c->x[1] = 0;
    if (c->x[2]) *(u32*)c->x[2] = 0;
    if (!k) { c->x[0] = kSslBadHandle; return; }
    if (!k->ssl) {
        k->ssl = SSL_new(host_ctx());
        SSL_set_fd(k->ssl, k->fd);
        // (the game also connects by IP: the secure server's station URL, resolved by the game; behind the proxy
        // every server it reaches is ours)
        in_addr ip4;
        k->proxied = server_host() && (nintendo_host(k->host) || inet_pton(AF_INET, k->host.c_str(), &ip4) == 1);
        const char* name = k->proxied ? server_host() : k->host.c_str();
        if (*name) {
            SSL_set_tlsext_host_name(k->ssl, name);
            if (g_verify) SSL_set1_host(k->ssl, name);
        }
        printf("[ssl] handshake with %s (fd %d)\n", k->host.c_str(), k->fd);
    }
    if (k->done) { c->x[0] = kSslOk; return; }
    u32 r = ssl_io(k, [&] { return SSL_connect(k->ssl); }, nullptr);
    if (r == kSslOk && !pin_ok(k->ssl)) {
        printf("[ssl] %s: server key does not match INKSPLASH_TLS_PIN, refused\n", k->host.c_str());
        k->verify_err = kSslVerifyFailed;
        r = kSslVerifyFailed;
    } else if (r == kSslOk) {
        k->done = true;
        printf("[ssl] %s: connected (%s, %s)\n", k->host.c_str(), SSL_get_version(k->ssl), SSL_get_cipher(k->ssl));
    } else if (r == kSslFailure && g_verify && SSL_get_verify_result(k->ssl) != X509_V_OK) {
        long v = SSL_get_verify_result(k->ssl);
        printf("[ssl] %s: certificate rejected (%s)\n", k->host.c_str(), X509_verify_cert_error_string(v));
        k->verify_err = kSslVerifyFailed;
        r = kSslVerifyFailed;
    }
    c->x[0] = r;
}
HLE_AS(ssl_DoHandshakeWithCertBuffer, "nnsslConnectionDoHandshakeWithCertBuffer") { handshake(c); }
HLE_AS(ssl_DoHandshake, "nnsslConnectionDoHandshake") { handshake(c); }
HLE_AS(ssl_GetVerifyCertError, "nnsslConnectionGetVerifyCertError") {
    std::lock_guard<std::mutex> l(g_m);
    SslConn* k = find(c->x[0]);
    if (c->x[1]) *(u32*)c->x[1] = k ? k->verify_err : 0;
    c->x[0] = kSslOk;
}

static SslConn* ready(Ctx* c) {
    SslConn* k = find(c->x[0]);
    return k && k->ssl && k->done ? k : nullptr;
}
// Read / Peek / Write (conn, buffer, int* outCount, u32 size)
HLE_AS(ssl_Read, "nnsslConnectionRead") {
    std::lock_guard<std::mutex> l(g_m);
    SslConn* k = ready(c); int* out = (int*)c->x[2]; void* buf = (void*)c->x[1]; int n = (int)(u32)c->x[3];
    if (out) *out = 0;
    if (!k) { c->x[0] = kSslBadHandle; return; }
    c->x[0] = ssl_io(k, [&] { return SSL_read(k->ssl, buf, n); }, out);
    SLOG("[ssl] Read(%d) -> 0x%x, %d\n", n, (u32)c->x[0], out ? *out : -1);
}
HLE_AS(ssl_Peek, "nnsslConnectionPeek") {
    std::lock_guard<std::mutex> l(g_m);
    SslConn* k = ready(c); int* out = (int*)c->x[2]; void* buf = (void*)c->x[1]; int n = (int)(u32)c->x[3];
    if (out) *out = 0;
    if (!k) { c->x[0] = kSslBadHandle; return; }
    c->x[0] = ssl_io(k, [&] { return SSL_peek(k->ssl, buf, n); }, out);
}
// An HTTP request (method line + headers in one write, as curl sends them): Host -> the proxy's name.
static bool host_rewrite(const char* b, int n, const char* host, std::string& out) {
    int i = 0;
    while (i < n && i < 10 && b[i] >= 'A' && b[i] <= 'Z') i++;
    if (i == 0 || i >= n || b[i] != ' ') return false;
    std::string s(b, (size_t)n);
    size_t end = s.find("\r\n\r\n");
    for (size_t p = s.find("\r\n"); p != std::string::npos && (end == std::string::npos || p < end); p = s.find("\r\n", p + 2)) {
        if (strncasecmp(s.c_str() + p + 2, "host:", 5) != 0) continue;
        size_t v = p + 7, e = s.find("\r\n", v);
        if (e == std::string::npos) return false;
        out = s.substr(0, v) + " " + host + s.substr(e);
        return true;
    }
    return false;
}
void inkrec_request(const char* b, int n);   // (hle_inkrec.cpp: the match's ink follows its replay)
HLE_AS(ssl_Write, "nnsslConnectionWrite") {
    std::lock_guard<std::mutex> l(g_m);
    SslConn* k = ready(c); int* out = (int*)c->x[2]; const void* buf = (const void*)c->x[1]; int n = (int)(u32)c->x[3];
    if (out) *out = 0;
    if (!k) { c->x[0] = kSslBadHandle; return; }
    if (n > 20) inkrec_request((const char*)buf, n);
    std::string req;
    if (k->proxied && host_rewrite((const char*)buf, n, server_host(), req)) {
        c->x[0] = ssl_io(k, [&] { return SSL_write(k->ssl, req.data(), (int)req.size()); }, out);
        if (c->x[0] == kSslOk && out) *out = n;   // (SSL_write sends all or nothing)
    } else
        c->x[0] = ssl_io(k, [&] { return SSL_write(k->ssl, buf, n); }, out);
    SLOG("[ssl] Write(%d) -> 0x%x, %d\n", n, (u32)c->x[0], out ? *out : -1);
}
HLE_AS(ssl_Pending, "nnsslConnectionPending") {
    std::lock_guard<std::mutex> l(g_m);
    SslConn* k = ready(c);
    if (c->x[1]) *(int*)c->x[1] = k ? SSL_pending(k->ssl) : 0;
    c->x[0] = kSslOk;
}

// ---------------------------------------------------------------- nn::nsd
// ResolveEx(Fqdn* out, const Fqdn& in): Nintendo host names carry '%' for the environment ("lp1" = retail).
HLE_AS(nsd_ResolveEx, "_ZN2nn3nsd9ResolveExEPNS0_4FqdnERKS1_") {
    char* out = (char*)c->x[0]; const char* in = (const char*)c->x[1];
    std::string s;
    for (const char* p = in; *p && s.size() < 250; p++) { if (*p == '%') s += "lp1"; else s += *p; }
    snprintf(out, 256, "%s", s.c_str());
    SLOG("[net] nsd %s -> %s\n", in, out);
    c->x[0] = 0;
}
HLE_AS(nsd_Resolve, "_ZN2nn3nsd7ResolveEPNS0_4FqdnERKS1_") {
    char* out = (char*)c->x[0]; const char* in = (const char*)c->x[1];
    std::string s;
    for (const char* p = in; *p && s.size() < 250; p++) { if (*p == '%') s += "lp1"; else s += *p; }
    snprintf(out, 256, "%s", s.c_str());
    c->x[0] = 0;
}

// ---------------------------------------------------------------- our own server's HTTP API (friends, presence)
// A blocking HTTPS request to the Inksplash2 server (background threads only), same TLS rules as the game's
// connections: behind the proxy (INKSPLASH_SERVER_HOST) the system store, else INKSPLASH_CA / INKSPLASH_TLS_PIN.
// Returns the HTTP status (0: no answer) and the body.
#ifndef _WIN32
#include <netdb.h>
#include <sys/socket.h>
#include <unistd.h>
#endif
std::string inks_sha256(const std::string& s) {   // (hle_saveguard.cpp)
    unsigned char h[EVP_MAX_MD_SIZE]; unsigned n = 0; char b[3]; std::string o;
    EVP_Digest(s.data(), s.size(), h, &n, EVP_sha256(), nullptr);
    for (unsigned i = 0; i < n; i++) { snprintf(b, sizeof b, "%02x", h[i]); o += b; }
    return o;
}
int inks_api(const char* method, const char* path, const std::string& token, const std::string& body, std::string* resp) {
    const char* host = server_host();
    const char* ip = getenv("INKSPLASH_SERVER_IP");
    std::string name = host ? host : (ip ? ip : "");
    if (name.empty()) return 0;
    const char* port = getenv("INKSPLASH_API_PORT");
    if (!port || !*port) port = "443";
    addrinfo hints{}; hints.ai_family = AF_INET; hints.ai_socktype = SOCK_STREAM;
    addrinfo* ai = nullptr;
    if (getaddrinfo(name.c_str(), port, &hints, &ai) != 0 || !ai) return 0;
#ifdef _WIN32
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) { freeaddrinfo(ai); return 0; }
    DWORD tmo = 8000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char*)&tmo, sizeof tmo); setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char*)&tmo, sizeof tmo);
    auto close_s = [&] { closesocket(s); };
    int fd = (int)s;
#else
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) { freeaddrinfo(ai); return 0; }
    timeval tmo{8, 0};
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tmo, sizeof tmo); setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tmo, sizeof tmo);
    auto close_s = [&] { close(s); };
    int fd = s;
#endif
    int cr = connect(s, ai->ai_addr, (int)ai->ai_addrlen);
    freeaddrinfo(ai);
    if (cr != 0) { close_s(); return 0; }
    SSL* ssl = SSL_new(host_ctx());
    SSL_set_fd(ssl, fd);
    SSL_set_tlsext_host_name(ssl, name.c_str());
    if (g_verify) SSL_set1_host(ssl, name.c_str());
    int status = 0;
    if (SSL_connect(ssl) == 1 && pin_ok(ssl)) {
        std::string req = std::string(method) + " " + path + " HTTP/1.1\r\nHost: " + name + "\r\nAuthorization: Bearer " + token +
                          "\r\nUser-Agent: Inksplash2\r\nContent-Type: text/plain\r\nContent-Length: " + std::to_string(body.size()) +
                          "\r\nConnection: close\r\n\r\n" + body;
        if (SSL_write(ssl, req.data(), (int)req.size()) == (int)req.size()) {
            std::string all;
            char buf[4096];
            for (int n; (n = SSL_read(ssl, buf, sizeof buf)) > 0 && all.size() < (1u << 20);) all.append(buf, (size_t)n);
            size_t he = all.find("\r\n\r\n");
            if (all.compare(0, 5, "HTTP/") == 0 && he != std::string::npos) {
                status = atoi(all.c_str() + all.find(' ') + 1);
                std::string head = all.substr(0, he), b = all.substr(he + 4);
                for (auto& ch : head) ch = (char)tolower((unsigned char)ch);
                if (head.find("transfer-encoding: chunked") != std::string::npos) {   // (Go answers chunked past ~4 KB)
                    std::string d;
                    for (size_t p = 0; p < b.size();) {
                        size_t le = b.find("\r\n", p);
                        if (le == std::string::npos) break;
                        size_t n = strtoul(b.c_str() + p, nullptr, 16);
                        if (!n) break;
                        d.append(b, le + 2, n);
                        p = le + 2 + n + 2;
                    }
                    b.swap(d);
                }
                if (resp) *resp = b;
            }
        }
    } else printf("[friends] %s: TLS to the server failed\n", path);
    SSL_free(ssl);
    close_s();
    return status;
}

// ---------------------------------------------------------------- a TLS connection for the chat (hle_chat.cpp; its own threads only)
// ours: to our server, with the rules above; otherwise to a public host, always checked against the system's certificates.
struct InksTls { SSL* ssl = nullptr; int fd = -1; };
static void sock_close(int fd) {
#ifdef _WIN32
    closesocket((SOCKET)(uintptr_t)(unsigned)fd);
#else
    close(fd);
#endif
}
static SSL_CTX* public_ctx() {
    static SSL_CTX* const ctx = [] {
        SSL_CTX* c = SSL_CTX_new(TLS_client_method());
        SSL_CTX_set_min_proto_version(c, TLS1_2_VERSION);
        load_system_roots(c);
        SSL_CTX_set_verify(c, SSL_VERIFY_PEER, nullptr);
        return c;
    }();
    return ctx;
}
void inks_tls_close(InksTls* t) {
    if (!t) return;
    if (t->ssl) SSL_free(t->ssl);
    if (t->fd >= 0) sock_close(t->fd);
    delete t;
}
InksTls* inks_tls_open(const std::string& public_host, std::string* name_out) {
    const bool ours = public_host.empty();
    std::string name = public_host, port = "443";
    if (ours) {
        const char *host = server_host(), *ip = getenv("INKSPLASH_SERVER_IP"), *p = getenv("INKSPLASH_API_PORT");
        name = host ? host : ip ? ip : "";
        if (p && *p) port = p;
    }
    if (name.empty()) return nullptr;
    if (name_out) *name_out = name;
#ifdef _WIN32
    static const int net = [] { WSADATA d; return WSAStartup(MAKEWORD(2, 2), &d); }();   // (the chat may come before the game's own sockets)
    if (net) return nullptr;
#endif
    SSL_CTX* ctx;
    { std::lock_guard<std::mutex> l(g_m); ctx = ours ? host_ctx() : public_ctx(); }
    addrinfo hints{}; hints.ai_family = ours ? AF_INET : AF_UNSPEC; hints.ai_socktype = SOCK_STREAM;
    addrinfo* all = nullptr;
    if (getaddrinfo(name.c_str(), port.c_str(), &hints, &all) != 0) return nullptr;
    int fd = -1, tries = 0;
    for (addrinfo* a = all; a && fd < 0 && tries < 4; a = a->ai_next, tries++) {
        const int s = (int)socket(a->ai_family, SOCK_STREAM, IPPROTO_TCP);
        if (s < 0) continue;
        sock_nonblock(s);
#ifdef _WIN32
        const bool wait = connect((SOCKET)(uintptr_t)(unsigned)s, a->ai_addr, (int)a->ai_addrlen) != 0 && WSAGetLastError() == WSAEWOULDBLOCK;
#else
        const bool wait = connect(s, a->ai_addr, a->ai_addrlen) != 0 && errno == EINPROGRESS;
#endif
        if (wait) sock_wait(s, false, 5000);
        int err = 1; socklen_t el = sizeof err;
        sockaddr_storage peer; socklen_t pl = sizeof peer;
#ifdef _WIN32
        getsockopt((SOCKET)(uintptr_t)(unsigned)s, SOL_SOCKET, SO_ERROR, (char*)&err, &el);
        const bool there = !err && getpeername((SOCKET)(uintptr_t)(unsigned)s, (sockaddr*)&peer, &pl) == 0;
#else
        getsockopt(s, SOL_SOCKET, SO_ERROR, &err, &el);
        const bool there = !err && getpeername(s, (sockaddr*)&peer, &pl) == 0;
#endif
        if (there) fd = s; else sock_close(s);
    }
    freeaddrinfo(all);
    if (fd < 0) return nullptr;
    InksTls* t = new InksTls;
    t->fd = fd;
    t->ssl = SSL_new(ctx);
    SSL_set_fd(t->ssl, fd);
    SSL_set_tlsext_host_name(t->ssl, name.c_str());
    if (!ours || g_verify) SSL_set1_host(t->ssl, name.c_str());
    for (int turn = 0; turn < 80; turn++) {   // (8 s)
        ERR_clear_error();
        const int r = SSL_connect(t->ssl);
        if (r == 1) {
            if (ours && !pin_ok(t->ssl)) break;
            return t;
        }
        const int e = SSL_get_error(t->ssl, r);
        if (e != SSL_ERROR_WANT_READ && e != SSL_ERROR_WANT_WRITE) break;
        sock_wait(fd, e == SSL_ERROR_WANT_READ, 100);
    }
    inks_tls_close(t);
    return nullptr;
}
// what has arrived; 0: nothing within wait_ms; -1: over
int inks_tls_read(InksTls* t, void* buf, int n, int wait_ms) {
    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(wait_ms);
    for (;;) {
        ERR_clear_error();
        const int r = SSL_read(t->ssl, buf, n);
        if (r > 0) return r;
        const int e = SSL_get_error(t->ssl, r);
        if (e != SSL_ERROR_WANT_READ && e != SSL_ERROR_WANT_WRITE) return -1;
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(until - std::chrono::steady_clock::now()).count();
        if (left <= 0) return 0;
        sock_wait(t->fd, e == SSL_ERROR_WANT_READ, (int)left);   // (what comes may be TLS's own, a session ticket: then again)
    }
}
bool inks_tls_write(InksTls* t, const std::string& s) {
    for (int turn = 0; turn < 100; turn++) {   // (10 s)
        ERR_clear_error();
        const int r = SSL_write(t->ssl, s.data(), (int)s.size());   // (all or nothing: no partial writes asked for)
        if (r > 0) return true;
        const int e = SSL_get_error(t->ssl, r);
        if (e != SSL_ERROR_WANT_READ && e != SSL_ERROR_WANT_WRITE) return false;
        sock_wait(t->fd, e == SSL_ERROR_WANT_READ, 100);
    }
    return false;
}
