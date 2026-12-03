package main

import (
	"encoding/hex"
	"testing"

	"inksplash2/server/nex"
)

// The PreparePostObject a Splatoon 2 plaza post sent (2026-12-03, DataStore method 24).
func TestPreparePost(t *testing.T) {
	b, _ := hex.DecodeString("00560000001c0000000100000000000000050000000000000000000500000003000000000000000007000000000000000000000000000003000000ffff01060000000800556e6b6e6f776e00010000010000010000010000010000")
	ds := openDataStore(t.TempDir())
	o, err := ds.prepare(1000, nex.NewReader(b))
	if err != nil {
		t.Fatal(err)
	}
	if o.ID != 1 || o.Size != 28 || o.Period != 7 || len(o.Extra) != 6 || o.Extra[0] != "Unknown" {
		t.Fatalf("decoded %+v", o)
	}
}
