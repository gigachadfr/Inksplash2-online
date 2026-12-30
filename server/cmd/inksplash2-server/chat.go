package main

// The text chat drawn over the game (runtime/hle_chat.cpp). One WebSocket per running game:
//
//	GET /api/chat    Authorization: Bearer <game token>
//
// Everyone who is not in a match shares one conversation; the players of a match (both teams together, or a Salmon Run
// shift) have their own while it lasts. The server chooses, from the matchmaking sessions. Messages are kept in memory
// only (the last ones, for those who come later) and never logged; what a player set up (favourite GIFs, muted players) and
// the players the administrators silenced are in <data>/chat.json.
//
// JSON, one object per message, "t" = what it is.
// From the game:
//
//	say   {"text","gif":{"url","w","h","slug","title"}}, one or both
//	state {"battle":bool}                 the game's own word on being in a battle: for sessions the server cannot tell
//	fav   {"gif":{..},"on":bool}          favourite GIFs, kept with the account
//	mute  {"pid","on":bool}               this player's messages are not sent to me any more
//	del   {"id"}, silence {"pid","min"}   administrators; min 0: may write again, -1: for good
//
// To the game:
//
//	hello {"me","admin","max","klipy","cid","favs":[..],"muted":[{"pid","name"}]}
//	room  {"match":bool,"n","log":[msg..]}   another conversation: forget what was shown
//	n     {"n"}                              how many are in it
//	msg   {"id","pid","name","at","text","gif"}
//	del   {"id"}
//	no    {"why":"slow"|"silenced"|"bad"}    the last message was refused
//
// GIFs: the games search and load them from KLIPY themselves, as its rules ask (docs.klipy.com: no proxy, no copies). The
// server gives its key to signed-in players only, and lets nothing but addresses of these media hosts, and of the GIFs people paste (Discord, Giphy, Tenor), through.

import (
	"encoding/hex"
	"encoding/json"
	"fmt"
	"log"
	"net/http"
	"net/url"
	"os"
	"path/filepath"
	"regexp"
	"slices"
	"strings"
	"sync"
	"time"
	"unicode"
	"unicode/utf8"

	"github.com/gorilla/websocket"
)

const (
	chatPath    = "/api/chat"
	chatKeep    = 100 // messages kept per conversation
	chatLongest = 200 // characters of a message
	chatFavs    = 200 // favourite GIFs per player
	chatMutes   = 200
)

// (media.tenor.com: Discord's favourites from before it moved to KLIPY)
var chatHosts = []string{"static.klipy.com", "static1.klipy.com", "static2.klipy.com", "media.tenor.com", "media1.tenor.com", "c.tenor.com"}

// The GIFs people paste from elsewhere: a Discord attachment (its address without the signature, see chatsign.go) and a Giphy one, in the
// size made for a chat. Games of the first version do not know them (chatConn.first).
var chatOthers = map[string]*regexp.Regexp{
	"cdn.discordapp.com": regexp.MustCompile(`^/attachments/\d{15,22}/\d{15,22}/[A-Za-z0-9._%()~-]+\.(?i:gif)$`),
	"media.giphy.com":    regexp.MustCompile(`^/media/[A-Za-z0-9]{5,40}/200\.gif$`),
}

type chatGIF struct {
	URL   string `json:"url"`
	W     int    `json:"w,omitempty"`
	H     int    `json:"h,omitempty"`
	Slug  string `json:"slug,omitempty"`
	Title string `json:"title,omitempty"`
}

type chatMsg struct {
	T    string   `json:"t,omitempty"`
	ID   int64    `json:"id"`
	PID  uint64   `json:"pid"`
	Name string   `json:"name"`
	At   int64    `json:"at"`
	Text string   `json:"text,omitempty"`
	GIF  *chatGIF `json:"gif,omitempty"`
}

type chatPlayer struct { // (chat.json)
	Favs     []chatGIF `json:"favs,omitempty"`
	Muted    []uint64  `json:"muted,omitempty"`
	Silenced time.Time `json:"silenced,omitzero"` // until
}

type chatConn struct {
	pid    uint64
	ws     *websocket.Conn
	out    chan []byte
	gone   chan struct{}
	once   sync.Once
	battle bool
	first  bool   // a game from before chatOthers: it gets their address as text
	room   uint32 // the match's session, 0: everyone's
	n      int    // the number of people it was told
	came   time.Time
}

func (c *chatConn) leave() { c.once.Do(func() { close(c.gone) }) }

type chatHub struct {
	w       *Web
	path    string
	klipy   string
	mu      sync.Mutex
	conns   map[*chatConn]bool
	logs    map[uint32][]chatMsg
	next    int64
	said    map[uint64][]time.Time
	players map[uint64]*chatPlayer
	running bool
	sign    chatSigner
}

func openChat(w *Web, data string) *chatHub {
	h := &chatHub{w: w, path: filepath.Join(data, "chat.json"), klipy: strings.TrimSpace(os.Getenv("INKSPLASH_KLIPY_KEY")),
		conns: map[*chatConn]bool{}, logs: map[uint32][]chatMsg{}, said: map[uint64][]time.Time{}, players: map[uint64]*chatPlayer{},
		next: time.Now().UnixMilli()} // (ids never used again after a restart)
	if b, err := os.ReadFile(h.path); err == nil {
		if err := json.Unmarshal(b, &h.players); err != nil {
			log.Printf("[chat] %s: %v", h.path, err)
			h.players = map[uint64]*chatPlayer{}
		}
	}
	if h.klipy == "" {
		log.Printf("[chat] no GIF search (set INKSPLASH_KLIPY_KEY)")
	}
	return h
}

func (h *chatHub) saveLocked() {
	b, _ := json.Marshal(h.players)
	if err := os.WriteFile(h.path+".tmp", b, 0o600); err == nil {
		os.Rename(h.path+".tmp", h.path)
	}
}

func (h *chatHub) playerLocked(pid uint64) *chatPlayer {
	p := h.players[pid]
	if p == nil {
		p = &chatPlayer{}
		h.players[pid] = p
	}
	return p
}

// inMatches: the session of each player who is in a match, and of those whose session does not tell (private battles, League:
// the game itself says when its battle is on). The others are known to be in a lobby.
func (w *Web) inMatches() (on, maybe map[uint64]uint32) {
	on, maybe = map[uint64]uint32{}, map[uint64]uint32{}
	if w.app == nil {
		return
	}
	shift := map[uint64]bool{} // (Salmon Run: only the players' presence tells the shift from the lobby)
	w.friends.mu.Lock()
	for pid, p := range w.friends.m {
		shift[pid] = p.app["InGame"] == "1"
	}
	w.friends.mu.Unlock()
	w.app.mm.mu.Lock()
	defer w.app.mm.mu.Unlock()
	for id, s := range w.app.mm.sessions {
		var m map[uint64]uint32
		switch {
		case s.festVersus() || s.inBattle() || (s.GameMode == coopMode && slices.ContainsFunc(s.Participants, func(p uint64) bool { return shift[p] })):
			m = on
		case s.GameMode == coopMode || (s.GameMode == 0 && s.ordinary()) || s.GameMode == 2 || s.GameMode == 3: // (2, 3: a Splatfest team being gathered)
			continue
		default:
			m = maybe
		}
		for _, p := range s.Participants {
			m[p] = max(m[p], id)
		}
	}
	return
}

// sessionsOf: what a player is in, for the log.
func (w *Web) sessionsOf(pid uint64) string {
	if w.app == nil {
		return "none"
	}
	w.app.mm.mu.Lock()
	defer w.app.mm.mu.Unlock()
	var l []string
	for id, s := range w.app.mm.sessions {
		if slices.Contains(s.Participants, pid) {
			l = append(l, fmt.Sprintf("%d (mode %d, attribs %v, %d players)", id, s.GameMode, s.Attribs, len(s.Participants)))
		}
	}
	return strings.Join(append(l, "end"), ", ")
}

// syncLocked puts everyone in the conversation they belong to now.
func (h *chatHub) syncLocked() {
	on, maybe := h.w.inMatches()
	people := map[uint32]map[uint64]bool{0: {}}
	for c := range h.conns {
		room := on[c.pid]
		if room == 0 && c.battle {
			room = maybe[c.pid]
		}
		if people[room] == nil {
			people[room] = map[uint64]bool{}
		}
		people[room][c.pid] = true
		if room != c.room {
			c.room, c.n = room, -1
		}
	}
	for id := range h.logs {
		if people[id] == nil {
			delete(h.logs, id)
		}
	}
	for c := range h.conns {
		n := len(people[c.room])
		if c.n == -1 {
			muted := h.mutedLocked(c.pid)
			all := []chatMsg{}
			for _, m := range h.logs[c.room] {
				if !slices.Contains(muted, m.PID) {
					all = append(all, c.forGame(m))
				}
			}
			h.sendLocked(c, map[string]any{"t": "room", "match": c.room != 0, "n": n, "log": all})
		} else if n != c.n {
			h.sendLocked(c, map[string]any{"t": "n", "n": n})
		}
		c.n = n
	}
}

func (h *chatHub) mutedLocked(pid uint64) []uint64 {
	if p := h.players[pid]; p != nil {
		return p.Muted
	}
	return nil
}

func (h *chatHub) sendLocked(c *chatConn, v any) {
	b, _ := json.Marshal(v)
	select {
	case c.out <- b:
	default:
		c.leave() // (it does not read any more)
	}
}

// watch: matches begin and end without a word from the chat. Runs while somebody is there.
func (h *chatHub) watch() {
	for {
		time.Sleep(time.Second)
		h.mu.Lock()
		if len(h.conns) == 0 {
			h.running = false
			h.mu.Unlock()
			return
		}
		h.syncLocked()
		h.mu.Unlock()
	}
}

// chatText: one line, without what could upset the others' screen (control and direction characters, piles of accents)
func chatText(s string) string {
	if !utf8.ValidString(s) {
		return ""
	}
	var b strings.Builder
	n, marks, space := 0, 0, true
	for _, r := range s {
		if unicode.IsSpace(r) {
			if !space {
				b.WriteByte(' ')
				n++
			}
			space, marks = true, 0
			continue
		}
		if unicode.IsControl(r) || (unicode.Is(unicode.Cf, r) && r != 0x200d) || unicode.Is(unicode.Co, r) || r == utf8.RuneError {
			continue
		}
		if unicode.Is(unicode.M, r) {
			if marks++; marks > 2 {
				continue
			}
		} else {
			marks = 0
		}
		space = false
		b.WriteRune(r)
		if n++; n >= chatLongest {
			break
		}
	}
	return strings.TrimSpace(b.String())
}

func (g *chatGIF) ok() bool {
	if g == nil || len(g.URL) > 500 || g.W < 0 || g.H < 0 || g.W > 4096 || g.H > 4096 || len(g.Slug) > 200 {
		return false
	}
	u, err := url.Parse(g.URL)
	if err != nil || u.Scheme != "https" || u.User != nil || u.RawQuery != "" || u.ForceQuery || u.Fragment != "" || !strings.HasSuffix(strings.ToLower(u.Path), ".gif") {
		return false
	}
	if re := chatOthers[u.Host]; !slices.Contains(chatHosts, u.Host) && (re == nil || !re.MatchString(u.EscapedPath())) {
		return false
	}
	for _, c := range g.URL + g.Slug { // (what the games put in a request)
		if c <= ' ' || c >= 0x7f || c == '"' || c == '\\' {
			return false
		}
	}
	g.Title = chatText(g.Title)
	return true
}

// forGame: a message as this game can show it
func (c *chatConn) forGame(m chatMsg) chatMsg {
	if c.first && m.GIF != nil {
		if u, err := url.Parse(m.GIF.URL); err == nil && chatOthers[u.Host] != nil {
			m.Text, m.GIF = strings.TrimSpace(m.Text+" "+m.GIF.URL), nil
		}
	}
	return m
}

type chatIn struct {
	T      string
	Text   string
	GIF    *chatGIF
	Battle bool
	On     bool
	PID    uint64
	ID     int64
	Min    int
}

// slowLocked: at most 5 messages in 8 s, and 2 GIFs
func (h *chatHub) slowLocked(pid uint64, gif bool) bool {
	now := time.Now()
	s := slices.DeleteFunc(h.said[pid], func(t time.Time) bool { return now.Sub(t) > 8*time.Second })
	cost := 1
	if gif {
		cost = 2
	}
	if len(s)+cost > 5 {
		h.said[pid] = s
		return true
	}
	for range cost {
		s = append(s, now)
	}
	h.said[pid] = s
	return false
}

func (h *chatHub) handle(c *chatConn, m chatIn, admin bool) {
	h.mu.Lock()
	defer h.mu.Unlock()
	no := func(why string) { h.sendLocked(c, map[string]string{"t": "no", "why": why}) }
	switch m.T {
	case "state":
		c.battle = m.Battle
		h.syncLocked()
		if on, maybe := h.w.inMatches(); c.battle && on[c.pid] == 0 && maybe[c.pid] != 0 { // (the title screen's picture is a battle too)
			log.Printf("[chat] pid %d says a battle is on (room %d), in: %s", c.pid, c.room, h.w.sessionsOf(c.pid))
		}
	case "say":
		x := chatMsg{T: "msg", PID: c.pid, At: time.Now().Unix()}
		if m.GIF != nil {
			if !m.GIF.ok() {
				no("bad")
				return
			}
			x.GIF = m.GIF
		}
		if x.Text = chatText(m.Text); x.Text == "" && x.GIF == nil {
			return
		}
		if p := h.players[c.pid]; p != nil && time.Now().Before(p.Silenced) {
			no("silenced")
			return
		}
		if h.slowLocked(c.pid, x.GIF != nil) {
			no("slow")
			return
		}
		a := h.w.store.ByPID(c.pid)
		if a == nil {
			return
		}
		x.Name = a.Name
		h.next++
		x.ID = h.next
		h.syncLocked()
		for o := range h.conns {
			if o.room == c.room && !slices.Contains(h.mutedLocked(o.pid), c.pid) {
				h.sendLocked(o, o.forGame(x))
			}
		}
		x.T = ""
		l := append(h.logs[c.room], x)
		h.logs[c.room] = l[max(0, len(l)-chatKeep):]
	case "fav":
		if !m.GIF.ok() {
			no("bad")
			return
		}
		p := h.playerLocked(c.pid)
		p.Favs = slices.DeleteFunc(p.Favs, func(g chatGIF) bool { return g.URL == m.GIF.URL })
		if m.On {
			p.Favs = append([]chatGIF{*m.GIF}, p.Favs...)
			p.Favs = p.Favs[:min(len(p.Favs), chatFavs)]
		}
		h.saveLocked()
	case "mute":
		if m.PID == 0 || m.PID == c.pid {
			return
		}
		p := h.playerLocked(c.pid)
		p.Muted = slices.DeleteFunc(p.Muted, func(q uint64) bool { return q == m.PID })
		if m.On && len(p.Muted) < chatMutes && h.w.store.ByPID(m.PID) != nil {
			p.Muted = append(p.Muted, m.PID)
		}
		h.saveLocked()
		c.n = -1 // (the conversation again, with or without their messages)
		h.syncLocked()
	case "del":
		if !admin {
			return
		}
		for room, l := range h.logs {
			h.logs[room] = slices.DeleteFunc(l, func(x chatMsg) bool { return x.ID == m.ID })
		}
		for o := range h.conns {
			h.sendLocked(o, map[string]any{"t": "del", "id": m.ID})
		}
	case "silence":
		if !admin || h.w.store.ByPID(m.PID) == nil {
			return
		}
		p := h.playerLocked(m.PID)
		switch {
		case m.Min < 0:
			p.Silenced = time.Now().AddDate(100, 0, 0)
		case m.Min == 0:
			p.Silenced = time.Time{}
		default:
			p.Silenced = time.Now().Add(time.Duration(min(m.Min, 60*24*365)) * time.Minute)
		}
		h.saveLocked()
		log.Printf("[chat] pid %d silenced by pid %d (%d min)", m.PID, c.pid, m.Min)
	}
}

// chatCID: what KLIPY knows a player by (it asks for one id per user): says nothing about the account
func (h *chatHub) cid(a *Account) string {
	return hex.EncodeToString(h.w.store.Derive("klipy:" + a.NSAID)[:12])
}

func (h *chatHub) serve(rw http.ResponseWriter, r *http.Request) {
	me := h.w.gameAccount(rw, r)
	if me == nil {
		return
	}
	pid, admin := me.PID, h.w.isAdmin(me)
	up := websocket.Upgrader{HandshakeTimeout: 20 * time.Second, CheckOrigin: func(r *http.Request) bool { return r.Header.Get("Origin") == "" }} // (no browser)
	ws, err := up.Upgrade(rw, r, nil)
	if err != nil {
		return
	}
	defer ws.Close()
	c := &chatConn{pid: pid, ws: ws, out: make(chan []byte, 64), gone: make(chan struct{}), n: -1, came: time.Now(),
		first: r.Header.Get("X-Inksplash-Chat") == ""}
	defer c.leave()

	h.mu.Lock()
	var old *chatConn
	n := 0
	for o := range h.conns { // (a game that lost its connection comes back before the server knows)
		if o.pid == pid {
			if n++; old == nil || o.came.Before(old.came) {
				old = o
			}
		}
	}
	if n >= 3 {
		old.leave()
	}
	hello := map[string]any{"t": "hello", "me": pid, "admin": admin, "max": chatLongest, "klipy": h.klipy, "cid": h.cid(me)}
	favs, muted := []chatGIF{}, []map[string]any{}
	if p := h.players[pid]; p != nil {
		favs = append(favs, p.Favs...)
		for _, q := range p.Muted {
			if a := h.w.store.ByPID(q); a != nil {
				muted = append(muted, map[string]any{"pid": q, "name": a.Name})
			}
		}
	}
	hello["favs"], hello["muted"] = favs, muted
	h.sendLocked(c, hello)
	h.conns[c] = true
	h.syncLocked()
	if !h.running {
		h.running = true
		go h.watch()
	}
	h.mu.Unlock()
	defer func() {
		h.mu.Lock()
		delete(h.conns, c)
		h.syncLocked()
		h.mu.Unlock()
	}()

	go func() { // writing
		defer ws.Close()
		beat := time.NewTicker(25 * time.Second) // (Cloudflare closes what is silent for 100 s)
		defer beat.Stop()
		for {
			var err error
			select {
			case b := <-c.out:
				ws.SetWriteDeadline(time.Now().Add(15 * time.Second))
				err = ws.WriteMessage(websocket.TextMessage, b)
			case <-beat.C:
				err = ws.WriteControl(websocket.PingMessage, nil, time.Now().Add(15*time.Second))
			case <-c.gone:
				return
			}
			if err != nil {
				return
			}
		}
	}()
	ws.SetReadLimit(4096)
	alive := func() { ws.SetReadDeadline(time.Now().Add(70 * time.Second)) }
	alive()
	ws.SetPongHandler(func(string) error { alive(); return nil })
	for {
		t, b, err := ws.ReadMessage()
		if err != nil {
			return
		}
		alive()
		var m chatIn
		if t != websocket.TextMessage || json.Unmarshal(b, &m) != nil {
			return
		}
		h.handle(c, m, admin)
	}
}
