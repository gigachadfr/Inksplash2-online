package main

// The game from a player's PC to their own phone (server/send): the server only makes the two devices meet.
//
//	POST   /api/app/send             the PC: {"pub":fingerprint,"name":..} -> {"code":"ABC234","id":..}; one per player, a new one replaces it
//	POST   /api/app/send/join        the phone: {"code":..,"pub":..,"name":..} -> {"id":..,"pub":the PC's,"name":the PC's}
//	POST   /api/app/send/{id}        either: what it says of itself (addresses...), and "seen": the last change of the other it knows ->
//	                                 the other's, at once if newer, else when it changes (25 s at most)
//	GET    /api/app/send/{id}/relay  WebSocket: when no direct way was found. What passes is encrypted between the two devices, slow
//	                                 (relayRate for everybody together: the server's own line is short) and never kept
//	DELETE /api/app/send/{id}
//
// Both devices are signed in to the same account: a code is of no use to anybody else, so the game goes from a player to the same player.
// Nothing is written to the disk.

import (
	"context"
	"crypto/rand"
	"encoding/hex"
	"encoding/json"
	"io"
	"log"
	"net/http"
	"net/netip"
	"strings"
	"sync"
	"time"

	"github.com/gorilla/websocket"
)

const sendCodeLife = 30 * time.Minute // until the phone gives it
const sendLife = 24 * time.Hour       // then, for a transfer that stops and goes on
const sendLetters = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789"
const relayMost = 2 // at once

var relayRate = 1 << 20 // bytes per second, all relays together

type sendSide struct {
	Pub   string   `json:"pub"`
	Name  string   `json:"name"`
	Addrs []string `json:"addrs"`
	Relay bool     `json:"relay"`
	Try   int      `json:"try"`
	Done  bool     `json:"done"`
	N     int      `json:"n"`
}

type sendSession struct {
	id, code string
	owner    uint64
	born     time.Time
	side     [2]sendSide // the PC, the phone
	changed  chan struct{}
	waiting  [2]chan *websocket.Conn // relay: the first one there waits for the other
}

type sendStore struct {
	mu     sync.Mutex
	byID   map[string]*sendSession
	wrong  map[uint64][]time.Time // codes that were not, per player
	old    map[string]time.Time   // sessions that a newer one of the same player took the place of
	relays int
	rate   struct {
		sync.Mutex
		next time.Time
	}
}

func (s *sendStore) clean() { // (mu held)
	for id, x := range s.byID {
		if life := time.Since(x.born); life > sendLife || x.side[1].Pub == "" && life > sendCodeLife {
			s.drop(id)
		}
	}
	for id, t := range s.old {
		if time.Since(t) > time.Hour {
			delete(s.old, id)
		}
	}
	for p, l := range s.wrong {
		if len(l) == 0 || time.Since(l[len(l)-1]) > 10*time.Minute {
			delete(s.wrong, p)
		}
	}
}

func (s *sendStore) drop(id string) { // (mu held)
	if x := s.byID[id]; x != nil {
		delete(s.byID, id)
		close(x.changed)
		x.changed = nil
	}
}

func (x *sendSession) touch() { // (mu held)
	close(x.changed)
	x.changed = make(chan struct{})
}

func okPub(p string) bool { b, err := hex.DecodeString(p); return err == nil && len(b) == 32 }

func shortName(s string) string {
	s = strings.Map(func(c rune) rune {
		if c < 32 || c == 127 {
			return -1
		}
		return c
	}, s)
	if r := []rune(s); len(r) > 40 {
		s = string(r[:40])
	}
	return s
}

func (w *Web) sendRoutes(mux *http.ServeMux) {
	s := &sendStore{byID: map[string]*sendSession{}, wrong: map[uint64][]time.Time{}, old: map[string]time.Time{}}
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
	mine("POST /api/app/send", func(r *http.Request, me *Account) (any, error) {
		var q struct{ Pub, Name string }
		if err := appBody(r, &q); err != nil || !okPub(q.Pub) {
			return nil, appError{400, "bad request"}
		}
		b := make([]byte, 24)
		rand.Read(b)
		code := make([]byte, 6)
		for k := range code {
			code[k] = sendLetters[int(b[16+k])%len(sendLetters)] // (32 letters: even)
		}
		x := &sendSession{id: hex.EncodeToString(b[:16]), code: string(code), owner: me.PID, born: time.Now(), changed: make(chan struct{})}
		x.side[0] = sendSide{Pub: q.Pub, Name: shortName(q.Name), N: 1}
		s.mu.Lock()
		defer s.mu.Unlock()
		s.clean()
		for id, o := range s.byID {
			if o.owner == me.PID {
				s.drop(id)
				s.old[id] = time.Now()
			}
		}
		s.byID[x.id] = x
		return map[string]string{"code": x.code, "id": x.id}, nil
	})
	mine("POST /api/app/send/join", func(r *http.Request, me *Account) (any, error) {
		var q struct{ Code, Pub, Name string }
		if err := appBody(r, &q); err != nil || !okPub(q.Pub) {
			return nil, appError{400, "bad request"}
		}
		s.mu.Lock()
		defer s.mu.Unlock()
		s.clean()
		if l := s.wrong[me.PID]; len(l) >= 10 && time.Since(l[len(l)-10]) < 10*time.Minute {
			return nil, appError{429, "too many tries"}
		}
		for _, x := range s.byID {
			if x.owner == me.PID && x.code == strings.ToUpper(q.Code) && x.side[0].Pub != q.Pub {
				x.side[1] = sendSide{Pub: q.Pub, Name: shortName(q.Name), N: x.side[1].N + 1}
				x.touch()
				return map[string]string{"id": x.id, "pub": x.side[0].Pub, "name": x.side[0].Name}, nil
			}
		}
		s.wrong[me.PID] = append(s.wrong[me.PID], time.Now())
		return nil, appError{404, "unknown code"}
	})
	// whose: the session, and which of its two sides this one is
	whose := func(id, pub string, me *Account) (*sendSession, int) { // (mu held)
		x := s.byID[id]
		if x == nil || x.owner != me.PID || pub == "" {
			return nil, 0
		}
		for k := range x.side {
			if x.side[k].Pub == pub {
				return x, k
			}
		}
		return nil, 0
	}
	mine("POST /api/app/send/{id}", func(r *http.Request, me *Account) (any, error) {
		var q struct {
			sendSide
			Seen int
		}
		if json.NewDecoder(io.LimitReader(r.Body, 1<<14)).Decode(&q) != nil || len(q.Addrs) > 40 {
			return nil, appError{400, "bad request"}
		}
		for _, a := range q.Addrs {
			if kind, at, ok := strings.Cut(a, ":"); !ok || kind != "u" && kind != "t" {
				return nil, appError{400, "bad request"}
			} else if _, err := netip.ParseAddrPort(at); err != nil {
				return nil, appError{400, "bad request"}
			}
		}
		end := time.NewTimer(25 * time.Second)
		defer end.Stop()
		for first := true; ; first = false {
			s.mu.Lock()
			x, k := whose(r.PathValue("id"), q.Pub, me)
			if x == nil {
				_, old := s.old[r.PathValue("id")]
				s.mu.Unlock()
				if old {
					return nil, appError{410, "replaced"}
				}
				return nil, appError{404, "over"}
			}
			if v := &x.side[k]; first && (strings.Join(v.Addrs, " ") != strings.Join(q.Addrs, " ") || v.Relay != q.Relay || v.Try != q.Try || v.Done != q.Done) {
				v.Addrs, v.Relay, v.Try, v.Done = q.Addrs, q.Relay, q.Try, q.Done
				v.N++
				x.touch()
			}
			o, changed := x.side[1-k], x.changed
			s.mu.Unlock()
			if o.N > q.Seen {
				return o, nil
			}
			select {
			case <-changed:
			case <-end.C:
				return o, nil
			case <-r.Context().Done():
				return nil, appError{499, "gone"}
			}
		}
	})
	mine("DELETE /api/app/send/{id}", func(r *http.Request, me *Account) (any, error) {
		s.mu.Lock()
		defer s.mu.Unlock()
		if x := s.byID[r.PathValue("id")]; x != nil && x.owner == me.PID {
			s.drop(x.id)
		}
		return map[string]bool{"ok": true}, nil
	})
	up := websocket.Upgrader{ReadBufferSize: 1 << 16, WriteBufferSize: 1 << 16, HandshakeTimeout: 20 * time.Second,
		CheckOrigin: func(r *http.Request) bool { return r.Header.Get("Origin") == "" }} // (no browser)
	mux.HandleFunc("GET /api/app/send/{id}/relay", func(rw http.ResponseWriter, r *http.Request) {
		me, err := w.appAccount(r)
		if err != nil {
			appAnswer(rw, r, nil, appError{401, "sign in"})
			return
		}
		s.mu.Lock()
		x, k := whose(r.PathValue("id"), r.URL.Query().Get("pub"), me)
		if x == nil {
			s.mu.Unlock()
			appAnswer(rw, r, nil, appError{404, "over"})
			return
		}
		other := x.waiting[1-k]
		if other == nil && s.relays >= relayMost {
			s.mu.Unlock()
			appAnswer(rw, r, nil, appError{503, "busy"})
			return
		}
		var here chan *websocket.Conn
		if other != nil {
			x.waiting[1-k] = nil
		} else {
			if old := x.waiting[k]; old != nil { // (the same device again: its first try is over)
				old <- nil
			}
			here = make(chan *websocket.Conn, 1)
			x.waiting[k] = here
			s.relays++
		}
		s.mu.Unlock()
		c, err := up.Upgrade(rw, r, nil)
		if other != nil { // the second one: the first carries on
			other <- c // (nil when the upgrade failed)
			return
		}
		defer func() { s.mu.Lock(); s.relays--; s.mu.Unlock() }()
		leave := func() bool { // (false: the other one came at this very moment)
			s.mu.Lock()
			defer s.mu.Unlock()
			if x.waiting[k] != here {
				return false
			}
			x.waiting[k] = nil
			return true
		}
		if err != nil {
			if !leave() {
				if o := <-here; o != nil {
					o.Close()
				}
			}
			return
		}
		defer c.Close()
		var o *websocket.Conn
		select {
		case o = <-here:
		case <-time.After(40 * time.Second):
			if !leave() {
				o = <-here
			}
		}
		if o == nil {
			return
		}
		defer o.Close()
		s.pipe(c, o)
	})
}

// pipe: from one to the other, until one leaves
func (s *sendStore) pipe(a, b *websocket.Conn) {
	start, total := time.Now(), [2]int64{}
	ctx, stop := context.WithCancel(context.Background())
	defer stop()
	var wg sync.WaitGroup
	for k, d := range [][2]*websocket.Conn{{a, b}, {b, a}} {
		from, to := d[0], d[1]
		from.SetReadLimit(1 << 17)
		alive := func() { from.SetReadDeadline(time.Now().Add(60 * time.Second)) }
		alive()
		ping := from.PingHandler()
		from.SetPingHandler(func(m string) error { alive(); return ping(m) })
		wg.Go(func() {
			defer stop()
			for {
				t, m, err := from.ReadMessage()
				if err != nil || t != websocket.BinaryMessage {
					return
				}
				alive()
				total[k] += int64(len(m))
				s.slow(ctx, len(m))
				to.SetWriteDeadline(time.Now().Add(60 * time.Second))
				if to.WriteMessage(websocket.BinaryMessage, m) != nil {
					return
				}
			}
		})
	}
	<-ctx.Done()
	a.Close()
	b.Close()
	wg.Wait()
	log.Printf("[send] relay: %.1f MB in %s", float64(total[0]+total[1])/1e6, time.Since(start).Round(time.Second))
}

// slow: waits until n more bytes fit the relays' share of the line
func (s *sendStore) slow(ctx context.Context, n int) {
	s.rate.Lock()
	now := time.Now()
	if s.rate.next.Before(now.Add(-200 * time.Millisecond)) {
		s.rate.next = now.Add(-200 * time.Millisecond)
	}
	s.rate.next = s.rate.next.Add(time.Duration(float64(n) / float64(relayRate) * 1e9))
	d := s.rate.next.Sub(now)
	s.rate.Unlock()
	if d > 0 {
		select {
		case <-ctx.Done():
		case <-time.After(d):
		}
	}
}
