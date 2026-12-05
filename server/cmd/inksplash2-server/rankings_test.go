package main

import (
	"os"
	"testing"
	"time"
)

func TestPeriodStarts(t *testing.T) {
	now := time.Date(2026, 12, 5, 9, 30, 0, 0, time.UTC) // a Saturday, 10:30 in Paris
	s := periodStarts(now)
	if got := s[0].In(time.UTC); !got.Equal(time.Date(2026, 12, 4, 23, 0, 0, 0, time.UTC)) {
		t.Fatalf("day %v", got)
	}
	if got := s[1].In(time.UTC); !got.Equal(time.Date(2026, 11, 29, 23, 0, 0, 0, time.UTC)) {
		t.Fatalf("week %v", got)
	}
	if !s[2].IsZero() {
		t.Fatal("all time")
	}
}

// INKSPLASH_TEST_RESULTS=<results dir>: real uploads; every battle once, players ranked
func TestTurfRankings(t *testing.T) {
	dir := os.Getenv("INKSPLASH_TEST_RESULTS")
	if dir == "" {
		t.Skip("INKSPLASH_TEST_RESULTS not set")
	}
	turfCache.battles = nil
	w := &Web{app: &App{resultsDir: dir, store: &Store{byNSA: map[string]*Account{}}}}
	t.Logf("%d battles", len(w.turfBattles()))
	for _, b := range w.turfRankings(time.Now(), 10) {
		for _, p := range b.Periods {
			for _, e := range p.Entries {
				t.Logf("%s %s #%d %s %d (%d battles)", b.Key, p.Key, e.Pos, e.Name, e.Value, e.Battles)
			}
		}
	}
}
