package main

import (
	"encoding/json"
	"os"
	"testing"
	"time"
)

// The stage is the shift's in the schedule, whatever the upload's byte says (it changes from job to job).
func TestCoopStageAt(t *testing.T) {
	at := func(d, h int) time.Time { return time.Date(2026, 12, d, h, 0, 0, 0, time.UTC) }
	s := &scheduler{loaded: time.Now(), coop: []CoopPhase{{Start: at(11, 18), End: at(13, 18), Stage: Stage{ID: 5002}}, {Start: at(15, 12), End: at(17, 6), Stage: Stage{ID: 5004}}}}
	for _, c := range []struct {
		t    time.Time
		want int64
	}{{at(11, 18), 5002}, {at(13, 17), 5002}, {at(13, 18), 0}, {at(15, 12), 5004}, {at(17, 6), 0}, {time.Time{}, 0}} {
		if got := s.coopStageAt(c.t); got != c.want {
			t.Errorf("%v: %d, not %d", c.t, got, c.want)
		}
	}
	if (*scheduler)(nil).coopStageAt(at(11, 18)) != 0 {
		t.Error("no schedule")
	}
}

// The live schedule (a copy): INKSPLASH_TEST_COOPSET=<dir with coopdata>: every shift of December 2026 has a stage.
func TestCoopStageLive(t *testing.T) {
	d := os.Getenv("INKSPLASH_TEST_COOPSET")
	if d == "" {
		t.Skip("INKSPLASH_TEST_COOPSET not set")
	}
	s := newScheduler(d, "")
	for _, h := range []string{"2026-12-11T18:00:00Z", "2026-12-15T12:00:00Z", "2026-12-17T06:00:00Z", "2026-12-24T12:00:00Z"} {
		at, _ := time.Parse(time.RFC3339, h)
		if id := s.coopStageAt(at); id < 5000 || id > 5004 {
			t.Errorf("%s: %d", h, id)
		} else {
			t.Log(h, id)
		}
	}
}

// A captured upload (not in git: players' data): INKSPLASH_TEST_COOP=<file>.
func TestCoopResult(t *testing.T) {
	f := os.Getenv("INKSPLASH_TEST_COOP")
	if f == "" {
		t.Skip("INKSPLASH_TEST_COOP not set")
	}
	raw, err := os.ReadFile(f)
	if err != nil {
		t.Fatal(err)
	}
	c, err := decodeCoopResult(raw)
	if err != nil {
		t.Fatal(err)
	}
	b, _ := json.MarshalIndent(c, "", " ")
	t.Logf("%s", b)
}
