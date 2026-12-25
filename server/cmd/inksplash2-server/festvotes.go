package main

// Splatfest votes, for the Discord bot's temporary team roles. The game publishes the player's team in its friend
// presence (app value FestTeam: Team_Alpha / Team_Bravo once the player voted, the festival's Teams[0] / Teams[1]),
// so a vote is seen the first time the player is online after voting, while the festival is announced, running or
// counting; it also uploads the vote itself (festonline.go). Kept in <data>/festvotes.json ({festival id: {pid: team}}, a few bytes per vote).
//
//	GET /internal/festvotes   (internal.go) {"festival": id, "votes": [{"discord": "<user id>", "team": 0|1}]}
//	                          the current festival's votes of the players signed in with Discord

import (
	"encoding/json"
	"log"
	"os"
	"path/filepath"
	"strconv"
	"strings"
	"sync"
	"time"
)

type festVotes struct {
	path string
	mu   sync.Mutex
	m    map[string]map[string]int // festival id -> pid -> team (0, 1)
	seen map[string]bool           // (unknown FestTeam values, logged once)
}

func openFestVotes(dataDir string) *festVotes {
	v := &festVotes{path: filepath.Join(dataDir, "festvotes.json"), m: map[string]map[string]int{}, seen: map[string]bool{}}
	if b, err := os.ReadFile(v.path); err == nil {
		if err := json.Unmarshal(b, &v.m); err != nil {
			log.Printf("[fest] %s: %v", v.path, err)
		}
	}
	return v
}

func (v *festVotes) saveLocked() {
	b, _ := json.MarshalIndent(v.m, "", " ")
	tmp := v.path + ".tmp"
	if os.WriteFile(tmp, b, 0o600) == nil {
		os.Rename(tmp, v.path)
	}
}

// festTeamIndex: the presence value -> 0 / 1 (-1: no team)
func festTeamIndex(val string) int {
	switch strings.TrimSpace(val) {
	case "Team_Alpha", "cAlpha":
		return 0
	case "Team_Bravo", "cBravo":
		return 1
	}
	return -1
}

// record: a presence update of a player (friends.go)
func (w *Web) recordFestVote(pid uint64, app map[string]string) {
	if w.votes == nil || w.sched == nil {
		return
	}
	val := app["FestTeam"]
	team := festTeamIndex(val)
	if team < 0 {
		if val != "" && val != "cNone" && val != "Team_None" {
			w.votes.mu.Lock()
			if !w.votes.seen[val] {
				w.votes.seen[val] = true
				log.Printf("[fest] unknown FestTeam value %q (pid %d)", val, pid)
			}
			w.votes.mu.Unlock()
		}
		return
	}
	f := w.sched.Get(time.Now()).Fest
	if f == nil || (f.State != "announced" && f.State != "running" && f.State != "counting") {
		return
	}
	w.votes.set(int64(f.ID), pid, team)
}

// set: a player's team for a festival (0 or 1), from the presence or the game's vote (festonline.go)
func (v *festVotes) set(festival int64, pid uint64, team int) {
	id, key := strconv.FormatInt(festival, 10), strconv.FormatUint(pid, 10)
	v.mu.Lock()
	defer v.mu.Unlock()
	if v.m[id] == nil {
		v.m[id] = map[string]int{}
	}
	if old, ok := v.m[id][key]; ok && old == team {
		return
	}
	v.m[id][key] = team
	log.Printf("[fest] pid %d: team %d of festival %s", pid, team, id)
	v.saveLocked()
}

// count: the votes for each team of a festival
func (v *festVotes) count(festival int64) (n [2]uint32) {
	v.mu.Lock()
	defer v.mu.Unlock()
	for _, team := range v.m[strconv.FormatInt(festival, 10)] {
		if team == 0 || team == 1 {
			n[team]++
		}
	}
	return
}

type festVote struct {
	Discord string `json:"discord"`
	Team    int    `json:"team"`
}

// current: the current festival's votes of players signed in with Discord
func (w *Web) currentFestVotes() map[string]any {
	out := map[string]any{"festival": 0, "votes": []festVote{}}
	f := w.sched.Get(time.Now()).Fest
	if f == nil || w.votes == nil {
		return out
	}
	id := strconv.FormatInt(f.ID, 10)
	out["festival"] = f.ID
	w.votes.mu.Lock()
	pids := w.votes.m[id]
	votes := []festVote{}
	for p, team := range pids {
		n, err := strconv.ParseUint(p, 10, 64)
		if err != nil {
			continue
		}
		if a := w.store.ByPID(n); a != nil {
			if d, ok := strings.CutPrefix(a.DiscordID, "discord:"); ok {
				votes = append(votes, festVote{d, team})
			}
		}
	}
	w.votes.mu.Unlock()
	out["votes"] = votes
	return out
}
