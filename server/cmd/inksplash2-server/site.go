package main

// The website (splat.giga-chad.eu): rotations, Salmon Run, Splatfest, server status (public); friends, profiles and
// plaza posts (signed in with Discord). Server-rendered (html/template, files in site/, embedded), a little JS for
// local times and countdowns. Original look; no game artwork.
//
// Sign-in: GET /connexion -> Discord (same redirect URI as the launcher's sign-in, state "w.<nonce>.<mac>", the
// nonce also in a cookie) -> /auth/discord/callback -> session cookie "isw" (pid + expiry, HMAC, 30 days).
// Forms carry a CSRF token tied to the session.

import (
	"bytes"
	"compress/zlib"
	"crypto/hmac"
	"crypto/sha256"
	"embed"
	"encoding/base64"
	"encoding/hex"
	"errors"
	"fmt"
	"hash/fnv"
	"html"
	"html/template"
	"image"
	"image/color"
	"image/png"
	"io"
	"io/fs"
	"log"
	"math"
	"net/http"
	"net/url"
	"os"
	"path/filepath"
	"sort"
	"strconv"
	"strings"
	"sync"
	"time"
)

//go:embed site
var siteFS embed.FS

const sessionTTL = 30 * 24 * time.Hour

// siteTemplates[lang][page]: each page parsed once per language (i18n.go: the functions t, when, day, flag...)
var siteTemplates = map[string]map[string]*template.Template{}

// stageImages: the operator's own screenshots of the stages, <data>/stage-images/<stage id>.jpg (or .png, .webp),
// never in git; a stage without one keeps its coloured tile.
var stageImages struct {
	dir string
	mu  sync.Mutex
	has map[int64]string
	at  time.Time
}

func stageImageFile(id int64) string {
	stageImages.mu.Lock()
	defer stageImages.mu.Unlock()
	if stageImages.dir == "" {
		return ""
	}
	if time.Since(stageImages.at) > time.Minute {
		stageImages.at, stageImages.has = time.Now(), map[int64]string{}
		files, _ := os.ReadDir(stageImages.dir)
		for _, f := range files {
			ext := filepath.Ext(f.Name())
			if ext != ".jpg" && ext != ".png" && ext != ".webp" {
				continue
			}
			if n, err := strconv.ParseInt(strings.TrimSuffix(f.Name(), ext), 10, 64); err == nil {
				stageImages.has[n] = f.Name()
			}
		}
	}
	return stageImages.has[id]
}

func (w *Web) stageImage(rw http.ResponseWriter, r *http.Request) {
	id, err := strconv.ParseInt(strings.TrimSuffix(r.PathValue("file"), filepath.Ext(r.PathValue("file"))), 10, 64)
	f := ""
	if err == nil {
		f = stageImageFile(id)
	}
	if f == "" {
		http.NotFound(rw, r)
		return
	}
	rw.Header().Set("Cache-Control", "public, max-age=86400")
	http.ServeFile(rw, r, filepath.Join(stageImages.dir, f))
}

var siteFuncs = template.FuncMap{
	"iso": func(t time.Time) string { return t.UTC().Format(time.RFC3339) },
	"hue": func(v any) int {
		h := fnv.New32a()
		fmt.Fprint(h, v)
		return int(h.Sum32() % 360)
	},
	"initials": func(s string) string {
		var out []rune
		for _, w := range strings.Fields(s) {
			r := []rune(w)
			if len(r) > 0 && len(out) < 2 {
				out = append(out, r[0])
			}
		}
		return strings.ToUpper(string(out))
	},
	"past": func(t time.Time) bool { return time.Now().After(t) },
	"inc":  func(i int) int { return i + 1 },
	"stageImg": func(id int64) string {
		if stageImageFile(id) == "" {
			return ""
		}
		return fmt.Sprintf("/stage/%d.jpg", id)
	},
	"dict": func(kv ...any) map[string]any {
		m := map[string]any{}
		for i := 0; i+1 < len(kv); i += 2 {
			m[fmt.Sprint(kv[i])] = kv[i+1]
		}
		return m
	},
	"list":      func(v ...any) []any { return v },
	"blankLine": func() festLine { return festLine{Speaker: "Left", Emotion: "Talk"} },
	"has":       func(p string) bool { _, err := fs.Stat(siteFS, "site/static/"+p); return err == nil },
	"kindIcon": func(kind string) string {
		return map[string]string{"mode.regular": "drop", "mode.ranked": "trophy", "mode.league": "users-three", "mode.x": "crown", "mode.fest": "confetti"}[kind]
	},
	"wpnImg": func(id int64) string {
		if id < 0 {
			return ""
		}
		return weaponWiki(uint32(id), nameOr(siteNames("en-US").Weapons, id, ""))
	},
	"slotIcon": func(kind int) string { return []string{"baseball-cap", "t-shirt", "sneaker"}[kind%3] },
}

func assetURL(p string) string { return "/static/" + p + "?v=" + assetVersion }

// assetVersion: a hash of the static files, in their URLs (a new release is never served from an old cache)
var assetVersion = func() string {
	h := sha256.New()
	for _, f := range []string{"site/static/style.css", "site/static/app.js", "site/static/admin.js", "site/static/replay.js", "site/static/app.css", "site/static/appmode.js", "site/guide.txt"} {
		b, _ := siteFS.ReadFile(f)
		h.Write(b)
	}
	return hex.EncodeToString(h.Sum(nil))[:10]
}()

// logoVersion: a hash of logo.png in its URL for Discord (its image proxy keeps external images by URL: a new logo
// gets a new URL)
var logoVersion = func() string {
	b, _ := siteFS.ReadFile("site/static/logo.png")
	h := sha256.Sum256(b)
	return hex.EncodeToString(h[:])[:10]
}()

func init() {
	siteFuncs["asset"] = assetURL
	pages, _ := fs.Glob(siteFS, "site/*.html")
	for _, p := range pages {
		name := strings.TrimSuffix(filepath.Base(p), ".html")
		if name == "layout" || name == "partials" {
			continue
		}
		for _, l := range siteLangs {
			if siteTemplates[l.Code] == nil {
				siteTemplates[l.Code] = map[string]*template.Template{}
			}
			siteTemplates[l.Code][name] = template.Must(template.New("layout.html").Funcs(siteFuncs).Funcs(langFuncs(l.Code)).Funcs(guideFuncs(l.Code)).
				ParseFS(siteFS, "site/layout.html", "site/partials.html", p))
		}
	}
}

type sitePage struct {
	Title, Nav string
	Lang       string // (i18n.go)
	Path       string // (the page's own path and query: the language menu comes back to it)
	Me         *PlayerView
	Admin      bool // (festadmin.go: INKSPLASH_ADMINS)
	Requests   int  // (friend requests waiting for an answer)
	CSRF       string
	Flash      string
	Site       string
	App        bool // (appmode.go: shown by the Android app)
	Data       any
}

// ---- session

func (w *Web) sessionValue(pid uint64, exp time.Time) string {
	p := fmt.Sprintf("%d.%d", pid, exp.Unix())
	m := hmac.New(sha256.New, w.store.Derive("web-session"))
	m.Write([]byte(p))
	return p + "." + base64.RawURLEncoding.EncodeToString(m.Sum(nil))
}

func (w *Web) sessionAccount(r *http.Request) (*Account, string) {
	c, err := r.Cookie("isw")
	if err != nil {
		return nil, ""
	}
	parts := strings.Split(c.Value, ".")
	if len(parts) != 3 {
		return nil, ""
	}
	pid, err1 := strconv.ParseUint(parts[0], 10, 64)
	exp, err2 := strconv.ParseInt(parts[1], 10, 64)
	if err1 != nil || err2 != nil || time.Now().Unix() > exp {
		return nil, ""
	}
	if !hmac.Equal([]byte(c.Value), []byte(w.sessionValue(pid, time.Unix(exp, 0)))) {
		return nil, ""
	}
	a := w.store.ByPID(pid)
	if a == nil {
		return nil, ""
	}
	cp := *a
	return &cp, c.Value
}

func (w *Web) csrfToken(session string) string {
	m := hmac.New(sha256.New, w.store.Derive("web-csrf"))
	m.Write([]byte(session))
	return hex.EncodeToString(m.Sum(nil))[:32]
}

func (w *Web) secureCookies() bool { return strings.HasPrefix(w.baseURL, "https://") }

func (w *Web) setCookie(rw http.ResponseWriter, name, value string, ttl time.Duration) {
	c := &http.Cookie{Name: name, Value: value, Path: "/", HttpOnly: true, Secure: w.secureCookies(), SameSite: http.SameSiteLaxMode}
	if ttl < 0 {
		c.MaxAge = -1
	} else {
		c.Expires = time.Now().Add(ttl)
	}
	http.SetCookie(rw, c)
}

func (w *Web) flash(rw http.ResponseWriter, msg string) {
	w.setCookie(rw, "isw_flash", base64.RawURLEncoding.EncodeToString([]byte(msg)), time.Minute)
}

// ---- rendering

// render: title is a catalog key (i18n.txt) or a name (a profile)
func (w *Web) render(rw http.ResponseWriter, r *http.Request, name, title, nav string, data any) {
	lang := langOf(r)
	t := siteTemplates[lang][name]
	if t == nil {
		http.Error(rw, "page", 500)
		return
	}
	if _, ok := catalog[title]; ok {
		title = tr(lang, title)
	}
	p := sitePage{Title: title, Nav: nav, Data: data, Site: w.baseURL, Lang: lang, Path: r.URL.RequestURI(), App: appVersion(r) != ""}
	if a, sess := w.sessionAccount(r); a != nil {
		v := w.view(a, false)
		p.Me, p.CSRF, p.Admin = &v, w.csrfToken(sess), w.isAdmin(a)
		in, _ := w.graph.Pending(a.PID)
		p.Requests = len(in)
	}
	if c, err := r.Cookie("isw_flash"); err == nil {
		if b, err := base64.RawURLEncoding.DecodeString(c.Value); err == nil {
			p.Flash = string(b)
		}
		w.setCookie(rw, "isw_flash", "", -1)
	}
	var buf bytes.Buffer
	if err := t.Execute(&buf, p); err != nil {
		log.Printf("[site] %s: %v", name, err)
		http.Error(rw, tr(lang, "err.server"), 500)
		return
	}
	siteHeaders(rw)
	rw.Header().Set("Vary", "Accept-Language, Cookie, User-Agent")
	rw.Header().Set("Content-Language", lang)
	rw.Header().Set("Content-Type", "text/html; charset=utf-8")
	rw.Header().Set("Cache-Control", "no-store")
	io.WriteString(rw, withIcons(buf.String()))
}

func siteHeaders(rw http.ResponseWriter) {
	h := rw.Header()
	h.Set("Content-Security-Policy", "default-src 'self'; img-src 'self' https://cdn.discordapp.com https://cdn.wikimg.net data:; "+
		"style-src 'self' https://fonts.googleapis.com; style-src-attr 'unsafe-inline'; font-src https://fonts.gstatic.com; script-src 'self'; "+
		"frame-ancestors 'none'; base-uri 'none'; form-action 'self'")
	h.Set("X-Content-Type-Options", "nosniff")
	h.Set("Referrer-Policy", "same-origin")
}

// signedIn: the page needs an account; otherwise the sign-in page.
func (w *Web) signedIn(rw http.ResponseWriter, r *http.Request) *Account {
	a, _ := w.sessionAccount(r)
	if a == nil {
		w.render(rw, r, "connexion", "nav.login", "", map[string]any{"next": r.URL.Path, "friends": discordFriendsOn()})
	}
	return a
}

// checkForm: POST from our own pages with the session's CSRF token.
func (w *Web) checkForm(rw http.ResponseWriter, r *http.Request) *Account {
	a, sess := w.sessionAccount(r)
	if a == nil {
		http.Redirect(rw, r, "/connexion", http.StatusSeeOther)
		return nil
	}
	r.ParseForm()
	if !hmac.Equal([]byte(r.PostFormValue("csrf")), []byte(w.csrfToken(sess))) {
		http.Error(rw, tr(langOf(r), "err.form_expired"), http.StatusForbidden)
		return nil
	}
	return a
}

// ---- routes

func (w *Web) siteRoutes(mux *http.ServeMux) {
	static, _ := fs.Sub(siteFS, "site/static")
	fileServer := http.StripPrefix("/static/", http.FileServer(http.FS(static)))
	mux.Handle("GET /static/", http.HandlerFunc(func(rw http.ResponseWriter, r *http.Request) {
		rw.Header().Set("Cache-Control", "public, max-age=3600")
		siteHeaders(rw)
		fileServer.ServeHTTP(rw, r)
	}))
	mux.HandleFunc("GET /favicon.ico", func(rw http.ResponseWriter, r *http.Request) {
		http.Redirect(rw, r, "/static/splat.png", http.StatusMovedPermanently)
	})
	mux.HandleFunc("GET /stage/{file}", w.stageImage)
	// by map code (the game's Rich Presence knows the stage's model name, not its id)
	mux.HandleFunc("GET /stage/code/{code}", func(rw http.ResponseWriter, r *http.Request) {
		id, ok := w.sched.Names().Codes[r.PathValue("code")]
		if !ok || stageImageFile(id) == "" {
			http.NotFound(rw, r)
			return
		}
		rw.Header().Set("Cache-Control", "public, max-age=86400")
		http.ServeFile(rw, r, filepath.Join(stageImages.dir, stageImageFile(id)))
	})
	mux.HandleFunc("GET /langue", w.setLang)
	mux.HandleFunc("GET /{$}", w.pageHome)
	mux.HandleFunc("GET /rotations", w.pageRotations)
	mux.HandleFunc("GET /festival", w.pageFestival)
	mux.HandleFunc("GET /statut", w.pageStatus)
	mux.HandleFunc("GET /amis", w.pageFriends)
	mux.HandleFunc("POST /amis", w.postFriends)
	mux.HandleFunc("POST /pseudo", w.postName)     // (playername.go)
	mux.HandleFunc("POST /compte", w.postAccount)  // (crossinput.go: cross-device matchmaking)
	mux.HandleFunc("POST /commander", w.postOrder) // (orders.go: SplatNet gear orders)
	mux.HandleFunc("GET /profil", func(rw http.ResponseWriter, r *http.Request) {
		if a := w.signedIn(rw, r); a != nil {
			http.Redirect(rw, r, fmt.Sprintf("/profil/%d", a.PID), http.StatusSeeOther)
		}
	})
	mux.HandleFunc("GET /compte", func(rw http.ResponseWriter, r *http.Request) { // (the launcher's button)
		if a := w.signedIn(rw, r); a != nil {
			http.Redirect(rw, r, fmt.Sprintf("/profil/%d#compte", a.PID), http.StatusSeeOther)
		}
	})
	mux.HandleFunc("GET /profil/{pid}", w.pageProfile)
	w.replayRoutes(mux)  // (replayview.go)
	w.appModeRoutes(mux) // (appmode.go: the Android app)
	w.installRoutes(mux) // (installguide.go: how to install the launcher and the app)
	mux.HandleFunc("GET /plaza", w.pagePlaza)
	mux.HandleFunc("GET /classements", w.pageRankings)
	mux.HandleFunc("GET /admin/festivals", w.pageAdminFests)
	mux.HandleFunc("POST /admin/festivals", w.postAdminFests)
	mux.HandleFunc("GET /admin/festivals/{slug}", w.pageAdminFest)
	mux.HandleFunc("POST /admin/festivals/{slug}", w.postAdminFest)
	mux.HandleFunc("GET /admin/festivals/{slug}/f/{name}", w.adminFestFile)
	mux.HandleFunc("GET /post/{file}", w.postImage)
	mux.HandleFunc("GET /connexion", w.webLogin)
	mux.HandleFunc("POST /deconnexion", func(rw http.ResponseWriter, r *http.Request) {
		if w.checkForm(rw, r) != nil {
			w.setCookie(rw, "isw", "", -1)
			http.Redirect(rw, r, "/", http.StatusSeeOther)
		}
	})
	// the game's Discord Rich Presence (runtime discord_rpc.inc): the current Salmon Run stage and its picture
	mux.HandleFunc("GET /api/web/now", func(rw http.ResponseWriter, r *http.Request) {
		sc := w.sched.Get(time.Now())
		out := map[string]any{"site": w.baseURL, "logo": w.baseURL + "/static/logo.png?v=" + logoVersion}
		if len(sc.Coop) > 0 && !sc.Coop[0].Start.After(time.Now()) {
			st := sc.Coop[0].Stage
			img := ""
			if st.Image != "" {
				img = w.baseURL + st.Image
			}
			out["coop_stage"], out["coop_image"] = st.Name, img
		}
		if sc.Fest != nil && sc.Fest.State == "running" {
			out["fest"] = sc.Fest.Teams[0].Name + " vs " + sc.Fest.Teams[1].Name
		}
		writeJSON(rw, 200, out)
	})
	mux.HandleFunc("GET /api/web/status", func(rw http.ResponseWriter, r *http.Request) {
		st := w.status()
		writeJSON(rw, 200, map[string]any{"online": st.Online, "playing": st.Playing, "sessions": st.Sessions})
	})
}

// ---- sign-in

func (w *Web) webState(nonce string) string {
	m := hmac.New(sha256.New, w.store.Derive("web-oauth-state"))
	m.Write([]byte(nonce))
	return "w." + nonce + "." + hex.EncodeToString(m.Sum(nil))[:24]
}

func (w *Web) webLogin(rw http.ResponseWriter, r *http.Request) {
	next := r.URL.Query().Get("next")
	if !strings.HasPrefix(next, "/") || strings.HasPrefix(next, "//") {
		next = "/"
	}
	if w.devLogin {
		if name := r.URL.Query().Get("name"); name != "" {
			acc, err := w.store.Ensure("local:"+strings.ToLower(gameName(name)), gameName(name), "")
			if err == nil {
				w.setCookie(rw, "isw", w.sessionValue(acc.PID, time.Now().Add(sessionTTL)), sessionTTL)
			}
			http.Redirect(rw, r, next, http.StatusSeeOther)
			return
		}
		w.render(rw, r, "connexion", "nav.login", "", map[string]any{"next": next, "dev": true})
		return
	}
	if w.clientID == "" {
		L := langOf(r)
		page(rw, L, tr(L, "page.unavailable"), "<p>"+html.EscapeString(tr(L, "page.unavailable_text"))+"</p>")
		return
	}
	nonce := randCode(18)
	w.setCookie(rw, "isw_state", nonce+"|"+next, 10*time.Minute)
	q := url.Values{"client_id": {w.clientID}, "response_type": {"code"}, "scope": {discordScope()},
		"redirect_uri": {w.baseURL + "/auth/discord/callback"}, "state": {w.webState(nonce)}, "prompt": {"none"}}
	http.Redirect(rw, r, "https://discord.com/oauth2/authorize?"+q.Encode(), http.StatusFound)
}

// webCallback: the Discord callback of a website sign-in (state "w.").
func (w *Web) webCallback(rw http.ResponseWriter, r *http.Request, st string) {
	c, err := r.Cookie("isw_state")
	w.setCookie(rw, "isw_state", "", -1)
	nonce, next, _ := strings.Cut(func() string {
		if err != nil {
			return ""
		}
		return c.Value
	}(), "|")
	if nonce == "" || !hmac.Equal([]byte(st), []byte(w.webState(nonce))) {
		L := langOf(r)
		page(rw, L, tr(L, "page.error"), "<p>"+html.EscapeString(tr(L, "page.session_expired"))+` <a href="/connexion">`+html.EscapeString(tr(L, "page.retry"))+"</a></p>")
		return
	}
	if !strings.HasPrefix(next, "/") || strings.HasPrefix(next, "//") {
		next = "/"
	}
	if r.URL.Query().Get("error") != "" {
		http.Redirect(rw, r, "/", http.StatusSeeOther)
		return
	}
	id, name, avatar, token, err := w.discordUser(r.URL.Query().Get("code"))
	if err != nil {
		log.Printf("[site] discord sign-in failed: %v", err)
		L := langOf(r)
		page(rw, L, tr(L, "page.error"), "<p>"+html.EscapeString(tr(L, "page.discord_failed"))+` <a href="/connexion">`+html.EscapeString(tr(L, "page.retry"))+"</a></p>")
		return
	}
	acc, err := w.store.Ensure("discord:"+id, name, avatar)
	if err != nil {
		L := langOf(r)
		page(rw, L, tr(L, "page.error"), "<p>"+html.EscapeString(tr(L, "err.server"))+"</p>")
		return
	}
	go w.refreshAvatar(*acc)
	go w.syncDiscordFriends(*acc, token)
	log.Printf("[site] %s signed in on the website (pid %d)", acc.Name, acc.PID)
	w.setCookie(rw, "isw", w.sessionValue(acc.PID, time.Now().Add(sessionTTL)), sessionTTL)
	http.Redirect(rw, r, next, http.StatusSeeOther)
}

// ---- pages

type homeData struct {
	Status serverStatus
	Sched  Schedule
	Online []PlayerView // (friends online, signed in)
	Now    time.Time
}

func (w *Web) pageHome(rw http.ResponseWriter, r *http.Request) {
	d := homeData{Status: w.status(), Sched: w.sched.GetLang(time.Now(), langOf(r)), Now: time.Now()}
	if a, _ := w.sessionAccount(r); a != nil {
		for _, f := range w.friendsOf(a).Friends {
			if f.Status != "offline" {
				d.Online = append(d.Online, f)
			}
		}
	}
	w.render(rw, r, "home", "nav.home", "home", d)
}

func (w *Web) pageRotations(rw http.ResponseWriter, r *http.Request) {
	w.render(rw, r, "rotations", "nav.rotations", "rotations", w.sched.GetLang(time.Now(), langOf(r)))
}

func (w *Web) pageFestival(rw http.ResponseWriter, r *http.Request) {
	w.render(rw, r, "festival", "nav.festival", "festival", w.sched.GetLang(time.Now(), langOf(r)).Fest)
}

type statusData struct {
	Status     serverStatus
	CPU        float64
	MemUsed    float64
	MemTotal   float64
	MemPct     float64
	Load       string
	SysUptime  string
	ServerUp   string
	BCATOK     bool
	CheckedNow time.Time
}

func (w *Web) statusNow() statusData {
	st := w.status()
	d := statusData{Status: st, CPU: hostCPU(), Load: hostLoad(), BCATOK: st.BCATFiles == 3, CheckedNow: time.Now()}
	if used, total := hostMem(); total > 0 {
		d.MemUsed, d.MemTotal, d.MemPct = float64(used)/1024, float64(total)/1024, 100*float64(used)/float64(total)
	}
	return d
}

func (w *Web) pageStatus(rw http.ResponseWriter, r *http.Request) {
	d := w.statusNow()
	d.SysUptime, d.ServerUp = fmtUptime(langOf(r), hostUptime()), fmtUptime(langOf(r), time.Duration(d.Status.UptimeSec)*time.Second)
	w.render(rw, r, "statut", "nav.status", "statut", d)
}

func (w *Web) pageFriends(rw http.ResponseWriter, r *http.Request) {
	a := w.signedIn(rw, r)
	if a == nil {
		return
	}
	w.render(rw, r, "amis", "nav.friends", "amis", w.friendsOf(a))
}

var errBadCode = errors.New("code ami invalide")

// friendRequest: a friend operation as the player asked for it (a friend code or a player): the website and the launcher (app.go).
// other is nil when there is no such player.
func (w *Web) friendRequest(me *Account, op, code string, pid uint64) (res string, other *Account, err error) {
	if code != "" {
		c, ok := ParseFriendCode(code)
		if !ok {
			return "", nil, errBadCode
		}
		other = w.store.ByFriendCode(c)
	} else if pid != 0 {
		other = w.store.ByPID(pid)
	}
	res, err = w.friendAction(op, me, other)
	return res, other, err
}

// friendResultText: what the player reads after friendRequest
func friendResultText(lang, res string, other *Account, err error) string {
	switch {
	case err == errBadCode:
		return tr(lang, "flash.bad_code")
	case err != nil:
		return "❌ " + friendErrText(lang, err)
	case res == "sent":
		return tr(lang, "flash.sent", other.Name)
	case res == "accepted":
		return tr(lang, "flash.now_friends", other.Name)
	case res == "declined":
		return tr(lang, "flash.declined")
	case res == "removed":
		return tr(lang, "flash.removed", other.Name)
	}
	return ""
}

func (w *Web) postFriends(rw http.ResponseWriter, r *http.Request) {
	me := w.checkForm(rw, r)
	if me == nil {
		return
	}
	pid, _ := strconv.ParseUint(r.PostFormValue("pid"), 10, 64)
	res, other, err := w.friendRequest(me, r.PostFormValue("op"), r.PostFormValue("code"), pid)
	w.flash(rw, friendResultText(langOf(r), res, other, err))
	http.Redirect(rw, r, "/amis", http.StatusSeeOther)
}

type profileData struct {
	P        PlayerView
	Friends  int
	IsMe     bool
	IsFriend bool
	Pending  bool
	Posts    []postView
	Coop     []coopView
	CoopMore []coopView    // (the older ones, behind "see more")
	VS       []vsView      // (vsresult.go: battles, newest first)
	VSGroups []vsGroup     // (the same by battle kind)
	Gear     []gearView    // (the gear of the newest battle)
	Order    *orderView    // (orders.go: the viewer's current SplatNet order)
	Controls *controlsView // (own profile: crossinput.go)
	OwnName  bool          // (own profile: they chose their name, playername.go)
	Discord  string        // (own profile: the name Discord has)
	NameMax  int
	Figures  *vsFigures // (nil without a battle)
}

// vsFigures: averages of the last battles (at most 50), the launcher's (page_people.cpp)
type vsFigures struct {
	Wins  int    // of 100
	Kills string // per battle
	Ink   int
}

func figuresOf(vs []vsView, lang string) *vsFigures {
	n := min(len(vs), 50)
	if n == 0 {
		return nil
	}
	var wins, kills, ink float64
	for _, v := range vs[:n] {
		if v.Win {
			wins++
		}
		kills += float64(v.Me.Kills)
		ink += float64(v.Me.Inked)
	}
	k := float64(n)
	return &vsFigures{Wins: int(math.Round(100 * wins / k)), Kills: decimal(lang, kills/k), Ink: int(math.Round(ink / k))}
}

// decimal: one digit after the language's decimal mark
func decimal(lang string, v float64) string {
	s := fmt.Sprintf("%.1f", v)
	if b := langInfo(lang).base; b != "en" && b != "ja" {
		s = strings.Replace(s, ".", ",", 1)
	}
	return s
}

// vsGroup: the battles of one kind (Turf War, Ranked...): the newest ones shown, the others behind "see more"
type vsGroup struct {
	Kind        string
	Shown, More []vsView
}

const profileShown = 5 // (battles of each kind, Salmon Run shifts)

func groupBattles(vs []vsView) []vsGroup {
	var out []vsGroup
	for _, k := range []string{"mode.regular", "mode.ranked", "mode.league", "mode.x", "mode.fest"} {
		g := vsGroup{Kind: k}
		for _, v := range vs {
			if v.Kind != k {
				continue
			}
			if len(g.Shown) < profileShown {
				g.Shown = append(g.Shown, v)
			} else {
				g.More = append(g.More, v)
			}
		}
		if len(g.Shown) > 0 {
			out = append(out, g)
		}
	}
	return out
}

// profileAccount: the player whose profile me may open (local test accounts only show theirs), else nil
func (w *Web) profileAccount(me *Account, pid uint64) *Account {
	a := w.store.ByPID(pid)
	if a == nil || (!strings.HasPrefix(a.DiscordID, "discord:") && a.PID != me.PID) {
		return nil
	}
	return a
}

// between: friends, or a request waiting on one side
func (w *Web) between(me, a *Account) (friends, pending bool) {
	if a.PID == me.PID {
		return false, false
	}
	if w.graph.AreFriends(me.PID, a.PID) {
		return true, false
	}
	in, out := w.graph.Pending(me.PID)
	for _, q := range append(in, out...) {
		if q.From == a.PID || q.To == a.PID {
			return false, true
		}
	}
	return false, false
}

func (w *Web) pageProfile(rw http.ResponseWriter, r *http.Request) {
	me := w.signedIn(rw, r)
	if me == nil {
		return
	}
	pid, _ := strconv.ParseUint(r.PathValue("pid"), 10, 64)
	a := w.profileAccount(me, pid)
	if a == nil {
		http.NotFound(rw, r)
		return
	}
	isMe := a.PID == me.PID
	d := profileData{P: w.view(a, isMe), Friends: len(w.graph.Friends(a.PID)), IsMe: isMe}
	d.IsFriend, d.Pending = w.between(me, a)
	if isMe {
		c := w.store.controls(me.PID)
		d.Controls = &controlsView{Choice: me.Cross, KBM: c.kbm, On: c.cross}
		d.OwnName, d.Discord, d.NameMax = me.OwnName, me.DiscordName, nameUnits
	}
	d.Order = w.orderViewOf(me.PID, langOf(r))
	d.Coop = w.coopResults(a.PID, 30, langOf(r))
	if len(d.Coop) > profileShown {
		d.Coop, d.CoopMore = d.Coop[:profileShown], d.Coop[profileShown:]
	}
	d.VS = w.vsResults(a.PID, 150, langOf(r))
	d.VSGroups, d.Figures = groupBattles(d.VS), figuresOf(d.VS, langOf(r))
	if len(d.VS) > 0 {
		d.Gear = d.VS[0].Gear
	}
	for _, p := range w.postViews(60) {
		if p.Owner == a.PID {
			d.Posts = append(d.Posts, p)
		}
	}
	w.render(rw, r, "profil", a.Name, "profil", d)
}

type postView struct {
	ID      uint64
	Owner   uint64
	Author  string
	Created time.Time
}

func (w *Web) postViews(n int) []postView {
	if w.posts == nil {
		return nil
	}
	w.posts.mu.Lock()
	var out []postView
	for _, o := range w.posts.objs {
		if o.Completed && o.Uploaded && o.Size > 64 { // (an empty board compresses to ~28 bytes)
			out = append(out, postView{ID: o.ID, Owner: o.Owner, Created: o.Created})
		}
	}
	w.posts.mu.Unlock()
	sort.Slice(out, func(i, j int) bool { return out[i].Created.After(out[j].Created) })
	if len(out) > n {
		out = out[:n]
	}
	for i := range out {
		if a := w.store.ByPID(out[i].Owner); a != nil {
			out[i].Author = a.Name
		}
	}
	return out
}

func (w *Web) pagePlaza(rw http.ResponseWriter, r *http.Request) {
	if w.signedIn(rw, r) == nil {
		return
	}
	w.render(rw, r, "plaza", "nav.plaza", "plaza", w.postViews(90))
}

// postImage: /post/<id>.png, the 320x120 1-bit drawing (zlib, LSB first) as a PNG.
func (w *Web) postImage(rw http.ResponseWriter, r *http.Request) {
	id, err := strconv.ParseUint(strings.TrimSuffix(r.PathValue("file"), ".png"), 10, 64)
	if a, _ := w.sessionAccount(r); a == nil || err != nil || !strings.HasSuffix(r.PathValue("file"), ".png") {
		http.NotFound(rw, r)
		return
	}
	w.servePost(rw, r, id)
}

func (w *Web) servePost(rw http.ResponseWriter, r *http.Request, id uint64) {
	if w.posts == nil {
		http.NotFound(rw, r)
		return
	}
	w.posts.mu.Lock()
	o := w.posts.objs[id]
	ok := o != nil && o.Completed
	w.posts.mu.Unlock()
	if !ok {
		http.NotFound(rw, r)
		return
	}
	raw, err := os.ReadFile(filepath.Join(w.posts.dir, fmt.Sprintf("%d.bin", id)))
	if err != nil {
		http.NotFound(rw, r)
		return
	}
	img, err := postPNG(raw)
	if err != nil {
		log.Printf("[site] post %d: %v", id, err)
		http.NotFound(rw, r)
		return
	}
	rw.Header().Set("Content-Type", "image/png")
	rw.Header().Set("Cache-Control", "private, max-age=86400")
	rw.Write(img)
}

func postPNG(raw []byte) ([]byte, error) {
	const W, H = 320, 120
	zr, err := zlib.NewReader(bytes.NewReader(raw))
	if err != nil {
		return nil, err
	}
	bits, err := io.ReadAll(io.LimitReader(zr, W*H/8+1))
	if err != nil {
		return nil, err
	}
	if len(bits) != W*H/8 {
		return nil, fmt.Errorf("%d bytes, not %d", len(bits), W*H/8)
	}
	// ink on transparent: the page puts the paper colour behind it
	img := image.NewPaletted(image.Rect(0, 0, W, H), color.Palette{color.NRGBA{0, 0, 0, 0}, color.NRGBA{0x1a, 0x14, 0x26, 0xff}})
	for y := 0; y < H; y++ {
		for x := 0; x < W; x++ {
			if bits[y*W/8+x/8]>>(x%8)&1 != 0 {
				img.Pix[y*img.Stride+x] = 1
			}
		}
	}
	var buf bytes.Buffer
	if err := png.Encode(&buf, img); err != nil {
		return nil, err
	}
	return buf.Bytes(), nil
}

// ---- the machine (status page)

var hostCPUState struct{ idle, total uint64 }

func hostCPU() float64 {
	raw, err := os.ReadFile("/proc/stat")
	if err != nil {
		return -1
	}
	line, _, _ := strings.Cut(string(raw), "\n")
	f := strings.Fields(line)
	if len(f) < 5 {
		return -1
	}
	var idle, total uint64
	for i, s := range f[1:] {
		v, _ := strconv.ParseUint(s, 10, 64)
		total += v
		if i == 3 || i == 4 {
			idle += v
		}
	}
	di, dt := idle-hostCPUState.idle, total-hostCPUState.total
	hostCPUState.idle, hostCPUState.total = idle, total
	if dt == 0 {
		return 0
	}
	return 100 * float64(dt-di) / float64(dt)
}

func hostMem() (usedMB, totalMB uint64) {
	raw, _ := os.ReadFile("/proc/meminfo")
	var total, avail uint64
	for _, l := range strings.Split(string(raw), "\n") {
		f := strings.Fields(l)
		if len(f) >= 2 {
			v, _ := strconv.ParseUint(f[1], 10, 64)
			switch f[0] {
			case "MemTotal:":
				total = v
			case "MemAvailable:":
				avail = v
			}
		}
	}
	return (total - avail) / 1024, total / 1024
}

func hostLoad() string {
	raw, _ := os.ReadFile("/proc/loadavg")
	f := strings.Fields(string(raw))
	if len(f) < 3 {
		return "?"
	}
	return f[0] + " · " + f[1] + " · " + f[2]
}

func hostUptime() time.Duration {
	raw, _ := os.ReadFile("/proc/uptime")
	f := strings.Fields(string(raw))
	if len(f) == 0 {
		return 0
	}
	s, _ := strconv.ParseFloat(f[0], 64)
	return time.Duration(s) * time.Second
}

func fmtUptime(lang string, d time.Duration) string {
	days, h, m := int(d.Hours())/24, int(d.Hours())%24, int(d.Minutes())%60
	ud, uh, um := tr(lang, "unit.day"), tr(lang, "unit.hour"), tr(lang, "unit.min")
	switch {
	case days > 0:
		return fmt.Sprintf("%d %s %d %s", days, ud, h, uh)
	case h > 0:
		return fmt.Sprintf("%d %s %02d", h, uh, m)
	}
	return fmt.Sprintf("%d %s", m, um)
}
