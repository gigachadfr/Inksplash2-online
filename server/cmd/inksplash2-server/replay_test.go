package main

import (
	"bytes"
	"compress/zlib"
	"encoding/binary"
	"fmt"
	"math"
	"net/http"
	"net/http/httptest"
	"os"
	"reflect"
	"testing"
	"time"
)

// bitWriter: the other way round of bitReader
type bitWriter struct {
	b  []byte
	at int
}

func (w *bitWriter) bits(v uint64, n int) {
	for i := 0; i < n; i++ {
		if w.at&7 == 0 {
			w.b = append(w.b, 0)
		}
		w.b[w.at>>3] |= byte(v>>i&1) << (w.at & 7)
		w.at++
	}
}
func (w *bitWriter) align() { w.at = len(w.b) * 8 }
func (w *bitWriter) signed(v float64, n int, max float64) {
	top := uint64(1) << (n - 1)
	q := uint64(math.Round(math.Abs(v) / max * float64(top-1)))
	if v < 0 {
		q |= top
	}
	w.bits(q, n)
}

// madeReplay writes a replay as the game does: whole coordinates for each player's first position, differences after that
func madeReplay(f *replayFile) []byte {
	w := &bitWriter{}
	w.bits(1, 16)
	w.bits(uint64(uint32(f.App)), 32)
	w.bits(uint64(f.StageID), 32)
	w.bits(uint64(f.Rule+1), 3)
	w.bits(f.Recorder, 64)
	w.bits(uint64(len(f.Players)), 8)
	w.bits(uint64(f.Frames), 16)
	w.bits(uint64(len(f.Stage)+1), 16)
	for _, c := range []byte(f.Stage + "\x00") {
		w.bits(uint64(c), 8)
	}
	w.bits(uint64(f.Session), 32)
	w.bits(f.Start, 64)
	w.align()
	for _, p := range f.Players {
		w.bits(uint64(p.Team+1), 2)
		w.bits(p.Account, 64)
		w.bits(uint64(p.Slot), 4)
		for _, v := range append([]uint32{p.Weapon}, p.Gear[:]...) {
			w.bits(uint64(v), 32)
		}
	}
	for _, p := range f.Players {
		for _, n := range []int{len(p.Pos), len(p.Painted), len(p.Ink), len(p.Special)} {
			w.bits(uint64(n), 16)
		}
		last := replayKey{}
		for i, k := range p.Pos {
			w.bits(uint64(k.F-last.F)&255, 8)
			if i == 0 {
				w.bits(0, 3)
				for _, v := range []float64{k.X, k.Y, k.Z} {
					w.signed(v, 12, 1000)
				}
			} else {
				w.bits(1, 3) // (10 bits, up to 250 units)
				for _, v := range []float64{k.X - last.X, k.Y - last.Y, k.Z - last.Z} {
					w.signed(v, 10, 250)
				}
			}
			w.align()
			last = k
		}
		for _, v := range p.Painted {
			w.bits(uint64(v.F), 16)
			w.bits(uint64(v.V/10), 9)
		}
		for _, l := range [][]replayVal{p.Ink, p.Special} {
			for _, v := range l {
				w.bits(uint64(v.F), 16)
				w.bits(uint64(math.Round(v.V*127)), 7)
			}
		}
		w.align()
	}
	for _, kind := range []string{"hit", "death", "water", "spawn", "special", "rule", "special_end"} {
		var l []replayEvent
		for _, e := range f.Events {
			if e.Type == kind || (kind == "water" && e.Type == "out") {
				l = append(l, e)
			}
		}
		w.bits(uint64(len(l)), 16)
		for _, e := range l {
			w.bits(uint64(e.F), 16)
			switch kind {
			case "hit":
				w.bits(uint64(e.Slot), 4)
				w.bits(uint64(e.Other), 4)
				w.bits(uint64(e.Cause), 32)
				w.bits(uint64(math.Round(float64(e.Value)*1023/1000)), 10)
			case "death":
				w.bits(uint64(e.Other), 4)
				w.bits(uint64(e.Slot), 4)
				w.bits(uint64(e.Cause), 32)
			default:
				w.bits(uint64(e.Slot), 4)
			}
			switch {
			case e.Type == "out":
				w.bits(1, 1)
			case e.Type == "water":
				w.bits(0, 1)
			case kind == "spawn":
				for _, v := range []float64{e.At.X, e.At.Y, e.At.Z} {
					w.signed(v, 12, 1000)
				}
			case kind == "rule":
				w.bits(uint64(e.Value), 4)
			}
			w.align()
		}
	}
	var z bytes.Buffer
	c := zlib.NewWriter(&z)
	c.Write(w.b)
	c.Close()
	return z.Bytes()
}

func testReplay(recorder uint64) *replayFile {
	f := &replayFile{Version: 1, App: 5, StageID: 4, Rule: 0, Recorder: recorder, Frames: 900, Stage: "Fld_Upland00_Vss", Session: 77, Start: 1234567,
		Players: []replayTrack{
			{Team: 0, Account: 1001, Slot: 0, Weapon: 40, Gear: [3]uint32{1, 2, 3}},
			{Team: 1, Account: 1002, Slot: 1, Weapon: 0, Gear: [3]uint32{4, 5, 6}},
		},
		Events: []replayEvent{
			{F: 300, Type: "hit", Slot: 0, Other: 1, Cause: 3<<24 | 40, Value: 280},
			{F: 320, Type: "death", Slot: 1, Other: 0, Cause: 3<<24 | 40},
			{F: 700, Type: "water", Slot: 0, Other: -1},
			{F: 710, Type: "special", Slot: 1, Other: -1},
			{F: 710, Type: "rule", Slot: 1, Other: -1, Value: 6},
			{F: 800, Type: "special_end", Slot: 1, Other: -1},
			{F: 860, Type: "out", Slot: 1, Other: -1},
			{F: 880, Type: "spawn", Slot: 0, Other: -1, At: replayKey{X: 100, Y: 20, Z: -500}},
		}}
	for i := range f.Players {
		p := &f.Players[i]
		s := float64(1 - 2*i)
		// (stretches 0-255, 256-512: the second one starts a frame later, and has a gap of 256 frames)
		for _, k := range []replayKey{{F: 0, X: 340 * s, Z: -525 * s}, {F: 100, X: 340 * s, Y: 10, Z: -400 * s}, {F: 255, X: 200 * s, Y: 10, Z: -300 * s}, {F: 256, X: 200 * s, Y: 10, Z: -299 * s}, {F: 512, X: 100 * s, Z: -250 * s}, {F: 513, X: 100 * s, Z: -250 * s}, {F: 768, X: 50 * s, Z: -200 * s}} {
			p.Pos = append(p.Pos, k)
		}
		p.Painted = []replayVal{{0, 0}, {256, 120}, {513, 300}}
		p.Special = []replayVal{{0, 0}, {255, .5}, {256, .5}, {512, 1}, {513, 1}, {768, 0}}
		p.Ink = []replayVal{{0, 1}, {400, 0}}
	}
	return f
}

func TestReplayFile(t *testing.T) {
	want := testReplay(1001)
	got, err := decodeReplay(madeReplay(want))
	if err != nil {
		t.Fatal(err)
	}
	if got.Stage != want.Stage || got.StageID != 4 || got.Rule != 0 || got.Frames != 900 || got.Recorder != 1001 || got.Session != 77 || got.Start != 1234567 {
		t.Errorf("header: %+v", got)
	}
	if !reflect.DeepEqual(got.Events, want.Events) {
		if len(got.Events) != len(want.Events) {
			t.Fatalf("%d events, want %d", len(got.Events), len(want.Events))
		}
		for i := range want.Events {
			g, w := got.Events[i], want.Events[i]
			if math.Abs(g.At.X-w.At.X)+math.Abs(g.At.Y-w.At.Y)+math.Abs(g.At.Z-w.At.Z) < 2 {
				g.At = w.At
			}
			if g != w {
				t.Errorf("event %d: %+v, want %+v", i, g, w)
			}
		}
	}
	for i, p := range got.Players {
		w := want.Players[i]
		if p.Team != w.Team || p.Account != w.Account || p.Slot != w.Slot || p.Weapon != w.Weapon || p.Gear != w.Gear || !reflect.DeepEqual(p.Painted, w.Painted) {
			t.Errorf("player %d: %+v", i, p)
		}
		for j, k := range p.Pos {
			if q := w.Pos[j]; k.F != q.F || math.Abs(k.X-q.X) > 2 || math.Abs(k.Y-q.Y) > 2 || math.Abs(k.Z-q.Z) > 2 {
				t.Errorf("player %d position %d: %+v, want %+v", i, j, k, q)
			}
		}
	}
	good := madeReplay(want)
	for _, bad := range [][]byte{nil, []byte("not a replay"), good[:len(good)/2]} {
		if _, err := decodeReplay(bad); err == nil {
			t.Errorf("%d bytes accepted", len(bad))
		}
	}
}

func TestPositionFramesUnknownLayout(t *testing.T) {
	if got := positionFrames([]int{0, 10, 20}, nil, nil); !reflect.DeepEqual(got, []int{0, 10, 30}) {
		t.Error(got)
	}
	if got := positionFrames(nil, nil, nil); len(got) != 0 {
		t.Error(got)
	}
}

func storedUpload(t *testing.T, s *replayStore, owner uint64, start time.Time) *replayUpload {
	t.Helper()
	u := &replayUpload{ID: s.next, Owner: owner, Token: fmt.Sprint("token", s.next), Start: start, Session: 77, StageID: 4, Stage: "Fld_Upland00_Vss",
		Slots: []replaySlot{{Account: 1001, Name: "Ann"}, {Account: 1002, Name: "Bob"}}}
	s.next++
	s.all[u.ID] = u
	return u
}

func madeInk(side int, pictures ...[]uint64) []byte {
	b := binary.LittleEndian.AppendUint16([]byte("INK1"), uint16(side))
	b = binary.LittleEndian.AppendUint16(b, uint16(len(pictures)))
	for i, runs := range pictures {
		var r []byte
		for _, v := range runs {
			r = binary.AppendUvarint(r, v)
		}
		b = binary.LittleEndian.AppendUint16(b, uint16(60*i))
		b = binary.LittleEndian.AppendUint32(b, uint32(len(r)))
		b = append(b, r...)
	}
	return b
}

func TestReplayUploads(t *testing.T) {
	s := openReplayStore(t.TempDir())
	start := time.Date(2026, 12, 24, 5, 0, 0, 0, time.UTC)
	a, b := storedUpload(t, s, 1, start), storedUpload(t, s, 2, start.Add(3*time.Second))
	other := storedUpload(t, s, 1, start.Add(10*time.Minute))
	mux := http.NewServeMux()
	mux.HandleFunc("/ds/log/{id}/{token}", s.upload)
	mux.HandleFunc("POST /ds/log/{id}/{token}/ink", s.uploadInk)
	mux.HandleFunc("POST /ds/log/{id}/{token}/colours", s.uploadColours)
	mux.HandleFunc("POST /ds/log/{id}/{token}/moves", s.uploadMoves)
	send := func(path string, body []byte) int {
		rec := httptest.NewRecorder()
		mux.ServeHTTP(rec, httptest.NewRequest("POST", path, bytes.NewReader(body)))
		return rec.Code
	}
	at := func(u *replayUpload) string { return fmt.Sprintf("/ds/log/%d/%s", u.ID, u.Token) }
	if c := send(fmt.Sprintf("/ds/log/%d/wrong", a.ID), madeReplay(testReplay(1001))); c != 404 {
		t.Error("wrong token:", c)
	}
	for _, u := range []*replayUpload{a, b, other} {
		if c := send(at(u), madeReplay(testReplay(1000+u.Owner))); c != 204 {
			t.Error("upload:", c)
		}
		if c := send(at(u), []byte("again")); c != 404 {
			t.Error("a second upload:", c)
		}
	}
	if l := s.battle(b.ID); len(l) != 2 || l[0].ID != a.ID || l[1].ID != b.ID {
		t.Errorf("battle: %+v", l)
	}
	if l := s.battle(other.ID); len(l) != 1 {
		t.Errorf("another battle: %+v", l)
	}
	if u := s.find(2, start.Add(3*time.Second), 4); u == nil || u.ID != a.ID {
		t.Errorf("find: %+v", u)
	}
	if u := s.find(2, start.Add(3*time.Second), 5); u != nil {
		t.Errorf("another stage: %+v", u)
	}

	// the ink: 16 x 16 cells, everything of the first team's, then half of it the other one's
	one, two := madeInk(16, []uint64{256<<2 | 1}), madeInk(16, []uint64{256<<2 | 1}, []uint64{128<<2 | 3, 128<<2 | 2})
	for name, bad := range map[string][]byte{"empty": nil, "short": two[:len(two)-1], "long": append(append([]byte{}, two...), 0), "too few cells": madeInk(16, []uint64{255<<2 | 1}),
		"too many": madeInk(16, []uint64{257<<2 | 1}), "no run": madeInk(16, []uint64{0, 256<<2 | 1})} {
		if c := send(at(a)+"/ink", bad); c != 400 {
			t.Errorf("%s ink: %d", name, c)
		}
	}
	kept := func() (ids []uint64) {
		for _, u := range []*replayUpload{a, b, other} {
			_, err := os.Stat(s.path(u.ID, "ink"))
			if (err == nil) != (u.Ink > 0) {
				t.Errorf("%d: %d pictures, file: %v", u.ID, u.Ink, err)
			}
			if u.Ink > 0 {
				ids = append(ids, u.ID)
			}
		}
		return
	}
	if c := send(at(a)+"/ink", one); c != 204 || !reflect.DeepEqual(kept(), []uint64{a.ID}) {
		t.Error("ink:", c, kept())
	}
	if c := send(at(b)+"/ink", two); c != 204 || !reflect.DeepEqual(kept(), []uint64{b.ID}) { // (more pictures: replaces it)
		t.Error("longer ink:", c, kept())
	}
	if c := send(at(a)+"/ink", one); c != 204 || !reflect.DeepEqual(kept(), []uint64{b.ID}) { // (fewer: not kept)
		t.Error("shorter ink:", c, kept())
	}
	if u := inkOf(s.battle(a.ID)); u == nil || u.ID != b.ID {
		t.Errorf("inkOf: %+v", u)
	}
	if again := openReplayStore(s.dir); len(again.all) != 3 || again.all[b.ID].Ink != 2 || again.next != s.next {
		t.Error("not read back")
	}

	// the teams' colours, as each console showed them
	for body, want := range map[string]int{"FF4FA3 C6F432": 204, "ff4fa3 C6F432": 400, "FF4FA3": 400, "": 400, "FF4FA3 C6F432 000000": 400} {
		if c := send(at(other)+"/colours", []byte(body)); c != want {
			t.Errorf("colours %q: %d", body, c)
		}
	}
	if c := send(fmt.Sprintf("/ds/log/%d/wrong/colours", a.ID), []byte("FF4FA3 C6F432")); c != 404 {
		t.Error("colours, wrong token:", c)
	}
	send(at(a)+"/colours", []byte("112233 445566"))
	if c := coloursOf(s.battle(b.ID)); !reflect.DeepEqual(c, []string{"#112233", "#445566"}) {
		t.Error("colours:", c)
	}
	if c := coloursOf([]replayUpload{{Colours: "000000 111111"}, {}, {Colours: "AABBCC 445566"}, {Colours: "AABBCC 445566"}}); !reflect.DeepEqual(c, []string{"#aabbcc", "#445566"}) {
		t.Error("most common colours:", c)
	}
	if c := coloursOf([]replayUpload{{}}); c != nil {
		t.Error("no colours:", c)
	}

	// ink without its play log does not stand in the way of another console's
	c, d := storedUpload(t, s, 1, start.Add(time.Hour)), storedUpload(t, s, 2, start.Add(time.Hour))
	send(at(c)+"/ink", two)
	send(at(d), madeReplay(testReplay(1002)))
	if code := send(at(d)+"/ink", one); code != 204 || c.Ink != 0 || d.Ink != 1 {
		t.Error("ink of a battle without its first play log:", code, c.Ink, d.Ink)
	}
	if u := inkOf(s.battle(d.ID)); u == nil || u.ID != d.ID {
		t.Errorf("inkOf: %+v", u)
	}
}

func TestMergeReplay(t *testing.T) {
	f1, f2 := testReplay(1001), testReplay(1002)
	f2.Players[1].Pos[0].X = -333 // (Bob's own console is the one that knows best)
	ups := []replayUpload{{Slots: []replaySlot{{Account: 1001, Name: "Ann"}, {Account: 1002, Name: "Bob"}, {Account: 1003, Name: "Cid"}}}, {}}
	v := mergeReplay(ups, []*replayFile{f1, f2})
	if len(v.Players) != 3 || v.Players[1].Name != "Bob" || v.Players[1].Pos[0][1] != -333 || v.Players[0].Pos[0][1] != 340 {
		t.Fatalf("%+v", v.Players)
	}
	if p := v.Players[2]; p.Team != -1 || len(p.Pos) != 0 || p.Name != "Cid" {
		t.Errorf("not recorded: %+v", p)
	}
	n := map[string]int{}
	for i, e := range v.Events {
		n[e.Type]++
		if i > 0 && e.F < v.Events[i-1].F {
			t.Error("events out of order")
		}
	}
	if n["death"] != 1 || n["hit"] != 1 || n["rule"] != 0 {
		t.Error("events counted twice or not at all:", n)
	}
}
