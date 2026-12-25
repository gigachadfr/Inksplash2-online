package main

import (
	"net/http"
	"net/http/httptest"
	"slices"
	"strings"
	"testing"
	"time"

	"inksplash2/server/prudp"
)

func controlsApp(t *testing.T) (*App, *Store) {
	st, err := OpenStore(t.TempDir())
	if err != nil {
		t.Fatal(err)
	}
	a := &App{rmc: map[uint16]map[uint32]rmcMethod{}, store: st}
	a.registerMatchmaking()
	return a, st
}

func player(t *testing.T, st *Store, name string, kbm bool, cross string) uint64 {
	acc, err := st.Ensure("discord:"+name, name, "")
	if err != nil {
		t.Fatal(err)
	}
	st.Update(acc.PID, func(a *Account) { a.KBM, a.Cross = kbm, cross })
	return acc.PID
}

func TestControlsMeet(t *testing.T) {
	a, st := controlsApp(t)
	pad, padOn, padOff := player(t, st, "pad", false, ""), player(t, st, "pad-on", false, "on"), player(t, st, "pad-off", false, "off")
	kbm, kbmOff := player(t, st, "kbm", true, ""), player(t, st, "kbm-off", true, "off")
	for _, c := range []struct {
		p, q uint64
		want bool
	}{
		{pad, padOn, true}, {pad, padOff, true}, {padOn, padOff, true}, // pads always meet
		{kbm, kbmOff, true},                     // so do keyboards
		{kbm, padOn, true},                      // both on (the keyboard by default)
		{kbm, pad, false}, {kbm, padOff, false}, // a pad is off by default
		{kbmOff, padOn, false}, {kbmOff, pad, false},
	} {
		for _, x := range [][2]uint64{{c.p, c.q}, {c.q, c.p}} {
			if got := a.controlsAllow(&Session{Participants: []uint64{x[0]}}, x[1]); got != c.want {
				t.Errorf("%s with %s: %v", st.ByPID(x[0]).Name, st.ByPID(x[1]).Name, got)
			}
		}
	}
	if !a.controlsAllow(&Session{GameMode: coopMode, Participants: []uint64{pad}}, kbm) {
		t.Error("Salmon Run is not concerned")
	}
}

func TestControlsMatchmaking(t *testing.T) {
	a, st := controlsApp(t)
	pad, padOn, kbm, kbm2 := player(t, st, "pad", false, ""), player(t, st, "pad-on", false, "on"), player(t, st, "kbm", true, ""), player(t, st, "kbm2", true, "off")
	search := func(pid uint64) *Session {
		src := &Session{Attribs: []uint32{0, 0, 0, 0, 7, 0}, MinP: 1, MaxP: 8, Open: true}
		cr := criteria{GameMode: "0", Attribs: []string{"", "", "", "", "7", "0"}, VacantOnly: true, ExcludeLocked: true}
		return a.autoMatchmake(&prudp.Conn{PID: pid}, src, []criteria{cr}, "", 1, nil, 0)
	}
	s1 := search(pad)
	s2 := search(kbm)
	if s1 == s2 {
		t.Fatal("a keyboard player was put with a pad player who does not accept it")
	}
	if s := search(padOn); s != s1 && s != s2 {
		t.Fatal("a pad player who accepts both made a third session")
	}
	a.mm.mu.Lock()
	a.leaveAllLocked(padOn, 0)
	a.joinLocked(s2, padOn, "", 1) // (with the keyboard player)
	a.mm.mu.Unlock()
	if s := search(kbm2); s == s1 || s == s2 {
		t.Fatal("a keyboard player with cross-device off was put with a pad player")
	}
	// a closed session of players it may not meet is not waited for
	t0 := time.Now()
	a.mm.mu.Lock()
	s1.Open = false
	a.mm.mu.Unlock()
	search(kbm)
	if time.Since(t0) > time.Second {
		t.Fatal("waited for a session it may not join")
	}
	// joining by id: refused among strangers, allowed with a friend and in a room a player opened
	s1.Participants = []uint64{pad}
	if a.mayJoin(s1, kbm) {
		t.Fatal("joined a searched session of a stranger")
	}
	a.friends = func(x, y uint64) bool {
		return slices.Contains([]uint64{x, y}, pad) && slices.Contains([]uint64{x, y}, kbm)
	}
	if !a.mayJoin(s1, kbm) || !a.mayJoin(&Session{Participants: []uint64{padOn, pad}}, kbm2) {
		t.Fatal("friends and private rooms are not concerned")
	}
}

func TestInputReport(t *testing.T) {
	_, st := controlsApp(t)
	pid := player(t, st, "p", false, "")
	w := &Web{store: st}
	send := func(body, token string) int {
		r := httptest.NewRequest("POST", "/api/input", strings.NewReader(body))
		r.Header.Set("Authorization", "Bearer "+token)
		rec := httptest.NewRecorder()
		w.inputReport(rec, r)
		return rec.Code
	}
	tok := st.IssueToken(st.ByPID(pid), time.Hour)
	if send("kbm 1\n", "x") != http.StatusUnauthorized || send("kbm 1\n", tok) != http.StatusNoContent {
		t.Fatal("report refused, or taken without a token")
	}
	if c := st.controls(pid); !c.kbm || !c.cross {
		t.Fatalf("started with keyboard and mouse: %+v", c)
	}
	send("kbm 0\n", tok)
	if c := st.controls(pid); c.kbm || c.cross {
		t.Fatalf("back to the pad: %+v", c)
	}
	st.Update(pid, func(a *Account) { a.Cross = "on" })
	if c := st.controls(pid); !c.cross {
		t.Fatal("the player's choice counts whatever the controls")
	}
	if send("nothing", tok) != http.StatusBadRequest {
		t.Fatal("nonsense accepted")
	}
}
