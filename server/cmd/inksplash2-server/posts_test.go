package main

import (
	"encoding/hex"
	"fmt"
	"os"
	"path/filepath"
	"testing"
	"time"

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

// Other players' posts: the newest completed one of each player, its CoconutMeta as the game sent it (method 47).
func TestCoconutPosts(t *testing.T) {
	ds := openDataStore(t.TempDir())
	meta := []byte{0, 4, 0, 0, 0, 1, 2, 3, 4}
	req := append(append([]byte{}, meta...), 5, 0, 'h', 't', 't', 'p', 0) // (then the upload URL)
	add := func(id, owner uint64, age time.Duration, withPost bool) {
		o := &dsObject{ID: id, Owner: owner, Size: 300, Created: time.Now().Add(-age), Uploaded: true, Completed: true}
		ds.objs[id] = o
		os.WriteFile(filepath.Join(ds.dir, fmt.Sprintf("%d.bin", id)), make([]byte, 300), 0o600)
		if withPost {
			os.WriteFile(filepath.Join(ds.dir, fmt.Sprintf("%d.post", id)), req, 0o600)
		}
	}
	add(1, 10, 3*time.Hour, true)
	add(2, 10, time.Hour, true) // (player 10's newest)
	add(3, 11, 2*time.Hour, true)
	add(4, 12, time.Minute, false) // (no CoconutMeta: left out)
	add(5, 99, time.Minute, true)  // (the asking player's own)
	got := ds.coconutPosts(99, nil, 20)
	if len(got) != 2 || got[0].ID != 2 || got[1].ID != 3 || string(got[0].Meta) != string(meta) || got[0].Size != 300 {
		t.Fatalf("%+v", got)
	}
	ds.near = func() map[uint64]bool { return map[uint64]bool{11: true} } // (in the Square now: first)
	if got := ds.coconutPosts(99, nil, 1); len(got) != 1 || got[0].ID != 3 {
		t.Fatalf("who is there: %+v", got)
	}
	if got := ds.coconutPosts(99, []uint64{1, 5}, 20); len(got) != 2 || got[0].ID != 1 || got[1].ID != 5 {
		t.Fatalf("by id: %+v", got)
	}
}

func TestGearWiki(t *testing.T) {
	page, img := gearWiki("Clothing", "Aloha Shirt ")
	if page != "https://splatoonwiki.org/wiki/Aloha_Shirt" ||
		img != "https://cdn.wikimg.net/en/splatoonwiki/images/thumb/a/a0/S2_Gear_Clothing_Aloha_Shirt.png/120px-S2_Gear_Clothing_Aloha_Shirt.png" {
		t.Fatalf("got %s %s", page, img)
	}
	if p, i := gearWiki("Shoes", ""); p != "" || i != "" {
		t.Fatal("empty name")
	}
}
