package main

// Rankings.
//
// Website (/classements): from the Turf War battles the game uploads (vsresult.go), Splatfest ones included, players ranked
// by opponents splatted, turf inked and battles won, today / this week (Paris time, from Monday) / all time. Every player of a
// battle uploads it with everybody's numbers: a battle counts once (sameBattleKept).
//
// Game: the Splatoon 2 methods of the Ranking protocol (112; NintendoClients wiki, "Ranking Protocol (Splatoon 2)"):
//
//	16 UploadLeaguePoint(LeaguePointInfo{u64 tagId; u8 regionFlag; String leagueId; u32 point;
//	                     Map<u64, LeaguePlayerDetail{u64 principalId; i32 weaponId}> tagMembers; qBuffer applicationBuffer})
//	17 GetLeagueResult(String leagueId, u64 tagId) -> LeagueResult{LeaguePointInfo; u8 status; u32 specificRank;
//	                     u8 rankRatio; u32 tagNum; u32 matchCount}
//
// League points are kept in <data>/league.json (the best point of each team, per league id, 14 days); they also make
// the website's League ranking. X Power (22 UploadXPower, 23 GetXPowerRanking) and Ranked are not documented: their
// calls stay logged (UNHANDLED ... params) until a real one shows their layout.

import (
	"encoding/json"
	"fmt"
	"log"
	"net/http"
	"os"
	"path/filepath"
	"sort"
	"sync"
	"time"

	"inksplash2/server/nex"
	"inksplash2/server/prudp"
)

const protoRanking = 112

func (s *Store) ByNSA(nsa string) *Account {
	s.mu.Lock()
	defer s.mu.Unlock()
	return s.byNSA[nsa]
}

// ---------------------------------------------------------------- Turf War rankings (website)

type rankedBattle struct {
	Start   time.Time
	Stage   int64
	Players []vsPlayer
	Won     map[uint64]bool // accounts of the winning team (nobody when there was no opponent)
}

// the uploads of the modes that are always Turf War: regular battles, Splatfest battles (resultMethods)
var turfMethods = []int{51, 61, 54, 59, 64, 68}

var turfCache struct {
	sync.Mutex
	at      time.Time
	battles []rankedBattle
}

// turfBattles: every Turf War battle kept, once each (cached 30 s)
func (w *Web) turfBattles() []rankedBattle {
	turfCache.Lock()
	defer turfCache.Unlock()
	if time.Since(turfCache.at) < 30*time.Second && turfCache.battles != nil {
		return turfCache.battles
	}
	var out []rankedBattle
	if w.app != nil && w.app.resultsDir != "" {
		for _, m := range turfMethods {
			files, _ := filepath.Glob(filepath.Join(w.app.resultsDir, "*", fmt.Sprintf("*-%d-*.bin", m)))
			for _, f := range files {
				raw, err := os.ReadFile(f)
				if err != nil {
					continue
				}
				v, err := decodeVSResult(raw, m)
				if err != nil || v.Start.IsZero() {
					continue
				}
				players := append(append([]vsPlayer{v.Me}, v.Team...), v.Opponents...)
				if !sameBattleKept(out, v.Start, v.Stage, players) {
					out = append(out, rankedBattle{Start: v.Start, Stage: v.Stage, Players: players, Won: v.winners()})
				}
			}
		}
	}
	turfCache.at, turfCache.battles = time.Now(), out
	return out
}

// sameBattleKept: another player's upload of this battle is already in kept (same stage, a player in common, starts
// less than 90 s apart: each game stamps its own start; a player who left early is missing from some uploads)
func sameBattleKept(kept []rankedBattle, start time.Time, stage int64, players []vsPlayer) bool {
	for _, b := range kept {
		if d := start.Sub(b.Start); b.Stage != stage || d >= 90*time.Second || d <= -90*time.Second {
			continue
		}
		for _, p := range players {
			for _, q := range b.Players {
				if p.Account == q.Account {
					return true
				}
			}
		}
	}
	return false
}

type rankEntry struct {
	Pos     int
	PID     uint64 // (0: no account here)
	Name    string
	Value   uint64
	Battles int
	Avatar  string // (Discord picture, "" without one)
}

type rankBoard struct {
	Key     string // catalog key of its title
	Unit    string // catalog key of the value's unit
	Periods []rankPeriod
}

type rankPeriod struct {
	Key     string // rank.today / rank.week / rank.all
	Entries []rankEntry
}

type leagueTeamView struct {
	Pos     int
	Point   uint32
	Members []string
}

type leagueView struct {
	ID      string
	Start   time.Time // from the ID (zero when it is not one of the game's), and the players of a team
	Size    int
	Updated time.Time
	Teams   []leagueTeamView
}

type rankingsData struct {
	Boards []rankBoard
	League []leagueView
}

func parisTZ() *time.Location {
	if l, err := time.LoadLocation("Europe/Paris"); err == nil {
		return l
	}
	return time.UTC
}

// periodStarts: today, this week (from Monday) in Paris time, and all time (zero)
func periodStarts(now time.Time) []time.Time {
	t := now.In(parisTZ())
	day := time.Date(t.Year(), t.Month(), t.Day(), 0, 0, 0, 0, t.Location())
	week := day.AddDate(0, 0, -((int(day.Weekday()) + 6) % 7))
	return []time.Time{day, week, {}}
}

// turfRankings: opponents splatted, turf inked and battles won, per period, at most n players each
func (w *Web) turfRankings(now time.Time, n int) []rankBoard {
	battles := w.turfBattles()
	starts := periodStarts(now)
	boards := []rankBoard{{Key: "rank.splats", Unit: "rank.unit_splats"}, {Key: "rank.ink", Unit: "rank.unit_ink"}, {Key: "rank.wins", Unit: "rank.unit_wins"}}
	for pi, from := range starts {
		type acc struct {
			name    string
			last    time.Time
			values  [3]uint64 // (as boards)
			battles int
		}
		per := map[uint64]*acc{}
		for _, b := range battles {
			if b.Start.Before(from) {
				continue
			}
			for _, p := range b.Players {
				a := per[p.Account]
				if a == nil {
					a = &acc{}
					per[p.Account] = a
				}
				if b.Start.After(a.last) {
					a.name, a.last = p.Name, b.Start
				}
				a.values[0] += uint64(p.Kills)
				a.values[1] += uint64(p.Inked)
				if b.Won[p.Account] {
					a.values[2]++
				}
				a.battles++
			}
		}
		for bi := range boards {
			var es []rankEntry
			for id, a := range per {
				if bi == 2 && a.values[bi] == 0 {
					continue
				}
				e := rankEntry{Name: a.name, Value: a.values[bi], Battles: a.battles}
				if w.app != nil {
					if acct := w.app.store.ByNSA(fmt.Sprintf("%016x", id)); acct != nil {
						e.PID = acct.PID
					}
				}
				es = append(es, e)
			}
			sort.Slice(es, func(i, j int) bool {
				if es[i].Value != es[j].Value {
					return es[i].Value > es[j].Value
				}
				return es[i].Name < es[j].Name
			})
			if len(es) > n {
				es = es[:n]
			}
			for i := range es {
				es[i].Pos = i + 1
				if i > 0 && es[i].Value == es[i-1].Value {
					es[i].Pos = es[i-1].Pos
				}
			}
			boards[bi].Periods = append(boards[bi].Periods, rankPeriod{Key: []string{"rank.today", "rank.week", "rank.all"}[pi], Entries: es})
		}
	}
	return boards
}

// ---------------------------------------------------------------- League (Ranking protocol, game and website)

type leagueMember struct {
	PID    uint64 `json:"pid"`
	Weapon int32  `json:"weapon"`
}

type leagueTeam struct {
	TagID   uint64         `json:"tag"`
	Region  uint8          `json:"region"`
	Point   uint32         `json:"point"`
	Members []leagueMember `json:"members"`
	AppBuf  []byte         `json:"app,omitempty"`
	Matches int            `json:"matches"`
	Updated time.Time      `json:"updated"`
}

type leagueStore struct {
	mu   sync.Mutex
	path string
	// league id -> tag id (decimal) -> team
	Leagues map[string]map[string]*leagueTeam
}

func openLeagueStore(path string) *leagueStore {
	s := &leagueStore{path: path, Leagues: map[string]map[string]*leagueTeam{}}
	if b, err := os.ReadFile(path); err == nil {
		json.Unmarshal(b, &s.Leagues)
	}
	return s
}

func (s *leagueStore) saveLocked() {
	cut := time.Now().Add(-14 * 24 * time.Hour)
	for id, teams := range s.Leagues {
		newest := time.Time{}
		for _, t := range teams {
			if t.Updated.After(newest) {
				newest = t.Updated
			}
		}
		if newest.Before(cut) {
			delete(s.Leagues, id)
		}
	}
	if b, err := json.Marshal(s.Leagues); err == nil {
		if os.WriteFile(s.path+".tmp", b, 0o600) == nil {
			os.Rename(s.path+".tmp", s.path)
		}
	}
}

// rank: a team's place among its league's teams (by point; ties share the place), and the number of teams
func (s *leagueStore) rankLocked(league string, tag uint64) (team *leagueTeam, rank, teams int) {
	all := s.Leagues[league]
	team = all[fmt.Sprint(tag)]
	if team == nil {
		return nil, 0, len(all)
	}
	rank = 1
	for _, t := range all {
		if t.Point > team.Point {
			rank++
		}
	}
	return team, rank, len(all)
}

func writeLeaguePointInfo(w *nex.Writer, league string, tag uint64, t *leagueTeam) {
	w.Struct(0, func(w *nex.Writer) {
		w.U64(tag)
		var members []leagueMember
		var appBuf []byte
		var region uint8
		var point uint32
		if t != nil {
			members, appBuf, region, point = t.Members, t.AppBuf, t.Region, t.Point
		}
		w.U8(region)
		w.String(league)
		w.U32(point)
		w.U32(uint32(len(members)))
		for _, m := range members {
			w.U64(m.PID)
			w.Struct(0, func(w *nex.Writer) { w.U64(m.PID); w.S32(m.Weapon) })
		}
		w.QBuffer(appBuf)
	})
}

func (a *App) registerRanking(ls *leagueStore) {
	a.league = ls
	a.handle(protoRanking, 16, "Ranking.UploadLeaguePoint", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		_, p := r.Struct()
		t := &leagueTeam{TagID: p.U64(), Region: p.U8()}
		league := p.String()
		t.Point = p.U32()
		n := int(p.U32())
		for i := 0; i < n && i < 8 && p.Err() == nil; i++ {
			p.U64()
			_, d := p.Struct()
			t.Members = append(t.Members, leagueMember{PID: d.U64(), Weapon: d.S32()})
		}
		t.AppBuf = p.QBuffer()
		if p.Err() != nil || league == "" {
			log.Printf("[ranking] pid %d: league point upload not understood: %v", c.PID, p.Err())
			return nex.ResultSuccess
		}
		t.Updated = time.Now().UTC()
		ls.mu.Lock()
		if ls.Leagues[league] == nil {
			ls.Leagues[league] = map[string]*leagueTeam{}
		}
		key := fmt.Sprint(t.TagID)
		if old := ls.Leagues[league][key]; old != nil {
			t.Matches = old.Matches
			if old.Point > t.Point { // (the team's best point of the league counts)
				t.Point, t.AppBuf = old.Point, old.AppBuf
			}
		}
		t.Matches++
		ls.Leagues[league][key] = t
		ls.saveLocked()
		ls.mu.Unlock()
		log.Printf("[ranking] pid %d: league %s, team %d: %d points (%d members)", c.PID, league, t.TagID, t.Point, len(t.Members))
		return nex.ResultSuccess
	})
	a.handle(protoRanking, 17, "Ranking.GetLeagueResult", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		league := r.String()
		tag := r.U64()
		ls.mu.Lock()
		t, rank, teams := ls.rankLocked(league, tag)
		ls.mu.Unlock()
		matches, ratio := 0, 0
		if t != nil {
			matches = t.Matches
			if teams > 0 {
				ratio = (rank*100 + teams - 1) / teams // (top x %)
			}
		}
		w.Struct(0, func(w *nex.Writer) {
			writeLeaguePointInfo(w, league, tag, t)
			w.U8(0)
			w.U32(uint32(rank))
			w.U8(uint8(ratio))
			w.U32(uint32(teams))
			w.U32(uint32(matches))
		})
		log.Printf("[ranking] pid %d: league %s result for team %d: rank %d of %d", c.PID, league, tag, rank, teams)
		return nex.ResultSuccess
	})
}

// leagueTimes: "26122903T" is the League of 2026-12-29 03:00 UTC, in teams of four (P: pairs)
func leagueTimes(id string) (start time.Time, size int) {
	if len(id) != 9 || (id[8] != 'T' && id[8] != 'P') {
		return
	}
	t, err := time.Parse("06010215", id[:8])
	if err != nil {
		return
	}
	if id[8] == 'P' {
		return t, 2
	}
	return t, 4
}

// leagueViews: the newest leagues (at most n), their teams by point
func (w *Web) leagueViews(n int) []leagueView {
	if w.app == nil || w.app.league == nil {
		return nil
	}
	ls := w.app.league
	ls.mu.Lock()
	defer ls.mu.Unlock()
	var out []leagueView
	for id, teams := range ls.Leagues {
		lv := leagueView{ID: id}
		lv.Start, lv.Size = leagueTimes(id)
		for _, t := range teams {
			if t.Updated.After(lv.Updated) {
				lv.Updated = t.Updated
			}
			tv := leagueTeamView{Point: t.Point}
			for _, m := range t.Members {
				name := fmt.Sprint("#", m.PID)
				if acct := w.app.store.ByPID(m.PID); acct != nil {
					name = acct.Name
				}
				tv.Members = append(tv.Members, name)
			}
			lv.Teams = append(lv.Teams, tv)
		}
		sort.Slice(lv.Teams, func(i, j int) bool { return lv.Teams[i].Point > lv.Teams[j].Point })
		for i := range lv.Teams {
			lv.Teams[i].Pos = i + 1
			if i > 0 && lv.Teams[i].Point == lv.Teams[i-1].Point {
				lv.Teams[i].Pos = lv.Teams[i-1].Pos
			}
		}
		if len(lv.Teams) > 20 {
			lv.Teams = lv.Teams[:20]
		}
		out = append(out, lv)
	}
	sort.Slice(out, func(i, j int) bool { return out[i].Updated.After(out[j].Updated) })
	if len(out) > n {
		out = out[:n]
	}
	return out
}

func (w *Web) rankingsNow() rankingsData {
	d := rankingsData{Boards: w.turfRankings(time.Now(), 20), League: w.leagueViews(6)}
	for _, b := range d.Boards {
		for _, p := range b.Periods {
			for i := range p.Entries {
				if e := &p.Entries[i]; e.PID != 0 {
					if a := w.store.ByPID(e.PID); a != nil {
						e.Avatar = discordAvatarURL(a)
					}
				}
			}
		}
	}
	return d
}

func (w *Web) pageRankings(rw http.ResponseWriter, r *http.Request) {
	if w.signedIn(rw, r) == nil {
		return
	}
	w.render(rw, r, "classements", "nav.rankings", "classements", w.rankingsNow())
}
