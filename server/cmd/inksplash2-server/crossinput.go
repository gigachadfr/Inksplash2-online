package main

// Keyboard / mouse play and matchmaking. The game says at its start whether it runs in keyboard / mouse mode
// (INKSPLASH_KBM, the launcher's setting); each account has a "cross-device" setting (website, own profile). In the battles
// the server puts together, two players meet when both play on the same kind of controls, or when both have cross-device on.
// The setting is automatic until the player chooses: on when the game was started in keyboard / mouse mode, off otherwise.
// Not concerned: Salmon Run (nobody plays against anybody), private rooms, and joining a friend.
//
//	POST /api/input   (the game, with its account token) "kbm 1" or "kbm 0"; 204
//	POST /compte      (the website's form) cross = "" (automatic) | "on" | "off"

import (
	"bufio"
	"io"
	"log"
	"net/http"
	"strconv"
	"strings"
)

const coopMode = 20 // Salmon Run's game mode

// CrossOn: the cross-device setting in effect.
func (a *Account) CrossOn() bool { return a.Cross == "on" || a.Cross == "" && a.KBM }

type controls struct{ kbm, cross bool }

func (x controls) meets(y controls) bool { return x.kbm == y.kbm || x.cross && y.cross }

func (s *Store) controls(pid uint64) controls {
	s.mu.Lock()
	defer s.mu.Unlock()
	for _, a := range s.byNSA {
		if a.PID == pid {
			return controls{a.KBM, a.CrossOn()}
		}
	}
	return controls{}
}

// controlsAllow: these players and the session's may play together.
func (a *App) controlsAllow(s *Session, pids ...uint64) bool {
	if a.store == nil || s.GameMode == coopMode {
		return true
	}
	for _, q := range s.Participants {
		y := a.store.controls(q)
		for _, p := range pids {
			if p != q && !a.store.controls(p).meets(y) {
				return false
			}
		}
	}
	return true
}

// mayJoin: a player who joins a session by its id (a friend's, or a private room). A session the server put together keeps
// its players' choice, but for the joining player's own friends.
func (a *App) mayJoin(s *Session, pid uint64) bool {
	if a.store == nil || !s.Auto || s.GameMode == coopMode {
		return true
	}
	x := a.store.controls(pid)
	for _, q := range s.Participants {
		if q != pid && !x.meets(a.store.controls(q)) && (a.friends == nil || !a.friends(pid, q)) {
			return false
		}
	}
	return true
}

func (w *Web) inputReport(rw http.ResponseWriter, r *http.Request) {
	me := w.gameAccount(rw, r)
	if me == nil {
		return
	}
	sc := bufio.NewScanner(io.LimitReader(r.Body, 1024))
	for sc.Scan() {
		if f := strings.Fields(sc.Text()); len(f) == 2 && f[0] == "kbm" {
			kbm := f[1] == "1"
			if w.store.controls(me.PID).kbm != kbm {
				w.store.Update(me.PID, func(a *Account) { a.KBM = kbm })
			}
			c := w.store.controls(me.PID)
			log.Printf("[input] pid %d: keyboard / mouse %v, cross-device %v", me.PID, c.kbm, c.cross)
			rw.WriteHeader(http.StatusNoContent)
			return
		}
	}
	http.Error(rw, "bad request", http.StatusBadRequest)
}

type controlsView struct {
	Choice  string // "", "on", "off"
	KBM, On bool
}

// setCross: the player's cross-device choice; false when it is not one
func (w *Web) setCross(me *Account, v string) bool {
	if v != "" && v != "on" && v != "off" {
		return false
	}
	w.store.Update(me.PID, func(a *Account) { a.Cross = v })
	c := w.store.controls(me.PID)
	log.Printf("[input] pid %d: cross-device setting %q (keyboard / mouse %v, cross-device %v)", me.PID, v, c.kbm, c.cross)
	return true
}

func (w *Web) postAccount(rw http.ResponseWriter, r *http.Request) {
	me := w.checkForm(rw, r)
	if me == nil {
		return
	}
	if !w.setCross(me, r.PostFormValue("cross")) {
		http.Error(rw, "bad request", http.StatusBadRequest)
		return
	}
	w.flash(rw, tr(langOf(r), "cross.saved"))
	http.Redirect(rw, r, "/profil/"+strconv.FormatUint(me.PID, 10)+"#compte", http.StatusSeeOther)
}
