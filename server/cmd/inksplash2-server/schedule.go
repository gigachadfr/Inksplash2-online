package main

// Schedules for the website and the bot, from the BCAT files the server hands out (INKSPLASH_BCAT_DIR):
//   vsdata/VSSetting_0.byaml   Phases: {DateTime, Regular {MapID0, MapID1, Rule}}, the Turf War stages of each period
//                              (Ranked and League stages are not listed: the game draws them from PhasesSeeds/LoopSeeds)
//   coopdata/CoopSetting.byaml Phases: {StartDateTime, EndDateTime, StageID, WeaponSets [4], RareWeaponID}
//   fesdata/Festival.byaml     FestivalId, Time {Announce, Start, End, Result}, Teams [{Name, ShortName, Color}], Rule,
//                              SpecialStage (absent: no Splatfest)
// Display names: <data>/names.json, made from the player's own game files by server/tools/names.py (never in git);
// without it, "Stage 12".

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
	Specials   map[string]string `json:"specials"`
	Grades     map[string]string `json:"coop_grades"`
	Enemies    map[string]string `json:"coop_enemies"`
	Codes      map[string]int64  `json:"stage_codes"` // (map code, e.g. "Amida01" -> stage id)
	Head       map[string]string `json:"gear_head"`   // (gear ids in the match results)
	Clothes    map[string]string `json:"gear_clothes"`
	Shoes      map[string]string `json:"gear_shoes"`
	Abilities  map[string]string `json:"abilities"`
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
	Name      string `json:"name"`
	ShortName string `json:"short_name"`
	Color     string `json:"color"` // #rrggbb
}

type Festival struct {
	ID       int64      `json:"id"`
	Announce time.Time  `json:"announce"`
	Start    time.Time  `json:"start"`
	End      time.Time  `json:"end"`
	Result   time.Time  `json:"result"`
	Teams    []FestTeam `json:"teams"` // (two teams; the file's third entry is the neutral colour)
	Mode     string     `json:"mode"`
	Stage    *Stage     `json:"special_stage,omitempty"`
	State    string     `json:"state"` // "announced", "running", "counting", "results", "past", "upcoming"
}

type Schedule struct {
	Turf []TurfPhase `json:"turf"` // current and later periods
	Coop []CoopPhase `json:"coop"` // current and next shifts
	Fest *Festival   `json:"festival,omitempty"`
	// Ranked and League: drawn by the game from seeds, not in the files (later: the game's own draw)
	RankedKnown bool `json:"ranked_known"`
}

type scheduler struct {
	bcat, namesPath string
	fesDir          func() string // (the served fesdata: festadmin.go)
	mu              sync.Mutex
	sum             [32]byte
	names           nameTable
	turf            []TurfPhase
	coop            []CoopPhase
	fest            *Festival
	loaded          time.Time
}

func newScheduler(bcatDir, dataDir string) *scheduler {
	s := &scheduler{bcat: bcatDir, namesPath: filepath.Join(dataDir, "names.json")}
	s.fesDir = func() string { return filepath.Join(s.bcat, "fesdata") }
	return s
}

func (s *scheduler) name(m map[string]string, id int64, kind string) string {
	if n, ok := m[fmt.Sprint(id)]; ok {
		return n
	}
	return fmt.Sprintf("%s %d", kind, id)
}

func (s *scheduler) weaponName(id int64) string {
	switch id {
	case -1:
		return "Arme aléatoire"
	case -2:
		return "Arme aléatoire (dorée)"
	}
	return s.name(s.names.Weapons, id, "Arme")
}

func (s *scheduler) ruleName(r string) string {
	if n, ok := s.names.Rules[r]; ok {
		return n
	}
	return r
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
			ph.Mode = s.ruleName(ph.Rule)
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
				ph.Weapons = append(ph.Weapons, CoopWeapon{wid, s.weaponName(wid)})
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
			f.Mode = s.ruleName(rule)
			if v, ok := fm["SpecialStage"]; ok {
				id := byaml.Int(v)
				f.Stage = &Stage{ID: id, Name: s.name(s.names.Stages, id, "Stage")}
			}
			lang := func(v any) string {
				m := byaml.Map(v)
				for _, k := range []string{"EUfr", "USfr", "EUen", "USen", "JPja"} {
					if t := byaml.Str(m[k]); t != "" {
						return t
					}
				}
				return ""
			}
			for i, t := range byaml.List(fm["Teams"]) {
				if i >= 2 {
					break
				}
				tm := byaml.Map(t)
				ft := FestTeam{Name: lang(tm["Name"]), ShortName: lang(tm["ShortName"]), Color: "#888888"}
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

// Get: the current and next turf periods (3), Salmon Run shifts (current + 3), the festival (with its state).
func (s *scheduler) Get(now time.Time) Schedule {
	s.mu.Lock()
	defer s.mu.Unlock()
	s.reload()
	var out Schedule
	for _, p := range s.turf {
		if (p.End.IsZero() || p.End.After(now)) && len(out.Turf) < 3 {
			p.Stage = append([]Stage(nil), p.Stage...)
			for i := range p.Stage {
				p.Stage[i] = withImage(p.Stage[i])
			}
			out.Turf = append(out.Turf, p)
		}
	}
	for _, p := range s.coop {
		if p.End.After(now) && len(out.Coop) < 4 {
			p.Stage = withImage(p.Stage)
			out.Coop = append(out.Coop, p)
		}
	}
	if s.fest != nil {
		f := *s.fest
		f.State = festState(&f, now)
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
