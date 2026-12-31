package main

import (
	"bytes"
	"encoding/binary"
	"fmt"
	"net/http"
	"reflect"
	"testing"
	"time"
)

// shiftFile: a recording as the game writes it (runtime/hle_cooprec.cpp): two players, one wave and the start of another,
// a Steelhead splatted at frame 700, both baskets, a golden egg.
type shiftFile struct{ bytes.Buffer }

func (s *shiftFile) put(v ...any) {
	for _, x := range v {
		binary.Write(&s.Buffer, binary.LittleEndian, x)
	}
}
func (s *shiftFile) at(x, y, z int) { s.put(int16(x*16), int16(y*16), int16(z*16)) }

func madeShift() []byte {
	s := &shiftFile{}
	s.WriteString("COR1")
	s.put(uint8(1), uint8(2), uint32(1798509600))
	for i, k := range []string{"CoopEnemySakelienBomber", "CoopIkuraBank", "CoopGoldenIkura"} {
		s.put(uint8('K'), uint8(i), uint8(len(k)))
		s.WriteString(k)
	}
	wave := func(f, n, from, to, quota int) {
		s.put(uint8('W'), uint16(f), uint8(n), uint16(from), uint16(to), uint16(quota))
	}
	count := func(f, slot, golden, power, down, used, weapon int) {
		s.put(uint8('C'), uint16(f), uint8(slot), uint16(golden), uint16(power), uint8(down), uint8(used), uint16(weapon), uint8(9))
	}
	walk := func(f, slot, state, x int) {
		s.put(uint8('L'), uint16(f), uint8(slot), uint8(state))
		s.at(x, 100, 50)
	}
	actor := func(f, id, kind, x, y int) {
		s.put(uint8('A'), uint16(f), uint16(id), uint8(kind), uint8('P'), uint16(f), uint16(id))
		s.at(x, y, 0)
	}
	wave(100, 0, 300, 1300, 5)
	count(100, 0, 0, 0, 0, 0, 40)
	count(100, 1, 0, 0, 0, 0, 1010)
	walk(100, 0, 1, 0)
	walk(100, 1, 2, 10) // (a state left by the shift before)
	walk(110, 1, 1, 10)
	actor(100, 1, 1, -300, 60)
	actor(100, 2, 1, 200, 150)
	actor(400, 3, 0, 500, 100)
	s.put(uint8('P'), uint16(800), uint16(3))
	s.at(400, 100, 0)
	s.put(uint8('G'), uint16(800), uint16(3))
	actor(800, 4, 2, 400, 100)
	walk(850, 0, 1|16, 380)
	s.put(uint8('G'), uint16(850), uint16(4))
	walk(900, 1, 2, 20)
	count(900, 1, 0, 0, 1, 0, 1010)
	walk(1000, 1, 1, 20)
	count(1000, 0, 1, 30, 0, 0, 40)
	s.put(uint8('B'), uint16(1000), uint16(1))
	wave(2500, 1, 2500, 8500, 7)
	count(2500, 0, 0, 30, 0, 0, 200) // (the eggs of the new wave)
	count(2550, 0, 2, 30, 0, 0, 200)
	walk(2600, 0, 1, 100)
	s.put(uint8('E'), uint16(2700))
	return s.Bytes()
}

func madeCoopUpload(rec, ink []byte, colours string) []byte {
	b := append([]byte("COS1"), binary.LittleEndian.AppendUint32(nil, uint32(len(rec)))...)
	c := make([]byte, 16)
	copy(c, colours)
	return append(append(append(b, c...), rec...), ink...)
}

func TestShiftRecording(t *testing.T) {
	good := madeShift()
	d, err := decodeCoop(good)
	if err != nil {
		t.Fatal(err)
	}
	if d.Own != 1 || d.Players != 2 || d.Frames != 2600 || len(d.Waves) != 2 || d.Start.Unix() != 1798509600 {
		t.Errorf("header: %+v", d)
	}
	if w := d.Waves[0]; w.Start != 200 || w.End != 1200 || w.Quota != 5 || !reflect.DeepEqual(w.Got, [][2]int{{900, 1}}) || w.Tide != -1 {
		t.Errorf("wave: %+v", w)
	}
	if s := d.Slots[0]; len(s.Pos) != 3 || s.Pos[1] != [4]float64{750, 380, 100, 50} || !reflect.DeepEqual(s.Carry, [][2]int{{0, 0}, {750, 1}, {2500, 0}}) {
		t.Errorf("player: %+v", s)
	}
	if c := d.Slots[0].Counts; c[len(c)-1].Golden != 3 {
		t.Errorf("golden eggs: %+v", c)
	}
	if a := d.Actors[2]; a.Kind != "CoopEnemySakelienBomber" || a.From != 300 || a.To != 700 || !reflect.DeepEqual(a.Pos, []float64{300, 500, 0, 700, 400, 0}) {
		t.Errorf("Steelhead: %+v", a)
	}
	// nothing cut short or made up gets in, nothing makes the server fall
	for i := range good {
		if _, err := decodeCoop(good[:i]); err == nil {
			t.Errorf("cut at %d: accepted", i)
		}
	}
	for i := 10; i < len(good); i++ {
		for _, v := range []byte{0, 0x7f, 0xff} {
			b := bytes.Clone(good)
			b[i] = v
			if d, err := decodeCoop(b); err == nil {
				coopBaskets(d)
				coopSlots(d, nil)
			}
		}
	}

	// one basket a wave: the lower one at low tide only
	d.Waves[0].Tide, d.Waves[1].Tide = 0, 2
	coopBaskets(d)
	got := ""
	for _, a := range d.Actors {
		if a.Kind == "CoopIkuraBank" {
			got += fmt.Sprintf("%g %d-%d ", a.Pos[1], a.From, a.To)
		}
	}
	if got != "-300 0-1500 200 1500-2600 " {
		t.Errorf("baskets: %s", got)
	}

	// who is who: the recorder's own slot, the others by their eggs and their weapon
	res := &CoopResult{Me: coopPlayer{Name: "Bob", Weapons: []uint32{1010}}, Team: []coopPlayer{{Name: "Zoe", GoldenEggs: 9, Weapons: []uint32{10}}, {Name: "Ana", GoldenEggs: 3, PowerEggs: 30, Weapons: []uint32{40, 200}}}}
	if who := coopSlots(d, res); who[1] == nil || who[1].Name != "Bob" || who[0] == nil || who[0].Name != "Ana" || who[2] != nil {
		t.Errorf("names: %+v", who)
	}
}

func TestShiftReplays(t *testing.T) {
	w, s, creds := appServer(t)
	dir := t.TempDir()
	w.coops = openCoopStore(dir)
	w.replays = openReplayStore(t.TempDir())
	ana, bob := w.store.accountNamed(t, "Ana"), w.store.accountNamed(t, "Bob")
	send := func(a *Account, body []byte) int {
		req, _ := http.NewRequest("POST", s.URL+"/api/coop/replay", bytes.NewReader(body))
		if a != nil {
			req.Header.Set("Authorization", "Bearer "+w.store.IssueToken(a, time.Hour))
		}
		resp, err := http.DefaultClient.Do(req)
		if err != nil {
			t.Fatal(err)
		}
		resp.Body.Close()
		return resp.StatusCode
	}
	ink := madeInk(16, []uint64{256<<2 | 1})
	if c := send(nil, madeCoopUpload(madeShift(), ink, "26D94A E4683C")); c != 401 {
		t.Error("no account:", c)
	}
	for name, bad := range map[string][]byte{"empty": nil, "no recording": madeCoopUpload(nil, nil, ""), "cut": madeCoopUpload(madeShift()[:90], nil, ""), "bad ink": madeCoopUpload(madeShift(), ink[:len(ink)-1], ""),
		"wrong length": append([]byte("COS1\xff\xff\xff\x7f"), make([]byte, 100)...)} {
		if c := send(ana, bad); c != 400 {
			t.Errorf("%s: %d", name, c)
		}
	}
	if c := send(ana, madeCoopUpload(madeShift(), ink, "26D94A E4683C")); c != 204 {
		t.Fatal("upload:", c)
	}
	if c := send(bob, madeCoopUpload(madeShift(), nil, "<b> \"x\"")); c != 204 {
		t.Fatal("another upload:", c)
	}
	path := fmt.Sprintf("/api/app/replay/%d", coopReplays+1)
	if c, _, _ := ask(t, s, "", "GET", path, ""); c != 401 {
		t.Error("a replay without an account:", c)
	}
	c, v, _ := ask(t, s, creds["Zoe"], "GET", path, "")
	coop, _ := v["coop"].(map[string]any)
	if c != 200 || coop == nil || v["frames"] != 2600. || !reflect.DeepEqual(v["colours"], []any{"#26d94a", "#e4683c"}) || len(coop["waves"].([]any)) != 2 {
		t.Fatalf("replay: %d %v", c, v)
	}
	kinds := map[string]int{}
	for _, e := range v["events"].([]any) {
		e := e.(map[string]any)
		kinds[e["t"].(string)]++
		if e["t"] == "boss" && (e["f"] != 700. || e["v"] != 6.) {
			t.Errorf("boss: %v", e)
		}
	}
	for k, n := range map[string]int{"boss": 1, "death": 1, "spawn": 1, "egg": 2, "wave": 2} {
		if kinds[k] != n {
			t.Errorf("%s: %d events, want %d (%v)", k, kinds[k], n, kinds)
		}
	}
	if c, _, h := ask(t, s, creds["Zoe"], "GET", path+"/ink", ""); c != 200 || h.Get("Content-Length") != fmt.Sprint(len(ink)) {
		t.Error("ink:", c, h)
	}
	if c, v, _ := ask(t, s, creds["Zoe"], "GET", fmt.Sprintf("/api/app/replay/%d", coopReplays+2), ""); c != 200 || v["colours"] != nil || v["ink"] != nil {
		t.Errorf("without ink nor colours: %d %v", c, v["colours"])
	}
	for _, id := range []uint64{coopReplays, coopReplays + 3, 1 << 63} {
		if c, _, _ := ask(t, s, creds["Zoe"], "GET", fmt.Sprintf("/api/app/replay/%d", id), ""); c != 404 {
			t.Errorf("replay %d: %d", id, c)
		}
	}

	// found again from the results, after a restart too; not by strangers, not much later
	again, now := openCoopStore(dir), time.Now()
	if u := again.near(now, map[uint64]bool{ana.PID: true}); u == nil || u.N != 1 || u.Ink != 1 {
		t.Errorf("near: %+v", u)
	}
	if u := again.near(now, map[uint64]bool{99: true}); u != nil {
		t.Errorf("a stranger's: %+v", u)
	}
	if u := again.near(now.Add(10*time.Minute), map[uint64]bool{ana.PID: true}); u != nil {
		t.Errorf("another shift's: %+v", u)
	}
}

func (s *Store) accountNamed(t *testing.T, name string) *Account {
	t.Helper()
	for pid := uint64(1); pid < 1100; pid++ {
		if a := s.ByPID(pid); a != nil && a.Name == name {
			return a
		}
	}
	t.Fatal("no account ", name)
	return nil
}
