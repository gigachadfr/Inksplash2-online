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
	"net/http"
	"os"
	"path/filepath"
	"strings"
	"time"

	"inksplash2/server/prudp"
)

func main() {
	if len(os.Args) > 1 && os.Args[1] == "account" {
		cmdAccount(os.Args[2:])
		return
	}
	listen := flag.String("listen", ":8443", "TLS listen address (the game connects to port 443: map it, or run behind a proxy)")
	data := flag.String("data", "data", "data directory (accounts, secret key, certificate)")
	cert := flag.String("cert", "", "TLS certificate (PEM); default: a self-signed one in the data directory")
	key := flag.String("key", "", "TLS key (PEM)")
	pub := flag.String("public-addr", "127.0.0.1", "address the clients use to reach this server (secure server station URL)")
	pubPort := flag.Int("public-port", 443, "port the clients use (before the runtime's INKSPLASH_PORT_MAP)")
	verbose := flag.Bool("v", false, "log every packet")
	natIP := flag.String("nat-ip", "127.0.0.1", "NAT check address (nncs1; the clients' INKSPLASH_SERVER_IP)")
	natAlt := flag.String("nat-alt-ip", "127.0.0.2", "second NAT check address (nncs2; the clients' INKSPLASH_NAT_IP), empty if none")
	devLogin := flag.Bool("dev-login", false, "local tests: sign in with a typed name (only on a loopback listener)")
	flag.Parse()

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
	app.registerDataStore()
	app.registerNATTraversal()

	startNATCheck(*natIP, *natAlt, *verbose)

	srv := &prudp.Server{Handlers: map[uint8]prudp.Handler{1: &authHandler{app}, 2: &secureHandler{app}}, Verbose: *verbose}
	web := newWeb(store, *natIP, *natAlt)
	if *devLogin {
		if h, _, _ := strings.Cut(*listen, ":"); h != "127.0.0.1" && h != "localhost" {
			log.Fatal("-dev-login needs a loopback -listen address")
		}
		web.devLogin = true
		log.Printf("[web] test login enabled (no Discord)")
	}
	mux := http.NewServeMux()
	web.routes(mux)
	// one listener: WebSocket upgrades are NEX (PRUDP Lite), everything else is the web side
	root := http.HandlerFunc(func(rw http.ResponseWriter, r *http.Request) {
		if strings.EqualFold(r.Header.Get("Upgrade"), "websocket") {
			srv.ServeHTTP(rw, r)
			return
		}
		mux.ServeHTTP(rw, r)
	})

	if *cert == "" {
		*cert, *key = filepath.Join(*data, "tls.crt"), filepath.Join(*data, "tls.key")
		if _, err := os.Stat(*cert); err != nil {
			if err := selfSigned(*cert, *key); err != nil {
				log.Fatal(err)
			}
			log.Printf("self-signed certificate written to %s", *cert)
		}
	}
	hs := &http.Server{Addr: *listen, Handler: root, TLSConfig: &tls.Config{MinVersion: tls.VersionTLS12},
		ReadHeaderTimeout: 10 * time.Second}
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

// "account -name X -out FILE": create (or reuse) a local account and write the game's account file (tests
// without Discord).
func cmdAccount(args []string) {
	fs := flag.NewFlagSet("account", flag.ExitOnError)
	data := fs.String("data", "data", "data directory")
	name := fs.String("name", "Player", "nickname (max 10 characters)")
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
	acc, err := store.Ensure(key, *name)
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
