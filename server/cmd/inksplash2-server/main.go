// Inksplash2 server: accounts (Discord login), NEX (authentication, secure connection, matchmaking) for the
// Splatoon 2 port. Matches are peer-to-peer (Pia) like on the console: the server only connects players.
package main

import (
	"crypto/ecdsa"
	"crypto/elliptic"
	"crypto/rand"
	"crypto/tls"
	"crypto/x509"
	"crypto/x509/pkix"
	"encoding/pem"
	"flag"
	"fmt"
	"log"
	"math/big"
	"net"
	"net/http"
	"os"
	"path/filepath"
	"strings"
	"time"

	"golang.org/x/crypto/acme/autocert"

	"inksplash2/server/prudp"
)

func main() {
	if len(os.Args) > 1 && os.Args[1] == "account" {
		cmdAccount(os.Args[2:])
		return
	}
	if len(os.Args) > 1 && os.Args[1] == "fest-build" {
		cmdFestBuild(os.Args[2:])
		return
	}
	if len(os.Args) > 1 && os.Args[1] == "saveguard" {
		cmdSaveGuard(os.Args[2:])
		return
	}
	if len(os.Args) > 1 && os.Args[1] == "friends-all" {
		cmdFriendsAll(os.Args[2:])
		return
	}
	listen := flag.String("listen", ":8443", "TLS listen address (the game connects to port 443: map it, or run behind a proxy)")
	data := flag.String("data", "data", "data directory (accounts, secret key, certificate)")
	cert := flag.String("cert", "", "TLS certificate (PEM); default: a self-signed one in the data directory")
	key := flag.String("key", "", "TLS key (PEM)")
	pub := flag.String("public-addr", "127.0.0.1", "address the clients use to reach this server (secure server station URL)")
	pubPort := flag.Int("public-port", 443, "port the clients use (before the runtime's INKSPLASH_PORT_MAP)")
	verbose := flag.Bool("v", false, "log every packet")
	natIP := flag.String("nat-ip", "127.0.0.1", "local address the NAT check (nncs1) listens on (0.0.0.0 on a cloud instance)")
	natAlt := flag.String("nat-alt-ip", "127.0.0.2", "second local NAT check address on this machine (nncs2), empty if none")
	natPub := flag.String("nat-public", "", "public address of nncs1 given to the clients (default: -nat-ip)")
	natAltPub := flag.String("nat-alt-public", "", "public address of nncs2 given to the clients (the second instance, or -nat-alt-ip)")
	devLogin := flag.Bool("dev-login", false, "local tests: sign in with a typed name (only on a loopback listener)")
	acmeDomain := flag.String("acme-domain", "", "get a Let's Encrypt certificate for this domain (TLS-ALPN on the listener, port 443)")
	internalListen := flag.String("internal-listen", "127.0.0.1:8651", "loopback address of the Discord bot's API (internal.go; needs INKSPLASH_BOT_KEY)")
	natOnly := flag.Bool("nat-only", false, "run only the NAT check responder (second instance with the other public address)")
	behindProxy := flag.Bool("behind-proxy", false, "plain HTTP on a loopback -listen behind an HTTPS tunnel (Cloudflare): "+
		"client address from CF-Connecting-IP, no UDP NAT check (the clients answer it themselves)")
	flag.Parse()
	if *natOnly {
		startNATCheck(*natIP, "", *verbose)
		select {}
	}

	store, err := OpenStore(*data)
	if err != nil {
		log.Fatal(err)
	}
	app := &App{store: store, publicAddr: *pub, publicPort: *pubPort, secureKey: store.Derive("secure-server")[:16],
		verbose: *verbose, rmc: map[uint16]map[uint32]rmcMethod{}}
	app.online.conns = map[uint64]*prudp.Conn{}
	app.online.urls = map[uint64][]string{}
	app.registerAuth()
	app.registerSecure()
	app.registerUtility()
	app.registerMatchmaking()
	app.resultsDir = filepath.Join(*data, "results")
	app.registerDataStore()
	posts := openDataStore(filepath.Join(*data, "datastore"))
	app.registerPosts(posts)
	replays := openReplayStore(filepath.Join(*data, "replays"))
	app.registerReplays(replays)
	app.registerRanking(openLeagueStore(filepath.Join(*data, "league.json")))
	app.registerOrders(openOrderStore(filepath.Join(*data, "orders.json")))
	votes := openFestVotes(*data)
	app.registerFestival(votes, &festScores{dir: filepath.Join(*data, "festscores")})
	app.registerNATTraversal()

	if *behindProxy {
		if h, _, _ := strings.Cut(*listen, ":"); h != "127.0.0.1" && h != "localhost" {
			log.Fatal("-behind-proxy needs a loopback -listen address")
		}
		prudp.TrustProxy = true
		*natIP, *natAlt = "", ""
	} else {
		startNATCheck(*natIP, *natAlt, *verbose)
	}
	if *natPub != "" && *natPub != "0.0.0.0" {
		natReportIP = net.ParseIP(*natPub)
	}

	srv := &prudp.Server{Handlers: map[uint8]prudp.Handler{1: &authHandler{app}, 2: &secureHandler{app}}, Verbose: *verbose}
	if *natPub == "" {
		*natPub = *natIP
	}
	if *natAltPub == "" {
		*natAltPub = *natAlt
	}
	web := newWeb(store, *natPub, *natAltPub)
	posts.near = func() map[uint64]bool { return web.towns.players() }
	go web.avatarLoop()
	web.proxy = *behindProxy
	web.app = app
	web.posts = posts
	web.replays = replays
	web.coops = openCoopStore(filepath.Join(*data, "replays", "coop"))
	web.started = time.Now()
	if web.graph, err = openFriendGraph(*data); err != nil {
		log.Fatal(err)
	}
	app.friends = web.graph.AreFriends
	web.sched = newScheduler(web.bcatDir, *data)
	web.fests = newFestStore(*data, web.bcatDir)
	web.votes = votes
	web.sched.fesDir = func() string { return web.bcatSub("fesdata") }
	siteNames = web.sched.NamesFor
	web.openApp(*data)
	stageImages.dir = filepath.Join(*data, "stage-images")
	web.startInternal(*internalListen)
	if *devLogin {
		if h, _, _ := strings.Cut(*listen, ":"); h != "127.0.0.1" && h != "localhost" {
			log.Fatal("-dev-login needs a loopback -listen address")
		}
		web.devLogin = true
		log.Printf("[web] test login enabled (no Discord)")
	}
	mux := http.NewServeMux()
	web.routes(mux)
	// one listener: WebSocket upgrades are NEX (PRUDP Lite), but for the relay of send.go, the chat and the Square (town.go); the rest is the web side
	root := http.HandlerFunc(func(rw http.ResponseWriter, r *http.Request) {
		if strings.EqualFold(r.Header.Get("Upgrade"), "websocket") && !strings.HasPrefix(r.URL.Path, "/api/app/send/") && r.URL.Path != chatPath && r.URL.Path != townPath {
			srv.ServeHTTP(rw, r)
			return
		}
		mux.ServeHTTP(rw, r)
	})

	tlsConf := &tls.Config{MinVersion: tls.VersionTLS12}
	if *acmeDomain != "" {
		// Let's Encrypt for the web side; the game connects with Nintendo host names (SNI) and only checks the key
		// (INKSPLASH_TLS_PIN from inksplash2-login): every connection gets the domain's certificate
		m := &autocert.Manager{Prompt: autocert.AcceptTOS, HostPolicy: autocert.HostWhitelist(*acmeDomain),
			Cache: autocert.DirCache(filepath.Join(*data, "acme"))}
		tlsConf.GetCertificate = func(h *tls.ClientHelloInfo) (*tls.Certificate, error) {
			if h.ServerName != *acmeDomain {
				c := *h
				c.ServerName = *acmeDomain
				return m.GetCertificate(&c)
			}
			return m.GetCertificate(h)
		}
		tlsConf.NextProtos = []string{"h2", "http/1.1", "acme-tls/1"}
		*cert, *key = "", ""
	} else if *cert == "" {
		*cert, *key = filepath.Join(*data, "tls.crt"), filepath.Join(*data, "tls.key")
		if _, err := os.Stat(*cert); err != nil {
			if err := selfSigned(*cert, *key); err != nil {
				log.Fatal(err)
			}
			log.Printf("self-signed certificate written to %s", *cert)
		}
	}
	if *behindProxy {
		hs := &http.Server{Addr: *listen, Handler: root, ReadHeaderTimeout: 10 * time.Second}
		log.Printf("Inksplash2 server on http://%s behind a proxy", *listen)
		log.Fatal(hs.ListenAndServe())
	}
	hs := &http.Server{Addr: *listen, Handler: root, TLSConfig: tlsConf, ReadHeaderTimeout: 10 * time.Second}
	log.Printf("Inksplash2 server on %s (public %s:%d)", *listen, *pub, *pubPort)
	log.Fatal(hs.ListenAndServeTLS(*cert, *key))
}

func selfSigned(certPath, keyPath string) error {
	k, err := ecdsa.GenerateKey(elliptic.P256(), rand.Reader)
	if err != nil {
		return err
	}
	tpl := &x509.Certificate{SerialNumber: big.NewInt(time.Now().UnixNano()), Subject: pkix.Name{CommonName: "Inksplash2 server"},
		NotBefore: time.Now().Add(-time.Hour), NotAfter: time.Now().AddDate(5, 0, 0),
		DNSNames: []string{"*.n.srv.nintendo.net", "*.s.n.srv.nintendo.net", "localhost"}}
	der, err := x509.CreateCertificate(rand.Reader, tpl, tpl, &k.PublicKey, k)
	if err != nil {
		return err
	}
	kb, _ := x509.MarshalECPrivateKey(k)
	if err := os.WriteFile(certPath, pem.EncodeToMemory(&pem.Block{Type: "CERTIFICATE", Bytes: der}), 0o644); err != nil {
		return err
	}
	return os.WriteFile(keyPath, pem.EncodeToMemory(&pem.Block{Type: "EC PRIVATE KEY", Bytes: kb}), 0o600)
}

// "fest-build -data DIR -bcat DIR SLUG": build a festival made on the website (festadmin.go), as its "Générer" button
func cmdFestBuild(args []string) {
	fs := flag.NewFlagSet("fest-build", flag.ExitOnError)
	data := fs.String("data", "data", "data directory")
	bcat := fs.String("bcat", os.Getenv("INKSPLASH_BCAT_DIR"), "BCAT directory (its fesdata/ is the base festival)")
	fs.Parse(args)
	if fs.NArg() != 1 {
		log.Fatal("fest-build [-data DIR] [-bcat DIR] SLUG")
	}
	if err := newFestStore(*data, *bcat).build(fs.Arg(0)); err != nil {
		log.Fatal(err)
	}
}

// "account -name X -out FILE": create (or reuse) a local account and write the game's account file (tests
// without Discord).
func cmdAccount(args []string) {
	fs := flag.NewFlagSet("account", flag.ExitOnError)
	data := fs.String("data", "data", "data directory")
	name := fs.String("name", "Player", "nickname (at most 16 characters)")
	id := fs.String("id", "", "stable id for this local account (reuse the same account)")
	out := fs.String("out", "", "account file to write (default: stdout)")
	days := fs.Int("days", 30, "token lifetime")
	fs.Parse(args)
	store, err := OpenStore(*data)
	if err != nil {
		log.Fatal(err)
	}
	key := ""
	if *id != "" {
		key = "local:" + *id
	}
	acc, err := store.Ensure(key, *name, "")
	if err != nil {
		log.Fatal(err)
	}
	f := store.AccountFile(acc, time.Duration(*days)*24*time.Hour)
	if *out == "" {
		fmt.Print(f)
		return
	}
	if err := os.WriteFile(*out, []byte(f), 0o600); err != nil {
		log.Fatal(err)
	}
	log.Printf("account %s (pid %d) written to %s", acc.Name, acc.PID, *out)
}

// "friends-all -data DIR": every current player becomes friends with every other (once, when the server moves from
// "everyone is a friend" to friend lists). Run it with the server stopped.
func cmdFriendsAll(args []string) {
	fs := flag.NewFlagSet("friends-all", flag.ExitOnError)
	data := fs.String("data", "data", "data directory")
	onlyDiscord := fs.Bool("only-discord", false, "only accounts signed in with Discord (not the local test accounts)")
	fs.Parse(args)
	store, err := OpenStore(*data)
	if err != nil {
		log.Fatal(err)
	}
	g, err := openFriendGraph(*data)
	if err != nil {
		log.Fatal(err)
	}
	var pids []uint64
	for _, a := range store.All() {
		if *onlyDiscord && !strings.HasPrefix(a.DiscordID, "discord:") {
			continue
		}
		pids = append(pids, a.PID)
	}
	n, err := g.AllFriends(pids)
	if err != nil {
		log.Fatal(err)
	}
	log.Printf("%d players, %d new friend pairs", len(pids), n)
}
