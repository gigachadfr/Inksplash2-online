package main

import (
	"io"
	"net/http"
	"regexp"
	"strings"
	"testing"
)

// The Android app: the same pages with its layout, and only for it; its credential gives the website's session; a sign-in it
// started ends with the way back to it.
func TestAppMode(t *testing.T) {
	w, s, creds := appServer(t)
	const app, browser = "Mozilla/5.0 (Linux; Android 16) Chrome/143 Mobile Safari/537.36 InksplashApp/1.0", "Mozilla/5.0 (Linux; Android 16) Chrome/143 Mobile Safari/537.36"
	get := func(path, agent, cookie string) (int, string, http.Header) {
		t.Helper()
		req, _ := http.NewRequest("GET", s.URL+path, nil)
		req.Header.Set("User-Agent", agent)
		req.Header.Set("Accept-Language", "fr")
		if cookie != "" {
			req.Header.Set("Cookie", cookie)
		}
		resp, err := http.DefaultTransport.RoundTrip(req)
		if err != nil {
			t.Fatal(err)
		}
		defer resp.Body.Close()
		b, _ := io.ReadAll(resp.Body)
		return resp.StatusCode, string(b), resp.Header
	}
	marks := []string{"/static/app.css?v=", "/static/appmode.js?v=", "data-play", `href="/app"`, `class="home app"`}
	_, in, _ := get("/", app, "")
	_, out, _ := get("/", browser, "")
	for _, m := range marks {
		if !strings.Contains(in, m) {
			t.Errorf("app: no %q on the home page", m)
		}
		if strings.Contains(out, m) {
			t.Errorf("browser: %q on the home page", m)
		}
	}
	if c, b, _ := get("/app", app, ""); c != 200 || !strings.Contains(b, `data-set="note_request"`) || !strings.Contains(b, "Réglages") {
		t.Errorf("/app in the app: %d", c)
	}
	if c, _, h := get("/app", browser, ""); c != 303 || h.Get("Location") != "/" {
		t.Errorf("/app in a browser: %d %s", c, h.Get("Location"))
	}

	// what the installed apps ask, and the APK: both in the release
	for _, base := range []string{"", "http://127.0.0.1:1/files"} {
		t.Setenv("INKSPLASH_APP_RELEASE", base)
		for path, file := range map[string]string{"/android": "/Inksplash2.apk", "/android/version": "/Inksplash2-android.json"} {
			if base == "" {
				base = "https://github.com/gigachadfr/Inksplash2-online/releases/download/v2"
			}
			if c, _, h := get(path, "InksplashApp/1.0 (Android)", ""); c != 302 || h.Get("Location") != base+file {
				t.Errorf("%s: %d %s", path, c, h.Get("Location"))
			}
		}
	}

	// the credential -> the website's session
	if c, _, h := ask(t, s, "", "POST", "/api/app/session", ""); c != 401 || h.Get("Set-Cookie") != "" {
		t.Fatalf("session without a credential: %d", c)
	}
	if c, _, h := ask(t, s, creds["Ana"]+"x", "POST", "/api/app/session", ""); c != 401 || h.Get("Set-Cookie") != "" {
		t.Fatalf("session with a wrong credential: %d", c)
	}
	c, v, h := ask(t, s, creds["Ana"], "POST", "/api/app/session", "")
	cookie, _, _ := strings.Cut(h.Get("Set-Cookie"), ";")
	if c != 200 || v["name"] != "Ana" || !strings.HasPrefix(cookie, "isw=") || !strings.Contains(h.Get("Set-Cookie"), "HttpOnly") {
		t.Fatalf("session: %d %v %q", c, v, h.Get("Set-Cookie"))
	}
	if _, b, _ := get("/", app, cookie); !strings.Contains(b, "<span>Ana</span>") {
		t.Error("the session does not sign the pages in")
	}

	// a sign-in: the last page leads back to the app, not for the launcher
	w.devLogin = true
	for _, agent := range []string{app, "inksplash2-login"} {
		_, d, _ := ask(t, s, "", "POST", "/api/device", "", "User-Agent", agent)
		_, b, _ := get("/auth/dev?name=Bob&device="+d["code"].(string), browser, "")
		if strings.Contains(b, "inksplash2://open") != (agent == app) {
			t.Errorf("%s: end of the sign-in: %s", agent, b)
		}
		if _, p, _ := ask(t, s, "", "GET", "/api/device/"+d["code"].(string), ""); p["status"] != "ok" || p["credential"] == "" {
			t.Errorf("%s: %v", agent, p)
		}
	}
	for _, c := range appCertificates {
		if !regexp.MustCompile(`^([0-9A-F]{2}:){31}[0-9A-F]{2}$`).MatchString(c) {
			t.Errorf("certificate %q", c)
		}
	}
	if c, b, _ := get("/.well-known/assetlinks.json", "Google-StatementService", ""); c != 200 || !strings.Contains(b, appPackage) || !strings.Contains(b, appCertificates[0]) {
		t.Errorf("assetlinks: %d %s", c, b)
	}
}

// The install guide: shown without an account, opened on the visitor's system; one link gives each device its own file.
func TestInstallGuide(t *testing.T) {
	_, s, _ := appServer(t)
	get := func(path, agent, lang string) (int, string, string) {
		t.Helper()
		req, _ := http.NewRequest("GET", s.URL+path, nil)
		req.Header.Set("User-Agent", agent)
		req.Header.Set("Accept-Language", lang)
		resp, err := http.DefaultTransport.RoundTrip(req)
		if err != nil {
			t.Fatal(err)
		}
		defer resp.Body.Close()
		b, _ := io.ReadAll(resp.Body)
		return resp.StatusCode, string(b), resp.Header.Get("Location")
	}
	const release = "https://github.com/gigachadfr/Inksplash2-online/releases/download/v2/"
	for _, v := range []struct{ agent, device, file string }{
		{"Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 Chrome/143.0 Safari/537.36", "windows", "Inksplash2-Setup.exe"},
		{"Mozilla/5.0 (X11; Linux x86_64; rv:145.0) Gecko/20100101 Firefox/145.0", "linux", "Inksplash2-Setup-linux"},
		{"Mozilla/5.0 (Linux; Android 16; K) AppleWebKit/537.36 Chrome/143.0 Mobile Safari/537.36", "android", "Inksplash2.apk"},
		{"Mozilla/5.0 (iPhone; CPU iPhone OS 26_1 like Mac OS X) AppleWebKit/605.1.15 Version/26.1 Mobile/15E148 Safari/604.1", "", ""},
		{"Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) AppleWebKit/605.1.15 Version/26.1 Safari/605.1.15", "", ""},
		{"Mozilla/5.0 (X11; CrOS x86_64 14541.0.0) AppleWebKit/537.36 Chrome/143.0 Safari/537.36", "", ""},
		{"Mozilla/5.0 (X11; Linux aarch64) AppleWebKit/537.36 Chrome/143.0 Safari/537.36", "", ""},
		{"Mozilla/5.0 (compatible; Discordbot/2.0; +https://discordapp.com)", "", ""},
	} {
		for _, path := range []string{"/telecharger", "/download"} {
			code, _, to := get(path, v.agent, "fr")
			if v.file != "" && (code != 302 || to != release+v.file) || v.file == "" && (code != 303 || to != "/installer") {
				t.Errorf("%s with %q: %d %s", path, v.agent, code, to)
			}
		}
		code, b, _ := get("/installer", v.agent, "fr")
		if code != 200 || strings.Contains(b, `href="/telecharger"`) != (v.device != "") {
			t.Errorf("/installer with %q: %d", v.agent, code)
		}
		tab := map[string]string{"": "windows"}[v.device] + v.device
		if n := strings.Count(b, " checked>"); n != 1 || !regexp.MustCompile(`checked><svg class="i" aria-hidden="true"><use href="#i-`+tab+`-logo"`).MatchString(b) {
			t.Errorf("%q: the %s guide is not the one open (%d)", v.agent, tab, n)
		}
	}
	for system, file := range installFiles {
		if code, _, to := get("/telecharger/"+system, "x", "fr"); code != 302 || to != release+file {
			t.Errorf("/telecharger/%s: %d %s", system, code, to)
		}
	}
	if code, _, to := get("/telecharger/amiga", "x", "fr"); code != 303 || to != "/installer" {
		t.Errorf("/telecharger/amiga: %d %s", code, to)
	}
	// in every language: the warning first, the Discord, every picture there
	pic := regexp.MustCompile(`src="(/static/guide/[^"]+)"`)
	for _, l := range siteLangs {
		_, b, _ := get("/installer", "x", l.Code)
		law, first := strings.Index(b, `class="card law"`), strings.Index(b, `class="grid2"`)
		if law < 0 || law > first || !strings.Contains(b, discordInvite) || strings.Contains(b, "%!") || strings.Contains(b, "inst.") {
			t.Errorf("%s: the guide", l.Code)
		}
		srcs := pic.FindAllStringSubmatch(b, -1)
		if len(srcs) != 12 {
			t.Errorf("%s: %d pictures", l.Code, len(srcs))
		}
		for _, m := range srcs {
			if code, _, _ := get(m[1], "x", ""); code != 200 {
				t.Errorf("%s: %s %d", l.Code, m[1], code)
			}
		}
	}
	// the button: for visitors in a browser, not in the app
	if _, b, _ := get("/", "Mozilla/5.0 (Windows NT 10.0)", "fr"); strings.Count(b, `href="/installer"`) != 2 {
		t.Error("home page: no install button")
	}
	if _, b, _ := get("/", "InksplashApp/1.0", "fr"); strings.Contains(b, `href="/installer"`) {
		t.Error("the app shows the install button")
	}
}
