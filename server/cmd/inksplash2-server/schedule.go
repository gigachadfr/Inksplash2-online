package main

// Schedules for the website and the bot, from the BCAT files the server hands out (INKSPLASH_BCAT_DIR):
//   vsdata/VSSetting_0.byaml   Phases: {DateTime, Regular {MapID0, MapID1, Rule}}, the Turf War stages of each period
//                              (Ranked and League stages are not listed: the game draws them from PhasesSeeds/LoopSeeds)
//   coopdata/CoopSetting.byaml Phases: {StartDateTime, EndDateTime, StageID, WeaponSets [4], RareWeaponID}
//   fesdata/Festival.byaml     FestivalId, Time {Announce, Start, End, Result}, Teams [{Name, ShortName, Color}], Rule,
//                              SpecialStage (absent: no Splatfest)
// Display names: <data>/names.json, made from the player's own game files by server/tools/names.py (never in git);
// without it, "Stage 12". Its "langs" table ({"USen": {...}}, names.py -all) gives the website's other languages.

import (
	"crypto/sha256"
	"encoding/json"
	"fmt"
	"os"
	"path/filepath"
	"sort"
	"sync"
	"time"

	"inksplash2/server/byaml"
)

type nameTable struct {
	Rules      map[string]string `json:"rules"`
	Stages     map[string]string `json:"stages"`
	CoopStages map[string]string `json:"coop_stages"`
	Weapons    map[string]string `json:"weapons"`
	Subs       map[string]string `json:"subs"`
	Specials   map[string]string `json:"specials"`
	Grades     map[string]string `json:"coop_grades"`
	Enemies    map[string]string `json:"coop_enemies"`
	Codes      map[string]int64  `json:"stage_codes"` // (map code, e.g. "Amida01" -> stage id)
	Head       map[string]string `json:"gear_head"`   // (gear ids in the match results)
	Clothes    map[string]string `json:"gear_clothes"`
	Shoes      map[string]string `json:"gear_shoes"`
	Abilities  map[string]string `json:"abilities"`
	// shop price of the gear Murch can order, by kind ("0" head, "1" clothes, "2" shoes) then id (orders.go)
	Prices map[string]map[string]int `json:"gear_price,omitempty"`
	// the names of the pictures in the game's own files, by table then id (names.py): the launcher shows the player's
	Images map[string]map[string]string `json:"images,omitempty"`
}

type Stage struct {
	ID    int64  `json:"id"`
	Name  string `json:"name"`
	Image string `json:"image,omitempty"` // (path of the operator's screenshot, site.go: /stage/<id>.jpg)
}

func withImage(st Stage) Stage {
	if stageImageFile(st.ID) != "" {
		st.Image = fmt.Sprintf("/stage/%d.jpg", st.ID)
	}
	return st
}

type TurfPhase struct {
	Start time.Time `json:"start"`
	End   time.Time `json:"end"` // (zero: last phase)
	Rule  string    `json:"rule"`
	Mode  string    `json:"mode"`
	Stage []Stage   `json:"stages"`
}

type CoopWeapon struct {
	ID   int64  `json:"id"`
	Name string `json:"name"`
}

type CoopPhase struct {
	Start   time.Time    `json:"start"`
	End     time.Time    `json:"end"`
	Stage   Stage        `json:"stage"`
	Weapons []CoopWeapon `json:"weapons"`
}

type FestTeam struct {
	Name      string            `json:"name"`
	ShortName string            `json:"short_name"`
	Color     string            `json:"color"` // #rrggbb
	names     map[string]string // (by region code, EUfr...: the website's languages)
	shorts    map[string]string
}

type Festival struct {
	ID       int64      `json:"id"`
	Announce time.Time  `json:"announce"`
	Start    time.Time  `json:"start"`
	End      time.Time  `json:"end"`
	Result   time.Time  `json:"result"`
	Teams    []FestTeam `json:"teams"` // (two teams; the file's third entry is the neutral colour)
	Rule     string     `json:"rule"`
	Mode     string     `json:"mode"`
	Stage    *Stage     `json:"special_stage,omitempty"`
	State    string     `json:"state"` // "announced", "running", "counting", "results", "past", "upcoming"
}

type Schedule struct {
	Turf []TurfPhase `json:"turf"` // current and later periods
	Coop []CoopPhase `json:"coop"` // current and next shifts
	Fest *Festival   `json:"festival,omitempty"`
	// Ranked and League: drawn by the game from seeds, not in the files; the game's own draw, reported by the
	// players' games (ranked.go). Current and next 2.
	Ranked      []TurfPhase `json:"ranked"`
	League      []TurfPhase `json:"league"`
	RankedKnown bool        `json:"ranked_known"`
}

type scheduler struct {
	bcat, namesPath string
	fesDir          func() string // (the served fesdata: festadmin.go)
	mu              sync.Mutex
	sum             [32]byte
	names           nameTable
	langs           map[string]nameTable // (by region code)
	ranked          []rankedPhase        // (ranked.go: Ranked / League phases reported by the game)
	turf            []TurfPhase
	coop            []CoopPhase
	fest            *Festival
	loaded          time.Time
}

func newScheduler(bcatDir, dataDir string) *scheduler {
	s := &scheduler{bcat: bcatDir, namesPath: filepath.Join(dataDir, "names.json")}
	s.fesDir = func() string { return filepath.Join(s.bcat, "fesdata") }
	s.loadRanked()
	return s
}

func (s *scheduler) name(m map[string]string, id int64, kind string) string {
	if n, ok := m[fmt.Sprint(id)]; ok {
		return n
	}
	return fmt.Sprintf("%s %d", kind, id)
}

func (s *scheduler) weaponName(n nameTable, lang string, id int64) string {
	switch id {
	case -1:
		return tr(lang, "weapon.random")
	case -2:
		return tr(lang, "weapon.random_gold")
	}
	return s.name(n.Weapons, id, "Arme")
}

func (s *scheduler) ruleName(n nameTable, r string) string {
	if v, ok := n.Rules[r]; ok {
		return v
	}
	return r
}

// namesFor: the table of a website language (the default one when names.json has no "langs" or not this one)
func (s *scheduler) namesFor(lang string) nameTable {
	if t, ok := s.langs[langInfo(lang).Region]; ok {
		return t
	}
	return s.names
}

func (s *scheduler) NamesFor(lang string) nameTable {
	s.mu.Lock()
	defer s.mu.Unlock()
	s.reload()
	return s.namesFor(lang)
}

// reload: re-read the files when any changed (hash of all of them, cheap: a few hundred KB)
func (s *scheduler) reload() {
	if time.Since(s.loaded) < 30*time.Second {
		return
	}
	s.loaded = time.Now()
	files := []string{filepath.Join(s.bcat, "vsdata", "VSSetting_0.byaml"), filepath.Join(s.bcat, "coopdata", "CoopSetting.byaml"),
		filepath.Join(s.fesDir(), "Festival.byaml"), s.namesPath}
	data := make([][]byte, len(files))
	h := sha256.New()
	for i, f := range files {
		data[i], _ = os.ReadFile(f)
		h.Write([]byte(fmt.Sprintf("%d:", len(data[i]))))
		h.Write(data[i])
	}
	var sum [32]byte
	copy(sum[:], h.Sum(nil))
	if sum == s.sum {
		return
	}
	s.sum = sum
	s.names = nameTable{}
	json.Unmarshal(data[3], &s.names)
	var all struct {
		Langs map[string]nameTable `json:"langs"`
	}
	json.Unmarshal(data[3], &all)
	s.langs = all.Langs
	s.turf, s.coop, s.fest = nil, nil, nil
	if root, err := byaml.Parse(data[0]); err == nil && len(data[0]) > 0 {
		for _, p := range byaml.List(byaml.Map(root)["Phases"]) {
			pm := byaml.Map(p)
			reg := byaml.Map(pm["Regular"])
			if reg == nil {
				continue
			}
			ph := TurfPhase{Start: byaml.Time(pm["DateTime"]), Rule: byaml.Str(reg["Rule"])}
			for _, k := range []string{"MapID0", "MapID1"} {
				if v, ok := reg[k]; ok {
					id := byaml.Int(v)
					ph.Stage = append(ph.Stage, Stage{ID: id, Name: s.name(s.names.Stages, id, "Stage")})
				}
			}
			ph.Mode = s.ruleName(s.names, ph.Rule)
			s.turf = append(s.turf, ph)
		}
		sort.Slice(s.turf, func(i, j int) bool { return s.turf[i].Start.Before(s.turf[j].Start) })
		for i := range s.turf {
			if i+1 < len(s.turf) {
				s.turf[i].End = s.turf[i+1].Start
			}
		}
	}
	if root, err := byaml.Parse(data[1]); err == nil && len(data[1]) > 0 {
		for _, p := range byaml.List(byaml.Map(root)["Phases"]) {
			pm := byaml.Map(p)
			id := byaml.Int(pm["StageID"])
			ph := CoopPhase{Start: byaml.Time(pm["StartDateTime"]), End: byaml.Time(pm["EndDateTime"]),
				Stage: Stage{ID: id, Name: s.name(s.names.CoopStages, id, "Stage")}}
			for _, w := range byaml.List(pm["WeaponSets"]) {
				wid := byaml.Int(w)
				ph.Weapons = append(ph.Weapons, CoopWeapon{wid, s.weaponName(s.names, defaultLang, wid)})
			}
			s.coop = append(s.coop, ph)
		}
		sort.Slice(s.coop, func(i, j int) bool { return s.coop[i].Start.Before(s.coop[j].Start) })
	}
	if root, err := byaml.Parse(data[2]); err == nil && len(data[2]) > 0 {
		fm := byaml.Map(root)
		tm := byaml.Map(fm["Time"])
		if fm != nil && tm != nil {
			f := &Festival{ID: byaml.Int(fm["FestivalId"]), Announce: byaml.Time(tm["Announce"]), Start: byaml.Time(tm["Start"]),
				End: byaml.Time(tm["End"]), Result: byaml.Time(tm["Result"])}
			rule := byaml.Str(fm["Rule"])
			if rule == "" || rule == "cPnt" {
				rule = "cFes"
			}
			f.Rule, f.Mode = rule, s.ruleName(s.names, rule)
			if v, ok := fm["SpecialStage"]; ok {
				id := byaml.Int(v)
				f.Stage = &Stage{ID: id, Name: s.name(s.names.Stages, id, "Stage")}
			}
			texts := func(v any) map[string]string {
				out := map[string]string{}
				for k, t := range byaml.Map(v) {
					if str := byaml.Str(t); str != "" {
						out[k] = str
					}
				}
				return out
			}
			for i, t := range byaml.List(fm["Teams"]) {
				if i >= 2 {
					break
				}
				tm := byaml.Map(t)
				ft := FestTeam{names: texts(tm["Name"]), shorts: texts(tm["ShortName"]), Color: "#888888"}
				ft.Name, ft.ShortName = festText(ft.names, "EUfr"), festText(ft.shorts, "EUfr")
				if c := byaml.List(tm["Color"]); len(c) >= 3 {
					ch := func(v any) int { return min(255, max(0, int(byaml.Float(v)*255+0.5))) }
					ft.Color = fmt.Sprintf("#%02x%02x%02x", ch(c[0]), ch(c[1]), ch(c[2]))
				}
				f.Teams = append(f.Teams, ft)
			}
			if len(f.Teams) == 2 {
				s.fest = f
			}
		}
	}
}

// festText: a Splatfest text in a region's language, else the same language of the other region, else English, else any
func festText(m map[string]string, region string) string {
	same := map[string]string{"EUfr": "USfr", "USfr": "EUfr", "EUen": "USen", "USen": "EUen", "EUes": "USes", "USes": "EUes"}
	for _, k := range []string{region, same[region], "USen", "EUen", "EUfr", "JPja"} {
		if t := m[k]; t != "" {
			return t
		}
	}
	for _, k := range sortedKeys(m) {
		return m[k]
	}
	return ""
}

func sortedKeys(m map[string]string) []string {
	out := make([]string, 0, len(m))
	for k := range m {
		out = append(out, k)
	}
	sort.Strings(out)
	return out
}

func festState(f *Festival, now time.Time) string {
	switch {
	case now.Before(f.Announce):
		return "upcoming"
	case now.Before(f.Start):
		return "announced"
	case now.Before(f.End):
		return "running"
	case now.Before(f.Result):
		return "counting"
	case now.Before(f.Result.Add(7 * 24 * time.Hour)):
		return "results"
	}
	return "past"
}

// coopStageAt: the stage of the Salmon Run shift that was open at t (0: the schedule does not know)
func (s *scheduler) coopStageAt(t time.Time) int64 {
	if s == nil {
		return 0
	}
	s.mu.Lock()
	defer s.mu.Unlock()
	s.reload()
	for _, p := range s.coop {
		if !t.Before(p.Start) && t.Before(p.End) {
			return p.Stage.ID
		}
	}
	return 0
}

// Get: the current and next turf periods (3), Salmon Run shifts (current + 3), the festival (with its state), in
// English: the Discord bot and the game's Rich Presence (internal.go /internal/schedule, site.go /api/web/now).
func (s *scheduler) Get(now time.Time) Schedule { return s.GetLang(now, "en-US") }

// GetLang: the same with the names in a website language.
func (s *scheduler) GetLang(now time.Time, lang string) Schedule {
	s.mu.Lock()
	defer s.mu.Unlock()
	s.reload()
	n := s.namesFor(lang)
	var out Schedule
	for _, p := range s.turf {
		if (p.End.IsZero() || p.End.After(now)) && len(out.Turf) < 3 {
			p.Stage = append([]Stage(nil), p.Stage...)
			for i := range p.Stage {
				p.Stage[i].Name = s.name(n.Stages, p.Stage[i].ID, "Stage")
				p.Stage[i] = withImage(p.Stage[i])
			}
			p.Mode = s.ruleName(n, p.Rule)
			out.Turf = append(out.Turf, p)
		}
	}
	for _, p := range s.coop {
		if p.End.After(now) && len(out.Coop) < 4 {
			p.Stage.Name = s.name(n.CoopStages, p.Stage.ID, "Stage")
			p.Stage = withImage(p.Stage)
			p.Weapons = append([]CoopWeapon(nil), p.Weapons...)
			for i := range p.Weapons {
				p.Weapons[i].Name = s.weaponName(n, lang, p.Weapons[i].ID)
			}
			out.Coop = append(out.Coop, p)
		}
	}
	out.Ranked = s.rankedPhases(now, n, 1, 3)
	out.League = s.rankedPhases(now, n, 2, 3)
	out.RankedKnown = len(out.Ranked) > 0
	if out.RankedKnown { // (the game's own 2-hour Turf War draw, from the same report: ranked.go)
		out.Turf = s.rankedPhases(now, n, 0, 3)
	}
	if s.fest != nil {
		f := *s.fest
		f.State = festState(&f, now)
		f.Mode = s.ruleName(n, f.Rule)
		if f.Stage != nil {
			st := Stage{ID: f.Stage.ID, Name: s.name(n.Stages, f.Stage.ID, "Stage")}
			f.Stage = &st
		}
		f.Teams = append([]FestTeam(nil), f.Teams...)
		region := langInfo(lang).Region
		for i := range f.Teams {
			if len(f.Teams[i].names) == 0 {
				continue
			}
			f.Teams[i].Name, f.Teams[i].ShortName = festText(f.Teams[i].names, region), festText(f.Teams[i].shorts, region)
		}
		out.Fest = &f
	}
	return out
}

// BCATFiles: how many schedule files are present (status).
func (s *scheduler) BCATFiles() int {
	n := 0
	for _, f := range []string{filepath.Join(s.bcat, "vsdata/VSSetting_0.byaml"), filepath.Join(s.bcat, "coopdata/CoopSetting.byaml"),
		filepath.Join(s.fesDir(), "Festival.byaml")} {
		if _, err := os.Stat(f); err == nil {
			n++
		}
	}
	return n
}

// Names: the display-name table (for results).
func (s *scheduler) Names() nameTable {
	s.mu.Lock()
	defer s.mu.Unlock()
	s.reload()
	return s.names
}
