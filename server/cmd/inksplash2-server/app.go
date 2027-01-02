package main

// The launcher's side of the website: everything the site shows, as JSON, for the pages the launcher draws itself (baseline/
// inksplash2-runtime/launcher). It talks through inksplash2-login -agent, with the player's credential in the header
// "X-Inksplash-Credential". Numbers rather than names and pictures: the launcher has the game's files; the names of the ids
// come once (/api/app/names). Same functions as the pages of the site (site.go, orders.go, crossinput.go...).
//
//	GET    /api/app/feed?wait=<hash>       what the launcher watches: server, friends and requests, order, Splatfest, news; with
//	                                       wait, answers when it changed (50 s at most)
//	GET    /api/app/names?lang=            names of stages, weapons, gear, abilities..., and the names of their pictures
//	GET    /api/app/rotations?lang=        rotations, Salmon Run, Splatfest (schedule.go)
//	GET    /api/app/status                 server and machine
//	GET    /api/app/friends                friend code, friends, requests
//	POST   /api/app/friends/{op}?lang=     {"code":..} or {"pid":..}; op: request, accept, decline, remove
//	GET    /api/app/profile/{pid}          a player (0: me): gear, posts, my order
//	GET    /api/app/battles/{pid}          battles and Salmon Run
//	GET    /api/app/cross                  cross-device matchmaking; POST {"mode":"auto"|"on"|"off"}
//	POST   /api/app/order?lang=            {"pid":..,"kind":..}; DELETE: cancel it
//	GET    /api/app/rankings               Turf War boards and League
//	GET    /api/app/plaza                  the newest drawings; /api/app/post/{id}: one, as a PNG
//	GET    /api/app/avatar/{pid}           a player's picture
//	GET    /api/app/replay/{id}?lang=      a battle's replay; /api/app/replay/{id}/{map|relief|ink}: its files
//	       /api/app/save...                the save (saves.go)
//	       /api/app/mods...                the players' mods (mods.go)
//	       /api/app/send...                the game from the player's PC to their phone (send.go)
//	       /api/telemetry                  performance figures, without an account (telemetry.go)
//
// The rotations, the status, the names and the server part of the feed need no account, as on the site.

import (
	"compress/gzip"
	"context"
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"fmt"
	"io"
	"net/http"
	"os"
	"path/filepath"
	"strconv"
	"strings"
	"time"
)

func (w *Web) appRoutes(mux *http.ServeMux) {
	open := func(pattern string, f func(r *http.Request, me *Account) (any, error)) { // (me: nil when not signed in)
		mux.HandleFunc(pattern, func(rw http.ResponseWriter, r *http.Request) {
			me, _ := w.appAccount(r)
			v, err := f(r, me)
			appAnswer(rw, r, v, err)
		})
	}
	mine := func(pattern string, f func(r *http.Request, me *Account) (any, error)) {
		mux.HandleFunc(pattern, func(rw http.ResponseWriter, r *http.Request) {
			me, err := w.appAccount(r)
			if err != nil {
				appAnswer(rw, r, nil, appError{401, "sign in"})
				return
			}
			v, err := f(r, me)
			appAnswer(rw, r, v, err)
		})
	}
	open("GET /api/app/feed", w.appFeed)
	open("GET /api/app/names", func(r *http.Request, _ *Account) (any, error) { return w.appNames(appLang(r)), nil })
	open("GET /api/app/rotations", func(r *http.Request, _ *Account) (any, error) { return w.sched.GetLang(time.Now(), appLang(r)), nil })
	open("GET /api/app/status", func(r *http.Request, _ *Account) (any, error) {
		d := w.statusNow()
		return map[string]any{"server": d.Status, "cpu": round(d.CPU, 10), "mem_used": round(d.MemUsed, 10), "mem_total": round(d.MemTotal, 10),
			"load": d.Load, "host_uptime_s": int64(hostUptime().Seconds())}, nil
	})
	mine("GET /api/app/friends", func(_ *http.Request, me *Account) (any, error) { return w.friendsOf(me), nil })
	mine("POST /api/app/friends/{op}", w.appFriendOp)
	mine("GET /api/app/profile/{pid}", w.appProfile)
	mine("GET /api/app/battles/{pid}", w.appBattles)
	mine("GET /api/app/cross", func(_ *http.Request, me *Account) (any, error) { return w.appCross(me), nil })
	mine("POST /api/app/cross", func(r *http.Request, me *Account) (any, error) {
		var q struct{ Mode string }
		if err := appBody(r, &q); err != nil {
			return nil, err
		}
		if q.Mode == "auto" {
			q.Mode = ""
		} else if q.Mode == "" {
			return nil, appError{400, "bad request"}
		}
		if !w.setCross(me, q.Mode) {
			return nil, appError{400, "bad request"}
		}
		return w.appCross(w.store.ByPID(me.PID)), nil
	})
	mine("POST /api/app/name", w.appName)
	mine("POST /api/app/order", func(r *http.Request, me *Account) (any, error) {
		var q struct {
			PID  uint64
			Kind int
		}
		if err := appBody(r, &q); err != nil {
			return nil, err
		}
		g, err := w.placeOrder(me, w.profileAccount(me, q.PID), q.Kind, appLang(r))
		if err != nil {
			return nil, appError{409, tr(appLang(r), "order.impossible")}
		}
		return map[string]any{"text": noEmoji(tr(appLang(r), "order.done", g.Name)), "order": w.appOrder(me)}, nil
	})
	mine("DELETE /api/app/order", func(r *http.Request, me *Account) (any, error) {
		w.cancelOrder(me)
		return map[string]any{"text": noEmoji(tr(appLang(r), "order.cancelled"))}, nil
	})
	mine("GET /api/app/rankings", func(_ *http.Request, _ *Account) (any, error) { return w.appRankings(), nil })
	mine("GET /api/app/plaza", func(_ *http.Request, _ *Account) (any, error) { return appPosts(w.postViews(90)), nil })
	mux.HandleFunc("GET /api/app/post/{id}", func(rw http.ResponseWriter, r *http.Request) {
		id, err := strconv.ParseUint(r.PathValue("id"), 10, 64)
		if _, e := w.appAccount(r); e != nil || err != nil {
			http.NotFound(rw, r)
			return
		}
		w.servePost(rw, r, id)
	})
	mux.HandleFunc("GET /api/app/avatar/{pid}", func(rw http.ResponseWriter, r *http.Request) {
		me, err := w.appAccount(r)
		pid, _ := strconv.ParseUint(r.PathValue("pid"), 10, 64)
		if err != nil || (pid != me.PID && w.store.ByPID(pid) == nil) {
			http.NotFound(rw, r)
			return
		}
		rw.Header().Set("Content-Type", "image/jpeg")
		rw.Header().Set("Cache-Control", "private, max-age=86400")
		rw.Write(w.avatarJPEG(w.store.ByPID(pid)))
	})
	mine("GET /api/app/replay/{id}", func(r *http.Request, _ *Account) (any, error) {
		id, _ := strconv.ParseUint(r.PathValue("id"), 10, 64)
		if v := w.replayOf(id, appLang(r)); v != nil {
			return v, nil
		}
		return nil, appError{404, "not found"}
	})
	mux.HandleFunc("GET /api/app/replay/{id}/{file}", func(rw http.ResponseWriter, r *http.Request) {
		if _, err := w.appAccount(r); err != nil {
			http.NotFound(rw, r)
			return
		}
		w.replayFile(rw, r)
	})
	w.saveRoutes(mux)      // (saves.go)
	w.telemetryRoutes(mux) // (telemetry.go)
	w.sendRoutes(mux)      // (send.go)
	w.modRoutes(mux, mine) // (mods.go)
}

// ---- requests and answers

type appError struct {
	code int
	text string
}

func (e appError) Error() string { return e.text }

func (w *Web) appAccount(r *http.Request) (*Account, error) {
	a, err := w.store.CheckCredential(r.Header.Get("X-Inksplash-Credential"))
	if err != nil {
		return nil, err
	}
	cp := *a
	return &cp, nil
}

func appLang(r *http.Request) string { return langInfo(r.URL.Query().Get("lang")).Code }

func appBody(r *http.Request, v any) error {
	if json.NewDecoder(io.LimitReader(r.Body, 4096)).Decode(v) != nil {
		return appError{400, "bad request"}
	}
	return nil
}

// appAnswer: JSON, compressed, with an ETag: what the launcher already has is not sent again
func appAnswer(rw http.ResponseWriter, r *http.Request, v any, err error) {
	h := rw.Header()
	h.Set("Content-Type", "application/json")
	h.Set("Cache-Control", "private, no-cache")
	h.Set("X-Content-Type-Options", "nosniff")
	if err != nil {
		code := 500
		if e, ok := err.(appError); ok {
			code = e.code
		}
		rw.WriteHeader(code)
		json.NewEncoder(rw).Encode(map[string]string{"error": err.Error()})
		return
	}
	b, err := json.Marshal(v)
	if err != nil {
		rw.WriteHeader(500)
		return
	}
	if r.Method == "GET" {
		sum := sha256.Sum256(b)
		tag := `"` + hex.EncodeToString(sum[:10]) + `"`
		h.Set("ETag", tag)
		if strings.TrimPrefix(r.Header.Get("If-None-Match"), "W/") == tag {
			rw.WriteHeader(http.StatusNotModified)
			return
		}
	}
	if len(b) > 600 && strings.Contains(r.Header.Get("Accept-Encoding"), "gzip") {
		h.Set("Content-Encoding", "gzip")
		h.Set("Vary", "Accept-Encoding")
		z := gzip.NewWriter(rw)
		z.Write(b)
		z.Close()
		return
	}
	rw.Write(b)
}

// noEmoji: a text of the site for the launcher, whose fonts have none
func noEmoji(s string) string {
	s = strings.Map(func(c rune) rune {
		if c >= 0x1f000 || (c >= 0x2600 && c < 0x27c0) || c == 0xfe0f || (c >= 0x2b00 && c < 0x2c00) {
			return -1
		}
		return c
	}, s)
	return strings.TrimSpace(s)
}

// ---- what is watched

type appFest struct {
	ID    int64     `json:"id"`
	State string    `json:"state"`
	Start time.Time `json:"start"`
	End   time.Time `json:"end"`
	Teams []string  `json:"teams"`
	Color []string  `json:"colors"`
}

func (w *Web) feedNow(me *Account, lang string) map[string]any {
	st := w.status()
	out := map[string]any{"server": map[string]any{"online": st.Online, "playing": st.Playing, "version": st.Version}, "news": w.news.last(5)}
	if f := w.sched.GetLang(time.Now(), lang).Fest; f != nil {
		a := appFest{ID: f.ID, State: f.State, Start: f.Start, End: f.End}
		for _, t := range f.Teams {
			a.Teams, a.Color = append(a.Teams, t.Name), append(a.Color, t.Color)
		}
		out["fest"] = a
	}
	if me != nil {
		f := w.friendsOf(me)
		out["friends"], out["order"], out["save"] = f, w.appOrder(me), w.saves.rev(me.PID)
		out["mods"] = w.modFeed(me)
	}
	return out
}

func (w *Web) appFeed(r *http.Request, me *Account) (any, error) {
	wait, lang := r.URL.Query().Get("wait"), appLang(r)
	ctx, stop := context.WithTimeout(r.Context(), 50*time.Second)
	defer stop()
	for {
		v := w.feedNow(me, lang)
		b, _ := json.Marshal(v)
		sum := sha256.Sum256(b)
		v["hash"] = hex.EncodeToString(sum[:8])
		if wait == "" || v["hash"] != wait {
			return v, nil
		}
		select {
		case <-ctx.Done():
			return v, nil
		case <-time.After(3 * time.Second):
		}
	}
}

// ---- names

// appNames: names.json for one language, with the names of the pictures ("images", tools/names.py) and without the prices
func (w *Web) appNames(lang string) any {
	w.sched.NamesFor(lang) // (re-reads the file when it changed)
	w.sched.mu.Lock()
	defer w.sched.mu.Unlock()
	return map[string]any{"names": w.sched.namesFor(lang), "images": w.sched.names.Images}
}

// ---- friends

func (w *Web) appFriendOp(r *http.Request, me *Account) (any, error) {
	var q struct {
		Code string
		PID  uint64
	}
	if err := appBody(r, &q); err != nil {
		return nil, err
	}
	res, other, err := w.friendRequest(me, r.PathValue("op"), q.Code, q.PID)
	text := noEmoji(friendResultText(appLang(r), res, other, err))
	if err != nil {
		return nil, appError{409, text}
	}
	return map[string]any{"result": res, "text": text, "friends": w.friendsOf(me)}, nil
}

// ---- profile

type appGear struct {
	Kind      int      `json:"kind"`
	ID        uint32   `json:"id"`
	Abilities []uint32 `json:"ab"` // main, subs (255: still locked)
	Price     int      `json:"price,omitempty"`
}

type appPost struct {
	ID   uint64    `json:"id"`
	PID  uint64    `json:"pid"`
	Name string    `json:"name"`
	At   time.Time `json:"at"`
}

func appPosts(in []postView) []appPost {
	out := []appPost{}
	for _, p := range in {
		out = append(out, appPost{p.ID, p.Owner, p.Author, p.Created})
	}
	return out
}

func (w *Web) appOrder(me *Account) any {
	if w.app == nil {
		return nil
	}
	o, ok := w.app.orders.Get(me.PID)
	if !ok {
		return nil
	}
	from := ""
	if a := w.store.ByPID(o.From); a != nil {
		from = a.Name
	}
	return map[string]any{"kind": o.Kind, "id": o.ID, "skill": o.Skill, "price": o.Price, "from": o.From, "from_name": from, "at": o.At}
}

func (w *Web) appPlayer(r *http.Request, me *Account) *Account {
	pid, _ := strconv.ParseUint(r.PathValue("pid"), 10, 64)
	if pid == 0 {
		pid = me.PID
	}
	return w.profileAccount(me, pid)
}

func (w *Web) appProfile(r *http.Request, me *Account) (any, error) {
	a := w.appPlayer(r, me)
	if a == nil {
		return nil, appError{404, "not found"}
	}
	isMe := a.PID == me.PID
	friend, pending := w.between(me, a)
	gear := []appGear{}
	w.eachBattle(a.PID, 1, func(v *VSResult, _ string, _ *replayUpload) {
		prices := w.sched.Names().Prices
		for i, g := range v.Me.Gear {
			x := appGear{Kind: i, ID: g.ID, Abilities: g.Abilities}
			if len(g.Abilities) > 0 && g.Abilities[0] != 255 {
				x.Price = prices[fmt.Sprint(i)][fmt.Sprint(g.ID)]
			}
			gear = append(gear, x)
		}
	})
	posts := []postView{}
	for _, p := range w.postViews(60) {
		if p.Owner == a.PID {
			posts = append(posts, p)
		}
	}
	out := map[string]any{"player": w.view(a, isMe), "friends": len(w.graph.Friends(a.PID)), "me": isMe, "friend": friend, "pending": pending,
		"gear": gear, "posts": appPosts(posts), "order": w.appOrder(me)}
	if isMe {
		out["own_name"], out["discord_name"], out["name_max"] = a.OwnName, a.DiscordName, nameUnits
	}
	return out, nil
}

// a player of a battle: name, account here (0: none), weapon, splats, assists, deaths, specials, inked
func (w *Web) appBattlePlayer(p vsPlayer) []any {
	pid := uint64(0)
	if p.Account != 0 {
		if a := w.store.ByNSA(fmt.Sprintf("%016x", p.Account)); a != nil {
			pid = a.PID
		}
	}
	return []any{p.Name, pid, p.Weapon, p.Kills, p.Assists, p.Deaths, p.Special, p.Inked}
}

type appBattle struct {
	At     time.Time `json:"at"`
	Kind   string    `json:"kind"` // mode.regular, mode.ranked...
	Rule   string    `json:"rule,omitempty"`
	Stage  int64     `json:"stage"`
	Win    bool      `json:"win"`
	Turf   bool      `json:"turf,omitempty"` // (the scores are tenths of a percent)
	Score  [2]uint32 `json:"score"`
	Replay uint64    `json:"replay,omitempty"`
	Team   [][]any   `json:"team"` // the player first
	Other  [][]any   `json:"other"`
	Gear   []appGear `json:"gear"`
}

type appShift struct {
	At      time.Time   `json:"at"`
	Stage   int64       `json:"stage"`
	Weapons []uint32    `json:"weapons"`
	Special uint32      `json:"special"`
	Golden  uint32      `json:"golden"`
	Power   uint32      `json:"power"`
	Waves   int         `json:"waves"`
	Grade   uint32      `json:"grade"`
	Points  uint32      `json:"points"`
	Change  int32       `json:"change"`
	Score   uint32      `json:"score"`
	Pay     uint32      `json:"pay"`
	Kills   [][2]uint32 `json:"kills"` // (boss, count)
	Team    []string    `json:"team"`
	Replay  uint64      `json:"replay,omitempty"`
}

func (w *Web) appBattles(r *http.Request, me *Account) (any, error) {
	a := w.appPlayer(r, me)
	if a == nil {
		return nil, appError{404, "not found"}
	}
	battles, shifts := []appBattle{}, []appShift{}
	w.eachBattle(a.PID, 150, func(v *VSResult, kind string, replay *replayUpload) {
		b := appBattle{At: v.Start, Kind: kind, Rule: ruleCodes[v.Rule], Stage: v.Stage, Win: v.Win, Turf: v.Rule == 0,
			Score: [2]uint32{v.MyScore, v.TheirScore}, Team: [][]any{w.appBattlePlayer(v.Me)}, Other: [][]any{}, Gear: []appGear{}}
		if replay != nil {
			b.Replay = replay.ID
		}
		for _, p := range v.Team {
			b.Team = append(b.Team, w.appBattlePlayer(p))
		}
		for _, p := range v.Opponents {
			b.Other = append(b.Other, w.appBattlePlayer(p))
		}
		for i, g := range v.Me.Gear {
			b.Gear = append(b.Gear, appGear{Kind: i, ID: g.ID, Abilities: g.Abilities})
		}
		battles = append(battles, b)
	})
	w.eachShift(a.PID, 30, func(c *CoopResult) {
		s := appShift{At: c.PlayedAt, Stage: c.Stage, Weapons: c.Me.Weapons, Special: c.Me.Special, Golden: c.Me.GoldenEggs, Power: c.Me.PowerEggs,
			Waves: len(c.Waves), Grade: c.Grade, Points: c.GradePoints, Change: c.GradeChange, Score: c.Score, Pay: c.PayGrade, Kills: [][2]uint32{}, Team: []string{}}
		for _, b := range coopBosses {
			if k := c.Me.Kills[b]; k > 0 {
				s.Kills = append(s.Kills, [2]uint32{uint32(b), k})
			}
		}
		for _, t := range w.coopTeam(a.PID, c) {
			s.Team = append(s.Team, t.Name)
		}
		s.Replay = w.coopReplayOf(a.PID, c)
		shifts = append(shifts, s)
	})
	return map[string]any{"battles": battles, "coop": shifts}, nil
}

func (w *Web) appCross(me *Account) any {
	c := w.store.controls(me.PID)
	mode, last := me.Cross, "pad"
	if mode == "" {
		mode = "auto"
	}
	if c.kbm {
		last = "kbm"
	}
	return map[string]any{"mode": mode, "last": last, "on": c.cross}
}

// ---- rankings

func (w *Web) appRankings() any {
	type entry struct {
		Pos     int    `json:"pos"`
		PID     uint64 `json:"pid,omitempty"`
		Name    string `json:"name"`
		Value   uint64 `json:"value"`
		Battles int    `json:"battles"`
		Avatar  string `json:"avatar_url,omitempty"`
	}
	type period struct {
		Key     string  `json:"key"`
		Entries []entry `json:"entries"`
	}
	type board struct {
		Key     string   `json:"key"`
		Unit    string   `json:"unit"`
		Periods []period `json:"periods"`
	}
	type team struct {
		Pos     int      `json:"pos"`
		Point   uint32   `json:"point"`
		Members []string `json:"members"`
	}
	type league struct {
		ID      string    `json:"id"`
		Updated time.Time `json:"updated"`
		Teams   []team    `json:"teams"`
	}
	d := w.rankingsNow()
	boards, leagues := []board{}, []league{}
	for _, b := range d.Boards {
		x := board{Key: b.Key, Unit: b.Unit}
		for _, p := range b.Periods {
			y := period{Key: p.Key, Entries: []entry{}}
			for _, e := range p.Entries {
				y.Entries = append(y.Entries, entry{Pos: e.Pos, PID: e.PID, Name: e.Name, Value: e.Value, Battles: e.Battles, Avatar: e.Avatar})
			}
			x.Periods = append(x.Periods, y)
		}
		boards = append(boards, x)
	}
	for _, l := range d.League {
		x := league{ID: l.ID, Updated: l.Updated, Teams: []team{}}
		for _, t := range l.Teams {
			x.Teams = append(x.Teams, team{t.Pos, t.Point, t.Members})
		}
		leagues = append(leagues, x)
	}
	return map[string]any{"boards": boards, "league": leagues}
}

// ---- the news shown in the launcher's notifications: <data>/news.json, written by the bot's announcements (internal.go)

type newsItem struct {
	ID    int64     `json:"id"`
	At    time.Time `json:"at"`
	Title string    `json:"title"`
	Text  string    `json:"text"`
}

type newsStore struct {
	path string
}

func (s *newsStore) all() []newsItem {
	out := []newsItem{}
	if s != nil {
		if b, err := os.ReadFile(s.path); err == nil {
			json.Unmarshal(b, &out)
		}
	}
	return out
}

func (s *newsStore) last(n int) []newsItem {
	v := s.all()
	return v[max(0, len(v)-n):]
}

func (s *newsStore) add(title, text string) (newsItem, error) {
	v := s.all()
	it := newsItem{ID: time.Now().UnixMilli(), At: time.Now().UTC(), Title: title, Text: text}
	v = append(v, it)
	v = v[max(0, len(v)-50):]
	b, _ := json.MarshalIndent(v, "", " ")
	if err := os.WriteFile(s.path+".tmp", b, 0o600); err != nil {
		return it, err
	}
	return it, os.Rename(s.path+".tmp", s.path)
}

func (w *Web) openApp(data string) {
	w.news = &newsStore{path: filepath.Join(data, "news.json")}
	w.saves = &saveStore{dir: filepath.Join(data, "saves")}
	w.guard = openGuard(data)
	w.telemetry = &telemetryStore{dir: filepath.Join(data, "telemetry")}
	w.chat = openChat(w, data)
	w.towns = openTowns(w)
	w.mods = openMods(filepath.Join(data, "mods"))
}
