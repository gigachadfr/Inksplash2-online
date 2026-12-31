package main

import (
	"encoding/json"
	"fmt"
	"net/http"
	"net/http/httptest"
	"path/filepath"
	"slices"
	"strings"
	"testing"
	"time"

	"github.com/gorilla/websocket"
)

type chatOut struct {
	T, Why, Text, Name, Klipy, Cid string
	Me, PID                        uint64
	Admin, Match                   bool
	N                              int
	ID                             int64
	GIF                            *chatGIF
	Log                            []chatOut
	Favs                           []chatGIF
	Muted                          []struct {
		PID  uint64
		Name string
	}
}

type chatClient struct {
	t  *testing.T
	ws *websocket.Conn
}

func (c *chatClient) send(v string, a ...any) {
	c.t.Helper()
	if err := c.ws.WriteMessage(websocket.TextMessage, fmt.Appendf(nil, v, a...)); err != nil {
		c.t.Fatal(err)
	}
}

// want: the next message of this kind (others, but for "msg", are skipped)
func (c *chatClient) want(kind string) chatOut {
	c.t.Helper()
	for {
		c.ws.SetReadDeadline(time.Now().Add(5 * time.Second))
		_, b, err := c.ws.ReadMessage()
		if err != nil {
			c.t.Fatalf("waiting for %s: %v", kind, err)
		}
		var o chatOut
		if err := json.Unmarshal(b, &o); err != nil {
			c.t.Fatal(err)
		}
		if o.T == kind {
			return o
		}
		if o.T == "msg" {
			c.t.Fatalf("waiting for %s, got a message: %s", kind, b)
		}
	}
}

func TestChat(t *testing.T) {
	t.Setenv("INKSPLASH_KLIPY_KEY", "k-test")
	t.Setenv("INKSPLASH_ADMINS", "3")
	dir := t.TempDir()
	st, err := OpenStore(dir)
	if err != nil {
		t.Fatal(err)
	}
	w := newWeb(st, "", "")
	w.app = &App{store: st}
	w.app.mm.sessions = map[uint32]*Session{}
	w.chat = openChat(w, dir)
	srv := httptest.NewServer(http.HandlerFunc(w.chat.serve))
	defer srv.Close()
	var acc []*Account
	for i, n := range []string{"Ana", "Bob", "Chloé", "Dan"} {
		a, err := st.Ensure(fmt.Sprint(i+1), n, "")
		if err != nil {
			t.Fatal(err)
		}
		acc = append(acc, a)
	}
	dial := func(tok string) (*websocket.Conn, error) {
		c, _, err := websocket.DefaultDialer.Dial("ws"+strings.TrimPrefix(srv.URL, "http"), http.Header{"Authorization": {"Bearer " + tok}})
		return c, err
	}
	if _, err := dial("isk1.x.y"); err == nil {
		t.Fatal("a wrong token was taken")
	}
	join := func(i int) (*chatClient, chatOut) {
		ws, err := dial(st.IssueToken(acc[i], time.Hour))
		if err != nil {
			t.Fatal(err)
		}
		t.Cleanup(func() { ws.Close() })
		c := &chatClient{t, ws}
		return c, c.want("hello")
	}
	a, h := join(0)
	if h.Me != acc[0].PID || h.Admin || h.Klipy != "k-test" || len(h.Cid) != 24 || strings.Contains(h.Cid, acc[0].NSAID) {
		t.Fatalf("hello: %+v", h)
	}
	if r := a.want("room"); r.Match || r.N != 1 || len(r.Log) != 0 {
		t.Fatalf("first room: %+v", r)
	}
	b, _ := join(1)
	b.want("room")
	if n := a.want("n"); n.N != 2 {
		t.Fatalf("people: %+v", n)
	}
	a.send(`{"t":"say","text":"  salut\n\u0007 à \u202e tous  "}`)
	for _, c := range []*chatClient{a, b} {
		if m := c.want("msg"); m.Text != "salut à tous" || m.Name != "Ana" || m.PID != acc[0].PID {
			t.Fatalf("message: %+v", m)
		}
	}
	c, h := join(2) // (comes later: gets what was said; an administrator)
	if r := c.want("room"); !h.Admin || r.N != 3 || len(r.Log) != 1 || r.Log[0].Text != "salut à tous" {
		t.Fatalf("history: %+v %+v", h, r)
	}

	// a match: both players leave the general chat, the third one does not
	s := &Session{ID: 7, GameMode: 0, Attribs: []uint32{0, 0, 0, 0, 0, 0}, Participants: []uint64{acc[0].PID, acc[1].PID}}
	set := func(f func()) { w.app.mm.mu.Lock(); f(); w.app.mm.mu.Unlock() }
	set(func() { w.app.mm.sessions[7] = s })
	b.send(`{"t":"say","text":"lobby"}`)
	for _, x := range []*chatClient{a, b, c} {
		if m := x.want("msg"); m.Text != "lobby" {
			t.Fatalf("lobby: %+v", m)
		}
	}
	set(func() { s.Attribs[campAttrib] = 1 })
	for _, x := range []*chatClient{a, b} { // (watch sees it by itself)
		if r := x.want("room"); !r.Match || r.N != 2 || len(r.Log) != 0 {
			t.Fatalf("match room: %+v", r)
		}
	}
	a.send(`{"t":"say","text":"gg"}`)
	if m := b.want("msg"); m.Text != "gg" {
		t.Fatalf("match: %+v", m)
	}
	a.want("msg")
	c.send(`{"t":"say","text":"all"}`)
	if m := c.want("msg"); m.Text != "all" { // ("gg" would have come before)
		t.Fatalf("general: %+v", m)
	}
	set(func() { s.Attribs[campAttrib] = 0 })
	if r := a.want("room"); r.Match || len(r.Log) != 3 || r.Log[2].Text != "all" {
		t.Fatalf("after the match: %+v", r)
	}
	b.want("room")

	// a Salmon Run shift: the match's room while it runs (its session closes to others), the general chat before it and while waiting for the
	// next one ("Again!": a new open session, the players' presence and their games still say a shift is on)
	set(func() { s.GameMode, s.Open = coopMode, true })
	w.friends.mu.Lock()
	for _, x := range acc[:2] {
		w.friends.m[x.PID] = &gamePresence{app: map[string]string{"InGame": "1"}}
	}
	w.friends.mu.Unlock()
	a.send(`{"t":"state","battle":true}`)
	b.send(`{"t":"say","text":"before"}`)
	for _, x := range []*chatClient{a, b, c} {
		if m := x.want("msg"); m.Text != "before" {
			t.Fatalf("before the shift: %+v", m)
		}
	}
	set(func() { s.Open = false })
	for _, x := range []*chatClient{a, b} {
		if r := x.want("room"); !r.Match || r.N != 2 {
			t.Fatalf("shift: %+v", r)
		}
	}
	set(func() {
		w.app.mm.sessions[8] = &Session{ID: 8, GameMode: coopMode, Open: true, Participants: s.Participants}
		delete(w.app.mm.sessions, 7)
	})
	for _, x := range []*chatClient{a, b} {
		if r := x.want("room"); r.Match {
			t.Fatalf("after the shift: %+v", r)
		}
	}
	a.send(`{"t":"state","battle":false}`)
	set(func() { s.GameMode, s.Open = 0, false; delete(w.app.mm.sessions, 8); w.app.mm.sessions[7] = s })

	// a kind of session the server cannot tell: the game says when its battle is on
	set(func() { s.Attribs = []uint32{0} })
	a.send(`{"t":"state","battle":true}`)
	if r := a.want("room"); !r.Match || r.N != 1 {
		t.Fatalf("battle by the game: %+v", r)
	}
	a.send(`{"t":"state","battle":false}`)
	a.want("room")
	set(func() { delete(w.app.mm.sessions, 7) })
	a.send(`{"t":"state","battle":true}`) // (alone, offline: the general chat)
	a.send(`{"t":"say","text":"solo"}`)
	for _, x := range []*chatClient{a, b, c} {
		if m := x.want("msg"); m.Text != "solo" {
			t.Fatalf("offline: %+v", m)
		}
	}

	// GIFs: KLIPY's and Tenor's media only
	gif := `{"url":"https://static.klipy.com/ii/a/b.gif","w":200,"h":150,"slug":"cat-1","title":"Cat"}`
	b.send(`{"t":"say","gif":%s}`, gif)
	if m := c.want("msg"); m.GIF == nil || m.GIF.Slug != "cat-1" || m.Text != "" {
		t.Fatalf("gif: %+v", m)
	}
	a.want("msg")
	b.want("msg")
	for _, u := range []string{"http://static.klipy.com/a.gif", "https://static.klipy.com.evil.net/a.gif", "https://evil.net/a.gif", "https://static.klipy.com@evil.net/a.gif",
		"https://static.klipy.com/a.exe", "https://static.klipy.com/a.gif?x=1", "https://static.klipy.com:8/a.gif", "https://static.klipy.com/a b.gif", `https://static.klipy.com/\r\n.gif`} {
		b.send(`{"t":"say","gif":{"url":%q}}`, u)
		if o := b.want("no"); o.Why != "bad" {
			t.Fatalf("%s: %+v", u, o)
		}
	}
	b.send(`{"t":"fav","on":true,"gif":%s}`, gif)
	b.send(`{"t":"fav","on":true,"gif":{"url":"https://media.tenor.com/x/y.gif"}}`)

	// too fast
	for range 5 {
		c.send(`{"t":"say","text":"x"}`)
	}
	n := 0
	for range 5 {
		c.ws.SetReadDeadline(time.Now().Add(5 * time.Second))
		_, m, err := c.ws.ReadMessage()
		if err != nil {
			t.Fatal(err)
		}
		if strings.Contains(string(m), `"slow"`) {
			n++
		}
	}
	if n == 0 {
		t.Fatal("no limit")
	}

	// muted for one player; deleted and silenced by an administrator
	d, _ := join(3)
	r := d.want("room")
	d.send(`{"t":"mute","pid":%d,"on":true}`, acc[1].PID)
	r2 := d.want("room")
	if len(r2.Log) >= len(r.Log) || slices.ContainsFunc(r2.Log, func(m chatOut) bool { return m.PID == acc[1].PID }) {
		t.Fatalf("mute: %d then %d messages", len(r.Log), len(r2.Log))
	}
	d.send(`{"t":"silence","pid":%d,"min":5}`, acc[0].PID) // (not an administrator)
	d.send(`{"t":"del","id":%d}`, r.Log[0].ID)
	c.send(`{"t":"silence","pid":%d,"min":5}`, acc[1].PID)
	c.send(`{"t":"del","id":%d}`, r.Log[1].ID)
	if o := d.want("del"); o.ID != r.Log[1].ID {
		t.Fatalf("del: %+v", o)
	}
	b.ws.Close()
	b, h = join(1)
	if len(h.Favs) != 2 || h.Favs[0].URL != "https://media.tenor.com/x/y.gif" || h.Favs[1].Slug != "cat-1" {
		t.Fatalf("favourites: %+v", h.Favs)
	}
	b.want("room")
	b.send(`{"t":"say","text":"x"}`)
	if o := b.want("no"); o.Why != "silenced" {
		t.Fatalf("silenced: %+v", o)
	}
	again := openChat(w, dir) // (after a restart)
	if p := again.players[acc[1].PID]; p == nil || len(p.Favs) != 2 || !p.Silenced.After(time.Now()) {
		t.Fatalf("chat.json: %+v", p)
	}
	if again.players[acc[0].PID] != nil {
		t.Fatal("a player silenced another one")
	}
	if m, _ := filepath.Glob(filepath.Join(dir, "*.tmp")); len(m) != 0 {
		t.Fatal(m)
	}
}

func TestChatText(t *testing.T) {
	for in, want := range map[string]string{"": "", " \t\n ": "", "a\u200b\u2066b": "ab", "ナイス！ 👍": "ナイス！ 👍", "\xff\xfe": "",
		"z\u0300\u0301\u0302\u0303\u0304": "z\u0300\u0301", strings.Repeat("é", 500): strings.Repeat("é", chatLongest)} {
		if got := chatText(in); got != want {
			t.Errorf("%q: %q, not %q", in, got, want)
		}
	}
}
