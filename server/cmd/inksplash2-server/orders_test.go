package main

import (
	"bytes"
	"path/filepath"
	"testing"

	"inksplash2/server/nex"
)

func TestOrderedInfo(t *testing.T) {
	var w nex.Writer
	writeOrderedInfo(&w, gearOrder{}, false)
	want := []byte{0, 16, 0, 0, 0, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff}
	if !bytes.Equal(w.B, want) {
		t.Fatalf("no order: % x", w.B)
	}
	w = nex.Writer{}
	writeOrderedInfo(&w, gearOrder{Kind: 1, ID: 5001, Skill: 103, Price: 1200}, true)
	r := nex.NewReader(w.B)
	_, b := r.Struct()
	if k, id, sk, p := b.S32(), b.S32(), b.S32(), b.S32(); k != 1 || id != 5001 || sk != 103 || p != 1200 || r.Err() != nil {
		t.Fatalf("order: %d %d %d %d (%v)", k, id, sk, p, r.Err())
	}
}

func TestOrderStore(t *testing.T) {
	path := filepath.Join(t.TempDir(), "orders.json")
	s := openOrderStore(path)
	s.Set(1000, gearOrder{Kind: 2, ID: 7, Skill: 0, Price: 500, From: 1001})
	if o, ok := openOrderStore(path).Get(1000); !ok || o.ID != 7 || o.From != 1001 {
		t.Fatalf("reload: %+v %v", o, ok)
	}
	if !s.Clear(1000) || s.Clear(1000) {
		t.Fatal("clear")
	}
	if _, ok := openOrderStore(path).Get(1000); ok {
		t.Fatal("cleared order came back")
	}
}
