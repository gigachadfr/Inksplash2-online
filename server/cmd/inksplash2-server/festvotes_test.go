package main

import "testing"

func TestFestTeamIndex(t *testing.T) {
	for v, want := range map[string]int{"Team_Alpha": 0, "Team_Bravo": 1, "Team_None": -1, "cAlpha": 0, "cBravo": 1, "cNone": -1, "": -1, " cBravo ": 1, "cNeutral": -1} {
		if got := festTeamIndex(v); got != want {
			t.Errorf("%q: %d, not %d", v, got, want)
		}
	}
}
