package main

import (
	"os"
	"path/filepath"
	"testing"
)

// INKSPLASH_TEST_RESULTS=<results dir> (copies of real uploads: <pid>/<time>-61-UploadRegularMatchResultV2.bin)
func TestDecodeVSResults(t *testing.T) {
	dir := os.Getenv("INKSPLASH_TEST_RESULTS")
	if dir == "" {
		t.Skip("INKSPLASH_TEST_RESULTS not set")
	}
	files, _ := filepath.Glob(filepath.Join(dir, "*", "*-61-*.bin"))
	if len(files) == 0 {
		t.Skip("no battle uploads")
	}
	for _, f := range files {
		raw, _ := os.ReadFile(f)
		v, err := decodeVSResult(raw, 61)
		if err != nil {
			t.Fatalf("%s: %v", f, err)
		}
		t.Logf("%s: win %v %s rule %d stage %d %d-%d me %+v team %d opponents %d raw %v", filepath.Base(f), v.Win, v.Start,
			v.Rule, v.Stage, v.MyScore, v.TheirScore, v.Me, len(v.Team), len(v.Opponents), v.Raw)
		for _, o := range v.Opponents {
			t.Logf("  opponent %+v", o)
		}
	}
}
