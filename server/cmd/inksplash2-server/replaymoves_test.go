package main

import (
	"bytes"
	"fmt"
	"net/http"
	"net/http/httptest"
	"os"
	"reflect"
	"testing"
	"time"
)

func madeMoves(v ...[4]int) []byte { // slot, what, from, to
	b := []byte("MOV1")
	for _, m := range v {
		b = append(b, byte(m[0]|m[1]<<4), byte(m[2]), byte(m[2]>>8), byte(m[3]), byte(m[3]>>8))
	}
	return b
}

func TestMoves(t *testing.T) {
	good := madeMoves([4]int{1, 0, 300, 400}, [4]int{1, 1, 500, 702}, [4]int{1, 0, 800, 802}, [4]int{0, 0, 0, 65535})
	for i := range good {
		if _, err := decodeMoves(good[:i]); err == nil && (i < 9 || (i-4)%5 != 0) {
			t.Errorf("cut at %d: accepted", i)
		}
	}
	for _, b := range [][]byte{nil, []byte("MOV1"), []byte("MOV2\x01\x00\x00\x01\x00"), madeMoves([4]int{1, 2, 3, 4}), madeMoves([4]int{1, 0, 4, 3})} {
		if _, err := decodeMoves(b); err == nil {
			t.Errorf("accepted: %q", b)
		}
	}

	// sent after the play log, once, with its token; the fullest file serves the battle; gone with the recording
	s := openReplayStore(t.TempDir())
	start := time.Date(2027, 1, 1, 20, 0, 0, 0, time.UTC)
	a, b := storedUpload(t, s, 1, start), storedUpload(t, s, 2, start)
	mux := http.NewServeMux()
	mux.HandleFunc("POST /ds/log/{id}/{token}/moves", s.uploadMoves)
	send := func(u *replayUpload, token string, body []byte) int {
		rec := httptest.NewRecorder()
		mux.ServeHTTP(rec, httptest.NewRequest("POST", fmt.Sprintf("/ds/log/%d/%s/moves", u.ID, token), bytes.NewReader(body)))
		return rec.Code
	}
	if c := send(a, "wrong", good); c != 404 {
		t.Error("wrong token:", c)
	}
	if c := send(a, a.Token, good[:11]); c != 400 {
		t.Error("cut short:", c)
	}
	if c := send(a, a.Token, madeMoves([4]int{1, 0, 1, 90})); c != 204 {
		t.Error("first:", c)
	}
	if c := send(a, a.Token, good); c != 404 {
		t.Error("twice:", c)
	}
	if c := send(b, b.Token, good); c != 204 {
		t.Error("second console:", c)
	}
	if again := openReplayStore(s.dir); again.all[b.ID].Moves != 4 {
		t.Error("not read back")
	}
	m := s.movesOf([]replayUpload{*a, *b})
	if len(m) != 2 || len(m[1].Squid) != 2 || m[1].Jumps[0] != [3]int{500, 500, 702} {
		t.Errorf("moves: %+v", m)
	}
	if m := s.movesOf([]replayUpload{{}}); m != nil {
		t.Error("none sent:", m)
	}
	os.Remove(s.path(b.ID, "mov"))
	if m := s.movesOf([]replayUpload{*b}); m != nil {
		t.Error("lost file:", m)
	}

	// in the view: the jump's start in the air from the path, no flicker; nothing is guessed when the battle's moments are known
	v := &replayView{Frames: 2000, Players: []replayPlayerView{{Slot: 1, Pos: [][4]float64{{0, 0, 80, 0}, {560, 0, 80, 0}, {660, 0, 380, 200}, {702, 0, 100, 300}}}, {Slot: 2, Pos: [][4]float64{{0, 0, 0, 0}, {20, 40, 0, 0}}}}}
	showMoves(v, nil)
	if len(v.Players[1].Squid) != 1 {
		t.Errorf("guess: %+v", v.Players[1])
	}
	v.Players[0].Squid, v.Players[0].Jumps, v.Players[1].Squid = nil, nil, nil
	m, _ = decodeMoves(good)
	showMoves(v, m)
	if p := v.Players[0]; !reflect.DeepEqual(p.Squid, [][2]int{{300, 400}}) || !reflect.DeepEqual(p.Jumps, [][3]int{{500, 560, 702}}) {
		t.Errorf("noted: %+v", p)
	}
	if v.Players[1].Squid != nil {
		t.Error("guessed although noted")
	}
}

func TestGuessMoves(t *testing.T) {
	pos := [][4]float64{{0, 0, 100, 0}, {60, 50, 100, 0}, // walks
		{100, 130, 100, 0}, // swims
		{160, 130, 100, 0},
		{260, 130, 400, 100}, {340, 130, 110, 300}, // jumps
		{400, 130, 110, 300}, {420, 180, 110, 300}, // as fast, and the tank goes down: a brush
		{600, 180, 110, 300}, {700, 180, 500, 300}, {790, 180, 110, 300}} // splatted on the way
	ink := [][2]float64{{0, 1}, {400, 1}, {420, .5}, {800, .5}}
	m := guessMoves(pos, ink, [][2]int{{650, 760}})
	if !reflect.DeepEqual(m.Squid, [][2]int{{60, 100}}) || !reflect.DeepEqual(m.Jumps, [][3]int{{160, 160, 340}}) {
		t.Errorf("%+v", m)
	}
	guessMoves(nil, nil, nil)
}

func TestShiftMoves(t *testing.T) {
	d, err := decodeCoop(madeShift())
	if err != nil || d.Forms || d.moves() != nil {
		t.Fatal("a recording from before:", err)
	}
	d.Forms, d.Slots[0].Form = true, [][2]int{{10, 1}, {40, 3}, {50, 2}, {200, 0}, {2500, 1}}
	m := d.moves()[0]
	if !reflect.DeepEqual(m.Squid, [][2]int{{10, 50}, {2500, d.Frames}}) || !reflect.DeepEqual(m.Jumps, [][3]int{{40, 40, 200}}) {
		t.Errorf("%+v", m)
	}
}
