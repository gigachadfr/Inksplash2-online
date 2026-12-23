package main

// Friends for the game's nn::friends (the runtime's HLE asks here): the player's accepted friends (friendstore.go).
// Presence = online (a NEX secure connection is up) + what the game published: "online play" (DeclareOpenOnlinePlaySession)
// and its app values (Splatoon 2: SessionId, Mode, Attr, Full, InGame, FestTeam, MapId, Picture). The private battle
// "join a friend" flow reads SessionId from a friend in online play and joins that gathering.
//
// Authorization: Bearer <game token> (the account file's token). Plain text, one record per line, strings in hex:
//   GET  /api/friends   -> "F <nsa_id> <pid> <status 0|1|2> <hex name>" then "A <hex key> <hex value>" lines per friend
//   POST /api/presence  <- "play 0|1" and "A <hex key> <hex value>" lines (the full set of app values)

import (
	"bufio"
	"encoding/hex"
	"fmt"
	"io"
	"log"
	"net/http"
	"sort"
	"strings"
	"sync"
	"time"
)

type gamePresence struct {
	play bool
	app  map[string]string
	keys []string // (publication order)
	at   time.Time
}

type friendsState struct {
	mu sync.Mutex
	m  map[uint64]*gamePresence // by PID
}

func (w *Web) gameAccount(rw http.ResponseWriter, r *http.Request) *Account {
	tok, ok := strings.CutPrefix(r.Header.Get("Authorization"), "Bearer ")
	if !ok {
		http.Error(rw, "no token", http.StatusUnauthorized)
		return nil
	}
	a, err := w.store.CheckToken(strings.TrimSpace(tok))
	if err != nil {
		http.Error(rw, "bad token", http.StatusUnauthorized)
		return nil
	}
	return a
}

func (w *Web) friendsList(rw http.ResponseWriter, r *http.Request) {
	me := w.gameAccount(rw, r)
	if me == nil {
		return
	}
	var b strings.Builder
	mine := w.graph.Friends(me.PID)
	w.friends.mu.Lock()
	defer w.friends.mu.Unlock()
	for _, a := range w.store.All() {
		if _, ok := mine[a.PID]; !ok || a.PID == me.PID {
			continue
		}
		status := 0
		p := w.friends.m[a.PID]
		if w.app != nil && w.app.conn(a.PID) != nil {
			status = 1
			if p != nil && p.play {
				status = 2
			}
		}
		fmt.Fprintf(&b, "F %s %d %d %s\n", a.NSAID, a.PID, status, hex.EncodeToString([]byte(a.Name)))
		if status > 0 && p != nil {
			for _, k := range p.keys {
				fmt.Fprintf(&b, "A %s %s\n", hex.EncodeToString([]byte(k)), hex.EncodeToString([]byte(p.app[k])))
			}
		}
	}
	rw.Header().Set("Content-Type", "text/plain")
	io.WriteString(rw, b.String())
}

func (w *Web) presenceUpdate(rw http.ResponseWriter, r *http.Request) {
	me := w.gameAccount(rw, r)
	if me == nil {
		return
	}
	p := &gamePresence{app: map[string]string{}, at: time.Now()}
	sc := bufio.NewScanner(io.LimitReader(r.Body, 16<<10))
	for sc.Scan() {
		f := strings.Fields(sc.Text())
		switch {
		case len(f) == 2 && f[0] == "play":
			p.play = f[1] == "1"
		case len(f) >= 2 && f[0] == "A":
			k, err1 := hex.DecodeString(f[1])
			v := []byte{}
			var err2 error
			if len(f) > 2 {
				v, err2 = hex.DecodeString(f[2])
			}
			if err1 == nil && err2 == nil && len(k) > 0 && len(p.keys) < 32 {
				if _, dup := p.app[string(k)]; !dup {
					p.keys = append(p.keys, string(k))
				}
				p.app[string(k)] = string(v)
			}
		}
	}
	w.friends.mu.Lock()
	w.friends.m[me.PID] = p
	w.friends.mu.Unlock()
	w.recordFestVote(me.PID, p.app)
	var kv []string
	for _, k := range p.keys {
		kv = append(kv, k+"="+p.app[k])
	}
	log.Printf("[friends] pid %d presence: play %v %s", me.PID, p.play, strings.Join(kv, " "))
	rw.WriteHeader(http.StatusNoContent)
}

// All accounts, by PID.
func (s *Store) All() []Account {
	s.mu.Lock()
	defer s.mu.Unlock()
	out := make([]Account, 0, len(s.byNSA))
	for _, a := range s.byNSA {
		out = append(out, *a)
	}
	sort.Slice(out, func(i, j int) bool { return out[i].PID < out[j].PID })
	return out
}

// ---- profile images: avatars.go

func (w *Web) avatar(rw http.ResponseWriter, r *http.Request) {
	if w.gameAccount(rw, r) == nil {
		return
	}
	nsa := r.PathValue("nsa")
	var acc *Account
	for _, a := range w.store.All() {
		if a.NSAID == nsa {
			a := a
			acc = &a
			break
		}
	}
	if acc == nil {
		http.NotFound(rw, r)
		return
	}
	jpg := w.avatarJPEG(acc)
	rw.Header().Set("Content-Type", "image/jpeg")
	rw.Write(jpg)
}
