package main

import (
	"bytes"
	"encoding/hex"
	"os"
	"runtime"
	"slices"
	"strconv"
	"strings"
	"testing"
	"time"

	"inksplash2/server/nex"
	"inksplash2/server/prudp"
)

func TestSessionRoundTrip(t *testing.T) {
	h, err := os.ReadFile(os.Getenv("AM40"))
	if err != nil {
		t.Skip("no capture")
	}
	b, _ := hex.DecodeString(strings.TrimSpace(string(h)))
	r := nex.NewReader(b)
	_, p := r.Struct()
	start := p.Remaining()
	all := p.Rest()
	p = nex.NewReader(all)
	s := readSession(p)
	used := start - p.Remaining()
	var w nex.Writer
	writeSession(&w, s)
	if !bytes.Equal(w.B, all[:used]) {
		t.Fatalf("mismatch\n got %x\nwant %x", w.B, all[:used])
	}
	p.ListPID()
	p.U32()
	p.U32()
	_ = p.String()
	p.U16()
	n := int(p.U32())
	for i := 0; i < n; i++ {
		c := readCriteria(p)
		t.Logf("criteria %+v matches own session: %v", c, c.matches(s, 1))
	}
	p.ListU32()
	p.RawStruct()
	if p.Err() != nil || p.Remaining() != 0 {
		t.Fatalf("parse error %v, %d left", p.Err(), p.Remaining())
	}
}

func TestMatchesLoose(t *testing.T) {
	src := &Session{GameMode: 0, Attribs: []uint32{0, 0, 0, 0, 4279437056, 0}, MaxP: 8}
	s := &Session{GameMode: 0, Attribs: []uint32{0, 0, 0, 0, 4279437056, 20}, MaxP: 8, Open: true, Participants: []uint64{1001}}
	cr := criteria{Attribs: []string{"", "", "", "", "4279437056", "0"}, VacantOnly: true, ExcludeLocked: true}
	if cr.matches(s, 1) {
		t.Fatal("strict match should fail on attribute 5")
	}
	if !cr.matchesLoose(s, src, 1) {
		t.Fatal("loose match should accept attribute 5 difference")
	}
	src.Attribs[4], cr.Attribs[4] = 1, "1" // (another version: it searches for its own)
	if cr.matchesLoose(s, src, 1) {
		t.Fatal("loose match must keep attributes 0-4")
	}
	cr.Attribs[4] = ""
	if cr.matchesLoose(s, src, 1) {
		t.Fatal("loose match must keep attributes 0-4 the search does not ask for")
	}
	src.Attribs[4], cr.Attribs[4] = 4279437056, "4279437056"
	s.Open = false
	if cr.matchesLoose(s, src, 1) {
		t.Fatal("loose match must keep the lock rule")
	}
}

func TestURLKey(t *testing.T) {
	reg := "prudp:/address=192.168.1.200;port=4;Pl=3;Tpt=2;natf=0;natm=0;pmp=0;sid=30;upnp=0"
	old := "prudp:/address=192.168.1.200;port=4;PID=1001;Pl=3;RVCID=2;Tpt=2;natf=0;natm=0;pmp=0;sid=30;upnp=0"
	if urlKey(reg) != urlKey(old) {
		t.Fatalf("%s != %s", urlKey(reg), urlKey(old))
	}
	if urlKey(reg) == urlKey(strings.Replace(old, "port=4", "port=53131", 1)) {
		t.Fatal("port must be part of the key")
	}
	if withParam(old, "PID", "9") != old || withParam(reg, "PID", "9") != reg+";PID=9" {
		t.Fatal("withParam")
	}
}

// A Salmon Run private job host's UpdateMatchmakeSessionPart (captured 2026-11-28).
func TestSessionPart(t *testing.T) {
	b, _ := hex.DecodeString("006e00000007000000c1410000060000000000000000000000000000000000000089c2b84c01000000000000000000001a0000000200000001000004010000040040525600062800000000000000e058f8aa1f00000001000000000000010000ffffffff010000005f00000000000000010000")
	r := nex.NewReader(b)
	u := readSessionPart(r)
	if r.Err() != nil || r.Remaining() != 0 {
		t.Fatalf("err %v, %d bytes left", r.Err(), r.Remaining())
	}
	t.Logf("%+v", u)
	if u.GID != 7 || u.Flags != 0x41c1 || len(u.Attribs) != 6 {
		t.Fatalf("bad parse %+v", u)
	}
	if m := mergeParam(u.Param, u.Param); !bytes.Equal(m, u.Param) {
		t.Fatalf("merge with itself changed the param:\n%x\n%x", m, u.Param)
	}
	s := &Session{ID: 7, GameMode: 20, MinP: 2, MaxP: 4}
	u.apply(s)
	if s.GameMode != 20 || s.MaxP != 4 || s.Started == 0 || !bytes.Equal(s.Param, u.Param) {
		t.Fatalf("bad apply %+v", s)
	}
}

// Splatfest, as the game searches (2026-12-25): teams of one camp first (mode 3, attribute 3 = 2 + camp), then the team's
// host looks for the other camp's team (mode 13) with its team mates as additional participants.
func TestFestivalMatchmaking(t *testing.T) {
	a := &App{}
	a.mm.sessions = map[uint32]*Session{}
	const ver = 319760146
	want := func(mode, camp string) []criteria {
		return []criteria{{GameMode: mode, Attribs: []string{"", "", "", camp, "319760146", "0"}, VacantOnly: true, ExcludeLocked: true}}
	}
	team := func(pid uint64, camp uint32, own string) *Session {
		src := &Session{GameMode: 3, Attribs: []uint32{0, 0, 0, camp, ver, 0}, MinP: 1, MaxP: 4, Open: true, Flags: 0xa10}
		return a.autoMatchmake(&prudp.Conn{PID: pid}, src, want("3", own), "", 1, nil, 0)
	}
	versus := func(pid uint64, camp uint32, other string, mates []uint64, gid uint32) *Session {
		src := &Session{GameMode: 13, Attribs: []uint32{0, 0, 0, camp, ver, 0}, MinP: 1, MaxP: 8, Open: true, Flags: 0xa10}
		return a.autoMatchmake(&prudp.Conn{PID: pid}, src, want("13", other), "", 1, mates, gid)
	}
	s1 := team(1, 3, "3")
	if s := team(2, 3, "3"); s != s1 {
		t.Fatal("same camp: one team")
	}
	g1 := team(11, 2, "2")
	if g1 == s1 {
		t.Fatal("the camps must not share a team")
	}
	x1 := team(21, 3, "3") // joins the open Sukuna team
	if x1 != s1 {
		t.Fatal("third player of the camp: same team")
	}
	v := versus(1, 3, "2", []uint64{2, 21, 99}, s1.ID) // (99 is not in the team)
	if !slices.Equal(v.Participants, []uint64{1, 2, 21}) {
		t.Fatalf("the whole team, and only it, joins: %v", v.Participants)
	}
	if !slices.Equal(s1.Participants, []uint64{1, 2, 21}) || a.mm.sessions[s1.ID] == nil {
		t.Fatalf("the team stays together: %v", s1.Participants)
	}
	s2 := &Session{ID: 500, GameMode: 3, Participants: []uint64{31, 32}, Owner: 31, Flags: 0xa10}
	a.mm.sessions[500] = s2
	if w := versus(31, 3, "2", []uint64{32}, 500); w == v {
		t.Fatal("two teams of one camp must not meet when the search asks for the other camp")
	}
	if w := versus(11, 2, "3", nil, g1.ID); w != v || len(v.Participants) != 4 {
		t.Fatalf("the other camp joins the fuller session: %v", v.Participants)
	}
	if a.mm.sessions[g1.ID] != g1 || !slices.Equal(g1.Participants, []uint64{11}) {
		t.Fatal("a team of one keeps its session too: its host goes back to it after the battle")
	}
	team(11, 2, "2") // a new search: the old team is over
	if a.mm.sessions[g1.ID] == g1 || slices.Contains(v.Participants, 11) {
		t.Fatal("a new search leaves the old team and the old battle")
	}
}

// Two teams closed in the same second: the second search waits until the first host opens its session.
func TestFestivalTeamsAtTheSameTime(t *testing.T) {
	a := &App{rmc: map[uint16]map[uint32]rmcMethod{}}
	a.registerMatchmaking()
	search := func(pid uint64, camp uint32, other string) *Session {
		src := &Session{GameMode: 13, Attribs: []uint32{0, 0, 0, camp, 7, 0}, MinP: 1, MaxP: 8, Flags: 0xa10} // (closed)
		cr := criteria{GameMode: "13", Attribs: []string{"", "", "", other, "7", "0"}, VacantOnly: true, ExcludeLocked: true}
		return a.autoMatchmake(&prudp.Conn{PID: pid}, src, []criteria{cr}, "", 1, nil, 0)
	}
	first := search(1, 3, "2")
	t0 := time.Now()
	if same := search(2, 3, "2"); same == first || time.Since(t0) > time.Second {
		t.Fatal("another team of the same camp: its own session, without waiting")
	}
	time.AfterFunc(200*time.Millisecond, func() {
		var w nex.Writer
		a.rmc[protoMatchmakeExtension][2].fn(&prudp.Conn{PID: 1}, nex.NewReader([]byte{byte(first.ID), 0, 0, 0}), &w)
	})
	if s := search(3, 2, "3"); s != first {
		t.Fatalf("the other camp made session %d instead of joining %d", s.ID, first.ID)
	}
	a.mm.mu.Lock()
	defer a.mm.mu.Unlock()
	if !slices.Equal(first.Participants, []uint64{1, 3}) {
		t.Fatalf("players: %v", first.Participants)
	}
}

// A team of several players opens its session about 10 s after it made it: a team that searches in between, however late,
// waits for it (live, 2026-12-25: two teams of two, 7 s then 5 s apart, never met). One that leaves meanwhile gets nothing.
func TestFestivalTeamOpensLate(t *testing.T) {
	a := &App{rmc: map[uint16]map[uint32]rmcMethod{}}
	a.registerMatchmaking()
	defer func(o, w time.Duration) { openingWait, teamOpeningWait = o, w }(openingWait, teamOpeningWait)
	openingWait, teamOpeningWait = 20*time.Millisecond, 3*time.Second
	gather := func(camp uint32, pids ...uint64) *Session {
		a.mm.mu.Lock()
		defer a.mm.mu.Unlock()
		s := a.createLocked(&Session{GameMode: 3, Attribs: []uint32{0, 0, 0, camp, 7, 0}, MinP: 1, MaxP: 4}, pids[0])
		for _, p := range pids {
			a.joinLocked(s, p, "", 1)
		}
		return s
	}
	versus := func(team *Session, camp uint32, other string, five uint32) *Session {
		src := &Session{GameMode: 13, Attribs: []uint32{0, 0, 0, camp, 7, five}, MinP: 1, MaxP: 8, Flags: 0xa10} // (closed)
		cr := criteria{GameMode: "13", Attribs: []string{"", "", "", other, "7", strconv.Itoa(int(five))}, VacantOnly: true, ExcludeLocked: true}
		return a.autoMatchmake(&prudp.Conn{PID: team.Owner}, src, []criteria{cr}, "", 1, slices.Clone(team.Participants), team.ID)
	}
	alpha, bravo, late := gather(2, 1, 2), gather(3, 3, 4), gather(3, 5, 6)
	first := versus(alpha, 2, "3", 0)
	time.Sleep(3 * openingWait)
	time.AfterFunc(100*time.Millisecond, func() { // the late team's host gives up
		a.mm.mu.Lock()
		defer a.mm.mu.Unlock()
		a.leaveAllLocked(5, 0)
	})
	time.AfterFunc(400*time.Millisecond, func() {
		var w nex.Writer
		a.rmc[protoMatchmakeExtension][2].fn(&prudp.Conn{PID: 1}, nex.NewReader([]byte{byte(first.ID), 0, 0, 0}), &w)
	})
	gone := make(chan *Session)
	go func() { gone <- versus(late, 3, "2", 0) }()
	if s := versus(bravo, 3, "2", 10); s != first {
		t.Fatalf("the other team got %+v instead of session %d", s, first.ID)
	}
	if s := <-gone; s != nil {
		t.Fatalf("a team whose host left was put in session %d", s.ID)
	}
	a.mm.mu.Lock()
	defer a.mm.mu.Unlock()
	if !slices.Equal(first.Participants, []uint64{1, 2, 3, 4}) {
		t.Fatalf("players: %v", first.Participants)
	}
}

// A search that waits does not hold back the connection's other messages.
func TestSearchBesideTheConnection(t *testing.T) {
	a := &App{rmc: map[uint16]map[uint32]rmcMethod{}}
	a.registerMatchmaking()
	if !a.rmc[protoMatchmakeExtension][40].side || !a.rmc[protoMatchmakeExtension][15].side || a.rmc[protoMatchmakeExtension][2].side {
		t.Fatal("only the two searches run beside the connection")
	}
	started, release, ended := make(chan []byte), make(chan bool), make(chan bool)
	a.handle(200, 1, "test", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		defer close(ended)
		<-release
		started <- []byte{r.U8()}
		runtime.Goexit() // (no answer: this connection has no socket)
		return 0
	})
	a.beside(200, 1)
	msg := []byte{0, 0, 0, 0, 0x80 | 0x7f, 200, 0, 1, 0, 0, 0, 1, 0, 0, 0, 42}
	msg[0] = byte(len(msg) - 4)
	a.dispatch(&prudp.Conn{PID: 1}, msg) // (returns while the method waits)
	msg[len(msg)-1] = 0                  // (the connection may reuse its buffer)
	close(release)
	if b := <-started; b[0] != 42 {
		t.Fatalf("parameters changed under the search: %v", b)
	}
	<-ended
}

// A versus session whose host accepts its own camp after 20 s stays open to the other camp; groups (4 / 5) meet single players (2 / 3).
func TestFestivalCamps(t *testing.T) {
	a := &App{rmc: map[uint16]map[uint32]rmcMethod{}}
	a.registerMatchmaking()
	search := func(pid uint64, camp uint32, other string) *Session {
		src := &Session{GameMode: 13, Attribs: []uint32{0, 0, 0, camp, 7, 0}, MinP: 1, MaxP: 8, Open: true, Flags: 0xa10}
		cr := criteria{GameMode: "13", Attribs: []string{"", "", "", other, "7", "0"}, VacantOnly: true, ExcludeLocked: true}
		return a.autoMatchmake(&prudp.Conn{PID: pid}, src, []criteria{cr}, "", 1, nil, 0)
	}
	red := search(1, 3, "2")
	if search(2, 3, "2") == red {
		t.Fatal("same camp at once")
	}
	a.leave(2)
	var w nex.Writer // ModifyCurrentGameAttribute as the game sends it after 20 s: attribute "4", numbered from 1
	a.rmc[protoMatchmakeExtension][8].fn(&prudp.Conn{PID: 1}, nex.NewReader([]byte{byte(red.ID), 0, 0, 0, 4, 0, 0, 0, 2, 0, 0, 0}), &w)
	if !slices.Equal(red.Attribs, []uint32{0, 0, 0, 2, 7, 0}) {
		t.Fatalf("attributes: %v", red.Attribs)
	}
	if search(3, 2, "3") != red {
		t.Fatal("the other camp does not find the session any more")
	}
	if search(4, 3, "2") != red {
		t.Fatal("the same camp must find it after 20 s")
	}
	if search(5, 4, "5") != red {
		t.Fatal("a group of the other camp must meet single players")
	}
	a.leave(1, 3, 4, 5)
	challenge := func(pid uint64, camp uint32, other string) *Session {
		src := &Session{GameMode: 12, Attribs: []uint32{0, 0, 0, camp, 7, 10}, MinP: 1, MaxP: 8, Open: true, Flags: 0xa10}
		cr := criteria{GameMode: "12", Attribs: []string{"", "", "", other, "7", "10"}, VacantOnly: true, ExcludeLocked: true}
		return a.autoMatchmake(&prudp.Conn{PID: pid}, src, []criteria{cr}, "", 1, nil, 0)
	}
	pro := challenge(1, 1, "0")
	if challenge(2, 1, "0") == pro || search(3, 2, "3") == pro {
		t.Fatal("challenge: same camp at once, or a normal battle's search")
	}
	a.leave(2, 3)
	pro.Attribs[campAttrib] = 0 // after 20 s
	if challenge(4, 0, "1") != pro || challenge(5, 1, "0") != pro {
		t.Fatal("challenge: both camps must find the session after 20 s")
	}
	a.leave(1, 4, 5)
	group := search(6, 5, "4")
	if search(7, 5, "4") == group || search(8, 3, "2") == group {
		t.Fatal("same camp at once (group)")
	}
	if search(9, 2, "3") == nil || !slices.Contains(a.sessionOf(9).Participants, 8) {
		t.Fatal("a single player prefers a session of its own kind")
	}
}

// A search right after a battle waits for the lobby to open again; during a battle, or for other modes, it does not.
func TestReopening(t *testing.T) {
	a := &App{rmc: map[uint16]map[uint32]rmcMethod{}}
	a.online.conns = map[uint64]*prudp.Conn{}
	a.registerMatchmaking()
	search := func(pid uint64, attr5 uint32) *Session {
		src := &Session{GameMode: 0, Attribs: []uint32{0, 0, 0, 0, 7, attr5}, MinP: 1, MaxP: 8, SystemType: 1, Open: true, Flags: 0xa10}
		cr := criteria{GameMode: "0", MinP: "1", MaxP: "8", SystemType: "1", Attribs: []string{"", "", "", "0", "7", strconv.Itoa(int(attr5))}, VacantOnly: true, ExcludeLocked: true}
		return a.autoMatchmake(&prudp.Conn{PID: pid}, src, []criteria{cr}, "", 1, nil, 0)
	}
	attr3 := func(s *Session, v byte) {
		var w nex.Writer
		a.rmc[protoMatchmakeExtension][8].fn(&prudp.Conn{PID: s.Owner}, nex.NewReader([]byte{byte(s.ID), 0, 0, 0, 4, 0, 0, 0, v, 0, 0, 0}), &w)
	}
	s := search(1, 20)
	if search(2, 30) != s {
		t.Fatal("two players of the same mode must meet")
	}
	attr3(s, 1)
	t0 := time.Now()
	alone := search(3, 20)
	if alone == s || time.Since(t0) > 500*time.Millisecond {
		t.Fatal("a session in battle must not take, nor delay, a search")
	}
	if n := a.othersFor(3); n != 2 {
		t.Fatalf("%d other players, want 2", n)
	}
	a.leave(3)
	(&sessionPart{Flags: partStarted}).apply(s) // the battle has ended
	go func() { time.Sleep(300 * time.Millisecond); attr3(s, 0) }()
	t0 = time.Now()
	if search(3, 20) != s || time.Since(t0) < 250*time.Millisecond {
		t.Fatal("the search must wait for the lobby to open again")
	}
	if n := a.othersFor(3); n != 0 {
		t.Fatalf("%d other players, want 0", n)
	}
	attr3(s, 1)
	(&sessionPart{Flags: partStarted}).apply(s)
	s.Over = s.Over.Add(-reopeningWait)
	if search(4, 20) == s {
		t.Fatal("a lobby that never opens again must not hold a search")
	}
}

func (a *App) sessionOf(pid uint64) *Session {
	for _, s := range a.mm.sessions {
		if slices.Contains(s.Participants, pid) {
			return s
		}
	}
	return nil
}

func (a *App) leave(pids ...uint64) {
	for _, p := range pids {
		a.leaveAllLocked(p, notifEnded)
	}
}
