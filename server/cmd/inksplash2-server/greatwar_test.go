package main

import (
	"bytes"
	"encoding/binary"
	"fmt"
	"net/http"
	"os"
	"path/filepath"
	"slices"
	"testing"
	"time"
)

// crewShift: a shift of n players, told by the one in slot own: the one in slot i has i golden eggs and 10*i power eggs, weapon 1000+i.
// slots: how many of them are written (four: as the game did for every crew until 2026-12-31).
func crewShift(own, n, slots, seconds int) []byte {
	s := &shiftFile{}
	s.WriteString("COR1")
	if slots < n {
		own &= 3
	}
	s.put(uint8(own), uint8(n), uint32(1798509600))
	s.put(uint8('W'), uint16(100), uint8(0), uint16(300), uint16(1300), uint16(5))
	for i := range slots {
		s.put(uint8('L'), uint16(100), uint8(i), uint8(1))
		s.at(i*20, 100, 0)
		s.put(uint8('C'), uint16(100+i), uint8(i), uint16(i), uint16(10*i), uint8(0), uint8(0), uint16(1000+i), uint8(9))
	}
	s.put(uint8('E'), uint16(100+60*seconds))
	return s.Bytes()
}

// crewResult: what the player in slot own sends, as the game writes it: himself, and three others at most
func crewResult(id func(int) uint64, name func(int) string, own, n, quota int) []byte {
	pack := func(v ...any) []byte {
		var b bytes.Buffer
		for _, x := range v {
			binary.Write(&b, binary.LittleEndian, x)
		}
		return b.Bytes()
	}
	body := func(v uint8, b []byte) []byte { return append(pack(v, uint32(len(b))), b...) }
	str := func(s string) []byte { return append(pack(uint16(len(s)+1)), append([]byte(s), 0)...) }
	player := func(i int) []byte {
		return body(1, slices.Concat(pack(id(i)), str(name(i)), pack(uint32(i), uint32(10*i), uint32(0), uint32(0), uint32(9)),
			pack(uint32(1), uint32(1000+i)), pack(uint32(1), uint32(0)), pack(uint32(0))))
	}
	at := uint64(2026)<<26 | 12<<22 | 30<<17 | 23<<12
	b := slices.Concat(pack(uint32(1), at, at, at, uint8(0)), pack(uint32(0), uint32(0), int32(0), uint32(0), uint32(0), uint32(0), uint8(0), uint32(0), uint32(0)),
		pack(uint32(1)), body(0, pack(uint32(quota), uint32(20), uint32(700+own%2), uint32(3), uint32(0), uint32(1))), player(own))
	var team []int
	for i := 0; i < n && len(team) < 3; i++ {
		if i != own {
			team = append(team, i)
		}
	}
	b = append(b, pack(uint32(len(team)))...)
	for _, i := range team {
		b = append(b, player(i)...)
	}
	return slices.Concat(body(0, b), body(2, pack(uint32(0))))
}

func TestGreatWar(t *testing.T) {
	const crew = 7
	w, s, creds := appServer(t)
	dir := t.TempDir()
	w.coops, w.replays = openCoopStore(dir), openReplayStore(t.TempDir())
	all := []*Account{w.store.accountNamed(t, "Ana"), w.store.accountNamed(t, "Bob"), w.store.accountNamed(t, "Zoe")}
	for i := len(all); i < crew+1; i++ {
		a, err := w.store.Ensure(fmt.Sprint("discord:", 10+i), fmt.Sprint("Player", i), "")
		if err != nil {
			t.Fatal(err)
		}
		all = append(all, a)
	}
	id := func(i int) (v uint64) { fmt.Sscanf(all[i].NSAID, "%x", &v); return }
	name := func(i int) string { return all[i].Name }
	pids := func(n int) (l []uint64) {
		for _, a := range all[:n] {
			l = append(l, a.PID)
		}
		return
	}
	w.app.mm.sessions = map[uint32]*Session{5: {ID: 5, GameMode: coopMode, Participants: pids(crew)}, 6: {ID: 6, GameMode: coopMode, Participants: []uint64{all[crew].PID}}}
	send := func(i int, rec []byte) {
		t.Helper()
		req, _ := http.NewRequest("POST", s.URL+"/api/coop/replay", bytes.NewReader(madeCoopUpload(rec, nil, "")))
		req.Header.Set("Authorization", "Bearer "+w.store.IssueToken(all[i], time.Hour))
		if resp, err := http.DefaultClient.Do(req); err != nil || resp.StatusCode != 204 {
			t.Fatal(resp, err)
		}
	}
	// the recordings arrive before the results. One that left early, one of an older game, then everybody: one shift, the fullest is kept
	send(2, crewShift(2, crew, crew, 20))
	send(1, crewShift(1, crew, 4, 30))
	for i := range crew {
		send(i, crewShift(i, crew, crew, 30))
	}
	if u := w.coops.get(coopReplays + 1); u == nil || u.Players != crew || u.Frames != 1800 || len(w.coops.all) != 1 {
		t.Fatalf("one recording expected: %+v of %d", u, len(w.coops.all))
	}
	send(crew, crewShift(0, 1, 1, 30)) // (somebody else's, at the same moment)
	if len(w.coops.all) != 2 {
		t.Fatal("another crew's shift was dropped")
	}

	put := func(i int, sent time.Time, b []byte) {
		at := filepath.Join(w.app.resultsDir, fmt.Sprint(all[i].PID))
		os.MkdirAll(at, 0o700)
		if err := os.WriteFile(filepath.Join(at, sent.UTC().Format("20060102-150405.000")+"-69-UploadCoopResult.bin"), b, 0o600); err != nil {
			t.Fatal(err)
		}
	}
	now := time.Now()
	for i := range crew {
		put(i, now.Add(time.Duration(i)*10*time.Millisecond), crewResult(id, name, i, crew, 5))
	}
	put(crew, now, crewResult(id, name, crew, 1, 6)) // (another shift)

	for _, who := range []string{"Ana", "Zoe"} {
		c, v, _ := ask(t, s, creds[who], "GET", fmt.Sprint("/api/app/battles/", w.store.accountNamed(t, who).PID), "")
		shifts, _ := v["coop"].([]any)
		if c != 200 || len(shifts) != 1 {
			t.Fatalf("shifts of %s: %d %v", who, c, v)
		}
		x := shifts[0].(map[string]any)
		if x["replay"] != float64(coopReplays+1) || len(x["team"].([]any)) != crew-1 || slices.Contains(x["team"].([]any), any(who)) {
			t.Errorf("shift of %s: %v", who, x)
		}
	}
	c, v, _ := ask(t, s, creds["Ana"], "GET", fmt.Sprintf("/api/app/replay/%d", coopReplays+1), "")
	players, _ := v["players"].([]any)
	if c != 200 || len(players) != crew {
		t.Fatalf("replay: %d, %d players", c, len(players))
	}
	for i, p := range players {
		if p := p.(map[string]any); p["name"] != name(i) || p["pid"] != float64(all[i].PID) || p["slot"] != float64(i) {
			t.Errorf("player %d: %v %v %v", i, p["name"], p["pid"], p["slot"])
		}
	}

	// a recording of an older game, by the player in slot six (told as slot two): nobody gets another one's name
	d, err := decodeCoop(crewShift(6, crew, 4, 30))
	if err != nil {
		t.Fatal(err)
	}
	r, _ := decodeCoopResult(crewResult(id, name, 6, crew, 5))
	r.Sent = now
	r.Team = w.coopTeam(all[6].PID, r)
	for i, p := range coopSlots(d, r) {
		if (p == nil) != (i >= 4) || p != nil && p.Name != name(i) {
			t.Errorf("slot %d: %+v", i, p)
		}
	}
	if _, err := decodeCoop(crewShift(0, 13, 13, 30)); err == nil {
		t.Error("thirteen players")
	}
}
