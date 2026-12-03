package main

import (
	"encoding/json"
	"os"
	"testing"
)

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
