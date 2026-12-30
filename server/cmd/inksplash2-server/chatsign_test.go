package main

import (
	"encoding/json"
	"fmt"
	"net/http"
	"net/http/httptest"
	"net/url"
	"strings"
	"testing"
	"time"

	"github.com/gorilla/websocket"
)

const (
	discordGIF = "https://cdn.discordapp.com/attachments/1521958200210096240/1583890543795241123/clip.gif"
	giphyGIF   = "https://media.giphy.com/media/rIFJwAZ3n3BRsuV1az/200.gif"
)

func TestChatPastedHosts(t *testing.T) {
	for _, u := range []string{discordGIF, giphyGIF, "https://cdn.discordapp.com/attachments/1521958200210096240/1583890543795241123/My_clip-2%20.GIF",
		"https://media1.tenor.com/m/HV-FP9wPixEAAAAC/todo-aoi-iq.gif"} {
		if g := (chatGIF{URL: u}); !g.ok() {
			t.Errorf("refused: %s", u)
		}
	}
	for _, u := range []string{discordGIF + "?ex=1&is=1&hm=1", discordGIF + "?", discordGIF + "#a", "https://cdn.discordapp.com/attachments/1/2/clip.gif",
		"https://cdn.discordapp.com/attachments/1521958200210096240/1583890543795241123/../clip.gif",
		"https://cdn.discordapp.com/attachments/1521958200210096240/1583890543795241123/a/clip.gif",
		"https://cdn.discordapp.com/attachments/1521958200210096240/1583890543795241123/clip.exe",
		"https://cdn.discordapp.com/avatars/1521958200210096240/a.gif", "https://cdn.discordapp.com.evil.net" + strings.TrimPrefix(discordGIF, "https://cdn.discordapp.com"),
		"https://media.giphy.com/media/abcdef/giphy.gif", "https://media.giphy.com/media/a.b/200.gif", "https://i.giphy.com/abcdef.gif", "https://giphy.com/media/abcdef/200.gif"} {
		if g := (chatGIF{URL: u}); g.ok() {
			t.Errorf("taken: %s", u)
		}
	}
}

func TestChatSigned(t *testing.T) {
	asked, code := 0, 200
	ex := time.Now().Add(24 * time.Hour).Unix()
	answer := func(u string) string { return fmt.Sprintf("%s?ex=%x&is=6a2b&hm=%s&", u, ex, strings.Repeat("ab", 32)) }
	srv := httptest.NewServer(http.HandlerFunc(func(rw http.ResponseWriter, r *http.Request) {
		asked++
		if r.Method != "POST" || r.URL.Path != "/attachments/refresh-urls" || r.Header.Get("Authorization") != "Bot tok" {
			t.Errorf("%s %s", r.Method, r.URL)
		}
		if code != 200 {
			rw.WriteHeader(code)
			return
		}
		var q struct {
			URLs []string `json:"attachment_urls"`
		}
		json.NewDecoder(r.Body).Decode(&q)
		json.NewEncoder(rw).Encode(map[string]any{"refreshed_urls": []any{map[string]string{"original": q.URLs[0], "refreshed": answer(q.URLs[0])}}})
	}))
	defer srv.Close()
	old := discordAPI
	discordAPI = srv.URL
	defer func() { discordAPI = old }()
	t.Setenv("DISCORD_BOT_TOKEN", "tok")

	dir := t.TempDir()
	st, err := OpenStore(dir)
	if err != nil {
		t.Fatal(err)
	}
	w := newWeb(st, "", "")
	w.app = &App{store: st}
	w.app.mm.sessions = map[uint32]*Session{}
	w.chat = openChat(w, dir)
	acc, err := st.Ensure("1", "Ana", "")
	if err != nil {
		t.Fatal(err)
	}
	tok := st.IssueToken(acc, time.Hour)
	get := func(tok, u string) (int, string) {
		r := httptest.NewRequest("GET", "/api/chat/media?u="+url.QueryEscape(u), nil)
		r.Header.Set("Authorization", "Bearer "+tok)
		rw := httptest.NewRecorder()
		w.chat.serveSigned(rw, r)
		var a struct{ URL string }
		json.Unmarshal(rw.Body.Bytes(), &a)
		return rw.Code, a.URL
	}
	if c, _ := get("isk1.x.y", discordGIF); c != 401 || asked != 0 {
		t.Fatalf("without an account: %d", c)
	}
	for range 3 {
		if c, u := get(tok, discordGIF); c != 200 || u != answer(discordGIF) {
			t.Fatalf("%d %q", c, u)
		}
	}
	if asked != 1 {
		t.Fatalf("asked %d times", asked)
	}
	for _, u := range []string{"", giphyGIF, "https://evil.net/a.gif", discordGIF + "?ex=1"} {
		if c, _ := get(tok, u); c != 404 || asked != 1 {
			t.Fatalf("%s: %d", u, c)
		}
	}
	// refused: remembered for a moment, then asked again
	code = 429
	other := strings.Replace(discordGIF, "clip", "other", 1)
	for range 3 {
		if c, _ := get(tok, other); c != 502 {
			t.Fatal(c)
		}
	}
	if asked != 2 {
		t.Fatalf("asked %d times", asked)
	}
	code = 200
	w.chat.sign.known[other] = signedURL{until: time.Now()}
	if c, _ := get(tok, other); c != 200 || asked != 3 {
		t.Fatalf("%d, %d", c, asked)
	}
	// near its end: a new one
	w.chat.sign.known[discordGIF] = signedURL{"old", time.Now()}
	if _, u := get(tok, discordGIF); u != answer(discordGIF) || asked != 4 {
		t.Fatal(u, asked)
	}
	// an answer for something else is not passed on
	answer = func(string) string { return "https://evil.net/a.gif?ex=1&is=1&hm=" + strings.Repeat("ab", 32) }
	if c, _ := get(tok, strings.Replace(discordGIF, "clip", "third", 1)); c != 502 {
		t.Fatal(c)
	}
	// one player cannot take all the questions
	asked = 0
	answer = func(u string) string { return fmt.Sprintf("%s?ex=%x&is=6a2b&hm=%s&", u, ex, strings.Repeat("ab", 32)) }
	for i := range 40 {
		get(tok, strings.Replace(discordGIF, "clip", fmt.Sprint("n", i), 1))
	}
	if asked >= signOne || asked < 10 {
		t.Fatalf("asked %d times", asked)
	}
	t.Setenv("DISCORD_BOT_TOKEN", "")
	w.chat.sign = chatSigner{}
	if c, _ := get(tok, discordGIF); c != 502 {
		t.Fatal(c)
	}
}

// A GIF with words; and the games of the first version, that do not know Discord's and Giphy's addresses, get them as text.
func TestChatFirstVersion(t *testing.T) {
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
	join := func(id, name, version string) (*chatClient, chatOut) {
		a, err := st.Ensure(id, name, "")
		if err != nil {
			t.Fatal(err)
		}
		h := http.Header{"Authorization": {"Bearer " + st.IssueToken(a, time.Hour)}}
		if version != "" {
			h.Set("X-Inksplash-Chat", version)
		}
		ws, _, err := websocket.DefaultDialer.Dial("ws"+strings.TrimPrefix(srv.URL, "http"), h)
		if err != nil {
			t.Fatal(err)
		}
		t.Cleanup(func() { ws.Close() })
		c := &chatClient{t, ws}
		c.want("hello")
		return c, c.want("room")
	}
	a, _ := join("1", "Ana", "2")
	b, _ := join("2", "Bob", "")
	a.send(`{"t":"say","text":" look ","gif":{"url":%q}}`, discordGIF)
	if m := a.want("msg"); m.GIF == nil || m.GIF.URL != discordGIF || m.Text != "look" {
		t.Fatalf("%+v", m)
	}
	if m := b.want("msg"); m.GIF != nil || m.Text != "look "+discordGIF {
		t.Fatalf("%+v", m)
	}
	a.send(`{"t":"say","gif":{"url":"https://static.klipy.com/a.gif"}}`)
	if m := b.want("msg"); m.GIF == nil || m.Text != "" {
		t.Fatalf("%+v", m)
	}
	_, r := join("3", "Chloe", "2")
	_, r2 := join("4", "Dan", "")
	if len(r.Log) != 2 || r.Log[0].GIF == nil || len(r2.Log) != 2 || r2.Log[0].GIF != nil || r2.Log[1].GIF == nil {
		t.Fatalf("%+v\n%+v", r.Log, r2.Log)
	}
}
