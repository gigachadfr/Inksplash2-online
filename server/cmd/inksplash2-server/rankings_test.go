package main

import (
	"fmt"
	"os"
	"slices"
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

// Splatfest battles count like the regular ones; a win goes to the whole winning team, whoever uploaded the battle, and to
// nobody when there was no opponent
func TestRankingWins(t *testing.T) {
	now := time.Now()
	p := func(id uint64, kills, inked uint32) vsPlayer {
		return vsPlayer{Account: id, Name: string(rune('A' + id)), Kills: kills, Inked: inked}
	}
	var bs []rankedBattle
	for i, v := range []*VSResult{
		{Win: true, Me: p(1, 5, 700), Team: []vsPlayer{p(2, 1, 900)}, Opponents: []vsPlayer{p(3, 2, 300)}},
		{Win: false, Me: p(1, 1, 100), Opponents: []vsPlayer{p(2, 4, 400), p(3, 0, 200)}},
		{Win: true, Me: p(4, 0, 1000)}, // alone
	} {
		bs = append(bs, rankedBattle{Start: now.Add(time.Duration(i) * time.Second), Players: append(append([]vsPlayer{v.Me}, v.Team...), v.Opponents...), Won: v.winners()})
	}
	turfCache.at, turfCache.battles = now, bs
	defer func() { turfCache.battles = nil }()
	got := map[string]string{}
	for _, b := range (&Web{}).turfRankings(now, 10) {
		for _, e := range b.Periods[2].Entries {
			got[b.Key] += fmt.Sprintf("%s%d ", e.Name, e.Value)
		}
	}
	for k, want := range map[string]string{"rank.splats": "B6 C5 D2 E0 ", "rank.ink": "C1300 E1000 B800 D500 ", "rank.wins": "C2 B1 D1 "} {
		if got[k] != want {
			t.Errorf("%s: %q, want %q", k, got[k], want)
		}
	}
	for m, kind := range resultMethods {
		if turf := kind == "mode.regular" || kind == "mode.fest"; turf != slices.Contains(turfMethods, m) {
			t.Errorf("method %d (%s): counted %v", m, kind, !turf)
		}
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
