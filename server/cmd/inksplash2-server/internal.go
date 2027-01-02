package main

// Internal API for the Discord bot (cmd/inksplash2-bot): its own listener on loopback (-internal-listen, default
// 127.0.0.1:8651, never behind the tunnel), every request with "X-Inksplash-Bot-Key: <INKSPLASH_BOT_KEY>". JSON.
//
//	GET  /internal/status                     server, players, sessions, BCAT
//	GET  /internal/schedule                   rotations (schedule.go)
//	GET  /internal/festvotes                  the current Splatfest's player teams (festvotes.go)
//	GET  /internal/online                     players online and what they do
//	GET  /internal/player/{discord}           a player's profile (404: no account)
//	GET  /internal/friends/{discord}          friends, requests received and sent
//	POST /internal/friends/request  {"from":discord, "to":discord | "code":friend code}
//	POST /internal/friends/accept   {"from":discord (who accepts), "to":discord (who asked)}
//	POST /internal/friends/decline  (same)     POST /internal/friends/remove (same)
//	POST /internal/news  {"title":..., "text":...}    an announcement, for the launchers' notifications (app.go)

import (
	"crypto/subtle"
	"encoding/json"
	"errors"
	"io"
	"log"
	"net/http"
	"os"
	"sort"
	"strconv"
	"strings"
	"time"
)

var serverVersion = "dev" // (-ldflags "-X main.serverVersion=...")

// PlayerView: what the bot and the website show of a player.
type PlayerView struct {
	Name       string            `json:"name"`
	PID        uint64            `json:"pid"`
	Discord    string            `json:"discord_id,omitempty"`
	FriendCode string            `json:"friend_code,omitempty"`
	Status     string            `json:"status"` // "offline", "online", "playing" (online play: a match, a room)
	App        map[string]string `json:"app,omitempty"`
	Activity   string            `json:"activity,omitempty"` // human-readable (presence values)
	Created    time.Time         `json:"created"`
	LastSeen   time.Time         `json:"last_seen,omitzero"`
	Since      time.Time         `json:"friends_since,omitzero"`
	At         time.Time         `json:"requested_at,omitzero"`
	AvatarURL  string            `json:"avatar_url,omitempty"`
}

func discordAvatarURL(a *Account) string {
	id, ok := strings.CutPrefix(a.DiscordID, "discord:")
	if !ok {
		return ""
	}
	if a.Avatar != "" {
		return "https://cdn.discordapp.com/avatars/" + id + "/" + a.Avatar + ".png?size=128"
	}
	return ""
}

// presenceOf: status and the game's app values of a player.
func (w *Web) presenceOf(pid uint64) (string, map[string]string) {
	if w.app == nil || w.app.conn(pid) == nil {
		return "offline", nil
	}
	w.friends.mu.Lock()
	defer w.friends.mu.Unlock()
	p := w.friends.m[pid]
	if p == nil {
		return "online", nil
	}
	app := make(map[string]string, len(p.app))
	for k, v := range p.app {
		app[k] = v
	}
	if p.play {
		return "playing", app
	}
	return "online", app
}

// activity: a short text from the presence values (Splatoon 2: Mode, MapId, InGame...). Kept generic until the
// values are mapped (the Rich Presence step): "En ligne", "En partie".
func activity(status string, app map[string]string) string {
	switch status {
	case "playing":
		return "En partie"
	case "online":
		return "En ligne"
	}
	return "Hors ligne"
}

func (w *Web) view(a *Account, withCode bool) PlayerView {
	st, app := w.presenceOf(a.PID)
	v := PlayerView{Name: a.Name, PID: a.PID, Status: st, App: app, Activity: activity(st, app), Created: a.Created,
		LastSeen: a.LastSeen, AvatarURL: discordAvatarURL(a)}
	if id, ok := strings.CutPrefix(a.DiscordID, "discord:"); ok {
		v.Discord = id
	}
	if withCode {
		v.FriendCode = FormatFriendCode(w.store.FriendCode(a.PID))
	}
	return v
}

type friendsView struct {
	Me       PlayerView   `json:"me"`
	Friends  []PlayerView `json:"friends"`
	Incoming []PlayerView `json:"incoming"`
	Outgoing []PlayerView `json:"outgoing"`
}

func (w *Web) friendsOf(me *Account) friendsView {
	out := friendsView{Me: w.view(me, true), Friends: []PlayerView{}, Incoming: []PlayerView{}, Outgoing: []PlayerView{}}
	mine := w.graph.Friends(me.PID)
	for _, pid := range sortedPIDs(mine) {
		if a := w.store.ByPID(pid); a != nil {
			v := w.view(a, false)
			v.Since = mine[pid]
			out.Friends = append(out.Friends, v)
		}
	}
	// online first, then by name
	rank := map[string]int{"playing": 0, "online": 1, "offline": 2}
	sortViews(out.Friends, func(a, b PlayerView) bool {
		if rank[a.Status] != rank[b.Status] {
			return rank[a.Status] < rank[b.Status]
		}
		return strings.ToLower(a.Name) < strings.ToLower(b.Name)
	})
	in, outr := w.graph.Pending(me.PID)
	for _, r := range in {
		if a := w.store.ByPID(r.From); a != nil {
			v := w.view(a, false)
			v.At = r.At
			out.Incoming = append(out.Incoming, v)
		}
	}
	for _, r := range outr {
		if a := w.store.ByPID(r.To); a != nil {
			v := w.view(a, false)
			v.At = r.At
			out.Outgoing = append(out.Outgoing, v)
		}
	}
	return out
}

type serverStatus struct {
	Version      string    `json:"version"`
	Started      time.Time `json:"started"`
	UptimeSec    int64     `json:"uptime_s"`
	Accounts     int       `json:"accounts"`
	Online       int       `json:"online"`
	Playing      int       `json:"playing"`
	Sessions     int       `json:"sessions"`
	Posts        int       `json:"posts"`
	CrashesToday int       `json:"crashes_today"`
	BCATFiles    int       `json:"bcat_files"`
	DiscordLogin bool      `json:"discord_login"`
}

func (w *Web) status() serverStatus {
	st := serverStatus{Version: serverVersion, Started: w.started, UptimeSec: int64(time.Since(w.started).Seconds()),
		DiscordLogin: w.clientID != "" && w.secret != "" && w.baseURL != ""}
	for _, a := range w.store.All() {
		if st.DiscordLogin && !strings.HasPrefix(a.DiscordID, "discord:") { // a test account: not a player (but all there is on a local server)
			continue
		}
		st.Accounts++
		switch s, _ := w.presenceOf(a.PID); s {
		case "playing":
			st.Playing++
			st.Online++
		case "online":
			st.Online++
		}
	}
	if w.app != nil {
		w.app.mm.mu.Lock()
		st.Sessions = len(w.app.mm.sessions)
		w.app.mm.mu.Unlock()
	}
	if w.posts != nil {
		w.posts.mu.Lock()
		for _, o := range w.posts.objs {
			if o.Completed {
				st.Posts++
			}
		}
		w.posts.mu.Unlock()
	}
	w.mu.Lock()
	if w.crashDay == time.Now().UTC().Format("2006-01-02") {
		for _, n := range w.crashCount {
			st.CrashesToday += min(n, crashPerDay)
		}
	}
	w.mu.Unlock()
	if w.sched != nil {
		st.BCATFiles = w.sched.BCATFiles()
	}
	return st
}

// friendErrText: a friendAction error in a website language
func friendErrText(lang string, err error) string {
	keys := map[error]string{errFriendUnknown: "ferr.unknown", errFriendSelf: "ferr.self", errFriendAlready: "ferr.already",
		errFriendPending: "ferr.pending", errFriendTooMany: "ferr.too_many", errFriendFull: "ferr.full",
		errFriendNoReq: "ferr.no_request", errFriendNotFound: "ferr.not_friend"}
	if k, ok := keys[err]; ok {
		return tr(lang, k)
	}
	return err.Error()
}

func (w *Web) onlinePlayers() []PlayerView {
	out := []PlayerView{}
	for _, a := range w.store.All() {
		a := a
		if s, _ := w.presenceOf(a.PID); s != "offline" {
			out = append(out, w.view(&a, false))
		}
	}
	return out
}

// friendAction: the operations the bot and the website share. Errors are French text for the player (the bot; the
// website: friendErrText).
func (w *Web) friendAction(op string, me *Account, other *Account) (string, error) {
	if other == nil {
		return "", errFriendUnknown
	}
	switch op {
	case "request":
		acc, err := w.graph.Request(me.PID, other.PID)
		if err != nil {
			return "", err
		}
		if acc {
			log.Printf("[friends] %s (pid %d) and %s (pid %d) are now friends", me.Name, me.PID, other.Name, other.PID)
			return "accepted", nil
		}
		log.Printf("[friends] %s (pid %d) asks %s (pid %d)", me.Name, me.PID, other.Name, other.PID)
		return "sent", nil
	case "accept":
		if err := w.graph.Accept(me.PID, other.PID); err != nil {
			return "", err
		}
		log.Printf("[friends] %s (pid %d) and %s (pid %d) are now friends", me.Name, me.PID, other.Name, other.PID)
		return "accepted", nil
	case "decline":
		return "declined", w.graph.Decline(me.PID, other.PID)
	case "remove":
		if err := w.graph.Remove(me.PID, other.PID); err != nil {
			return "", err
		}
		log.Printf("[friends] %s (pid %d) removed %s (pid %d)", me.Name, me.PID, other.Name, other.PID)
		return "removed", nil
	}
	return "", errors.New("unknown operation")
}

// ---- the listener

func (w *Web) internalHandler(key string) http.Handler {
	mux := http.NewServeMux()
	mux.HandleFunc("GET /internal/status", func(rw http.ResponseWriter, r *http.Request) { writeJSON(rw, 200, w.status()) })
	mux.HandleFunc("GET /internal/schedule", func(rw http.ResponseWriter, r *http.Request) {
		writeJSON(rw, 200, w.sched.Get(time.Now()))
	})
	mux.HandleFunc("GET /internal/online", func(rw http.ResponseWriter, r *http.Request) { writeJSON(rw, 200, w.onlinePlayers()) })
	// festivals made on the website, published and built (the bot's Discord events: festadmin.go)
	mux.HandleFunc("GET /internal/festivals", func(rw http.ResponseWriter, r *http.Request) { writeJSON(rw, 200, w.fests.published()) })
	// the current Splatfest's teams of the players (festvotes.go: the bot's temporary team roles)
	mux.HandleFunc("GET /internal/festvotes", func(rw http.ResponseWriter, r *http.Request) { writeJSON(rw, 200, w.currentFestVotes()) })
	mux.HandleFunc("GET /internal/festivals/{slug}/panel.png", func(rw http.ResponseWriter, r *http.Request) {
		bi := w.fests.built(r.PathValue("slug"))
		if bi == nil {
			http.NotFound(rw, r)
			return
		}
		http.ServeFile(rw, r, w.fests.path(r.PathValue("slug"), "fesdata", "preview", "Panel_"+strconv.Itoa(bi.ID)+".png"))
	})
	mux.HandleFunc("POST /internal/news", func(rw http.ResponseWriter, r *http.Request) {
		var q struct{ Title, Text string }
		if json.NewDecoder(io.LimitReader(r.Body, 16<<10)).Decode(&q) != nil || strings.TrimSpace(q.Title) == "" {
			writeJSON(rw, 400, map[string]string{"error": "bad request"})
			return
		}
		it, err := w.news.add(strings.TrimSpace(q.Title), strings.TrimSpace(q.Text))
		if err != nil {
			writeJSON(rw, 500, map[string]string{"error": "storage"})
			return
		}
		writeJSON(rw, 200, it)
	})
	mux.HandleFunc("GET /internal/player/{discord}", func(rw http.ResponseWriter, r *http.Request) {
		a := w.store.ByDiscord(r.PathValue("discord"))
		if a == nil {
			writeJSON(rw, 404, map[string]string{"error": "no account"})
			return
		}
		v := w.view(a, true)
		writeJSON(rw, 200, map[string]any{"player": v, "friends": len(w.graph.Friends(a.PID))})
	})
	mux.HandleFunc("GET /internal/friends/{discord}", func(rw http.ResponseWriter, r *http.Request) {
		a := w.store.ByDiscord(r.PathValue("discord"))
		if a == nil {
			writeJSON(rw, 404, map[string]string{"error": "no account"})
			return
		}
		writeJSON(rw, 200, w.friendsOf(a))
	})
	mux.HandleFunc("POST /internal/friends/{op}", func(rw http.ResponseWriter, r *http.Request) {
		var req struct{ From, To, Code string }
		if json.NewDecoder(io.LimitReader(r.Body, 4096)).Decode(&req) != nil {
			writeJSON(rw, 400, map[string]string{"error": "bad request"})
			return
		}
		me := w.store.ByDiscord(req.From)
		if me == nil {
			writeJSON(rw, 404, map[string]string{"error": "no account"})
			return
		}
		var other *Account
		if req.Code != "" {
			if c, ok := ParseFriendCode(req.Code); ok {
				other = w.store.ByFriendCode(c)
			}
		} else {
			other = w.store.ByDiscord(req.To)
		}
		res, err := w.friendAction(r.PathValue("op"), me, other)
		if err != nil {
			// (the text is French, for the website; the bot shows its own text for the code)
			code := map[error]string{errFriendSelf: "self", errFriendAlready: "already", errFriendPending: "pending",
				errFriendTooMany: "too_many", errFriendFull: "full", errFriendNoReq: "no_request", errFriendNotFound: "not_friend"}[err]
			if other == nil {
				code = "not_found"
			}
			writeJSON(rw, 409, map[string]string{"error": err.Error(), "code": code})
			return
		}
		out := map[string]any{"result": res}
		if other != nil {
			out["other"] = w.view(other, false)
		}
		writeJSON(rw, 200, out)
	})
	return http.HandlerFunc(func(rw http.ResponseWriter, r *http.Request) {
		if subtle.ConstantTimeCompare([]byte(r.Header.Get("X-Inksplash-Bot-Key")), []byte(key)) != 1 {
			writeJSON(rw, 401, map[string]string{"error": "bad key"})
			return
		}
		mux.ServeHTTP(rw, r)
	})
}

func (w *Web) startInternal(addr string) {
	key := os.Getenv("INKSPLASH_BOT_KEY")
	if addr == "" || len(key) < 16 {
		log.Printf("[internal] bot API off (set INKSPLASH_BOT_KEY, 16+ characters)")
		return
	}
	if h, _, _ := strings.Cut(addr, ":"); h != "127.0.0.1" && h != "localhost" && h != "[::1]" {
		log.Fatal("-internal-listen must be a loopback address")
	}
	hs := &http.Server{Addr: addr, Handler: w.internalHandler(key), ReadHeaderTimeout: 10 * time.Second}
	go func() { log.Printf("[internal] bot API on %s", addr); log.Print(hs.ListenAndServe()) }()
}

func sortViews(v []PlayerView, less func(a, b PlayerView) bool) {
	sort.SliceStable(v, func(i, j int) bool { return less(v[i], v[j]) })
}
