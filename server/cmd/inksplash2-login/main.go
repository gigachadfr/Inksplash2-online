// inksplash2-login: the client side of the Inksplash2 online login, run by the launcher before the game.
//
//	inksplash2-login -server https://example.org -state <online dir> [-relogin] [-insecure]
//	inksplash2-login -server https://example.org -state <online dir> -report <file> [-report <file>...]
//
// First run: Discord sign-in in the browser (device flow), the long-lived credential is kept in <state>/credential.
// Every run: a fresh game token (<state>/account.txt, read by the runtime), the BCAT content (<state>/bcat) and the
// network settings for the runtime (<state>/online.env: INKSPLASH_SERVER_IP, INKSPLASH_NAT_IP, INKSPLASH_TLS_PIN).
// -send: the player's game to their phone (send.go).
// -agent: stays open and carries the launcher's requests (agent.go).
// -report: send these files (the game's log after a crash) to the server (POST /api/crash) and stop, no sign-in.
package main

import (
	"bytes"
	"context"
	"crypto/sha256"
	"crypto/tls"
	"crypto/x509"
	"encoding/hex"
	"encoding/json"
	"errors"
	"flag"
	"fmt"
	"io"
	"net"
	"net/http"
	"net/url"
	"os"
	"os/exec"
	"path/filepath"
	"runtime"
	"strings"
	"time"
)

var (
	server   = flag.String("server", "", "Inksplash2 server URL (https://...)")
	state    = flag.String("state", "", "folder for the credential, the account file and the BCAT content")
	relogin  = flag.Bool("relogin", false, "forget the saved login and sign in again")
	insecure = flag.Bool("insecure", false, "accept a self-signed server certificate (local tests)")
	agent    = flag.Bool("agent", false, "stay open for the launcher: requests on the standard input (agent.go)")
	cache    = flag.String("cache", "", "-agent: folder for the answers kept")
	reports  multiFlag
	client   *http.Client
	spkiPin  string
)

type multiFlag []string

func (m *multiFlag) String() string     { return strings.Join(*m, ",") }
func (m *multiFlag) Set(v string) error { *m = append(*m, v); return nil }

func main() {
	flag.Var(&reports, "report", "send this file to the server as a crash report (repeatable), then stop")
	flag.Parse()
	if *server == "" || *state == "" {
		flag.Usage()
		os.Exit(2)
	}
	*server = strings.TrimRight(*server, "/")
	// IPv4 only: the game reaches the server over IPv4, the address the server sees must be that one
	dialer := &net.Dialer{Timeout: 15 * time.Second}
	tr := &http.Transport{MaxIdleConnsPerHost: 6, IdleConnTimeout: 90 * time.Second, DialContext: func(ctx context.Context, _, addr string) (net.Conn, error) {
		return dialer.DialContext(ctx, "tcp4", addr)
	}, TLSClientConfig: &tls.Config{InsecureSkipVerify: *insecure,
		VerifyConnection: func(cs tls.ConnectionState) error {
			if len(cs.PeerCertificates) > 0 {
				s := sha256.Sum256(cs.PeerCertificates[0].RawSubjectPublicKeyInfo)
				spkiPin = hex.EncodeToString(s[:])
			}
			return nil
		}}}
	client = &http.Client{Timeout: 20 * time.Second, Transport: tr}
	if err := os.MkdirAll(*state, 0o700); err != nil {
		fail(err)
	}
	if *agent {
		client.Timeout = 90 * time.Second // (the feed answers after 50 s at most)
		runAgent()
		return
	}
	if *sendGame != "" {
		runSend()
		return
	}
	if len(reports) > 0 {
		if err := sendReports(); err != nil {
			fail(err)
		}
		return
	}
	if err := run(); err != nil {
		fail(err)
	}
}

func sendReports() error {
	cred, _ := os.ReadFile(filepath.Join(*state, "credential"))
	if len(bytes.TrimSpace(cred)) == 0 {
		return errors.New("pas connecté au serveur : lance le jeu une fois en ligne d'abord")
	}
	client.Timeout = 2 * time.Minute
	sent := 0
	for _, f := range reports {
		b, err := os.ReadFile(f)
		if err != nil || len(b) == 0 {
			continue // (a missing file: nothing to send)
		}
		const max = 8 << 20 // (the server's limit: keep the end, where the crash is)
		if len(b) > max {
			b = append([]byte("[report] (début du journal coupé)\n"), b[len(b)-max+64:]...)
		}
		req, _ := http.NewRequest("POST", *server+"/api/crash", bytes.NewReader(b))
		req.Header.Set("Content-Type", "text/plain; charset=utf-8")
		req.Header.Set("X-Inksplash-Credential", string(bytes.TrimSpace(cred)))
		req.Header.Set("X-Inksplash-File", filepath.Base(f))
		resp, err := client.Do(req)
		if err != nil {
			return err
		}
		var out struct {
			Error string `json:"error"`
		}
		json.NewDecoder(io.LimitReader(resp.Body, 1<<16)).Decode(&out)
		resp.Body.Close()
		if resp.StatusCode != 200 {
			return fmt.Errorf("%s : refusé par le serveur (%d %s)", filepath.Base(f), resp.StatusCode, out.Error)
		}
		fmt.Printf("[login] envoyé : %s (%d Ko)\n", filepath.Base(f), (len(b)+1023)/1024)
		sent++
	}
	if sent == 0 {
		return errors.New("aucun fichier à envoyer")
	}
	return nil
}

func fail(err error) {
	fmt.Fprintln(os.Stderr, "[login] erreur :", err)
	os.Exit(1)
}

func run() error {
	credPath := filepath.Join(*state, "credential")
	if *relogin {
		os.Remove(credPath)
	}
	cred, _ := os.ReadFile(credPath)
	acc, err := gameToken(strings.TrimSpace(string(cred)))
	if err != nil {
		if len(cred) > 0 {
			fmt.Println("[login] connexion expirée, reconnecte-toi")
		}
		c, err := deviceLogin()
		if err != nil {
			return err
		}
		if err := os.WriteFile(credPath, []byte(c+"\n"), 0o600); err != nil {
			return err
		}
		if acc, err = gameToken(c); err != nil {
			return err
		}
	}
	if err := os.WriteFile(filepath.Join(*state, "account.txt"), []byte(acc), 0o600); err != nil {
		return err
	}
	if err := writeEnv(); err != nil {
		return err
	}
	if err := syncBCAT(); err != nil {
		fmt.Println("[login] horaires BCAT non mis à jour :", err)
	}
	return nil
}

func postJSON(path string, body any, out any) (int, error) {
	b, _ := json.Marshal(body)
	resp, err := client.Post(*server+path, "application/json", bytes.NewReader(b))
	if err != nil {
		return 0, err
	}
	defer resp.Body.Close()
	return resp.StatusCode, json.NewDecoder(io.LimitReader(resp.Body, 1<<20)).Decode(out)
}

func getJSON(path string, out any) (int, error) {
	resp, err := client.Get(*server + path)
	if err != nil {
		return 0, err
	}
	defer resp.Body.Close()
	return resp.StatusCode, json.NewDecoder(io.LimitReader(resp.Body, 1<<20)).Decode(out)
}

func gameToken(cred string) (string, error) {
	if cred == "" {
		return "", errors.New("no credential")
	}
	var r struct {
		AccountFile string `json:"account_file"`
		Name        string `json:"name"`
	}
	code, err := postJSON("/api/token", map[string]string{"credential": cred}, &r)
	if err != nil {
		return "", err
	}
	if code != 200 || r.AccountFile == "" {
		return "", fmt.Errorf("HTTP %d", code)
	}
	fmt.Printf("[login] connecté : %s\n", r.Name)
	return r.AccountFile, nil
}

func openBrowser(u string) {
	var cmd *exec.Cmd
	switch runtime.GOOS {
	case "windows":
		cmd = exec.Command("rundll32", "url.dll,FileProtocolHandler", u)
	case "darwin":
		cmd = exec.Command("open", u)
	default:
		cmd = exec.Command("xdg-open", u)
	}
	cmd.Start()
}

func deviceLogin() (string, error) {
	var d struct {
		Code     string `json:"code"`
		LoginURL string `json:"login_url"`
	}
	if code, err := postJSON("/api/device", struct{}{}, &d); err != nil || code != 200 {
		return "", fmt.Errorf("server unreachable (%v, HTTP %d)", err, code)
	}
	fmt.Println("[login] connexion Discord dans ton navigateur ; si rien ne s'ouvre, va sur :")
	fmt.Println("        " + d.LoginURL)
	openBrowser(d.LoginURL)
	deadline := time.Now().Add(10 * time.Minute)
	for time.Now().Before(deadline) {
		time.Sleep(2 * time.Second)
		var p struct {
			Status     string `json:"status"`
			Credential string `json:"credential"`
		}
		code, err := getJSON("/api/device/"+url.PathEscape(d.Code), &p)
		if err != nil {
			continue
		}
		if code == 404 {
			return "", errors.New("le lien de connexion a expiré, relance")
		}
		if p.Status == "ok" && p.Credential != "" {
			return p.Credential, nil
		}
	}
	return "", errors.New("connexion pas terminée à temps")
}

// online.env: what the runtime needs to reach this server
func writeEnv() error {
	var cfg struct {
		NatIP    string `json:"nat_ip"`
		NatAltIP string `json:"nat_alt_ip"`
		ClientIP string `json:"client_ip"`
		Proxy    bool   `json:"proxy"`
	}
	if _, err := getJSON("/api/config", &cfg); err != nil {
		return err
	}
	u, _ := url.Parse(*server)
	host, port := u.Hostname(), u.Port()
	if cfg.Proxy {
		// server behind an HTTPS tunnel (Cloudflare): the game connects by name and checks the certificate normally,
		// and answers the NAT check itself with the address the server saw
		lines := []string{"INKSPLASH_SERVER_IP=" + host, "INKSPLASH_SERVER_HOST=" + host, "INKSPLASH_NATCHECK=local"}
		if ip := net.ParseIP(cfg.ClientIP); ip != nil && ip.To4() != nil {
			lines = append(lines, "INKSPLASH_PUBLIC_IP="+cfg.ClientIP)
		}
		return os.WriteFile(filepath.Join(*state, "online.env"), []byte(strings.Join(lines, "\n")+"\n"), 0o600)
	}
	lines := []string{"INKSPLASH_SERVER_IP=" + host, "INKSPLASH_TLS_PIN=" + spkiPin}
	if cfg.NatAltIP != "" {
		lines = append(lines, "INKSPLASH_NAT_IP="+cfg.NatAltIP)
	}
	if cfg.NatIP != "" && net.ParseIP(host) == nil {
		lines = append(lines, "INKSPLASH_NCS_IP="+cfg.NatIP)
	}
	if port != "" && port != "443" {
		lines = append(lines, "INKSPLASH_PORT_MAP=443="+port)
	}
	return os.WriteFile(filepath.Join(*state, "online.env"), []byte(strings.Join(lines, "\n")+"\n"), 0o600)
}

func syncBCAT() error {
	var m struct {
		Files map[string]string `json:"files"`
	}
	if code, err := getJSON("/api/bcat", &m); err != nil || code != 200 {
		return fmt.Errorf("manifest: %v (HTTP %d)", err, code)
	}
	root := filepath.Join(*state, "bcat")
	for rel, sum := range m.Files {
		parts := strings.Split(rel, "/")
		if len(parts) != 2 || parts[0] == "" || parts[1] == "" || strings.HasPrefix(parts[0], ".") || strings.HasPrefix(parts[1], ".") {
			continue
		}
		dst := filepath.Join(root, parts[0], parts[1])
		if b, err := os.ReadFile(dst); err == nil {
			s := sha256.Sum256(b)
			if hex.EncodeToString(s[:]) == sum {
				continue
			}
		}
		resp, err := client.Get(*server + "/bcat/" + url.PathEscape(parts[0]) + "/" + url.PathEscape(parts[1]))
		if err != nil {
			return err
		}
		b, err := io.ReadAll(io.LimitReader(resp.Body, 64<<20))
		resp.Body.Close()
		if err != nil || resp.StatusCode != 200 {
			return fmt.Errorf("%s: HTTP %d", rel, resp.StatusCode)
		}
		s := sha256.Sum256(b)
		if hex.EncodeToString(s[:]) != sum {
			return fmt.Errorf("%s: checksum mismatch", rel)
		}
		os.MkdirAll(filepath.Dir(dst), 0o700)
		if err := os.WriteFile(dst, b, 0o600); err != nil {
			return err
		}
	}
	return nil
}

var _ = x509.ParseCertificate
