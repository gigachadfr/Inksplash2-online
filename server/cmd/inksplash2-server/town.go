package main

// The Square with the other players in it (runtime/hle_town.cpp, notes/ONLINE_SQUARE.md). One WebSocket per running game whose
// player turned the option on:
//
//	GET /api/town    Authorization: Bearer <game token>
//
// A town has townMax players at most. Everyone goes to the fullest one with a free place, or back to theirs. Binary messages, the
// first byte tells what it is.
// From the game:
//
//	'S' sheet                  how the player looks (the game's own record of a player, townSheet bytes): at the start and when it changes
//	'M' move                   where the player is (townMove bytes), when it changed, 60 a second at most (sent several at a time)
//	'A' u8                     1: in the Square, 0: somewhere else (a shop, the lobby, a match). Nothing is drawn of who is away
//
// To the game:
//
//	'W' u8 version, u8 own slot, u8 places   a town: forget everyone
//	'P' u8 slot, sheet, move                 this player is in the Square, or looks different
//	'Q' u8 slot                              is not any more
//	'T' n times {u8 slot, move}              what moved since the last time (townBeat), every move in order
//
// What a game sends is never trusted: the sheet is written again from values within the game's own bounds, under the account's own
// id (so nobody passes for somebody else), and a move is only numbers.

import (
	"encoding/binary"
	"encoding/hex"
	"math"
	"net/http"
	"slices"
	"sync"
	"time"
	"unicode"
	"unicode/utf16"

	"github.com/gorilla/websocket"
)

const (
	townPath  = "/api/town"
	townSheet = 0x1a0
	townMove  = 14 // u16 time (ms), i16 x y z, u16 heading, u8 animation, u8 its speed, u8 flags, u8 1/256 ms
	townBeat  = 33 * time.Millisecond
	townQueue = 24               // moves of one player between two beats, all passed on: a jump or a change of form can last one picture
	townAway  = 15 * time.Minute // a place is kept this long for who is in a shop or a match
)

var townMax = 12

type townConn struct {
	pid     uint64
	key     uint64
	out     chan []byte
	gone    chan struct{}
	once    sync.Once
	town    *town
	slot    int
	sheet   []byte
	move    [townMove]byte
	here    bool
	moved   []byte // the moves since the last beat, one after the other
	left    time.Time
	sheets  float64 // (how many more it may send)
	moves   float64
	allowed time.Time
}

func (c *townConn) leave() { c.once.Do(func() { close(c.gone) }) }
func (c *townConn) send(b []byte) {
	select {
	case c.out <- b:
	default:
		c.leave() // (it does not read any more)
	}
}

// shown: what the others draw of this player
func (c *townConn) shown() bool { return c.here && c.sheet != nil && c.town != nil }

type town struct {
	slots []*townConn
}

func (t *town) people() (n int) {
	for _, c := range t.slots {
		if c != nil {
			n++
		}
	}
	return
}
func (t *town) tell(but *townConn, b []byte) {
	for _, c := range t.slots {
		if c != nil && c != but && c.here {
			c.send(b)
		}
	}
}

type townHub struct {
	w       *Web
	mu      sync.Mutex
	towns   []*town
	conns   map[*townConn]bool
	last    map[uint64]*town // where a player was: back there if there is room
	running bool
}

func openTowns(w *Web) *townHub {
	return &townHub{w: w, conns: map[*townConn]bool{}, last: map[uint64]*town{}}
}

// players: who has the option on, in the Square or for a moment elsewhere
func (h *townHub) players() map[uint64]bool {
	h.mu.Lock()
	defer h.mu.Unlock()
	m := map[uint64]bool{}
	for c := range h.conns {
		m[c.pid] = true
	}
	return m
}

func townPlayer(c *townConn) []byte {
	b := append(make([]byte, 0, 2+townSheet+townMove), 'P', byte(c.slot))
	return append(append(b, c.sheet...), c.move[:]...)
}

// enterLocked: a place in a town, and everyone who is there
func (h *townHub) enterLocked(c *townConn) {
	if c.town == nil {
		best := h.last[c.pid]
		if best == nil || best.people() >= townMax {
			best = nil
			for _, t := range h.towns {
				if n := t.people(); n < townMax && (best == nil || n > best.people()) {
					best = t
				}
			}
		}
		if best == nil {
			best = &town{slots: make([]*townConn, townMax)}
			h.towns = append(h.towns, best)
		}
		c.town, c.slot = best, slices.Index(best.slots, nil)
		best.slots[c.slot] = c
		h.last[c.pid] = best
	}
	c.send([]byte{'W', 1, byte(c.slot), byte(townMax)})
	for _, o := range c.town.slots {
		if o != nil && o != c && o.shown() {
			c.send(townPlayer(o))
		}
	}
}

func (h *townHub) exitLocked(c *townConn) {
	t := c.town
	if t == nil {
		return
	}
	if c.shown() {
		t.tell(c, []byte{'Q', byte(c.slot)})
	}
	t.slots[c.slot], c.town, c.moved = nil, nil, nil
	if t.people() == 0 {
		h.towns = slices.DeleteFunc(h.towns, func(x *town) bool { return x == t })
		for pid, x := range h.last {
			if x == t {
				delete(h.last, pid)
			}
		}
	}
}

// beat sends the moves, all of a town's in one message. Runs while somebody is there.
func (h *townHub) beat() {
	tick := time.NewTicker(townBeat)
	defer tick.Stop()
	for range tick.C {
		h.mu.Lock()
		if len(h.conns) == 0 {
			h.running = false
			h.mu.Unlock()
			return
		}
		for c := range h.conns {
			if !c.here && c.town != nil && time.Since(c.left) > townAway {
				h.exitLocked(c)
			}
		}
		for _, t := range h.towns {
			var who []*townConn
			for _, c := range t.slots {
				if c != nil && len(c.moved) > 0 && c.shown() {
					who = append(who, c)
				}
			}
			for _, c := range t.slots {
				if c == nil || !c.here {
					continue
				}
				b := []byte{'T'}
				for _, o := range who {
					if o != c {
						for m := o.moved; len(m) > 0; m = m[townMove:] {
							b = append(append(b, byte(o.slot)), m[:townMove]...)
						}
					}
				}
				if len(b) > 1 {
					c.send(b)
				}
			}
			for _, c := range who {
				c.moved = c.moved[:0]
			}
		}
		h.mu.Unlock()
	}
}

// townSheetOf: the sheet a game sent, with nothing in it that the others' game could not show. nil: it is not one
func townSheetOf(b []byte, key uint64) []byte {
	if len(b) != townSheet {
		return nil
	}
	le := binary.LittleEndian
	o := make([]byte, townSheet)
	num := func(at int, low, high, or int32) { // a number between these, or that one
		v := int32(le.Uint32(b[at:]))
		if v < low || v > high {
			v = or
		}
		le.PutUint32(o[at:], uint32(v))
	}
	real := func(at int, low, high, or float32) {
		v := math.Float32frombits(le.Uint32(b[at:]))
		if !(v >= low && v <= high) {
			v = or
		}
		le.PutUint32(o[at:], math.Float32bits(v))
	}
	le.PutUint32(o, 1)
	num(0x10, -1, 1<<20, 0)
	le.PutUint16(o[0x14:], 1)
	var name []uint16
	for i := range nameUnits {
		u := le.Uint16(b[0x16+2*i:])
		if u == 0 {
			break
		}
		name = append(name, u)
	}
	n := 0
	for _, r := range utf16.Decode(name) { // (no control characters, no half characters)
		if u := utf16.Encode([]rune{r}); r != unicode.ReplacementChar && !unicode.IsControl(r) && !unicode.Is(unicode.Cf, r) && !unicode.Is(unicode.Co, r) {
			for _, x := range u {
				le.PutUint16(o[0x16+n:], x)
				n += 2
			}
		}
	}
	if n == 0 {
		le.PutUint16(o[0x16:], '?')
	}
	num(0x3c, 0, 3, 0)    // girl, boy, Octoling girl, boy
	num(0x40, 0, 99, 0)   // hair
	num(0x44, 0, 6, 0)    // skin
	num(0x48, 0, 31, 0)   // eyes
	num(0x4c, 0, 9999, 0) // trousers
	for at := 0x50; at < 0xd0; at += 4 {
		num(at, -1, 99999, 0) // weapon, and three pieces of gear with their abilities
	}
	for at := 0xcc; at < 0xdc; at += 4 {
		real(at, 0, 1, 0.5)
	}
	for at := 0xdc; at < 0x100; at += 4 {
		num(at, -1, 99999, -1)
	}
	for _, at := range []int{0x100, 0x110, 0x160} { // ratings
		real(at, 0, 10000, 1600)
		real(at+4, 0, 1000, 250)
		real(at+8, 0, 1, 0.06)
		num(at+12, 0, 1<<20, 0)
	}
	for at := 0x120; at < 0x138; at += 4 {
		num(at, -1, 1<<20, 0) // level..
	}
	le.PutUint64(o[0x138:], key)
	copy(o[0x140:0x148], b[0x140:0x148]) // (the save's own id, the one on its drawings: nothing here knows it)
	num(0x148, 0, 99, 0)
	for at := 0x14c; at < 0x160; at += 4 {
		num(at, -1, 1<<20, -1)
	}
	for at := 0x170; at < townSheet; at += 4 {
		num(at, -1, 1<<20, 0)
	}
	return o
}

func (h *townHub) handle(c *townConn, b []byte) bool {
	h.mu.Lock()
	defer h.mu.Unlock()
	now := time.Now()
	past := now.Sub(c.allowed).Seconds()
	c.allowed = now
	c.sheets, c.moves = min(6, c.sheets+past/2), min(120, c.moves+past*60)
	switch {
	case b[0] == 'S':
		if c.sheets < 1 {
			return false
		}
		c.sheets--
		s := townSheetOf(b[1:], c.key)
		if s == nil {
			return false
		}
		if slices.Equal(s, c.sheet) {
			return true
		}
		c.sheet = s
		if c.shown() {
			c.town.tell(c, townPlayer(c))
		}
	case b[0] == 'M' && len(b) == 1+townMove:
		if c.moves < 1 {
			return true
		}
		c.moves--
		copy(c.move[:], b[1:])
		if len(c.moved) >= townQueue*townMove {
			c.moved = c.moved[:copy(c.moved, c.moved[townMove:])]
		}
		c.moved = append(c.moved, b[1:]...)
	case b[0] == 'A' && len(b) == 2:
		if here := b[1] != 0; here != c.here {
			if !here && c.shown() {
				c.town.tell(c, []byte{'Q', byte(c.slot)})
			}
			if c.here, c.left = here, now; here {
				h.enterLocked(c)
				if c.shown() {
					c.town.tell(c, townPlayer(c))
				}
			}
		}
	default:
		return false
	}
	return true
}

func (h *townHub) serve(rw http.ResponseWriter, r *http.Request) {
	me := h.w.gameAccount(rw, r)
	if me == nil {
		return
	}
	id, err := hex.DecodeString(me.NSAID)
	if err != nil || len(id) != 8 {
		http.Error(rw, "no id", http.StatusForbidden)
		return
	}
	up := websocket.Upgrader{HandshakeTimeout: 20 * time.Second, CheckOrigin: func(r *http.Request) bool { return r.Header.Get("Origin") == "" }} // (no browser)
	ws, err := up.Upgrade(rw, r, nil)
	if err != nil {
		return
	}
	defer ws.Close()
	c := &townConn{pid: me.PID, key: binary.BigEndian.Uint64(id), out: make(chan []byte, 256), gone: make(chan struct{}), allowed: time.Now(), sheets: 3, moves: 20}
	defer c.leave()
	h.mu.Lock()
	for o := range h.conns { // (one Square per player: a game that lost its connection comes back before the server knows)
		if o.pid == c.pid {
			h.exitLocked(o)
			delete(h.conns, o)
			o.leave()
		}
	}
	h.conns[c] = true
	if !h.running {
		h.running = true
		go h.beat()
	}
	h.mu.Unlock()
	defer func() {
		h.mu.Lock()
		if h.conns[c] {
			h.exitLocked(c)
			delete(h.conns, c)
		}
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
				err = ws.WriteMessage(websocket.BinaryMessage, b)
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
	ws.SetReadLimit(1024)
	alive := func() { ws.SetReadDeadline(time.Now().Add(70 * time.Second)) }
	alive()
	ws.SetPongHandler(func(string) error { alive(); return nil })
	for {
		t, b, err := ws.ReadMessage()
		if err != nil {
			return
		}
		alive()
		if t != websocket.BinaryMessage || len(b) == 0 {
			return
		}
		h.mu.Lock()
		on := h.conns[c]
		h.mu.Unlock()
		if !on || !h.handle(c, b) {
			return
		}
	}
}
