package main

// Match replays. After an online battle every console sends a "play log" (the game's SimpleReplay): DataStore method 66
// PreparePostPlayLog (PlayLogPreparePostParam -> DataStoreReqPostInfo), then the file over HTTPS. A console records only
// one or two of the players (the next one of its team and one of the other team), so the replay of a battle is put
// together from the files of all its players.
//
// Layouts worked out from the 5.5.2 binary (2026-12-24); the request also from the 251 real ones the server had logged.
//
//	PlayLogPreparePostParam v0 {
//	  List<struct v0 {u64 account id (0: free slot); String name; u64 evaluation; Map<String, Variant> udemae, save}>
//	  DateTime battle start (the console's own clock); u32 session; u32 file size
//	  Map<String, Variant> game_mode, game_rule, app_version, replay_version, stage_id, stage_name
//	}
//
// The file: zlib, then a bit stream (lowest bit first, "|": filled up to a whole byte):
//
//	u16 version (1); s32 app version; s32 stage id; 3b rule + 1; u64 recording account; u8 recorded players; u16 frames;
//	u16 length; stage name (with its 0); u32 session; u64 start |
//	per recorded player: 2b team + 1; u64 account; 4b slot; s32 weapon; s32 x 3 gear
//	per recorded player: u16 counts of positions, painted, ink, special;
//	  positions: u8 frames since the last one (its low 8 bits: positionFrames); 3b precision; precision 0: 3 x 12b coordinates, else 3 x n bits difference |
//	  painted: u16 frame, 9b points / 10; ink, special: u16 frame, 7b 0..1 |
//	hits: u16 count, each u16 frame, 4b attacker, 4b victim, u32 cause, 10b damage 0..1000 |
//	deaths: the same without the damage |   falls: u16 frame, 4b slot, 1b (1 out of the stage, 0 water) |
//	spawns: u16 frame, 4b slot, 3 x 12b coordinates |   special starts: u16 frame, 4b slot |
//	rule events: u16 frame, 4b slot, 4b kind |   special ends: u16 frame, 4b slot |

import (
	"bytes"
	"compress/zlib"
	"crypto/rand"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"log"
	"math"
	"net/http"
	"os"
	"path/filepath"
	"sort"
	"strconv"
	"sync"
	"time"

	"inksplash2/server/nex"
	"inksplash2/server/prudp"
)

const (
	replayMaxFile  = 0x2800            // (the game's buffer)
	replayMaxPlain = 0x10000           // (its buffer before compression)
	replayKept     = 5000              // uploads kept (about 3 KB each)
	replaySameGap  = 100 * time.Second // the consoles' clocks for one battle differ by a few seconds; two battles are minutes apart
)

// ---- the request

type replaySlot struct {
	Account uint64 `json:"account,omitempty"`
	Name    string `json:"name,omitempty"`
	Saved   bool   `json:"saved,omitempty"` // (in this console's file)
}

type replayUpload struct {
	ID       uint64       `json:"id"`
	Owner    uint64       `json:"owner"` // (server account)
	Token    string       `json:"token"`
	Received time.Time    `json:"received"`
	Start    time.Time    `json:"start"`
	Session  uint32       `json:"session"`
	Size     uint32       `json:"size"`
	Version  int          `json:"version"`
	Mode     int          `json:"mode"`
	Rule     int          `json:"rule"`
	StageID  int64        `json:"stage_id"`
	Stage    string       `json:"stage"`
	Slots    []replaySlot `json:"slots"`
	Uploaded bool         `json:"uploaded"`
	Ink      int          `json:"ink,omitempty"`     // (pictures of its ink: replayink.go)
	Moves    int          `json:"moves,omitempty"`   // (moments as a squid and super jumps it noted: replaymoves.go)
	Colours  string       `json:"colours,omitempty"` // ("RRGGBB RRGGBB", the ink of team 0 and 1 as this console showed it)
}

// variants reads a Map<String, Variant>.
func (r *rd) variants() map[string]any {
	m := map[string]any{}
	n := r.count(64)
	for i := 0; i < n && r.err == nil; i++ {
		k := r.str()
		switch t := r.u8(); t {
		case 0:
			m[k] = nil
		case 1:
			m[k] = int64(r.u64())
		case 2:
			m[k] = math.Float64frombits(r.u64())
		case 3:
			m[k] = r.u8() != 0
		case 4:
			m[k] = r.str()
		case 5, 6:
			m[k] = r.u64()
		default:
			if r.err == nil {
				r.err = fmt.Errorf("variant type %d", t)
			}
		}
	}
	return m
}

func decodePlayLogParam(raw []byte) (*replayUpload, error) {
	top := &rd{b: raw}
	p := top.structBody()
	u := &replayUpload{}
	n := p.count(16)
	for i := 0; i < n && p.err == nil; i++ {
		q := p.structBody()
		s := replaySlot{Account: q.u64(), Name: q.str()}
		q.u64()
		v := q.variants()
		s.Saved, _ = v["save"].(bool)
		if s.Account == 0 {
			s = replaySlot{}
		}
		u.Slots = append(u.Slots, s)
		if q.err != nil {
			p.err = q.err
		}
	}
	u.Start = nexDateTime(p.u64())
	u.Session, u.Size = p.u32(), p.u32()
	v := p.variants()
	num := func(k string) int { n, _ := v[k].(int64); return int(n) }
	u.Mode, u.Rule, u.Version, u.StageID = num("game_mode"), num("game_rule"), num("replay_version"), int64(num("stage_id"))
	u.Stage, _ = v["stage_name"].(string)
	for _, e := range []error{top.err, p.err} {
		if e != nil {
			return nil, e
		}
	}
	if u.Size == 0 || u.Size > replayMaxFile {
		return nil, fmt.Errorf("file of %d bytes", u.Size)
	}
	return u, nil
}

// ---- the file

type replayKey struct {
	F       int
	X, Y, Z float64
}

type replayVal struct {
	F int
	V float64
}

type replayTrack struct {
	Team    int
	Account uint64
	Slot    int
	Weapon  uint32
	Gear    [3]uint32
	Pos     []replayKey
	Painted []replayVal // points (steps of 10, at most 5000)
	Ink     []replayVal // 0..1: what is left in the tank
	Special []replayVal // 0..1: the special gauge
}

type replayEvent struct {
	F     int
	Type  string // hit, death, out, water, spawn, special, special_end, rule
	Slot  int    // the recorded player it happened to (hit: the one who hit)
	Other int    // hit: the victim; death: the killer; else -1
	Cause uint32 // hit, death
	Value int    // hit: damage; rule: kind of event
	At    replayKey
}

type replayFile struct {
	Version  int
	App      int32
	StageID  int32
	Rule     int
	Recorder uint64
	Frames   int
	Stage    string
	Session  uint32
	Start    uint64
	Players  []replayTrack
	Events   []replayEvent
}

// bitReader: the game's bit stream, lowest bit first
type bitReader struct {
	b   []byte
	at  int // (bits)
	err error
}

func (r *bitReader) bits(n int) uint64 {
	if r.err != nil || r.at+n > len(r.b)*8 {
		if r.err == nil {
			r.err = fmt.Errorf("replay: short at bit %d (+%d of %d)", r.at, n, len(r.b)*8)
		}
		return 0
	}
	var v uint64
	for i := 0; i < n; {
		have := 8 - r.at&7
		take := min(have, n-i)
		v |= uint64(r.b[r.at>>3]>>(r.at&7)&(1<<take-1)) << i
		i += take
		r.at += take
	}
	return v
}
func (r *bitReader) align()      { r.at = (r.at + 7) &^ 7 }
func (r *bitReader) u16() int    { return int(r.bits(16)) }
func (r *bitReader) u32() uint32 { return uint32(r.bits(32)) }

// signed: a value of n bits (the highest one is the sign) between -max and max
func (r *bitReader) signed(n int, max float64) float64 {
	v := r.bits(n)
	top := uint64(1) << (n - 1)
	f := float64(v&(top-1)) * max / float64(top-1)
	if v&top != 0 {
		return -f
	}
	return f
}

func (r *bitReader) point() (x, y, z float64) {
	return r.signed(12, 1000), r.signed(12, 1000), r.signed(12, 1000)
}

// positionFrames: the frames of a player's positions. The console writes the gap to the previous one on 8 bits, but
// gaps of 256 frames and a few more are common (the high bit is lost): a player's track is made of stretches of 255 frames or a little
// more, each one with its first and last position and those needed in between. The other tracks have whole frame numbers:
// painted starts every stretch, special has its first and last frame too.
func positionFrames(gaps []int, painted, special []replayVal) []int {
	type stretch struct{ from, to int }
	var all []stretch
	for i, k := 0, 0; i+1 < len(painted); i++ {
		from, next := painted[i].F, painted[i+1].F
		for k < len(special) && special[k].F < next {
			k++
		}
		if k+1 < len(special) && special[k+1].F == next { // (this stretch ends on the frame the next one starts)
			k++
		}
		if k > 0 {
			all = append(all, stretch{from, special[k-1].F})
		}
	}
	if n := len(painted); n > 0 && len(special) > 0 && special[len(special)-1].F >= painted[n-1].F {
		all = append(all, stretch{painted[n-1].F, special[len(special)-1].F})
	}
	out := make([]int, len(gaps))
	dead := map[[2]int]bool{} // (position, frame) already found to lead nowhere
	// at: position j is at frame f, in stretch i
	var at func(j, i, f int) bool
	at = func(j, i, f int) bool {
		out[j] = f
		if j+1 == len(gaps) {
			return true
		}
		if dead[[2]int{j, f}] {
			return false
		}
		if f == all[i].to && i+1 < len(all) && (f+gaps[j+1]-all[i+1].from)&255 == 0 && at(j+1, i+1, all[i+1].from) {
			return true
		}
		for _, g := range [2]int{gaps[j+1] + 256, gaps[j+1]} {
			if f+g <= all[i].to && at(j+1, i, f+g) {
				return true
			}
		}
		dead[[2]int{j, f}] = true
		return false
	}
	if len(gaps) == 0 || (len(all) > 0 && at(0, 0, all[0].from)) {
		return out
	}
	f := 0
	for j, g := range gaps { // (not a layout we know: the gaps as they are)
		f += g
		out[j] = f
	}
	return out
}

var replayBits = [8]int{12, 10, 9, 8, 7, 6, 5, 4} // (bits of a coordinate for each precision)

func decodeReplay(data []byte) (*replayFile, error) {
	z, err := zlib.NewReader(bytes.NewReader(data))
	if err != nil {
		return nil, err
	}
	plain, err := io.ReadAll(io.LimitReader(z, replayMaxPlain+1))
	if err != nil {
		return nil, err
	}
	if len(plain) > replayMaxPlain {
		return nil, errors.New("replay: too long")
	}
	r := &bitReader{b: plain}
	f := &replayFile{Version: r.u16(), App: int32(r.u32()), StageID: int32(r.u32()), Rule: int(r.bits(3)) - 1, Recorder: r.bits(64)}
	if r.err == nil && f.Version != 1 {
		return nil, fmt.Errorf("replay: version %d", f.Version)
	}
	players := int(r.bits(8))
	f.Frames = r.u16()
	name := make([]byte, 0, 32)
	for n := r.u16(); n > 0 && r.err == nil; n-- {
		if c := byte(r.bits(8)); c != 0 {
			name = append(name, c)
		}
	}
	f.Stage = string(name)
	f.Session, f.Start = r.u32(), r.bits(64)
	r.align()
	if players > 10 {
		return nil, fmt.Errorf("replay: %d players", players)
	}
	for i := 0; i < players; i++ {
		t := replayTrack{Team: int(r.bits(2)) - 1, Account: r.bits(64), Slot: int(r.bits(4)), Weapon: r.u32()}
		for j := range t.Gear {
			t.Gear[j] = r.u32()
		}
		f.Players = append(f.Players, t)
	}
	for i := range f.Players {
		t := &f.Players[i]
		nPos, nPaint, nInk, nSpecial := r.u16(), r.u16(), r.u16(), r.u16()
		var k replayKey
		gaps := make([]int, 0, nPos)
		for j := 0; j < nPos && r.err == nil; j++ {
			gaps = append(gaps, int(r.bits(8)))
			if p := int(r.bits(3)); p == 0 {
				k.X, k.Y, k.Z = r.point()
			} else {
				n := replayBits[p]
				max := 1000 / float64(uint(1)<<(12-n))
				k.X += r.signed(n, max)
				k.Y += r.signed(n, max)
				k.Z += r.signed(n, max)
			}
			r.align()
			t.Pos = append(t.Pos, k)
		}
		for j := 0; j < nPaint && r.err == nil; j++ {
			t.Painted = append(t.Painted, replayVal{r.u16(), float64(r.bits(9)) * 10})
		}
		for j := 0; j < nInk && r.err == nil; j++ {
			t.Ink = append(t.Ink, replayVal{r.u16(), float64(r.bits(7)) / 127})
		}
		for j := 0; j < nSpecial && r.err == nil; j++ {
			t.Special = append(t.Special, replayVal{r.u16(), float64(r.bits(7)) / 127})
		}
		r.align()
		if r.err == nil {
			for j, at := range positionFrames(gaps, t.Painted, t.Special) {
				t.Pos[j].F = at
			}
		}
	}
	list := func(kind string, read func(*replayEvent)) {
		for n := r.u16(); n > 0 && r.err == nil; n-- {
			e := replayEvent{F: r.u16(), Type: kind, Slot: int(r.bits(4)), Other: -1}
			if read != nil {
				read(&e)
			}
			r.align()
			if r.err == nil {
				f.Events = append(f.Events, e)
			}
		}
	}
	list("hit", func(e *replayEvent) {
		e.Other, e.Cause = int(r.bits(4)), r.u32()
		e.Value = int(math.Round(float64(r.bits(10)) * 1000 / 1023))
	})
	list("death", func(e *replayEvent) { // (written killer, victim)
		e.Other, e.Slot = e.Slot, int(r.bits(4))
		e.Cause = r.u32()
	})
	list("water", func(e *replayEvent) {
		if r.bits(1) != 0 {
			e.Type = "out"
		}
	})
	list("spawn", func(e *replayEvent) { e.At.X, e.At.Y, e.At.Z = r.point() })
	list("special", nil)
	list("rule", func(e *replayEvent) { e.Value = int(r.bits(4)) })
	list("special_end", nil)
	if r.err != nil {
		return nil, r.err
	}
	sort.SliceStable(f.Events, func(i, j int) bool { return f.Events[i].F < f.Events[j].F })
	return f, nil
}

// ---- kept uploads: <data>/replays/<id>.json (the request), <id>.bin (the file), <id>.ink (replayink.go) and <id>.mov (replaymoves.go)

type replayStore struct {
	mu   sync.Mutex
	dir  string
	next uint64
	all  map[uint64]*replayUpload
}

func openReplayStore(dir string) *replayStore {
	s := &replayStore{dir: dir, next: 1, all: map[uint64]*replayUpload{}}
	os.MkdirAll(dir, 0o700)
	files, _ := filepath.Glob(filepath.Join(dir, "*.json"))
	for _, f := range files {
		b, err := os.ReadFile(f)
		var u replayUpload
		if err != nil || json.Unmarshal(b, &u) != nil || u.ID == 0 {
			continue
		}
		s.all[u.ID] = &u
		s.next = max(s.next, u.ID+1)
	}
	return s
}

func (s *replayStore) path(id uint64, ext string) string {
	return filepath.Join(s.dir, fmt.Sprintf("%d.%s", id, ext))
}

func (s *replayStore) save(u *replayUpload) { // (locked)
	b, _ := json.MarshalIndent(u, "", " ")
	if err := os.WriteFile(s.path(u.ID, "json"), b, 0o600); err != nil {
		log.Printf("[replay] %d: %v", u.ID, err)
	}
}

func (s *replayStore) prepare(owner uint64, raw []byte) (*replayUpload, error) {
	u, err := decodePlayLogParam(raw)
	if err != nil {
		return nil, err
	}
	t := make([]byte, 16)
	rand.Read(t)
	u.Owner, u.Token, u.Received = owner, hex.EncodeToString(t), time.Now().UTC()
	s.mu.Lock()
	defer s.mu.Unlock()
	u.ID = s.next
	s.next++
	s.all[u.ID] = u
	s.save(u)
	if len(s.all) > replayKept {
		ids := make([]uint64, 0, len(s.all))
		for id := range s.all {
			ids = append(ids, id)
		}
		sort.Slice(ids, func(i, j int) bool { return ids[i] < ids[j] })
		for _, id := range ids[:len(ids)-replayKept] {
			delete(s.all, id)
			os.Remove(s.path(id, "json"))
			os.Remove(s.path(id, "bin"))
			os.Remove(s.path(id, "ink"))
			os.Remove(s.path(id, "mov"))
		}
	}
	return u, nil
}

func (a *App) registerReplays(s *replayStore) {
	a.handle(protoDataStore, 66, "DataStore.PreparePostPlayLog", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		u, err := s.prepare(c.PID, r.Rest())
		if err != nil {
			log.Printf("[replay] pid %d PreparePostPlayLog: %v", c.PID, err)
			return nex.CoreInvalidArgument
		}
		log.Printf("[replay] pid %d play log %d: %s, session %#x, %d bytes", c.PID, u.ID, u.Stage, u.Session, u.Size)
		w.Struct(0, func(w *nex.Writer) { // DataStoreReqPostInfo
			w.U64(u.ID)
			w.String(fmt.Sprintf("%s/ds/log/%d/%s", dsUploadHost, u.ID, u.Token))
			w.U32(0) // request headers
			w.U32(0) // form fields
			w.Buffer(nil)
		})
		return nex.ResultSuccess
	})
}

// upload: the file, to the address given by method 66 (the game confirms nothing afterwards)
func (s *replayStore) upload(rw http.ResponseWriter, r *http.Request) {
	id, _ := strconv.ParseUint(r.PathValue("id"), 10, 64)
	s.mu.Lock()
	u := s.all[id]
	ok := u != nil && r.PathValue("token") == u.Token && !u.Uploaded
	s.mu.Unlock()
	if !ok {
		http.Error(rw, "no such object", http.StatusNotFound)
		return
	}
	body, err := readUpload(r, replayMaxFile)
	if err != nil {
		http.Error(rw, "bad upload", http.StatusBadRequest)
		return
	}
	f, err := decodeReplay(body)
	if err != nil {
		log.Printf("[replay] play log %d (%d bytes) does not decode, kept: %v", id, len(body), err)
	}
	s.mu.Lock()
	defer s.mu.Unlock()
	if err := os.WriteFile(s.path(id, "bin"), body, 0o600); err != nil {
		http.Error(rw, "storage", http.StatusInternalServerError)
		return
	}
	u.Uploaded = true
	s.save(u)
	if f != nil {
		log.Printf("[replay] play log %d uploaded: %d bytes, %d players, %.0f s, %d events", id, len(body), len(f.Players),
			float64(f.Frames)/60, len(f.Events))
	}
	rw.WriteHeader(http.StatusNoContent)
}

// sameBattle: do two consoles' uploads tell the same battle?
func sameBattle(a, b *replayUpload) bool {
	if a.Session != b.Session || a.StageID != b.StageID || a.Rule != b.Rule || a.Start.Sub(b.Start).Abs() > replaySameGap {
		return false
	}
	for i, s := range a.Slots {
		if i < len(b.Slots) && s.Account != b.Slots[i].Account {
			return false
		}
	}
	return a.Owner != b.Owner || a.ID == b.ID
}

// battle: the uploads of the battle upload id belongs to (sent ones only), by id; the first one names the battle
func (s *replayStore) battle(id uint64) []replayUpload {
	s.mu.Lock()
	defer s.mu.Unlock()
	u := s.all[id]
	if u == nil || !u.Uploaded {
		return nil
	}
	var out []replayUpload
	for _, v := range s.all {
		if v.Uploaded && sameBattle(u, v) {
			out = append(out, *v)
		}
	}
	sort.Slice(out, func(i, j int) bool { return out[i].ID < out[j].ID })
	return out
}

// find: the replay of a battle a player's results show (its start, on the same console's clock, and stage), nil when
// there is none. The upload returned is the battle's first one (its id: the address of the replay).
func (s *replayStore) find(owner uint64, start time.Time, stage int64) *replayUpload {
	if s == nil {
		return nil
	}
	var id uint64
	s.mu.Lock()
	for _, u := range s.all {
		if u.Owner == owner && u.StageID == stage && u.Uploaded && u.Start.Sub(start).Abs() <= 5*time.Second {
			id = u.ID
		}
	}
	s.mu.Unlock()
	if ups := s.battle(id); len(ups) > 0 {
		return &ups[0]
	}
	return nil
}
