package main

// Salmon Run results (DataStore method 69, UploadCoopResult), decoded from the uploads the game sends after each
// shift. Layout worked out from captured uploads (results/<pid>/*.bin) against the result screens; fields still
// unsure are kept but marked "raw" (not shown).
//
//	struct v0 {
//	  u32 job number (shifts worked)
//	  DateTime shift start, shift end, played at
//	  u8  ?; u32 grade (0 Apprentice .. 5 Profreshional); u32 grade points; i32 grade change; u32 job score; u32 pay grade %
//	  u32 ?; u8 ? (1..7, not the stage: it changes from one job to the next within a shift); u32 raw (hazard x10?)
//	  List<(u32 enemy, u32 count)> enemies that appeared
//	  List<struct v0 {6 x u32}> waves (raw: power eggs, golden eggs...)
//	  struct v1 player {u64 id; String name; u32 golden eggs; u32 power eggs; u32 raw1; u32 raw2; u32 special;
//	                    List<u32> weapon per wave; List<u32> specials used per wave; List<(u32 enemy, u32 kills)>; ...}
//	  List<struct v1 teammate (same)>
//	}
//	struct v2 totals {u32 grizzco points; u32 shifts; u32 golden eggs; u32 power eggs; u32 rescued; u32 points}

import (
	"encoding/binary"
	"errors"
	"fmt"
	"os"
	"path/filepath"
	"slices"
	"sort"
	"strconv"
	"sync"
	"time"
)

type coopPlayer struct {
	ID          uint64         `json:"id"`
	Name        string         `json:"name"`
	GoldenEggs  uint32         `json:"golden_eggs"`
	PowerEggs   uint32         `json:"power_eggs"`
	Raw1        uint32         `json:"raw1"` // (rescues or deaths: to confirm)
	Raw2        uint32         `json:"raw2"`
	Special     uint32         `json:"special"`
	Weapons     []uint32       `json:"weapons"`
	SpecialUses []uint32       `json:"special_uses"`
	Kills       map[int]uint32 `json:"kills"`
	Rest        []byte         `json:"rest,omitempty"`
}

type CoopResult struct {
	Job         uint32         `json:"job"`
	ShiftStart  time.Time      `json:"shift_start"`
	ShiftEnd    time.Time      `json:"shift_end"`
	PlayedAt    time.Time      `json:"played_at"`
	Grade       uint32         `json:"grade"`
	GradePoints uint32         `json:"grade_points"`
	GradeChange int32          `json:"grade_change"`
	Score       uint32         `json:"score"`
	PayGrade    uint32         `json:"pay_grade"`
	Stage       int64          `json:"stage"` // (not in the upload: the shift's, from the schedule; eachShift. 0 = not known)
	HazardRaw   uint32         `json:"hazard_raw"`
	Appeared    map[int]uint32 `json:"appeared"`
	Waves       [][]uint32     `json:"waves_raw"`
	Me          coopPlayer     `json:"me"`
	Team        []coopPlayer   `json:"team"`
	Totals      []uint32       `json:"totals_raw"`
	Sent        time.Time      `json:"-"` // (when it arrived: eachShift)
}

// nexDateTime: year<<26 | month<<22 | day<<17 | hour<<12 | minute<<6 | second
func nexDateTime(v uint64) time.Time {
	if v == 0 {
		return time.Time{}
	}
	return time.Date(int(v>>26), time.Month(v>>22&15), int(v>>17&31), int(v>>12&31), int(v>>6&63), int(v&63), 0, time.UTC)
}

type rd struct {
	b   []byte
	o   int
	err error
}

func (r *rd) need(n int) bool {
	if r.err == nil && r.o+n > len(r.b) {
		r.err = fmt.Errorf("short at %d (+%d of %d)", r.o, n, len(r.b))
	}
	return r.err == nil
}
func (r *rd) u8() uint8 {
	if !r.need(1) {
		return 0
	}
	r.o++
	return r.b[r.o-1]
}
func (r *rd) u16() uint16 {
	if !r.need(2) {
		return 0
	}
	r.o += 2
	return binary.LittleEndian.Uint16(r.b[r.o-2:])
}
func (r *rd) u32() uint32 {
	if !r.need(4) {
		return 0
	}
	r.o += 4
	return binary.LittleEndian.Uint32(r.b[r.o-4:])
}
func (r *rd) u64() uint64 {
	if !r.need(8) {
		return 0
	}
	r.o += 8
	return binary.LittleEndian.Uint64(r.b[r.o-8:])
}
func (r *rd) str() string {
	n := int(r.u16())
	if !r.need(n) {
		return ""
	}
	s := r.b[r.o : r.o+n]
	r.o += n
	for i, c := range s {
		if c == 0 {
			s = s[:i]
			break
		}
	}
	return string(s)
}

// structBody: a NEX structure header (u8 version, u32 length); returns a reader on its body and skips it here.
func (r *rd) structBody() *rd {
	r.u8()
	n := int(r.u32())
	if !r.need(n) {
		return &rd{err: r.err}
	}
	s := &rd{b: r.b[r.o : r.o+n]}
	r.o += n
	return s
}

func (r *rd) count(max int) int {
	n := int(r.u32())
	if n > max && r.err == nil {
		r.err = fmt.Errorf("list of %d at %d", n, r.o-4)
	}
	return n
}

func (r *rd) pairs() map[int]uint32 {
	n := r.count(64)
	m := map[int]uint32{}
	for i := 0; i < n && r.err == nil; i++ {
		k := r.u32()
		m[int(k)] = r.u32()
	}
	return m
}

func (r *rd) list32() []uint32 {
	n := r.count(16)
	out := []uint32{}
	for i := 0; i < n && r.err == nil; i++ {
		out = append(out, r.u32())
	}
	return out
}

func readCoopPlayer(r *rd) coopPlayer {
	s := r.structBody()
	p := coopPlayer{ID: s.u64(), Name: s.str()}
	p.GoldenEggs, p.PowerEggs, p.Raw1, p.Raw2, p.Special = s.u32(), s.u32(), s.u32(), s.u32(), s.u32()
	p.Weapons = s.list32()
	p.SpecialUses = s.list32()
	p.Kills = s.pairs()
	if s.err == nil && s.o < len(s.b) {
		p.Rest = append([]byte(nil), s.b[s.o:]...)
	}
	if s.err != nil && r.err == nil {
		r.err = s.err
	}
	return p
}

func decodeCoopResult(raw []byte) (*CoopResult, error) {
	top := &rd{b: raw}
	r := top.structBody()
	c := &CoopResult{}
	c.Job = r.u32()
	c.ShiftStart, c.ShiftEnd, c.PlayedAt = nexDateTime(r.u64()), nexDateTime(r.u64()), nexDateTime(r.u64())
	r.u8()
	c.Grade, c.GradePoints, c.GradeChange, c.Score, c.PayGrade = r.u32(), r.u32(), int32(r.u32()), r.u32(), r.u32()
	r.u32()
	r.u8()
	c.HazardRaw = r.u32()
	c.Appeared = r.pairs()
	for n, i := r.count(5), 0; i < n && r.err == nil; i++ {
		w := r.structBody()
		var vals []uint32
		for w.err == nil && w.o+4 <= len(w.b) {
			vals = append(vals, w.u32())
		}
		c.Waves = append(c.Waves, vals)
	}
	c.Me = readCoopPlayer(r)
	for n, i := r.count(coopCrewMost-1), 0; i < n && r.err == nil; i++ {
		if p := readCoopPlayer(r); p.Name != "" || p.PowerEggs > 0 {
			c.Team = append(c.Team, p)
		}
	}
	if r.err != nil {
		return nil, r.err
	}
	if top.o < len(top.b) {
		t := top.structBody()
		for t.err == nil && t.o+4 <= len(t.b) {
			c.Totals = append(c.Totals, t.u32())
		}
	}
	if top.err != nil {
		return nil, top.err
	}
	if c.PlayedAt.IsZero() {
		return nil, errors.New("no date")
	}
	return c, nil
}

// ---- for the website and the bot

var coopBosses = []int{3, 6, 9, 12, 13, 14, 15, 16, 21}

type coopKill struct {
	Name  string
	Count uint32
}

type coopView struct {
	PlayedAt    time.Time
	Stage       string
	StageID     int64
	Weapons     []string
	Special     string
	GoldenEggs  uint32
	PowerEggs   uint32
	Waves       int
	Grade       string
	GradePoints uint32
	GradeChange int32
	Score       uint32
	PayGrade    uint32
	BossKills   uint32
	Kills       []coopKill // (bosses killed, by count)
	Team        []string
	Replay      uint64 // (coopreplay.go; 0: none)
}

func nameOr(m map[string]string, id any, def string) string {
	if n, ok := m[fmt.Sprint(id)]; ok && n != "" {
		return n
	}
	return def
}

// coopResults: a player's newest n Salmon Run results, decoded from the kept uploads.
func (w *Web) coopResults(pid uint64, n int, lang string) []coopView {
	names := w.sched.NamesFor(lang)
	var out []coopView
	w.eachShift(pid, n, func(c *CoopResult) {
		v := coopView{PlayedAt: c.PlayedAt, StageID: c.Stage, Stage: nameOr(names.CoopStages, c.Stage, "Salmon Run"),
			Special: nameOr(names.Specials, c.Me.Special, ""), GoldenEggs: c.Me.GoldenEggs, PowerEggs: c.Me.PowerEggs,
			Waves: len(c.Waves), Grade: nameOr(names.Grades, c.Grade, ""), GradePoints: c.GradePoints, GradeChange: c.GradeChange,
			Score: c.Score, PayGrade: c.PayGrade}
		for _, wid := range c.Me.Weapons {
			v.Weapons = append(v.Weapons, nameOr(names.Weapons, wid, fmt.Sprint("Arme ", wid)))
		}
		for _, b := range coopBosses {
			if k := c.Me.Kills[b]; k > 0 {
				v.BossKills += k
				v.Kills = append(v.Kills, coopKill{nameOr(names.Enemies, b, fmt.Sprint("Boss ", b)), k})
			}
		}
		sort.Slice(v.Kills, func(i, j int) bool { return v.Kills[i].Count > v.Kills[j].Count })
		for _, t := range w.coopTeam(pid, c) {
			v.Team = append(v.Team, t.Name)
		}
		v.Replay = w.coopReplayOf(pid, c)
		out = append(out, v)
	})
	return out
}

// eachShift: a player's Salmon Run shifts, newest first, at most n
func (w *Web) eachShift(pid uint64, n int, f func(c *CoopResult)) {
	if w.app == nil || w.app.resultsDir == "" {
		return
	}
	files, _ := filepath.Glob(filepath.Join(w.app.resultsDir, fmt.Sprint(pid), "*-69-*.bin"))
	sort.Sort(sort.Reverse(sort.StringSlice(files))) // (names start with the date)
	for _, name := range files {
		if n <= 0 {
			return
		}
		raw, err := os.ReadFile(name)
		if err != nil {
			continue
		}
		c, err := decodeCoopResult(raw)
		if err != nil {
			continue
		}
		c.Stage = w.sched.coopStageAt(c.ShiftStart)
		if a := w.accountOf(pid); a != nil && c.Me.ID == 0 { // (a Great War's players above the fourth sent nothing about themselves, until 2026-12-31)
			c.Me.Name = a.Name
			fmt.Sscanf(a.NSAID, "%x", &c.Me.ID)
		}
		if s := filepath.Base(name); len(s) > 19 {
			c.Sent, _ = time.Parse("20060102-150405.000", s[:19])
		}
		f(c)
		n--
	}
}

func (w *Web) accountOf(pid uint64) *Account {
	if w.store == nil {
		return nil
	}
	return w.store.ByPID(pid)
}

// ---- crews of more than four (Great War). A result tells of four players at most: the others are found in what they sent themselves.

const (
	coopCrewMost   = 12
	coopResultsGap = time.Minute // the crew's results arrive together
)

type shiftFileAt struct {
	pid  uint64
	sent time.Time
	path string
}

// shiftIndex: when each player sent the results of a shift; a player's folder is read again when it has changed
type shiftIndex struct {
	mu   sync.Mutex
	dirs map[string]*shiftDir
}

type shiftDir struct {
	mod   time.Time
	files []shiftFileAt // (by date)
}

// around: the results sent within gap of t
func (x *shiftIndex) around(dir string, t time.Time, gap time.Duration) (out []shiftFileAt) {
	x.mu.Lock()
	defer x.mu.Unlock()
	if x.dirs == nil {
		x.dirs = map[string]*shiftDir{}
	}
	players, _ := os.ReadDir(dir)
	for _, p := range players {
		pid, err := strconv.ParseUint(p.Name(), 10, 64)
		if err != nil {
			continue
		}
		at := filepath.Join(dir, p.Name())
		st, err := os.Stat(at)
		if err != nil {
			continue
		}
		d := x.dirs[p.Name()]
		if d == nil || !d.mod.Equal(st.ModTime()) || time.Since(d.mod) < 2*time.Second { // (two files in the same tick of the clock)
			d = &shiftDir{mod: st.ModTime()}
			names, _ := filepath.Glob(filepath.Join(at, "*-69-*.bin"))
			sort.Strings(names)
			for _, n := range names {
				if s := filepath.Base(n); len(s) > 19 {
					if sent, err := time.Parse("20060102-150405.000", s[:19]); err == nil {
						d.files = append(d.files, shiftFileAt{pid, sent, n})
					}
				}
			}
			x.dirs[p.Name()] = d
		}
		for i := sort.Search(len(d.files), func(i int) bool { return !d.files[i].sent.Before(t.Add(-gap)) }); i < len(d.files) && !d.files[i].sent.After(t.Add(gap)); i++ {
			out = append(out, d.files[i])
		}
	}
	return out
}

// sameShift: two results of one shift (its waves are the same; the crew's power eggs, the third number, can differ by one)
func sameShift(a, b *CoopResult) bool {
	if !a.ShiftStart.Equal(b.ShiftStart) || len(a.Waves) != len(b.Waves) || len(a.Waves) == 0 {
		return false
	}
	for i := range a.Waves {
		if len(a.Waves[i]) != len(b.Waves[i]) {
			return false
		}
		for k := range a.Waves[i] {
			if k != 2 && a.Waves[i][k] != b.Waves[i][k] {
				return false
			}
		}
	}
	return true
}

// coopTeam: the players with whom pid worked the shift c
func (w *Web) coopTeam(pid uint64, c *CoopResult) []coopPlayer {
	if len(c.Team) < 3 || c.Sent.IsZero() || w.app == nil || w.app.resultsDir == "" { // (three: four players, perhaps more)
		return c.Team
	}
	team, known := slices.Clone(c.Team), map[uint64]bool{0: true, c.Me.ID: true}
	for _, p := range team {
		known[p.ID] = true
	}
	for _, f := range w.shifts.around(w.app.resultsDir, c.Sent, coopResultsGap) {
		if f.pid == pid || len(team) >= coopCrewMost-1 {
			continue
		}
		raw, err := os.ReadFile(f.path)
		if err != nil {
			continue
		}
		o, err := decodeCoopResult(raw)
		if err != nil || !sameShift(c, o) {
			continue
		}
		if a := w.accountOf(f.pid); a != nil && o.Me.ID == 0 {
			o.Me.Name = a.Name
			fmt.Sscanf(a.NSAID, "%x", &o.Me.ID)
		}
		if o.Me.Name != "" && !known[o.Me.ID] {
			known[o.Me.ID] = true
			team = append(team, o.Me)
		}
	}
	return team
}
