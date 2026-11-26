package main

import (
	"bytes"
	"encoding/hex"
	"os"
	"strings"
	"testing"

	"inksplash2/server/nex"
)

func TestSessionRoundTrip(t *testing.T) {
	h, err := os.ReadFile(os.Getenv("AM40"))
	if err != nil {
		t.Skip("no capture")
	}
	b, _ := hex.DecodeString(strings.TrimSpace(string(h)))
	r := nex.NewReader(b)
	_, p := r.Struct()
	start := p.Remaining()
	all := p.Rest()
	p = nex.NewReader(all)
	s := readSession(p)
	used := start - p.Remaining()
	var w nex.Writer
	writeSession(&w, s)
	if !bytes.Equal(w.B, all[:used]) {
		t.Fatalf("mismatch\n got %x\nwant %x", w.B, all[:used])
	}
	p.ListPID()
	p.U32()
	p.U32()
	_ = p.String()
	p.U16()
	n := int(p.U32())
	for i := 0; i < n; i++ {
		c := readCriteria(p)
		t.Logf("criteria %+v matches own session: %v", c, c.matches(s, 1))
	}
	p.ListU32()
	p.RawStruct()
	if p.Err() != nil || p.Remaining() != 0 {
		t.Fatalf("parse error %v, %d left", p.Err(), p.Remaining())
	}
}
