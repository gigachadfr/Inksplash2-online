package main

// Ranked and League schedules. They are not in the BCAT files: the game draws them itself from VSSetting's seeds, for
// the current and the next month. The runtime reads what the game drew and posts it (hle_online.cpp rot_report):
//
//	POST /api/schedule/report   (Bearer game token) one line per 2-hour phase of both months:
//	  "P <start> <end> <hours>" then 4 entries "<rule> <stage count> <stage 0> <stage 1>", the phase's +0x14, +0x2c,
//	  +0x5c and +0x44 entries: Regular, Ranked, Splatfest (Turf War, 3 stages: + the special stage), League
//	  (rule: 0 cPnt, 1 cVar, 2 cVlf, 3 cVgl, 4 cVcl; times: Unix seconds)
//
// A report is kept only when its Turf War entries agree with the Turf War periods of the BCAT files (rule cPnt, the
// same two stages): that proves it comes from the game and that it was read right. Kept in <data>/ranked.json.

import (
	"bufio"
	"encoding/json"
	"fmt"
	"io"
	"log"
	"net/http"
	"os"
	"path/filepath"
	"sort"
	"strings"
	"time"
)

var ruleCodes = map[int]string{0: "cPnt", 1: "cVar", 2: "cVlf", 3: "cVgl", 4: "cVcl"}

type rankedEntry struct {
	Rule   int      `json:"rule"`
	Stages [2]int64 `json:"stages"`
}

type rankedPhase struct {
	Start  int64       `json:"start"`
	End    int64       `json:"end"`
	Ranked rankedEntry `json:"ranked"`
	League rankedEntry `json:"league"`
}

func (s *scheduler) rankedPath() string {
	return filepath.Join(filepath.Dir(s.namesPath), "ranked.json")
}

func (s *scheduler) loadRanked() {
	b, err := os.ReadFile(s.rankedPath())
	if err != nil {
		return
	}
	var v []rankedPhase
	if json.Unmarshal(b, &v) == nil {
		s.ranked = v
	}
}

// parseScheduleReport: the report's phases, and how many Turf War entries agree / disagree with the BCAT periods
func (s *scheduler) parseScheduleReport(body string) (out []rankedPhase, agree, disagree int, err error) {
	sc := bufio.NewScanner(strings.NewReader(body))
	for sc.Scan() {
		var p rankedPhase
		var hours int
		var e [4][4]int64
		n, _ := fmt.Sscanf(sc.Text(), "P %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d", &p.Start, &p.End, &hours,
			&e[0][0], &e[0][1], &e[0][2], &e[0][3], &e[1][0], &e[1][1], &e[1][2], &e[1][3],
			&e[2][0], &e[2][1], &e[2][2], &e[2][3], &e[3][0], &e[3][1], &e[3][2], &e[3][3])
		if n != 19 {
			return nil, 0, 0, fmt.Errorf("bad line %q", sc.Text())
		}
		if p.End-p.Start != int64(hours)*3600 || hours < 1 || hours > 24 {
			return nil, 0, 0, fmt.Errorf("bad times %q", sc.Text())
		}
		p.Ranked = rankedEntry{int(e[1][0]), [2]int64{e[1][2], e[1][3]}}
		p.League = rankedEntry{int(e[3][0]), [2]int64{e[3][2], e[3][3]}}
		for _, x := range []rankedEntry{p.Ranked, p.League} {
			if x.Rule < 1 || x.Rule > 4 || x.Stages[0] < 0 || x.Stages[1] < 0 || x.Stages[0] > 200 || x.Stages[1] > 200 {
				return nil, 0, 0, fmt.Errorf("bad entry %q", sc.Text())
			}
		}
		// the Turf War entry against the BCAT period that holds this phase
		start := time.Unix(p.Start, 0)
		for _, t := range s.turf {
			if start.Before(t.Start) || (!t.End.IsZero() && !start.Before(t.End)) || len(t.Stage) != 2 {
				continue
			}
			if e[0][0] == 0 && e[0][2] == t.Stage[0].ID && e[0][3] == t.Stage[1].ID {
				agree++
			} else {
				disagree++
			}
			break
		}
		out = append(out, p)
	}
	return out, agree, disagree, nil
}

// scheduleReport: POST /api/schedule/report (web.go)
func (w *Web) scheduleReport(rw http.ResponseWriter, r *http.Request) {
	a := w.gameAccount(rw, r)
	if a == nil {
		return
	}
	body, _ := io.ReadAll(io.LimitReader(r.Body, 1<<20))
	s := w.sched
	s.mu.Lock()
	defer s.mu.Unlock()
	s.reload()
	phases, agree, disagree, err := s.parseScheduleReport(string(body))
	if err == nil && (agree < 10 || disagree > 0) {
		err = fmt.Errorf("Turf War entries: %d agree, %d disagree with the BCAT periods", agree, disagree)
	}
	if err != nil {
		first, _, _ := strings.Cut(string(body), "\n")
		log.Printf("[sched] schedule report from %s (pid %d) refused: %v (first line %q)", a.Name, a.PID, err, first)
		http.Error(rw, "refused", http.StatusUnprocessableEntity)
		return
	}
	// merged with what is kept (by start time); phases ended more than a day ago are dropped
	byStart := map[int64]rankedPhase{}
	for _, p := range s.ranked {
		byStart[p.Start] = p
	}
	for _, p := range phases {
		byStart[p.Start] = p
	}
	cut := time.Now().Add(-24 * time.Hour).Unix()
	var all []rankedPhase
	for _, p := range byStart {
		if p.End > cut {
			all = append(all, p)
		}
	}
	sort.Slice(all, func(i, j int) bool { return all[i].Start < all[j].Start })
	s.ranked = all
	if b, err := json.Marshal(all); err == nil {
		tmp := s.rankedPath() + ".tmp"
		if os.WriteFile(tmp, b, 0o600) == nil {
			os.Rename(tmp, s.rankedPath())
		}
	}
	log.Printf("[sched] Ranked / League schedules from %s (pid %d): %d phases (%d Turf War checks)", a.Name, a.PID, len(phases), agree)
	rw.WriteHeader(http.StatusNoContent)
}

// rankedPhases: the current and next n phases of one kind, in a website language (GetLang)
func (s *scheduler) rankedPhases(now time.Time, n nameTable, league bool, count int) []TurfPhase {
	var out []TurfPhase
	for _, p := range s.ranked {
		if p.End <= now.Unix() || len(out) >= count {
			continue
		}
		e := p.Ranked
		if league {
			e = p.League
		}
		ph := TurfPhase{Start: time.Unix(p.Start, 0).UTC(), End: time.Unix(p.End, 0).UTC(), Rule: ruleCodes[e.Rule]}
		ph.Mode = s.ruleName(n, ph.Rule)
		for _, id := range e.Stages {
			ph.Stage = append(ph.Stage, withImage(Stage{ID: id, Name: s.name(n.Stages, id, "Stage")}))
		}
		out = append(out, ph)
	}
	return out
}
