package main

import (
	"encoding/binary"
	"fmt"
	"math"
	"net/http"
	"net/http/httptest"
	"strings"
	"testing"
	"time"

	"github.com/gorilla/websocket"
)

type townGame struct {
	t  *testing.T
	ws *websocket.Conn
}

func (g *townGame) send(b ...byte) {
	g.t.Helper()
	if err := g.ws.WriteMessage(websocket.BinaryMessage, b); err != nil {
		g.t.Fatal(err)
	}
}

// want: the next message of this kind, moves skipped unless asked for
func (g *townGame) want(kind byte) []byte {
	g.t.Helper()
	for {
		g.ws.SetReadDeadline(time.Now().Add(3 * time.Second))
		_, b, err := g.ws.ReadMessage()
		if err != nil {
			g.t.Fatalf("waiting for %c: %v", kind, err)
		}
		if b[0] == kind {
			return b
		}
		if b[0] != 'T' {
			g.t.Fatalf("waiting for %c, got %c (%d bytes)", kind, b[0], len(b))
		}
	}
}

// sheet: a player as the game writes one
func testSheet(name string, hat uint32) []byte {
	b := make([]byte, townSheet)
	le := binary.LittleEndian
	b[0], b[0x14] = 1, 1
	for i, r := range []rune(name) {
		le.PutUint16(b[0x16+2*i:], uint16(r))
	}
	le.PutUint32(b[0x40:], 10)
	le.PutUint32(b[0x64:], hat)
	le.PutUint32(b[0xd0:], math.Float32bits(0.25))
	le.PutUint64(b[0x138:], 0x6666)
	le.PutUint64(b[0x140:], 0x7777)
	return b
}

func TestTown(t *testing.T) {
	defer func(n int) { townMax = n }(townMax)
	townMax = 3
	st, err := OpenStore(t.TempDir())
	if err != nil {
		t.Fatal(err)
	}
	w := newWeb(st, "", "")
	h := openTowns(w)
	srv := httptest.NewServer(http.HandlerFunc(h.serve))
	defer srv.Close()
	join := func(i int) *townGame {
		a, err := st.Ensure(fmt.Sprint(i+1), fmt.Sprint("P", i), "")
		if err != nil {
			t.Fatal(err)
		}
		ws, _, err := websocket.DefaultDialer.Dial("ws"+strings.TrimPrefix(srv.URL, "http"), http.Header{"Authorization": {"Bearer " + st.IssueToken(a, time.Hour)}})
		if err != nil {
			t.Fatal(err)
		}
		t.Cleanup(func() { ws.Close() })
		return &townGame{t, ws}
	}
	enter := func(g *townGame, name string) int {
		g.send(append([]byte{'S'}, testSheet(name, 2041)...)...)
		g.send('A', 1)
		w := g.want('W')
		if w[1] != 1 || w[3] != 3 {
			t.Fatalf("town: %v", w)
		}
		return int(w[2])
	}
	a, b := join(0), join(1)
	sa := enter(a, "Ana")
	sb := enter(b, "Bob\u202e\x01")
	p := b.want('P') // (who was there first)
	if int(p[1]) != sa || len(p) != 2+townSheet+townMove || p[2+0x16] != 'A' {
		t.Fatalf("the first one: %v", p[:40])
	}
	if k := binary.LittleEndian.Uint64(p[2+0x138:]); k == 0x6666 {
		t.Fatal("a player chose whose sheet it is")
	}
	p = a.want('P')
	if int(p[1]) != sb || p[2+0x16+4] != 'b' || p[2+0x16+6] != 0 || p[2+0x16+8] != 0 {
		t.Fatalf("the second one: %v", p[:40])
	}
	mv := []byte{'M', 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14}
	b.send(mv...)
	if m := a.want('T'); len(m) != 2+townMove || int(m[1]) != sb || m[2] != 1 || m[15] != 14 {
		t.Fatalf("a move: %v", m)
	}
	b.send('A', 0) // a shop
	if q := a.want('Q'); int(q[1]) != sb {
		t.Fatalf("away: %v", q)
	}
	b.send(append([]byte{'S'}, testSheet("Bob", 3000)...)...) // other clothes there: nothing is told
	c := join(2)
	enter(c, "Cho")
	c.want('P')
	a.want('P')
	d := join(3) // (full, Bob's place is kept)
	enter(d, "Dan")
	b.send('A', 1)
	if w := b.want('W'); int(w[2]) != sb {
		t.Fatalf("another place: %v", w)
	}
	b.want('P')
	b.want('P')
	if p = a.want('P'); int(p[1]) != sb || binary.LittleEndian.Uint32(p[2+0x64:]) != 3000 {
		t.Fatalf("back with other clothes: %v", p[:40])
	}
	c.want('P')
	b.send(append([]byte{'S'}, testSheet("Bob", 3001)...)...) // the same without leaving
	if p = a.want('P'); binary.LittleEndian.Uint32(p[2+0x64:]) != 3001 {
		t.Fatal("other clothes")
	}
	c.want('P')
	b.ws.Close() // quits
	if q := a.want('Q'); int(q[1]) != sb {
		t.Fatalf("quit: %v", q)
	}
	c.want('Q')
	b = join(1) // and comes back, twice (the connection was lost: the first one is not closed)
	enter(b, "Bob")
	a.want('P')
	b = join(1)
	a.want('Q')
	enter(b, "Bob")
	a.want('P')
	d.ws.SetReadDeadline(time.Now().Add(200 * time.Millisecond))
	if _, m, err := d.ws.ReadMessage(); err == nil {
		t.Fatalf("the second town heard of the first: %v", m)
	}
}

func TestTownSheet(t *testing.T) {
	if townSheetOf(make([]byte, 20), 1) != nil {
		t.Fatal("a short sheet")
	}
	b := testSheet("Zoé", 2041)
	le := binary.LittleEndian
	o := townSheetOf(b, 5)
	if le.Uint32(o[0x64:]) != 2041 || le.Uint16(o[0x1a:]) != 'é' || math.Float32frombits(le.Uint32(o[0xd0:])) != 0.25 || le.Uint64(o[0x138:]) != 5 || le.Uint64(o[0x140:]) != 0x7777 {
		t.Fatalf("a good sheet was changed: %v", o)
	}
	for i := range b {
		b[i] = 0xff
	}
	o = townSheetOf(b, 5)
	if le.Uint32(o[0x3c:]) > 3 || le.Uint32(o[0x40:]) > 99 || le.Uint16(o[0x16:]) == 0 || math.IsNaN(float64(math.Float32frombits(le.Uint32(o[0xd0:])))) || o[0] != 1 {
		t.Fatalf("a bad sheet was taken: %v", o)
	}
}
