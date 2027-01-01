package main

import (
	"crypto/hmac"
	"crypto/rand"
	"crypto/sha256"
	"encoding/base64"
	"encoding/hex"
	"encoding/json"
	"fmt"
	"html"
	"io"
	"log"
	"net"
	"net/http"
	"net/url"
	"os"
	"path/filepath"
	"strings"
	"sync"
	"time"
	"unicode/utf8"

	"inksplash2/server/prudp"
)

// Web side: Discord login (device flow for the launcher), token refresh, client config and BCAT content.
//
//	POST /api/device                -> {"code", "login_url"}      the launcher opens login_url in a browser
//	GET  /login?device=CODE         -> Discord sign-in page
//	GET  /auth/discord/callback     <- Discord (OAuth2 code)       binds the account to the device code
//	GET  /api/device/CODE           -> {"status":"pending"} | {"status":"ok","credential":...}
//	POST /api/token  {credential}   -> {"account_file":...}        short-lived game token (the runtime's account file)
//	GET  /api/config                -> addresses the client needs (NAT check addresses)
//	POST /api/crash (credential header, log body) -> {"saved":...}  crash report (crash.go)
//	GET  /api/bcat                  -> {"files":{"vsdata/VSSetting_0.byaml":"<sha256>",...}}
//	GET  /bcat/<dir>/<file>         -> file
type Web struct {
	store      *Store
	baseURL    string // https://domain
	clientID   string
	secret     string
	natIP      string
	natAlt     string
	bcatDir    string
	mu         sync.Mutex
	devices    map[string]*device
	devLogin   bool // local tests: sign in with a typed name instead of Discord
	proxy      bool // behind an HTTPS tunnel: clients run the NAT check themselves
	app        *App // (friends: who is online)
	friends    friendsState
	posts      *dataStore   // (posts.go: DataStore objects, the upload URL)
	replays    *replayStore // (replay.go: the consoles' play logs)
	coops      *coopStore   // (coopreplay.go: Salmon Run shifts)
	shifts     shiftIndex   // (coopresult.go: when their results were sent)
	crashDay   string       // (crash.go: reports per player and day)
	crashCount map[uint64]int
	graph      *friendGraph // (friendstore.go: friend lists)
	sched      *scheduler   // (schedule.go: rotations from BCAT)
	fests      *festStore   // (festadmin.go: Splatfests made on the website)
	votes      *festVotes   // (festvotes.go: the players' Splatfest teams, for the bot's team roles)
	started    time.Time
	news       *newsStore      // (app.go: the launcher's news)
	saves      *saveStore      // (saves.go)
	guard      *saveGuard      // edited saves (saveguard.go)
	telemetry  *telemetryStore // (telemetry.go)
	chat       *chatHub        // (chat.go)
	towns      *townHub
	mods       *modStore // (mods.go)
}

type device struct {
	created    time.Time
	credential string
	name       string
	app        bool // (the Android app asked: the last page leads back to it)
}

const credentialTTL = 180 * 24 * time.Hour
const gameTokenTTL = 24 * time.Hour

func newWeb(store *Store, natIP, natAlt string) *Web {
	w := &Web{store: store, baseURL: strings.TrimRight(os.Getenv("INKSPLASH_BASE_URL"), "/"),
		clientID: os.Getenv("DISCORD_CLIENT_ID"), secret: os.Getenv("DISCORD_CLIENT_SECRET"),
		natIP: natIP, natAlt: natAlt, bcatDir: os.Getenv("INKSPLASH_BCAT_DIR"), devices: map[string]*device{}}
	w.friends.m = map[uint64]*gamePresence{}
	if w.clientID == "" || w.secret == "" || w.baseURL == "" {
		log.Printf("[web] Discord login disabled (set INKSPLASH_BASE_URL, DISCORD_CLIENT_ID, DISCORD_CLIENT_SECRET)")
	}
	return w
}

func (w *Web) routes(mux *http.ServeMux) {
	mux.HandleFunc("POST /api/device", w.newDevice)
	mux.HandleFunc("GET /api/device/{code}", w.pollDevice)
	mux.HandleFunc("GET /login", w.loginPage)
	mux.HandleFunc("GET /auth/discord/start", w.discordStart)
	mux.HandleFunc("GET /auth/discord/callback", w.discordCallback)
	mux.HandleFunc("GET /auth/dev", w.devCallback)
	mux.HandleFunc("POST /api/token", w.token)
	mux.HandleFunc("POST /api/crash", w.crashReport)
	mux.HandleFunc("/ds/up/{id}/{token}", func(rw http.ResponseWriter, r *http.Request) {
		if w.posts == nil {
			http.NotFound(rw, r)
			return
		}
		w.posts.upload(rw, r)
	})
	mux.HandleFunc("/ds/log/{id}/{token}", func(rw http.ResponseWriter, r *http.Request) { // (replay.go)
		if w.replays == nil {
			http.NotFound(rw, r)
			return
		}
		w.replays.upload(rw, r)
	})
	mux.HandleFunc("POST /ds/log/{id}/{token}/ink", func(rw http.ResponseWriter, r *http.Request) { // (replayink.go)
		if w.replays == nil {
			http.NotFound(rw, r)
			return
		}
		w.replays.uploadInk(rw, r)
	})
	mux.HandleFunc("POST /ds/log/{id}/{token}/colours", func(rw http.ResponseWriter, r *http.Request) {
		if w.replays == nil {
			http.NotFound(rw, r)
			return
		}
		w.replays.uploadColours(rw, r)
	})
	mux.HandleFunc("POST /ds/log/{id}/{token}/moves", func(rw http.ResponseWriter, r *http.Request) { // (replaymoves.go)
		if w.replays == nil {
			http.NotFound(rw, r)
			return
		}
		w.replays.uploadMoves(rw, r)
	})
	mux.HandleFunc("GET /ds/obj/{id}", func(rw http.ResponseWriter, r *http.Request) { // (posts.go: other players' posts)
		if w.posts == nil {
			http.NotFound(rw, r)
			return
		}
		w.posts.download(rw, r)
	})
	mux.HandleFunc("GET /api/config", w.config)
	mux.HandleFunc("GET /api/bcat", w.bcatManifest)
	mux.HandleFunc("GET /api/friends", w.friendsList)
	mux.HandleFunc("POST /api/presence", w.presenceUpdate)
	mux.HandleFunc("POST /api/save/guard", w.guardPost)
	mux.HandleFunc("POST /api/input", w.inputReport)              // (crossinput.go: keyboard / mouse or pad)
	mux.HandleFunc("GET /api/match/others", w.matchOthers)        // (matchmaking.go)
	mux.HandleFunc("POST /api/coop/replay", w.uploadCoop)         // (coopreplay.go: a Salmon Run shift, recorded by the game)
	mux.HandleFunc("POST /api/schedule/report", w.scheduleReport) // (ranked.go: Ranked / League as the game drew them)
	mux.HandleFunc("GET /api/avatar/{nsa}", w.avatar)
	mux.HandleFunc("GET "+chatPath, func(rw http.ResponseWriter, r *http.Request) { // (chat.go)
		if w.chat == nil {
			http.NotFound(rw, r)
			return
		}
		w.chat.serve(rw, r)
	})
	mux.HandleFunc("GET "+townPath, func(rw http.ResponseWriter, r *http.Request) { // (town.go)
		if w.towns == nil {
			http.NotFound(rw, r)
			return
		}
		w.towns.serve(rw, r)
	})
	mux.HandleFunc("GET "+chatPath+"/media", func(rw http.ResponseWriter, r *http.Request) { // (chatsign.go)
		if w.chat == nil {
			http.NotFound(rw, r)
			return
		}
		w.chat.serveSigned(rw, r)
	})
	mux.HandleFunc("GET /bcat/{dir}/{file}", w.bcatFile)
	mux.HandleFunc("/v1/NX/", w.coral) // (Coral: the NSO app game API, api-lp1.znc)
	w.siteRoutes(mux)                  // (site.go: the website)
	w.appRoutes(mux)                   // (app.go: the same for the launcher)
}

func randCode(n int) string {
	b := make([]byte, n)
	rand.Read(b)
	return strings.TrimRight(base64.RawURLEncoding.EncodeToString(b), "=")
}

func writeJSON(rw http.ResponseWriter, code int, v any) {
	rw.Header().Set("Content-Type", "application/json")
	rw.WriteHeader(code)
	json.NewEncoder(rw).Encode(v)
}

// page: a small page of the sign-in flows (opened by inksplash2-login in the browser); body is HTML
func page(rw http.ResponseWriter, lang, title, body string) {
	rw.Header().Set("Content-Type", "text/html; charset=utf-8")
	io.WriteString(rw, withIcons(fmt.Sprintf(`<!doctype html><html lang="%s"><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1"><title>%s</title>
<link rel="icon" href="/static/splat.png" type="image/png">
<link rel="stylesheet" href="https://fonts.googleapis.com/css2?family=Rubik:wght@400;500;700;900&amp;display=swap"><link rel="stylesheet" href="%s">
<body class="solo">`+iconsMark+`<div class="bg" aria-hidden="true"></div>
<main><section class="card login"><span class="login-logo"><svg class="i" aria-hidden="true"><use href="#i-splat0"/></svg><img src="/static/splat.png" alt="" width="96" height="96"></span><h1>%s</h1>%s</section></main>`,
		lang, html.EscapeString(title), assetURL("style.css"), html.EscapeString(title), body)))
}

// pageMsg: page() with a title and a sentence of the catalog (i18n.txt; its %s, arg, in bold)
func pageMsg(rw http.ResponseWriter, r *http.Request, titleKey, textKey string, arg ...string) {
	L := langOf(r)
	page(rw, L, tr(L, titleKey), msgBody(L, textKey, arg...))
}

func msgBody(L, textKey string, arg ...string) string {
	body := html.EscapeString(tr(L, textKey))
	if len(arg) > 0 {
		a, b := trSplit(L, textKey)
		body = html.EscapeString(a) + "<b>" + html.EscapeString(arg[0]) + "</b>" + html.EscapeString(b)
	}
	return "<p>" + body + "</p>"
}

// pageSignedIn: the end of a sign-in started by the launcher or by the Android app (a link that brings it back in front)
func pageSignedIn(rw http.ResponseWriter, r *http.Request, d *device, textKey, name string) {
	L := langOf(r)
	if !d.app {
		page(rw, L, tr(L, "page.ok"), msgBody(L, textKey, name))
		return
	}
	page(rw, L, tr(L, "page.ok"), msgBody(L, "app.signed_in", name)+`<a class="btn big" href="inksplash2://open">`+html.EscapeString(tr(L, "app.return"))+`</a>`)
}

// ---- device flow
func (w *Web) newDevice(rw http.ResponseWriter, r *http.Request) {
	code := randCode(18)
	w.mu.Lock()
	for k, d := range w.devices {
		if time.Since(d.created) > 15*time.Minute {
			delete(w.devices, k)
		}
	}
	if len(w.devices) > 10000 {
		w.mu.Unlock()
		writeJSON(rw, http.StatusServiceUnavailable, map[string]string{"error": "busy"})
		return
	}
	w.devices[code] = &device{created: time.Now(), app: appVersion(r) != ""}
	w.mu.Unlock()
	out := map[string]string{"code": code, "login_url": w.baseURL + "/login?device=" + code}
	if w.clientID != "" && !w.devLogin { // (without our page in between: the app has already said what follows)
		out["start_url"] = w.baseURL + "/auth/discord/start?device=" + code
	}
	writeJSON(rw, 200, out)
}

func (w *Web) pollDevice(rw http.ResponseWriter, r *http.Request) {
	w.mu.Lock()
	d := w.devices[r.PathValue("code")]
	if d != nil && d.credential != "" {
		delete(w.devices, r.PathValue("code"))
	}
	w.mu.Unlock()
	switch {
	case d == nil:
		writeJSON(rw, 404, map[string]string{"status": "expired"})
	case d.credential == "":
		writeJSON(rw, 200, map[string]string{"status": "pending"})
	default:
		writeJSON(rw, 200, map[string]string{"status": "ok", "credential": d.credential, "name": d.name})
	}
}

func (w *Web) loginPage(rw http.ResponseWriter, r *http.Request) {
	code := r.URL.Query().Get("device")
	w.mu.Lock()
	d := w.devices[code]
	w.mu.Unlock()
	if d == nil {
		pageMsg(rw, r, "page.expired", "page.expired_text")
		return
	}
	if w.devLogin {
		page(rw, langOf(r), "Inksplash2 (test local)", `<form action="/auth/dev"><input type="hidden" name="device" value="`+html.EscapeString(code)+
			`"><p>Nom de joueur (test) :</p><input name="name" maxlength="10" required> <button class="btn">OK</button></form>`)
		return
	}
	if w.clientID == "" {
		pageMsg(rw, r, "page.unavailable", "page.unavailable_text")
		return
	}
	L := langOf(r)
	note := ""
	if discordFriendsOn() {
		note = "<p>" + html.EscapeString(tr(L, "login.friends")) + "</p>"
	}
	page(rw, L, "Inksplash2", "<p>"+html.EscapeString(tr(L, "page.connect"))+"</p>"+note+`
<a class="btn discord" href="/auth/discord/start?device=`+url.QueryEscape(code)+`"><svg class="i" aria-hidden="true"><use href="#i-discord-logo"/></svg>`+html.EscapeString(tr(L, "login.discord"))+`</a>`)
}

// state = device code + MAC (the callback only binds a device the server handed out)
func (w *Web) state(code string) string {
	m := hmac.New(sha256.New, w.store.Derive("oauth-state"))
	m.Write([]byte(code))
	return code + "." + hex.EncodeToString(m.Sum(nil))[:24]
}

func (w *Web) discordStart(rw http.ResponseWriter, r *http.Request) {
	code := r.URL.Query().Get("device")
	q := url.Values{"client_id": {w.clientID}, "response_type": {"code"}, "scope": {discordScope()},
		"redirect_uri": {w.baseURL + "/auth/discord/callback"}, "state": {w.state(code)}, "prompt": {"none"}}
	http.Redirect(rw, r, "https://discord.com/oauth2/authorize?"+q.Encode(), http.StatusFound)
}

func (w *Web) discordCallback(rw http.ResponseWriter, r *http.Request) {
	st := r.URL.Query().Get("state")
	if strings.HasPrefix(st, "w.") { // (a website sign-in, site.go)
		w.webCallback(rw, r, st)
		return
	}
	code, _, _ := strings.Cut(st, ".")
	if !hmac.Equal([]byte(st), []byte(w.state(code))) {
		pageMsg(rw, r, "page.error", "page.bad_request")
		return
	}
	w.mu.Lock()
	d := w.devices[code]
	w.mu.Unlock()
	if d == nil {
		pageMsg(rw, r, "page.expired", "page.relaunch")
		return
	}
	if e := r.URL.Query().Get("error"); e != "" {
		pageMsg(rw, r, "page.cancelled", "page.cancelled_text")
		return
	}
	id, name, avatar, token, err := w.discordUser(r.URL.Query().Get("code"))
	if err != nil {
		log.Printf("[web] discord login failed: %v", err)
		pageMsg(rw, r, "page.error", "page.discord_failed")
		return
	}
	acc, err := w.store.Ensure("discord:"+id, gameName(name), avatar)
	if err != nil {
		pageMsg(rw, r, "page.error", "err.server")
		return
	}
	w.mu.Lock()
	d.credential = w.store.IssueCredential(acc, credentialTTL)
	d.name = acc.Name
	w.mu.Unlock()
	go w.refreshAvatar(*acc) // (the picture may have changed)
	go w.syncDiscordFriends(*acc, token)
	log.Printf("[web] %s logged in with Discord (pid %d)", acc.Name, acc.PID)
	pageSignedIn(rw, r, d, "page.ok_text", acc.Name)
}

func (w *Web) devCallback(rw http.ResponseWriter, r *http.Request) {
	if !w.devLogin {
		http.NotFound(rw, r)
		return
	}
	code, name := r.URL.Query().Get("device"), gameName(r.URL.Query().Get("name"))
	w.mu.Lock()
	d := w.devices[code]
	w.mu.Unlock()
	if d == nil {
		pageMsg(rw, r, "page.expired", "page.relaunch")
		return
	}
	acc, err := w.store.Ensure("local:"+strings.ToLower(name), name, "")
	if err != nil {
		pageMsg(rw, r, "page.error", "err.server")
		return
	}
	w.mu.Lock()
	d.credential = w.store.IssueCredential(acc, credentialTTL)
	d.name = acc.Name
	w.mu.Unlock()
	pageSignedIn(rw, r, d, "page.ok_local", acc.Name)
}

// Switch nicknames: at most 10 characters
func gameName(s string) string {
	s = strings.TrimSpace(s)
	if s == "" {
		s = "Player"
	}
	for utf8.RuneCountInString(s) > 10 {
		_, n := utf8.DecodeLastRuneInString(s)
		s = s[:len(s)-n]
	}
	return s
}

func (w *Web) discordUser(code string) (id, name, avatar, token string, err error) {
	form := url.Values{"client_id": {w.clientID}, "client_secret": {w.secret}, "grant_type": {"authorization_code"},
		"code": {code}, "redirect_uri": {w.baseURL + "/auth/discord/callback"}}
	cl := &http.Client{Timeout: 15 * time.Second}
	resp, err := cl.PostForm("https://discord.com/api/oauth2/token", form)
	if err != nil {
		return "", "", "", "", err
	}
	defer resp.Body.Close()
	var tok struct {
		AccessToken string `json:"access_token"`
		TokenType   string `json:"token_type"`
	}
	if b, _ := io.ReadAll(io.LimitReader(resp.Body, 1<<16)); resp.StatusCode != 200 || json.Unmarshal(b, &tok) != nil || tok.AccessToken == "" {
		return "", "", "", "", fmt.Errorf("token exchange: HTTP %d", resp.StatusCode)
	}
	req, _ := http.NewRequest("GET", "https://discord.com/api/users/@me", nil)
	req.Header.Set("Authorization", "Bearer "+tok.AccessToken)
	resp2, err := cl.Do(req)
	if err != nil {
		return "", "", "", "", err
	}
	defer resp2.Body.Close()
	var u struct {
		ID         string `json:"id"`
		Username   string `json:"username"`
		GlobalName string `json:"global_name"`
		Avatar     string `json:"avatar"`
	}
	if b, _ := io.ReadAll(io.LimitReader(resp2.Body, 1<<16)); resp2.StatusCode != 200 || json.Unmarshal(b, &u) != nil || u.ID == "" {
		return "", "", "", "", fmt.Errorf("users/@me: HTTP %d", resp2.StatusCode)
	}
	name = u.GlobalName
	if name == "" {
		name = u.Username
	}
	return u.ID, name, u.Avatar, tok.AccessToken, nil
}

// ---- game tokens
func (w *Web) token(rw http.ResponseWriter, r *http.Request) {
	var req struct {
		Credential string `json:"credential"`
	}
	if json.NewDecoder(io.LimitReader(r.Body, 4096)).Decode(&req) != nil {
		writeJSON(rw, 400, map[string]string{"error": "bad request"})
		return
	}
	acc, err := w.store.CheckCredential(req.Credential)
	if err != nil {
		writeJSON(rw, 401, map[string]string{"error": "login again"})
		return
	}
	if strings.HasPrefix(acc.DiscordID, "discord:") && acc.ProfileAt.IsZero() {
		// (once: the Discord sign-in reads the avatar, Ensure sets ProfileAt; the login tool falls back to it on 401)
		log.Printf("[web] %s (pid %d): Discord sign-in asked again (profile picture)", acc.Name, acc.PID)
		writeJSON(rw, 401, map[string]string{"error": "login again (profile)"})
		return
	}
	writeJSON(rw, 200, map[string]string{"account_file": w.store.AccountFile(acc, gameTokenTTL), "name": acc.Name})
}

func (w *Web) config(rw http.ResponseWriter, r *http.Request) {
	host, _, err := net.SplitHostPort(prudp.ClientAddr(r))
	if err != nil {
		host = prudp.ClientAddr(r)
	}
	cfg := map[string]any{"nat_ip": w.natIP, "nat_alt_ip": w.natAlt, "client_ip": host}
	if w.proxy {
		cfg["proxy"] = true
	}
	writeJSON(rw, 200, cfg)
}

// ---- BCAT content (schedules)
func (w *Web) bcatManifest(rw http.ResponseWriter, r *http.Request) {
	files := map[string]string{}
	if w.bcatDir != "" {
		subs, _ := os.ReadDir(w.bcatDir)
		for _, sub := range subs {
			if !sub.IsDir() || strings.HasPrefix(sub.Name(), ".") {
				continue
			}
			dir := w.bcatSub(sub.Name()) // (fesdata: the festival made on the website, festadmin.go)
			ents, _ := os.ReadDir(dir)
			for _, e := range ents {
				if !e.Type().IsRegular() || strings.HasPrefix(e.Name(), ".") {
					continue
				}
				if b, err := os.ReadFile(filepath.Join(dir, e.Name())); err == nil {
					s := sha256.Sum256(b)
					files[sub.Name()+"/"+e.Name()] = hex.EncodeToString(s[:])
				}
			}
		}
	}
	writeJSON(rw, 200, map[string]any{"files": files})
}

func (w *Web) bcatFile(rw http.ResponseWriter, r *http.Request) {
	dir, file := r.PathValue("dir"), r.PathValue("file")
	if w.bcatDir == "" || strings.ContainsAny(dir+file, `/\`) || strings.HasPrefix(dir, ".") || strings.HasPrefix(file, ".") {
		http.NotFound(rw, r)
		return
	}
	http.ServeFile(rw, r, filepath.Join(w.bcatSub(dir), file))
}
