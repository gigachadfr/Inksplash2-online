package main

import (
	"bytes"
	"encoding/hex"
	"os"
	"strings"
	"testing"

	"inksplash2/server/nex"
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
	src.Attribs[4] = 1
	if cr.matchesLoose(s, src, 1) {
		t.Fatal("loose match must keep attributes 0-4")
	}
	src.Attribs[4] = 4279437056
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
