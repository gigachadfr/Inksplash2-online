package main

// Online battle results (DataStore UploadRegularMatchResultV2, method 61; the other modes' uploads are tried with the
// same layout), decoded from the uploads the game sends after each battle (results/<pid>/*.bin). Layout worked out from
// a 1-vs-1 Turf War (both players' uploads of the same battle, 2026-12-04); fields still unsure are kept "raw". The stage
// checked against 245 battles whose replay request (replay.go) names the map, 17 maps (2026-12-24): what was taken for a
// rule and a stage before the scores (0, 12) was the header of their structure. Only Turf War uploads seen so far: the
// rule of the other modes is not known.
//
//	struct v0 {                               (NEX structure: u8 version, u32 length)
//	  u32 raw0 (0); u32 raw1 (1); u8 result (1 win, 2 lose); u32 stage
//	  record me
//	  List<record> teammates; List<record> opponents
//	  u32 raw3; DateTime battle start; u32 raw4; u32 raw5; u32 raw6; u32 raw7
//	}
//	struct v0 {u32 my team's score; u32 other team's score (Turf War: inked % x 10); u32 raw8}
//
//	record = struct { struct player {u64 account id; String name; u8 level; u32 raw; u32 raw; u32 raw; i32 raw (-1);
//	                                 u32 main weapon; gear head, clothes, shoes}
//	                  u32 kills; u32 assists; u32 deaths; u32 specials; u32 inked; u32 raw }
//	         u8 raw; u32 raw; u32 raw; u32 raw
//	gear = u32 id; List<u32> abilities (main, then one per sub slot; 255 = slot not unlocked yet)

import (
	"crypto/md5"
	"fmt"
	"net/url"
	"os"
	"path/filepath"
	"sort"
	"strings"
	"time"
)

type vsGear struct {
	ID        uint32   `json:"id"`
	Abilities []uint32 `json:"abilities"` // (main, subs; 255: slot still locked)
}

type vsPlayer struct {
	Account uint64    `json:"account"`
	Name    string    `json:"name"`
	Level   uint8     `json:"level"`
	Weapon  uint32    `json:"weapon"`
	Gear    [3]vsGear `json:"gear"` // head, clothes, shoes
	Kills   uint32    `json:"kills"`
	Assists uint32    `json:"assists"`
	Deaths  uint32    `json:"deaths"`
	Special uint32    `json:"specials"`
	Inked   uint32    `json:"inked"`
	Raw     []uint32  `json:"raw,omitempty"`
}

type VSResult struct {
	Method     int        `json:"method"`
	Win        bool       `json:"win"`
	ResultRaw  uint8      `json:"result_raw"`
	Start      time.Time  `json:"start"`
	Rule       int        `json:"rule"` // (-1: not known)
	Stage      int64      `json:"stage"`
	MyScore    uint32     `json:"my_score"`
	TheirScore uint32     `json:"their_score"`
	Me         vsPlayer   `json:"me"`
	Team       []vsPlayer `json:"team"`
	Opponents  []vsPlayer `json:"opponents"`
	Raw        []uint32   `json:"raw,omitempty"`
}

func readVSGear(r *rd) vsGear {
	g := vsGear{ID: r.u32()}
	g.Abilities = r.list32()
	return g
}

func readVSRecord(r *rd) vsPlayer {
	rec := r.structBody()
	pl := rec.structBody()
	p := vsPlayer{Account: pl.u64(), Name: pl.str(), Level: pl.u8()}
	p.Raw = append(p.Raw, pl.u32(), pl.u32(), pl.u32(), pl.u32())
	p.Weapon = pl.u32()
	for i := range p.Gear {
		p.Gear[i] = readVSGear(pl)
	}
	p.Kills, p.Assists, p.Deaths, p.Special, p.Inked = rec.u32(), rec.u32(), rec.u32(), rec.u32(), rec.u32()
	p.Raw = append(p.Raw, rec.u32(), uint32(r.u8()), r.u32(), r.u32(), r.u32())
	if pl.err != nil {
		r.err = pl.err
	} else if rec.err != nil {
		r.err = rec.err
	}
	return p
}

func decodeVSResult(raw []byte, method int) (*VSResult, error) {
	top := &rd{b: raw}
	r := top.structBody()
	v := &VSResult{Method: method, Rule: -1}
	if k := resultMethods[method]; k == "mode.regular" || k == "mode.fest" {
		v.Rule = 0 // (always Turf War)
	}
	v.Raw = append(v.Raw, r.u32(), r.u32())
	v.ResultRaw = r.u8()
	v.Win = v.ResultRaw == 1
	v.Stage = int64(r.u32())
	v.Me = readVSRecord(r)
	for _, list := range []*[]vsPlayer{&v.Team, &v.Opponents} {
		n := r.count(8)
		for i := 0; i < n && r.err == nil; i++ {
			*list = append(*list, readVSRecord(r))
		}
	}
	v.Raw = append(v.Raw, r.u32())
	v.Start = nexDateTime(r.u64())
	v.Raw = append(v.Raw, r.u32(), r.u32(), r.u32(), r.u32())
	scores := top.structBody()
	v.MyScore, v.TheirScore = scores.u32(), scores.u32()
	v.Raw = append(v.Raw, scores.u32())
	for _, e := range []error{r.err, top.err, scores.err} {
		if e != nil {
			return nil, e
		}
	}
	if v.ResultRaw != 1 && v.ResultRaw != 2 {
		return nil, fmt.Errorf("result byte %d", v.ResultRaw)
	}
	return v, nil
}

// winners: the accounts of the winning team; none in a battle nobody played against
func (v *VSResult) winners() map[uint64]bool {
	won := map[uint64]bool{}
	if len(v.Opponents) == 0 {
		return won
	}
	team := v.Opponents
	if v.Win {
		team = append([]vsPlayer{v.Me}, v.Team...)
	}
	for _, p := range team {
		won[p.Account] = true
	}
	return won
}

// ---- views (website)

type gearView struct {
	Slot, Name string
	Main       string
	Subs       []string // ("" : slot not unlocked yet)
	Image      string   // (Inkipedia's picture of it, "" when its English name is unknown)
	Wiki       string   // (its Inkipedia page)
	// SplatNet order (orders.go): kind 0 head / 1 clothes / 2 shoes, the gear and its main ability; Price 0 = Murch cannot
	// order it (amiibo, Octo Expansion, Splatfest gear...) or its main ability is unknown
	Kind, ID, Skill, Price int
}

// gearWiki: the Inkipedia page and picture of a piece of gear from its English name ("Aloha Shirt"); kind: Headgear,
// Clothing or Shoes. Pictures are hotlinked from the wiki's CDN (MediaWiki path: md5 of the file name).
func gearWiki(kind, en string) (page, img string) {
	if strings.TrimSpace(en) == "" {
		return "", ""
	}
	name := strings.ReplaceAll(strings.TrimSpace(en), " ", "_")
	file := "S2_Gear_" + kind + "_" + name + ".png"
	h := fmt.Sprintf("%x", md5.Sum([]byte(file)))
	esc := url.PathEscape(file)
	return "https://splatoonwiki.org/wiki/" + url.PathEscape(name),
		fmt.Sprintf("https://cdn.wikimg.net/en/splatoonwiki/images/thumb/%s/%s/%s/120px-%s", h[:1], h[:2], esc, esc)
}

type vsPlayerView struct {
	Name                                   string
	Weapon                                 string
	WeaponImg                              string // (Inkipedia's picture of the weapon, "" when unknown)
	PID                                    uint64 // (0: no account on this server: no profile link)
	Kills, Assists, Deaths, Special, Inked uint32
	Me                                     bool
}

type vsView struct {
	Start               time.Time
	Kind                string // (the battle kind: a catalog key, mode.regular...)
	Mode, Stage         string
	Rule                string // (the rule's name: Turf War, Splat Zones...)
	StageID             int64
	Replay              uint64 // (replay.go: 0 when there is none)
	Win                 bool
	MyScore, TheirScore string
	Share               int // (my team's part of both scores, of 100: the bar)
	Me                  vsPlayerView
	Team, Opponents     []vsPlayerView
	Gear                []gearView
}

func (w *Web) gearViews(p vsPlayer, n nameTable, lang string) []gearView {
	var out []gearView
	for i, slot := range []string{tr(lang, "gear.head"), tr(lang, "gear.clothes"), tr(lang, "gear.shoes")} {
		g := p.Gear[i]
		table := []map[string]string{n.Head, n.Clothes, n.Shoes}[i]
		gv := gearView{Slot: slot, Name: nameOr(table, g.ID, fmt.Sprint("Équipement ", g.ID)), Kind: i, ID: int(g.ID), Skill: -1}
		if len(g.Abilities) > 0 && g.Abilities[0] != 255 {
			gv.Skill = int(g.Abilities[0])
			gv.Price = n.Prices[fmt.Sprint(i)][fmt.Sprint(g.ID)]
		}
		en := siteNames("en-US")
		gv.Wiki, gv.Image = gearWiki([]string{"Headgear", "Clothing", "Shoes"}[i], nameOr([]map[string]string{en.Head, en.Clothes, en.Shoes}[i], g.ID, ""))
		for k, a := range g.Abilities {
			name := ""
			if a != 255 {
				name = nameOr(n.Abilities, a, fmt.Sprint("Bonus ", a))
			}
			if k == 0 {
				gv.Main = name
			} else {
				gv.Subs = append(gv.Subs, name)
			}
		}
		out = append(out, gv)
	}
	return out
}

// weaponWiki: Inkipedia's picture of a main weapon from its English name ("Inkbrush Nouveau"), hotlinked like gearWiki.
// Hero Mode weapons (ids 10000-13999) have no picture of that name: none.
func weaponWiki(id uint32, en string) string {
	en = strings.TrimSpace(en)
	if en == "" || (id >= 10000 && id < 14000) {
		return ""
	}
	file := "S2_Weapon_Main_" + strings.ReplaceAll(en, " ", "_") + ".png"
	h := fmt.Sprintf("%x", md5.Sum([]byte(file)))
	esc := url.PathEscape(file)
	return fmt.Sprintf("https://cdn.wikimg.net/en/splatoonwiki/images/thumb/%s/%s/%s/120px-%s", h[:1], h[:2], esc, esc)
}

func (w *Web) vsPlayerViewOf(p vsPlayer, n nameTable) vsPlayerView {
	v := vsPlayerView{Name: p.Name, Weapon: nameOr(n.Weapons, p.Weapon, fmt.Sprint("Arme ", p.Weapon)),
		WeaponImg: weaponWiki(p.Weapon, nameOr(siteNames("en-US").Weapons, p.Weapon, "")),
		Kills:     p.Kills, Assists: p.Assists, Deaths: p.Deaths, Special: p.Special, Inked: p.Inked}
	if w.app != nil && w.app.store != nil && p.Account != 0 { // (Account: the network service account id, as rankings.go)
		if a := w.app.store.ByNSA(fmt.Sprintf("%016x", p.Account)); a != nil {
			v.PID = a.PID
		}
	}
	return v
}

// resultMethods: the battle uploads (datastore.go) by method number (the battle kind: a catalog key, i18n.txt)
var resultMethods = map[int]string{51: "mode.regular", 52: "mode.ranked", 53: "mode.league", 54: "mode.fest", 59: "mode.fest",
	60: "mode.x", 61: "mode.regular", 62: "mode.ranked", 63: "mode.league", 64: "mode.fest", 65: "mode.x", 68: "mode.fest"}

// eachBattle: a player's battles, newest first, at most n
func (w *Web) eachBattle(pid uint64, n int, f func(v *VSResult, kind string, replay *replayUpload)) {
	if w.app == nil || w.app.resultsDir == "" {
		return
	}
	files, _ := filepath.Glob(filepath.Join(w.app.resultsDir, fmt.Sprint(pid), "*.bin"))
	sort.Sort(sort.Reverse(sort.StringSlice(files))) // (names start with the date)
	for _, name := range files {
		if n <= 0 {
			return
		}
		var method int
		parts := strings.Split(filepath.Base(name), "-")
		if len(parts) < 4 {
			continue
		}
		fmt.Sscan(parts[2], &method)
		kind, ok := resultMethods[method]
		if !ok {
			continue
		}
		raw, err := os.ReadFile(name)
		if err != nil {
			continue
		}
		v, err := decodeVSResult(raw, method)
		if err != nil {
			continue
		}
		replay := w.replays.find(pid, v.Start, v.Stage)
		if v.Rule < 0 && replay != nil { // (ranked and league: the rule is in the replay)
			v.Rule = replay.Rule
		}
		f(v, kind, replay)
		n--
	}
}

// vsResults: the battles of a player for the website, newest first, at most n
func (w *Web) vsResults(pid uint64, n int, lang string) []vsView {
	names := w.sched.NamesFor(lang)
	var out []vsView
	w.eachBattle(pid, n, func(v *VSResult, kind string, replay *replayUpload) {
		rule := ruleCodes[v.Rule] // (the game's rule enum: ranked.go)
		view := vsView{Start: v.Start, Kind: kind, Mode: tr(lang, kind), Stage: nameOr(names.Stages, v.Stage, fmt.Sprint("Stage ", v.Stage)), StageID: v.Stage,
			Win: v.Win, Me: w.vsPlayerViewOf(v.Me, names), Gear: w.gearViews(v.Me, names, lang)}
		if replay != nil {
			view.Replay = replay.ID
		}
		if r := nameOr(names.Rules, rule, ""); r != "" {
			view.Mode += " · " + r
			view.Rule = r
		}
		score := func(s uint32) string {
			if v.Rule == 0 {
				return decimal(lang, float64(s)/10) + " %"
			}
			return fmt.Sprint(s)
		}
		view.MyScore, view.TheirScore = score(v.MyScore), score(v.TheirScore)
		if both := uint64(v.MyScore) + uint64(v.TheirScore); both > 0 {
			view.Share = int((uint64(v.MyScore)*100 + both/2) / both)
		}
		view.Me.Me = true
		view.Team = append(view.Team, view.Me)
		for _, p := range v.Team {
			view.Team = append(view.Team, w.vsPlayerViewOf(p, names))
		}
		for _, p := range v.Opponents {
			view.Opponents = append(view.Opponents, w.vsPlayerViewOf(p, names))
		}
		out = append(out, view)
	})
	return out
}
