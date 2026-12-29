package main

// The Android app (android/): the site's own pages, shown by the app. It says so in its User-Agent ("InksplashApp/1"), and gets
// site/static/app.css and appmode.js on top of the phone layout (Play button, the launcher's layout when the phone is held
// sideways), its settings (/app) and no account form: it signs in like the launcher (POST /api/device, in the browser), keeps
// that credential and trades it here for the website's session.

import (
	"net/http"
	"os"
	"regexp"
	"strings"
	"time"
)

var appAgent = regexp.MustCompile(`\bInksplashApp/([0-9][0-9.]{0,15})`)

// appVersion: the version of the app that asks, "" for a browser
func appVersion(r *http.Request) string {
	if m := appAgent.FindStringSubmatch(r.UserAgent()); m != nil {
		return m[1]
	}
	return ""
}

// appCertificates: SHA-256 of the certificates the app is signed with. Android opens the site's /replay and /profil links in
// the app only when it reads them here (/.well-known/assetlinks.json)
var appCertificates = []string{"9E:E9:5D:73:C3:DC:96:75:F9:2C:96:5C:DC:80:93:82:11:15:E2:25:AD:67:C9:EE:29:9F:B1:D9:03:50:34:C3"}

const appPackage = "eu.gigachad.inksplash2"

// appRelease: where the APK and what describes it are, with the rest of the release (tools/release); INKSPLASH_APP_RELEASE: elsewhere,
// for tests
func appRelease() string {
	if s := os.Getenv("INKSPLASH_APP_RELEASE"); s != "" {
		return strings.TrimSuffix(s, "/") + "/"
	}
	return "https://github.com/gigachadfr/Inksplash2-online/releases/download/v2/"
}

func (w *Web) appModeRoutes(mux *http.ServeMux) {
	mux.HandleFunc("GET /android", func(rw http.ResponseWriter, r *http.Request) { // (short: the launcher shows it, to type on the phone)
		http.Redirect(rw, r, appRelease()+"Inksplash2.apk", http.StatusFound)
	})
	// the installed apps ask it for their newest version (android/ Update.java): the file android/build.sh makes beside the APK
	mux.HandleFunc("GET /android/version", func(rw http.ResponseWriter, r *http.Request) {
		http.Redirect(rw, r, appRelease()+"Inksplash2-android.json", http.StatusFound)
	})
	mux.HandleFunc("GET /app", func(rw http.ResponseWriter, r *http.Request) {
		if appVersion(r) == "" { // (its settings are the app's: nothing to show in a browser)
			http.Redirect(rw, r, "/", http.StatusSeeOther)
			return
		}
		w.render(rw, r, "app", "app.settings", "app", map[string]any{"Version": appVersion(r)})
	})
	// the credential of the app -> the session cookie of the website, as at the end of a sign-in on the site
	mux.HandleFunc("POST /api/app/session", func(rw http.ResponseWriter, r *http.Request) {
		me, err := w.appAccount(r)
		if err != nil {
			appAnswer(rw, r, nil, appError{401, "sign in"})
			return
		}
		w.setCookie(rw, "isw", w.sessionValue(me.PID, time.Now().Add(sessionTTL)), sessionTTL)
		appAnswer(rw, r, map[string]any{"name": me.Name, "pid": me.PID, "until": time.Now().Add(sessionTTL).Unix()}, nil)
	})
	mux.HandleFunc("GET /.well-known/assetlinks.json", func(rw http.ResponseWriter, r *http.Request) {
		if len(appCertificates) == 0 {
			http.NotFound(rw, r)
			return
		}
		writeJSON(rw, 200, []any{map[string]any{"relation": []string{"delegate_permission/common.handle_all_urls"},
			"target": map[string]any{"namespace": "android_app", "package_name": appPackage, "sha256_cert_fingerprints": appCertificates}}})
	})
}
