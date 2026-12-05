package main

import (
	"fmt"
	"strings"
	"testing"
	"time"
)

// A report is kept only when its Turf War entries agree with the BCAT periods.
func TestScheduleReport(t *testing.T) {
	t0 := time.Date(2026, 12, 1, 0, 0, 0, 0, time.UTC)
	s := &scheduler{turf: []TurfPhase{{Start: t0.Add(-time.Hour), End: t0.Add(30 * 24 * time.Hour), Stage: []Stage{{ID: 5}, {ID: 9}}}}}
	report := func(turfStage int) string {
		var b strings.Builder
		for i := 0; i < 12; i++ {
			st := t0.Add(time.Duration(i) * 2 * time.Hour).Unix()
			fmt.Fprintf(&b, "P %d %d 2 0 2 %d 9 %d 2 3 4 0 3 %d 9 3 2 7 8\n", st, st+7200, turfStage, 1+i%4, turfStage)
		}
		return b.String()
	}
	ph, agree, disagree, err := s.parseScheduleReport(report(5))
	if err != nil || agree != 12 || disagree != 0 || len(ph) != 12 || ph[1].Ranked.Rule != 2 || ruleCodes[ph[1].Ranked.Rule] != "cVar" || ph[0].League.Stages != [2]int64{7, 8} {
		t.Fatalf("good report: %v %d %d %+v", err, agree, disagree, ph[:2])
	}
	if _, agree, disagree, _ := s.parseScheduleReport(report(6)); agree != 0 || disagree != 12 {
		t.Fatalf("other Turf War stage: %d agree %d disagree", agree, disagree)
	}
	if _, _, _, err := s.parseScheduleReport(strings.Replace(report(5), " 2 0 2 5 9 ", " 2 1 2 5 9 ", 1)); err == nil {
		t.Fatal("Turf War entry with a ranked rule accepted")
	}
	if _, _, _, err := s.parseScheduleReport("P 1 2 3\n"); err == nil {
		t.Fatal("short line accepted")
	}
	s.ranked = ph
	if got := s.rankedPhases(t0.Add(3*time.Hour), nameTable{}, 2, 3); len(got) != 3 || got[0].Rule != "cVlf" || got[0].Stage[0].ID != 7 {
		t.Fatalf("league phases: %+v", got)
	}
	if got := s.rankedPhases(t0.Add(3*time.Hour), nameTable{}, 0, 3); len(got) != 3 || got[0].Rule != "cPnt" || got[0].Stage[0].ID != 5 {
		t.Fatalf("turf phases: %+v", got)
	}
	if got := s.rankedPhases(t0.Add(-5*time.Hour), nameTable{}, 1, 3); got != nil {
		t.Fatalf("a report that does not reach now: %+v", got)
	}
}
