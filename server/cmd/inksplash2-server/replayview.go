package main

// Match replays on the website: /replay/<id> (signed-in players), drawn by static/replay.js from /replay/<id>/data. Every
// console's file has the paths of one or two players (replay.go): the battle's files are put together here.

import (
	"encoding/json"
	"fmt"
	"math"
	"net/http"
	"os"
	"path/filepath"
	"sort"
	"strconv"
	"strings"
	"time"
)

type replayPlayerView struct {
	Slot    int             `json:"slot"`
	Team    int             `json:"team"` // (0, 1; -1: not known, nobody recorded this player)
	Name    string          `json:"name"`
	PID     uint64          `json:"pid,omitempty"` // (an account of this server)
	Weapon  string          `json:"weapon,omitempty"`
	Main    *uint32         `json:"weapon_id,omitempty"` // (its picture in the launcher)
	Image   string          `json:"image,omitempty"`
	Pos     [][4]float64    `json:"pos"` // frame, x, y, z
	Painted [][2]float64    `json:"painted,omitempty"`
	Ink     [][2]float64    `json:"ink,omitempty"`
	Special [][2]float64    `json:"special,omitempty"`
	Squid   [][2]int        `json:"squid,omitempty"` // from, to: in the form of a squid (replaymoves.go)
	Jumps   [][3]int        `json:"jumps,omitempty"` // super jumps: asked for, in the air, landed
	Coop    *coopPlayerView `json:"coop,omitempty"`  // (coopreplay.go)
}

type replayEventView struct {
	F     int        `json:"f"`
	Type  string     `json:"t"`
	Slot  int        `json:"s"`
	Other int        `json:"o"`           // (-1: nobody)
	Value float64    `json:"v,omitempty"` // (hit: health taken, of 100)
	With  string     `json:"w,omitempty"` // (hit, death: the main weapon it was done with)
	At    [3]float64 `json:"at"`
	with  int64      // (weapon id, -1: not a main weapon)
}

type replayView struct {
	ID      uint64             `json:"id"`
	Frames  int                `json:"frames"` // (60 per second)
	Stage   string             `json:"stage"`
	StageID int64              `json:"stage_id"`
	Rule    string             `json:"rule"`
	Start   time.Time          `json:"start"`
	Players []replayPlayerView `json:"players"`
	Events  []replayEventView  `json:"events"`
	Map     *replayMap         `json:"map,omitempty"`
	Ink     string             `json:"ink,omitempty"` // (address of its ink: replayink.go)
	InkArea *[4]float64        `json:"ink_area,omitempty"`
	Colours []string           `json:"colours,omitempty"` // (team 0, 1)
	Coop    *coopView2         `json:"coop,omitempty"`    // (a Salmon Run shift: coopreplay.go)
}

// replayMap: the operator's top view of a stage, <data>/stage-maps/<map code>.jpg (.png, .webp), never in git. The picture covers
// the square from -1000 to 1000 units, seen from above with x to the right and z down, unless its name says otherwise:
// <map code>@<x0>,<z0>,<x1>,<z1>.jpg. <map code>.relief@<the same>.png: its relief alone, black and white with transparency, which goes over
// the ink. cmd/inksplash2-stagemaps draws both from the game's files.
type replayMap struct {
	URL    string     `json:"url"`
	Relief string     `json:"relief,omitempty"`
	Area   [4]float64 `json:"area"`
	Code   string     `json:"code"` // (the map's name, and Version: the launcher keeps its pictures)
	Ver    string     `json:"ver"`
	Ground float64    `json:"ground,omitempty"` // (square units of ground that take ink: <data>/stage-maps/ground.json)
}

func (w *Web) stageMap(code string) (file string, area [4]float64) {
	area = [4]float64{-1000, -1000, 1000, 1000}
	if w.replays == nil || code == "" || strings.ContainsAny(code, "/\\*?[") {
		return "", area
	}
	files, _ := filepath.Glob(filepath.Join(filepath.Dir(w.replays.dir), "stage-maps", code+"*"))
	for _, f := range files {
		ext := filepath.Ext(f)
		name, at, sized := strings.Cut(strings.TrimSuffix(filepath.Base(f), ext), "@")
		if name != code || (ext != ".jpg" && ext != ".png" && ext != ".webp") {
			continue
		}
		if sized {
			a := area
			if n, _ := fmt.Sscanf(at, "%g,%g,%g,%g", &a[0], &a[1], &a[2], &a[3]); n != 4 || a[2] <= a[0] || a[3] <= a[1] {
				continue
			}
			area = a
		}
		return f, area
	}
	return "", area
}

func stageGround(dir, code string) float64 {
	var all map[string]float64
	if b, err := os.ReadFile(filepath.Join(dir, "ground.json")); err != nil || json.Unmarshal(b, &all) != nil {
		return 0
	}
	return all[code]
}

// mapCode: "Fld_Upland00_Vss" -> "Upland00", the key of the name tables' map codes
func mapCode(stage string) string {
	s := strings.TrimPrefix(stage, "Fld_")
	if i := strings.LastIndexByte(s, '_'); i > 0 {
		s = s[:i]
	}
	return s
}

func round(v float64, steps float64) float64 { return math.Round(v*steps) / steps }

// mergeReplay: one view from the files of a battle, in the uploads' order. A player recorded twice: the player's own
// console first. An event is taken from the file its player's path comes from.
func mergeReplay(ups []replayUpload, files []*replayFile) *replayView {
	v := &replayView{}
	source := map[int]int{} // slot -> file
	track := map[int]*replayTrack{}
	for i, f := range files {
		if f == nil {
			continue
		}
		v.Frames = max(v.Frames, f.Frames)
		for j := range f.Players {
			t := &f.Players[j]
			if track[t.Slot] == nil || (t.Account == f.Recorder && files[source[t.Slot]].Recorder != t.Account) {
				track[t.Slot], source[t.Slot] = t, i
			}
		}
	}
	names := map[int]string{}
	for _, u := range ups {
		for i, s := range u.Slots {
			if s.Account != 0 && names[i] == "" {
				names[i] = s.Name
			}
		}
	}
	for slot := 0; slot < 16; slot++ {
		t := track[slot]
		name, listed := names[slot]
		if t == nil && !listed {
			continue
		}
		p := replayPlayerView{Slot: slot, Team: -1, Name: name, Pos: [][4]float64{}}
		if t != nil {
			p.Team = t.Team
			for _, k := range t.Pos {
				p.Pos = append(p.Pos, [4]float64{float64(k.F), round(k.X, 10), round(k.Y, 10), round(k.Z, 10)})
			}
			vals := func(in []replayVal, steps float64) (out [][2]float64) {
				for _, k := range in {
					out = append(out, [2]float64{float64(k.F), round(k.V, steps)})
				}
				return
			}
			p.Painted, p.Ink, p.Special = vals(t.Painted, 1), vals(t.Ink, 100), vals(t.Special, 100)
		}
		v.Players = append(v.Players, p)
	}
	for i, f := range files {
		if f == nil {
			continue
		}
		for _, e := range f.Events {
			from, ok := source[e.Slot]
			if !ok && e.Other >= 0 {
				from, ok = source[e.Other]
			}
			if !ok || from != i || e.Type == "rule" {
				continue
			}
			o := replayEventView{F: e.F, Type: e.Type, Slot: e.Slot, Other: e.Other, with: -1}
			if e.Type == "hit" {
				o.Value = float64(e.Value) / 10
			}
			if e.Cause>>24 == 3 { // (3: a main weapon, its id below)
				o.with = int64(e.Cause & 0xffffff)
			}
			if e.Type == "spawn" {
				o.At = [3]float64{round(e.At.X, 10), round(e.At.Y, 10), round(e.At.Z, 10)}
			}
			v.Events = append(v.Events, o)
		}
	}
	sort.SliceStable(v.Events, func(i, j int) bool { return v.Events[i].F < v.Events[j].F })
	return v
}

// replayMapOf: the top view of a replay's stage, when there is one
func (w *Web) replayMapOf(v *replayView, code string) {
	f, area := w.stageMap(code)
	if f == "" {
		return
	}
	v.Map = &replayMap{URL: fmt.Sprintf("/replay/%d/map%s", v.ID, filepath.Ext(f)), Area: area, Ground: stageGround(filepath.Dir(f), code), Code: code}
	if st, err := os.Stat(f); err == nil {
		v.Map.Ver = fmt.Sprintf("%x-%x", st.ModTime().Unix(), st.Size())
	}
	if f, a := w.stageMap(code + ".relief"); f != "" && a == area {
		v.Map.Relief = fmt.Sprintf("/replay/%d/relief%s", v.ID, filepath.Ext(f))
	}
}

func (w *Web) replayOf(id uint64, lang string) *replayView {
	if id > coopReplays && w.coops != nil {
		return w.coopReplay(id, lang)
	}
	if w.replays == nil {
		return nil
	}
	ups := w.replays.battle(id)
	files := make([]*replayFile, len(ups))
	some := false
	for i, u := range ups {
		if b, err := os.ReadFile(w.replays.path(u.ID, "bin")); err == nil {
			if f, err := decodeReplay(b); err == nil && len(f.Players) > 0 {
				files[i], some = f, true
			}
		}
	}
	if !some {
		return nil
	}
	v := mergeReplay(ups, files)
	n := w.sched.NamesFor(lang)
	u := ups[0]
	v.ID, v.StageID, v.Start = u.ID, u.StageID, u.Start
	v.Stage = nameOr(n.Stages, u.StageID, mapCode(u.Stage))
	v.Rule = nameOr(n.Rules, ruleCodes[u.Rule], "")
	w.replayMapOf(v, mapCode(u.Stage))
	if inkOf(ups) != nil {
		v.Ink = fmt.Sprintf("/replay/%d/ink", u.ID)
		v.InkArea = &inkArea
	}
	v.Colours = coloursOf(ups)
	showMoves(v, w.replays.movesOf(ups))
	weapons := map[int]uint32{}
	for _, f := range files {
		if f != nil {
			for _, t := range f.Players {
				weapons[t.Slot] = t.Weapon
			}
		}
	}
	accounts := map[int]uint64{}
	for _, x := range ups {
		for i, s := range x.Slots {
			if s.Account != 0 {
				accounts[i] = s.Account
			}
		}
	}
	for i := range v.Events {
		if e := &v.Events[i]; e.with >= 0 && (e.Type == "hit" || e.Type == "death") {
			e.With = nameOr(n.Weapons, e.with, "")
		}
	}
	for i := range v.Players {
		p := &v.Players[i]
		if id, ok := weapons[p.Slot]; ok {
			p.Weapon, p.Main = nameOr(n.Weapons, id, fmt.Sprint("#", id)), &id
			p.Image = weaponWiki(id, nameOr(siteNames("en-US").Weapons, id, ""))
		}
		if a := accounts[p.Slot]; a != 0 && w.store != nil {
			if acc := w.store.ByNSA(fmt.Sprintf("%016x", a)); acc != nil {
				p.PID = acc.PID
			}
		}
	}
	return v
}

func (w *Web) replayRoutes(mux *http.ServeMux) {
	get := func(rw http.ResponseWriter, r *http.Request) *replayView {
		id, _ := strconv.ParseUint(r.PathValue("id"), 10, 64)
		v := w.replayOf(id, langOf(r))
		if v == nil {
			http.NotFound(rw, r)
		}
		return v
	}
	mux.HandleFunc("GET /replay/{id}", func(rw http.ResponseWriter, r *http.Request) {
		if w.signedIn(rw, r) == nil {
			return
		}
		if v := get(rw, r); v != nil {
			title := "replay.title"
			if v.Coop != nil {
				title = "replay.shift"
			}
			w.render(rw, r, "replay", title, "replay", v)
		}
	})
	mux.HandleFunc("GET /replay/{id}/data", func(rw http.ResponseWriter, r *http.Request) {
		if a, _ := w.sessionAccount(r); a == nil {
			http.Error(rw, "sign in", http.StatusUnauthorized)
			return
		}
		if v := get(rw, r); v != nil {
			siteHeaders(rw)
			rw.Header().Set("Cache-Control", "private, no-store")
			writeJSON(rw, 200, v)
		}
	})
	mux.HandleFunc("GET /replay/{id}/{file}", func(rw http.ResponseWriter, r *http.Request) {
		if a, _ := w.sessionAccount(r); a == nil {
			http.NotFound(rw, r)
			return
		}
		w.replayFile(rw, r)
	})
}

// replayFile: {file} of the replay {id}: map.png, relief.png, ink (the website and the launcher)
func (w *Web) replayFile(rw http.ResponseWriter, r *http.Request) {
	id, _ := strconv.ParseUint(r.PathValue("id"), 10, 64)
	what, _, _ := strings.Cut(r.PathValue("file"), ".")
	if w.replays == nil || (what != "map" && what != "relief" && what != "ink") {
		http.NotFound(rw, r)
		return
	}
	if id > coopReplays {
		w.coopReplayFile(rw, r, id, what)
		return
	}
	ups := w.replays.battle(id)
	if len(ups) == 0 {
		http.NotFound(rw, r)
		return
	}
	code, f := mapCode(ups[0].Stage), ""
	switch what {
	case "map":
		f, _ = w.stageMap(code)
	case "relief":
		f, _ = w.stageMap(code + ".relief")
	case "ink":
		if u := inkOf(ups); u != nil {
			f = w.replays.path(u.ID, "ink")
			rw.Header().Set("Content-Type", "application/octet-stream")
		}
	}
	if f == "" {
		http.NotFound(rw, r)
		return
	}
	rw.Header().Set("Cache-Control", "private, max-age=86400")
	http.ServeFile(rw, r, f)
}
