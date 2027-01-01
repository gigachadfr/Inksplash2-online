package main

// Replays of Salmon Run shifts. The game records none, so Inksplash2 does (runtime/hle_cooprec.cpp, where the recording is described):
// players, Salmonids, eggs and waves, with the ink as for a battle (replayink.go). Sent at the shift's end, POST /api/coop/replay:
//
//	"COS1", u32 bytes of the recording, "RRGGBB RRGGBB" and three zeros, the recording ("COR1"), the ink ("INK1", or nothing)
//
// Every console records the whole crew (twelve players at most: a Great War): one recording is enough for a shift. Kept as <data>/replays/coop/<n>.json, .cor and .ink; its
// address is /replay/<coopReplays + n>. The players' names come from the shift's results (coopresult.go), found when it is watched: the
// one who sent it by the slot, the others by what they collected.

import (
	"bytes"
	"encoding/binary"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"log"
	"math"
	"net/http"
	"os"
	"path/filepath"
	"slices"
	"sort"
	"strings"
	"sync"
	"time"
)

const (
	coopReplays     = uint64(1) << 40 // the first address
	coopRecMax      = 1 << 20
	coopReplaysKept = 1500             // (about 0.5 MB each)
	coopSameShift   = 3 * time.Minute  // a recording arrives within this time of its results (a shift lasts at least a minute, a new crew half of one)
	coopSameStart   = 45 * time.Second // two recordings of one shift: it began at the same moment (a slow connection sends late)
	coopHeader      = 4 + 4 + 16
)

type coopUpload struct {
	N       uint64    `json:"n"`
	Owner   uint64    `json:"owner"`
	At      time.Time `json:"at"`
	Colours string    `json:"colours,omitempty"`
	Ink     int       `json:"ink,omitempty"` // (pictures)
	Frames  int       `json:"frames"`
	Crew    []uint64  `json:"crew,omitempty"`    // the players of its session when it arrived
	Players int       `json:"players,omitempty"` // how many of them it shows
}

func (u *coopUpload) start() time.Time { return u.At.Add(-time.Duration(u.Frames) * time.Second / 60) }

func (u *coopUpload) of(crew map[uint64]bool) bool {
	return crew[u.Owner] || slices.ContainsFunc(u.Crew, func(p uint64) bool { return crew[p] })
}

func (u *coopUpload) id() uint64 { return coopReplays + u.N }

type coopStore struct {
	mu   sync.Mutex
	dir  string
	next uint64
	all  map[uint64]*coopUpload
}

func openCoopStore(dir string) *coopStore {
	s := &coopStore{dir: dir, next: 1, all: map[uint64]*coopUpload{}}
	os.MkdirAll(dir, 0o700)
	files, _ := filepath.Glob(filepath.Join(dir, "*.json"))
	for _, f := range files {
		var u coopUpload
		if b, err := os.ReadFile(f); err != nil || json.Unmarshal(b, &u) != nil || u.N == 0 {
			continue
		}
		s.all[u.N] = &u
		s.next = max(s.next, u.N+1)
	}
	return s
}

func (s *coopStore) path(n uint64, ext string) string {
	return filepath.Join(s.dir, fmt.Sprintf("%d.%s", n, ext))
}

func (s *coopStore) get(id uint64) *coopUpload {
	if s == nil || id <= coopReplays {
		return nil
	}
	s.mu.Lock()
	defer s.mu.Unlock()
	if u := s.all[id-coopReplays]; u != nil {
		c := *u
		return &c
	}
	return nil
}

// add keeps a recording. The crew sends the same shift at the same moment: the first one stays, unless a later one shows more (a player who
// left early, an older game that knows four players only). false: it was there already
func (s *coopStore) add(u *coopUpload, rec, ink []byte) (bool, error) {
	s.mu.Lock()
	defer s.mu.Unlock()
	u.N = s.next
	if len(u.Crew) > 1 {
		crew := map[uint64]bool{}
		for _, p := range u.Crew {
			crew[p] = true
		}
		for _, o := range s.all {
			if len(o.Crew) > 1 && o.of(crew) && o.start().Sub(u.start()).Abs() <= coopSameStart {
				if u.Players <= o.Players && (u.Players < o.Players || u.Frames <= o.Frames+300) {
					return false, nil
				}
				u.N = o.N
				break
			}
		}
	}
	return true, s.write(u, rec, ink)
}

func (s *coopStore) write(u *coopUpload, rec, ink []byte) error {
	b, _ := json.MarshalIndent(u, "", " ")
	if err := os.WriteFile(s.path(u.N, "cor"), rec, 0o600); err != nil {
		return err
	}
	if len(ink) > 0 {
		if err := os.WriteFile(s.path(u.N, "ink"), ink, 0o600); err != nil {
			return err
		}
	}
	if err := os.WriteFile(s.path(u.N, "json"), b, 0o600); err != nil {
		return err
	}
	if len(ink) == 0 {
		os.Remove(s.path(u.N, "ink")) // (of the one it replaces)
	}
	s.next = max(s.next, u.N+1)
	s.all[u.N] = u
	for n := range s.all {
		if n+coopReplaysKept < s.next {
			delete(s.all, n)
			for _, ext := range []string{"json", "cor", "ink"} {
				os.Remove(s.path(n, ext))
			}
		}
	}
	return nil
}

// near: the recording sent around t, by one of these players or by one of their crew
func (s *coopStore) near(t time.Time, owners map[uint64]bool) *coopUpload {
	if s == nil {
		return nil
	}
	s.mu.Lock()
	defer s.mu.Unlock()
	var best *coopUpload
	for _, u := range s.all {
		if d := u.At.Sub(t).Abs(); u.of(owners) && d <= coopSameShift && (best == nil || d < best.At.Sub(t).Abs() || (d == best.At.Sub(t).Abs() && u.N < best.N)) {
			best = u
		}
	}
	if best == nil {
		return nil
	}
	c := *best
	return &c
}

// coopCrew: the accounts of a shift's players
func (w *Web) coopCrew(pid uint64, c *CoopResult) map[uint64]bool {
	m := map[uint64]bool{pid: true}
	for _, p := range w.coopTeam(pid, c) {
		if a := w.store.ByNSA(fmt.Sprintf("%016x", p.ID)); a != nil {
			m[a.PID] = true
		}
	}
	return m
}

// crewNow: the players of the Salmon Run session pid is in
func (w *Web) crewNow(pid uint64) []uint64 {
	if w.app == nil {
		return nil
	}
	w.app.mm.mu.Lock()
	defer w.app.mm.mu.Unlock()
	for _, s := range w.app.mm.sessions {
		if s.GameMode == coopMode && slices.Contains(s.Participants, pid) {
			return slices.Clone(s.Participants)
		}
	}
	return nil
}

// coopReplayOf: the address of a shift's replay, 0 when there is none. c: one of its results, that pid's console sent at c.Sent
func (w *Web) coopReplayOf(pid uint64, c *CoopResult) uint64 {
	if w.coops == nil || w.store == nil || c.Sent.IsZero() {
		return 0
	}
	if u := w.coops.near(c.Sent, w.coopCrew(pid, c)); u != nil {
		return u.id()
	}
	return 0
}

// uploadCoop: POST /api/coop/replay
func (w *Web) uploadCoop(rw http.ResponseWriter, r *http.Request) {
	me := w.gameAccount(rw, r)
	if me == nil {
		return
	}
	if w.coops == nil {
		http.NotFound(rw, r)
		return
	}
	body, err := io.ReadAll(io.LimitReader(r.Body, coopHeader+coopRecMax+inkMaxFile+1))
	u := &coopUpload{Owner: me.PID, At: time.Now().UTC(), Crew: w.crewNow(me.PID)}
	var rec, ink []byte
	if err == nil {
		rec, ink, err = splitCoopUpload(body, u)
	}
	if err != nil {
		log.Printf("[replay] pid %d: Salmon Run recording refused (%d bytes): %v", me.PID, len(body), err)
		http.Error(rw, "bad upload", http.StatusBadRequest)
		return
	}
	// another player of the crew was first (without a session, known by the shift's results when they are there already)
	seen := false
	if len(u.Crew) < 2 {
		w.eachShift(me.PID, 1, func(c *CoopResult) {
			if !c.Sent.IsZero() && u.At.Sub(c.Sent).Abs() <= coopSameShift {
				seen = w.coops.near(c.Sent, w.coopCrew(me.PID, c)) != nil
			}
		})
	}
	if !seen {
		kept, err := w.coops.add(u, rec, ink)
		if err != nil {
			http.Error(rw, "storage", http.StatusInternalServerError)
			return
		}
		seen = !kept
	}
	if seen {
		rw.WriteHeader(http.StatusNoContent)
		return
	}
	log.Printf("[replay] pid %d: Salmon Run shift %d, %d players, %d s, %d bytes, %d pictures of its ink in %d", me.PID, u.N, u.Players, u.Frames/60, len(rec), u.Ink, len(ink))
	rw.WriteHeader(http.StatusNoContent)
}

func splitCoopUpload(b []byte, u *coopUpload) (rec, ink []byte, err error) {
	if len(b) < coopHeader || string(b[:4]) != "COS1" {
		return nil, nil, errors.New("not a shift")
	}
	n := int(binary.LittleEndian.Uint32(b[4:]))
	if n > coopRecMax || n > len(b)-coopHeader {
		return nil, nil, fmt.Errorf("a recording of %d bytes", n)
	}
	if c := bytes.TrimRight(b[8:coopHeader], "\x00"); teamColours.Match(c) {
		u.Colours = string(c)
	}
	rec, ink = b[coopHeader:coopHeader+n], b[coopHeader+n:]
	d, err := decodeCoop(rec)
	if err != nil {
		return nil, nil, err
	}
	u.Frames, u.Players = d.Frames, 0
	for _, t := range d.Slots {
		if len(t.Pos) > 0 {
			u.Players++
		}
	}
	if len(ink) > 0 {
		if len(ink) > inkMaxFile {
			return nil, nil, errors.New("too much ink")
		}
		if u.Ink, err = checkInk(ink); err != nil {
			return nil, nil, err
		}
	}
	return rec, ink, nil
}

// ---- the recording

type coopWave struct {
	N     int      `json:"n"`     // 0..
	Start int      `json:"start"` // its first and last frame
	End   int      `json:"end"`
	Quota int      `json:"quota"`
	Got   [][2]int `json:"got"`             // frame, golden eggs delivered
	Tide  int      `json:"tide"`            // 0 low, 1 normal, 2 high; -1 not known
	Event int      `json:"event,omitempty"` // (the results' number: a night event when not 0)
}

type coopCount struct{ F, Golden, Power, Downs, Used, Weapon, Special int }

type coopTrack struct {
	State  [][2]int     // frame, state (1 in play, 2 down)
	Carry  [][2]int     // frame, 1: with a golden egg
	Pos    [][4]float64 // frame, x, y, z
	Counts []coopCount
	Form   [][2]int // frame, 1 a squid, 2 in a super jump (games since 2027-01 tell it)

	wave, before int // golden eggs of the wave being read, of those before it
}

type coopActor struct {
	Kind string    `json:"k"`
	Boss int       `json:"b,omitempty"` // (the results' enemy number: coopBosses, and 1, 2 for the two larger small ones)
	Name string    `json:"name,omitempty"`
	From int       `json:"from"`
	To   int       `json:"to"`
	Pos  []float64 `json:"pos"` // frame, x, z, frame, x, z...
	y    float64   // (its height at first)
}

type coopRecording struct {
	Own, Players int
	Start        time.Time
	Frames       int
	Waves        []coopWave
	Slots        [coopCrewMost]coopTrack
	Actors       []*coopActor
	Forms        bool // (it tells who is a squid and who jumps)
}

func decodeCoop(b []byte) (*coopRecording, error) {
	if len(b) < 10 || string(b[:4]) != "COR1" {
		return nil, errors.New("not a recording")
	}
	d := &coopRecording{Own: int(b[4]), Players: int(b[5]), Start: time.Unix(int64(binary.LittleEndian.Uint32(b[6:])), 0).UTC()}
	r := &rd{b: b, o: 10}
	kinds := map[int]string{}
	live := map[int]*coopActor{}
	pos := func() (p [3]float64) {
		for i := range p {
			p[i] = float64(int16(r.u16())) / 16
		}
		return
	}
	slot := func() *coopTrack {
		s := r.u8()
		if int(s) >= coopCrewMost {
			r.err = fmt.Errorf("slot %d at %d", s, r.o)
			s = 0
		}
		return &d.Slots[s]
	}
	base, last, done := -1, 0, false
	for r.err == nil && r.o < len(b) && !done {
		t := r.u8()
		if t == 'K' {
			k, n := int(r.u8()), int(r.u8())
			if r.need(n) {
				kinds[k] = string(b[r.o : r.o+n])
				r.o += n
			}
			continue
		}
		f := int(r.u16())
		if base < 0 {
			base = f
		}
		if f -= base; f < 0 || f > 60*60*15 {
			return nil, fmt.Errorf("frame %d at %d", f, r.o)
		}
		last = max(last, f)
		switch t {
		case 'W':
			w := coopWave{N: int(r.u8()), Start: int(r.u16()) - base, End: int(r.u16()) - base, Quota: int(r.u16()), Got: [][2]int{}, Tide: -1}
			if i := len(d.Waves) - 1; i >= 0 && d.Waves[i].N == w.N {
				d.Waves[i].Start, d.Waves[i].End = w.Start, w.End
				if w.Quota > 0 {
					d.Waves[i].Quota = w.Quota
				}
			} else if len(d.Waves) < 5 {
				d.Waves = append(d.Waves, w)
			}
		case 'B':
			if n, i := int(r.u16()), len(d.Waves)-1; i >= 0 {
				d.Waves[i].Got = append(d.Waves[i].Got, [2]int{f, n})
			}
		case 'C':
			s := slot()
			c := coopCount{f, int(r.u16()), int(r.u16()), int(r.u8()), int(r.u8()), int(r.u16()), int(r.u8())}
			if c.Golden < s.wave { // (the game counts them from nothing in each wave)
				s.before += s.wave
			}
			s.wave = c.Golden
			c.Golden += s.before
			s.Counts = append(s.Counts, c)
		case 'L':
			s := slot()
			st, p := r.u8(), pos()
			if v, n := int(st&15), len(s.State); n == 0 || s.State[n-1][1] != v {
				s.State = append(s.State, [2]int{f, v})
			}
			if v, n := int(st>>4&1), len(s.Carry); n == 0 || s.Carry[n-1][1] != v {
				s.Carry = append(s.Carry, [2]int{f, v})
			}
			if v, n := int(st>>5&3), len(s.Form); n == 0 && v > 0 || n > 0 && s.Form[n-1][1] != v {
				s.Form = append(s.Form, [2]int{f, v})
				d.Forms = true
			}
			s.Pos = append(s.Pos, [4]float64{float64(f), round(p[0], 10), round(p[1], 10), round(p[2], 10)})
		case 'A':
			id, k := int(r.u16()), int(r.u8())
			live[id] = &coopActor{Kind: kinds[k], From: f, To: -1}
			d.Actors = append(d.Actors, live[id])
		case 'P':
			id, p := int(r.u16()), pos()
			if a := live[id]; a != nil {
				if len(a.Pos) == 0 {
					a.y = p[1]
				}
				a.Pos = append(a.Pos, float64(f), math.Round(p[0]), math.Round(p[2]))
			}
		case 'G':
			if id := int(r.u16()); live[id] != nil {
				live[id].To = f
				delete(live, id)
			}
		case 'E':
			done = true
		default:
			return nil, fmt.Errorf("record %#x at %d", t, r.o)
		}
	}
	if r.err != nil {
		return nil, r.err
	}
	if !done || len(d.Waves) == 0 || last < 60 {
		return nil, errors.New("not a whole shift")
	}
	d.Frames = last
	for _, a := range live {
		a.To = last
	}
	return d, nil
}

// moves: as in a battle (replaymoves.go); nil: this recording does not tell them
func (d *coopRecording) moves() map[int]*playerMoves {
	if !d.Forms {
		return nil
	}
	m := map[int]*playerMoves{}
	for s := range d.Slots {
		p, l := &playerMoves{}, d.Slots[s].Form
		for bit := 1; bit < 3; bit++ {
			from := -1
			for i := 0; i <= len(l); i++ {
				f, on := d.Frames, false
				if i < len(l) {
					f, on = l[i][0], l[i][1]&bit != 0
				}
				if on && from < 0 {
					from = f
				} else if !on && from >= 0 {
					if bit == 1 {
						p.Squid = append(p.Squid, [2]int{from, f})
					} else {
						p.Jumps = append(p.Jumps, [3]int{from, from, f})
					}
					from = -1
				}
			}
		}
		m[s] = p
	}
	return m
}

// coopBaskets: a stage has two baskets, both there all along: the lower one serves at low tide, the other one the rest of
// the time. Each wave shows its own (both when its tide is not known).
func coopBaskets(d *coopRecording) {
	var low, high *coopActor
	others := []*coopActor{}
	for _, a := range d.Actors {
		if a.Kind != "CoopIkuraBank" || len(a.Pos) == 0 {
			others = append(others, a)
			continue
		}
		if low == nil || a.y < low.y {
			low = a
		}
		if high == nil || a.y > high.y {
			high = a
		}
	}
	if low == nil || low == high {
		return
	}
	for i, w := range d.Waves {
		from, to := 0, d.Frames
		if i > 0 {
			from = w.Start - 900
		}
		if i+1 < len(d.Waves) {
			to = d.Waves[i+1].Start - 900
		}
		for _, a := range []*coopActor{low, high} {
			if w.Tide < 0 || (w.Tide == 0) == (a == low) {
				c := *a
				c.From, c.To = from, to
				others = append(others, &c)
			}
		}
	}
	d.Actors = others
}

// ---- the view (the same as a battle's, replayview.go, with what only a shift has)

type coopView2 struct {
	Waves  []coopWave   `json:"waves"`
	Actors []*coopActor `json:"actors"`
}

// coopStageCodes: the shifts' stages -> their maps
var coopStageCodes = map[int64]string{5000: "Shakeup00", 5001: "Shakeship00", 5002: "Shakehouse00", 5003: "Shakelift00", 5004: "Shakeride00"}

// coopSpecies: the game's name of a Salmonid -> its number in the results (names.json, coop_enemies)
var coopSpecies = map[string]int{"SakelienSmall": 0, "SakelienStandard": 1, "SakelienLarge": 2, "SakelienGolden": 3, "SakelienBomber": 6, "SakelienCupTwins": 9,
	"SakelienShield": 12, "SakelienSnake": 13, "SakelienTower": 14, "Sakediver": 15, "Sakedozer": 16, "Sakerocket": 21}

type coopPlayerView struct {
	Weapons [][2]int     `json:"weapons"` // frame, main weapon (a new one each wave)
	Images  []string     `json:"images,omitempty"`
	Golden  [][2]float64 `json:"golden"` // frame, this shift's golden eggs
	Power   [][2]float64 `json:"power"`
	Carry   [][2]int     `json:"carry"`
	Special int          `json:"special_id,omitempty"`
}

func (w *Web) coopReplay(id uint64, lang string) *replayView {
	u := w.coops.get(id)
	if u == nil {
		return nil
	}
	b, err := os.ReadFile(w.coops.path(u.N, "cor"))
	if err != nil {
		return nil
	}
	d, err := decodeCoop(b)
	if err != nil {
		return nil
	}
	n := w.sched.NamesFor(lang)
	res := w.coopResultNear(u, d)
	v := &replayView{ID: id, Frames: d.Frames, Start: d.Start, Rule: "Salmon Run", Colours: coloursOf([]replayUpload{{Colours: u.Colours}}), Events: []replayEventView{}}
	if v.Start.Sub(u.At).Abs() > 20*time.Minute { // (a PC with a wrong clock)
		v.Start = u.At.Add(-time.Duration(d.Frames) * time.Second / 60)
	}
	v.StageID = w.sched.coopStageAt(v.Start)
	if res != nil && v.StageID == 0 {
		v.StageID = res.Stage
	}
	code := coopStageCodes[v.StageID]
	v.Stage = nameOr(n.CoopStages, v.StageID, "Salmon Run")
	w.replayMapOf(v, code)
	if u.Ink > 0 {
		v.Ink, v.InkArea = fmt.Sprintf("/replay/%d/ink", id), &inkArea
	}
	v.Coop = &coopView2{Waves: d.Waves, Actors: []*coopActor{}}
	for i := range v.Coop.Waves {
		if res != nil && i < len(res.Waves) && len(res.Waves[i]) >= 6 {
			v.Coop.Waves[i].Event, v.Coop.Waves[i].Tide = int(res.Waves[i][4]), int(res.Waves[i][5])
		}
	}
	coopBaskets(d)
	for _, a := range d.Actors {
		a.Kind = strings.TrimPrefix(a.Kind, "CoopEnemy")
		if k, ok := coopSpecies[a.Kind]; ok {
			a.Boss, a.Name = k, nameOr(n.Enemies, k, strings.TrimPrefix(a.Kind, "Sakelien"))
		}
		if len(a.Pos) > 0 {
			v.Coop.Actors = append(v.Coop.Actors, a)
		}
	}
	for _, a := range v.Coop.Actors { // a boss that is gone before the wave's end: splatted
		if a.Boss < 3 { // (a small one, an egg, the basket)
			continue
		}
		for _, wv := range d.Waves {
			if a.To > wv.Start && a.To < wv.End-10 && a.To < d.Frames-5 {
				v.Events = append(v.Events, replayEventView{F: a.To, Type: "boss", Slot: -1, Other: -1, With: a.Name, with: -1, Value: float64(a.Boss)})
			}
		}
	}
	who := coopSlots(d, res)
	for s := range d.Slots {
		t := &d.Slots[s]
		if len(t.Pos) == 0 {
			continue
		}
		p := replayPlayerView{Slot: s, Team: 0, Name: fmt.Sprintf("P%d", s+1), Pos: t.Pos, Coop: &coopPlayerView{Weapons: [][2]int{}, Golden: [][2]float64{}, Power: [][2]float64{}, Carry: t.Carry}}
		if r := who[s]; r != nil {
			p.Name = r.Name
			if a := w.store.ByNSA(fmt.Sprintf("%016x", r.ID)); a != nil {
				p.PID = a.PID
			}
		}
		used := 0
		for i, c := range t.Counts {
			if k := len(p.Coop.Weapons); c.Weapon > 0 && c.Weapon < 20000 && (k == 0 || p.Coop.Weapons[k-1][1] != c.Weapon) {
				p.Coop.Weapons = append(p.Coop.Weapons, [2]int{c.F, c.Weapon})
				p.Coop.Images = append(p.Coop.Images, weaponWiki(uint32(c.Weapon), nameOr(siteNames("en-US").Weapons, c.Weapon, "")))
			}
			p.Coop.Special = c.Special
			if i == 0 || t.Counts[i-1].Golden != c.Golden {
				p.Coop.Golden = append(p.Coop.Golden, [2]float64{float64(c.F), float64(c.Golden)})
				if i > 0 && c.Golden > t.Counts[i-1].Golden {
					v.Events = append(v.Events, replayEventView{F: c.F, Type: "egg", Slot: s, Other: -1, Value: float64(c.Golden - t.Counts[i-1].Golden)})
				}
			}
			if i == 0 || t.Counts[i-1].Power != c.Power {
				p.Coop.Power = append(p.Coop.Power, [2]float64{float64(c.F), float64(c.Power)})
			}
			if c.Used > used {
				v.Events = append(v.Events, replayEventView{F: c.F, Type: "special", Slot: s, Other: -1}, replayEventView{F: c.F + 360, Type: "special_end", Slot: s, Other: -1})
			}
			used = c.Used
		}
		if k := len(p.Coop.Weapons); k > 0 {
			id := uint32(p.Coop.Weapons[0][1])
			p.Main, p.Weapon, p.Image = &id, nameOr(n.Weapons, id, fmt.Sprint("#", id)), p.Coop.Images[0]
		}
		down := false
		for _, st := range t.State {
			if st[1] == 2 {
				if st[0] < d.Waves[0].Start { // (left there by the shift before)
					continue
				}
				down = true
				v.Events = append(v.Events, replayEventView{F: st[0], Type: "death", Slot: s, Other: -1})
			} else if down {
				down = false
				v.Events = append(v.Events, replayEventView{F: st[0], Type: "spawn", Slot: s, Other: -1})
			}
		}
		v.Players = append(v.Players, p)
	}
	showMoves(v, d.moves())
	for i, wv := range v.Coop.Waves {
		got := 0
		if k := len(wv.Got); k > 0 {
			got = wv.Got[k-1][1]
		}
		v.Events = append(v.Events, replayEventView{F: max(0, wv.Start), Type: "wave", Slot: -1, Other: -1, Value: float64(i + 1)})
		if wv.End < d.Frames && got >= wv.Quota && wv.Quota > 0 {
			v.Events = append(v.Events, replayEventView{F: wv.End, Type: "clear", Slot: -1, Other: -1, Value: float64(i + 1)})
		}
	}
	sort.SliceStable(v.Events, func(i, j int) bool { return v.Events[i].F < v.Events[j].F })
	return v
}

// coopResultNear: the results of the shift u recorded, of one of its players (nil: none yet)
func (w *Web) coopResultNear(u *coopUpload, d *coopRecording) *CoopResult {
	var best *CoopResult
	w.eachShift(u.Owner, 400, func(c *CoopResult) {
		if !c.Sent.IsZero() && c.Sent.Sub(u.At).Abs() <= coopSameShift && (best == nil || c.Sent.Sub(u.At).Abs() < best.Sent.Sub(u.At).Abs()) {
			best = c
		}
	})
	if best != nil {
		best.Team = w.coopTeam(u.Owner, best)
	}
	return best
}

// coopSlots: who played in each slot. The recording's own slot is the results' "me"; the others are told by what they collected
func coopSlots(d *coopRecording, c *CoopResult) (who [coopCrewMost]*coopPlayer) {
	if c == nil {
		return
	}
	crew := []*coopPlayer{&c.Me}
	for i := range c.Team {
		crew = append(crew, &c.Team[i])
	}
	// (until 2026-12-31 the game told only four of a larger crew, and the own slot modulo four)
	own := d.Players <= 4
	for _, t := range d.Slots[4:] {
		own = own || len(t.Counts) > 0
	}
	taken := map[int]bool{}
	if own && d.Own < len(who) {
		who[d.Own], taken[0] = &c.Me, true
	}
	type pair struct{ slot, mate, far int }
	var all []pair
	for s := range d.Slots {
		if t := d.Slots[s].Counts; who[s] == nil && len(t) > 0 {
			z := t[len(t)-1]
			for m, p := range crew {
				far := 20*abs(z.Golden-int(p.GoldenEggs)) + abs(z.Power-int(p.PowerEggs))
				if k := len(p.Weapons); k == 0 || int(p.Weapons[k-1]) != z.Weapon {
					far += 1000
				}
				all = append(all, pair{s, m, far})
			}
		}
	}
	sort.SliceStable(all, func(i, j int) bool { return all[i].far < all[j].far })
	for _, p := range all {
		if who[p.slot] == nil && !taken[p.mate] {
			who[p.slot], taken[p.mate] = crew[p.mate], true
		}
	}
	return
}

func abs(v int) int {
	if v < 0 {
		return -v
	}
	return v
}

func (w *Web) coopReplayFile(rw http.ResponseWriter, r *http.Request, id uint64, what string) {
	u := w.coops.get(id)
	if u == nil {
		http.NotFound(rw, r)
		return
	}
	if what == "ink" {
		if u.Ink == 0 {
			http.NotFound(rw, r)
			return
		}
		rw.Header().Set("Content-Type", "application/octet-stream")
		rw.Header().Set("Cache-Control", "private, max-age=86400")
		http.ServeFile(rw, r, w.coops.path(u.N, "ink"))
		return
	}
	v := w.coopReplay(id, langOf(r))
	f := ""
	if v != nil {
		f, _ = w.stageMap(coopStageCodes[v.StageID] + map[string]string{"relief": ".relief"}[what])
	}
	if f == "" {
		http.NotFound(rw, r)
		return
	}
	rw.Header().Set("Cache-Control", "private, max-age=86400")
	http.ServeFile(rw, r, f)
}
