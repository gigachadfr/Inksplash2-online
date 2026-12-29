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
