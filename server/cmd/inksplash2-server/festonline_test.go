package main

import (
	"bytes"
	"encoding/binary"
	"encoding/hex"
	"os"
	"path/filepath"
	"slices"
	"strings"
	"testing"
	"time"

	"inksplash2/server/nex"
	"inksplash2/server/prudp"
)

func festTestApp(t *testing.T) (*App, *festVotes, string, func(method uint32, params []byte) (uint32, []byte)) {
	dir := t.TempDir()
	a := &App{rmc: map[uint16]map[uint32]rmcMethod{}}
	v := openFestVotes(dir)
	a.registerFestival(v, &festScores{dir: filepath.Join(dir, "festscores")})
	return a, v, dir, func(method uint32, params []byte) (uint32, []byte) {
		m, ok := a.rmc[protoRanking][method]
		if !ok {
			t.Fatalf("method %d not answered", method)
		}
		var w nex.Writer
		res := m.fn(&prudp.Conn{PID: 7002}, nex.NewReader(params), &w)
		return res, w.B
	}
}

func TestFestivalLobby(t *testing.T) {
	_, v, dir, call := festTestApp(t)
	// the lobby's question, as the game sent it on 2026-12-25: an empty list, not an error
	req, _ := hex.DecodeString("89130000")
	if res, out := call(25, req); res&0x80000000 != 0 || !bytes.Equal(out, []byte{0, 0, 0, 0}) {
		t.Errorf("GetEventMatchResult: %#x %x", res, out)
	}
	// a vote as the game sends it, kept across a restart
	req, _ = hex.DecodeString("00050000008913000001")
	if res, out := call(19, req); res&0x80000000 != 0 || len(out) != 0 {
		t.Errorf("vote: %#x %x", res, out)
	}
	if v.m["5001"]["7002"] != 1 || openFestVotes(dir).m["5001"]["7002"] != 1 {
		t.Errorf("vote not kept: %v", v.m)
	}
	if res, _ := call(26, []byte{0, 5, 0, 0, 0, 0x89, 0x13, 0, 0, 2}); res&0x80000000 != 0 {
		t.Errorf("AcquireEventMatchRight: %#x", res)
	}
}

func TestFestivalScores(t *testing.T) {
	_, _, dir, call := festTestApp(t)
	var w nex.Writer
	w.Struct(0, func(w *nex.Writer) {
		w.U64(77)
		w.U8(4)
		w.U32(5001)
		w.U8(1)
		w.U32(1234)
		w.U32(9)
		w.U32(1)
		w.QBuffer([]byte("abc"))
	})
	call(20, w.B)
	var e nex.Writer
	e.Struct(0, func(w *nex.Writer) {
		w.U32(5001)
		w.U8(2)
		w.U32(2)
		for _, n := range []string{"A", "B"} {
			w.Struct(0, func(w *nex.Writer) { w.String(n); w.QBuffer(make([]byte, 0x1a0)) })
		}
		w.DateTime(time.Now())
		w.String("x")
	})
	call(24, e.B)
	for _, bad := range [][]byte{nil, {1}, e.B[:40], {0, 9, 0, 0, 0, 0x89, 0x13, 0, 0, 2, 0xff, 0xff, 0xff, 0xff}} { // cut or wrong data: no crash, nothing kept
		call(19, bad)
		call(20, bad)
		call(24, bad)
	}
	b, err := os.ReadFile(filepath.Join(dir, "festscores", "5001.jsonl"))
	if err != nil {
		t.Fatal(err)
	}
	l := strings.Split(strings.TrimSpace(string(b)), "\n")
	if len(l) != 2 || !strings.Contains(l[0], `"score":1234`) || !strings.Contains(l[1], `"winners":["A","B"]`) {
		t.Errorf("kept: %q", l)
	}
}

// festBattle: a battle result as the game sent it on 2026-12-25 (UploadFesMatchResultV4), its first structure left out,
// with other numbers in the places the server reads.
func festBattle(team, mode uint8, points, total uint32) []byte {
	var w nex.Writer
	w.Struct(0, func(w *nex.Writer) { w.Bytes(make([]byte, 353)) })
	b, _ := hex.DecodeString("000c000000180000002000000002000000001e000000891300000000000000000000000000000000000000400600009006000001001c0000000135000000350000000000000000000000010000010000000a000000")
	b[0x1a], b[0x39] = team, mode
	binary.LittleEndian.PutUint32(b[0x3a:], points)
	binary.LittleEndian.PutUint32(b[0x3e:], total)
	return append(w.B, b...)
}

func TestFestivalResult(t *testing.T) {
	a, v, dir, call := festTestApp(t)
	a.resultsDir = filepath.Join(dir, "results")
	a.registerDataStore()
	send := func(pid uint64, raw []byte) {
		var w nex.Writer
		if res := a.rmc[protoDataStore][68].fn(&prudp.Conn{PID: pid}, nex.NewReader(raw), &w); res&0x80000000 != 0 {
			t.Fatalf("result refused: %#x", res)
		}
	}
	if fest, s, err := readFestBattle(festBattle(0, 1, 53, 53)); err != nil || fest != 5001 || s.Team != 0 || s.Mode != 1 || s.Points != 53 || s.Total != 53 {
		t.Fatalf("%d %+v %v", fest, s, err)
	}
	v.set(5001, 7001, 0)
	v.set(5001, 7002, 1)
	v.set(5001, 7003, 1)
	send(7001, festBattle(0, 1, 53, 53))
	send(7001, festBattle(0, 1, 53, 53)) // the same result sent twice counts once
	send(7001, festBattle(0, 1, 53, 106))
	send(7002, festBattle(1, 1, 1100, 1100))
	send(7003, festBattle(1, 2, 7, 7))
	send(7003, festBattle(1, 1, 9, 9)[:380]) // cut: not counted
	req, _ := hex.DecodeString("89130000")
	res, out := call(18, req)
	ver, r := nex.NewReader(out).Struct()
	if res&0x80000000 != 0 || ver != 1 || r.U32() != 5001 || r.U32() != 3 || !slices.Equal(r.ListU32(), []uint32{1, 2}) || len(r.ListU32()) != 4 {
		t.Fatalf("result: %#x version %d %x", res, ver, out)
	}
	r.U64()
	r.U8()
	if n := r.U32(); n != 4 {
		t.Fatalf("%d totals", n)
	}
	got := map[[2]uint64]bool{{r.U64(), r.U64()}: true, {r.U64(), r.U64()}: true}
	if !got[[2]uint64{106, 1100}] || !got[[2]uint64{0, 7}] || r.Err() != nil || r.Remaining() != 0 {
		t.Fatalf("totals %v, %v, %d bytes left", got, r.Err(), r.Remaining())
	}
}
