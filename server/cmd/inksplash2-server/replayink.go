package main

// The ink of a recorded battle. The game's own files (replay.go) only tell how much each player inked, not where. Inksplash2
// takes a picture of the floor's ink map every second of the match (runtime/hle_inkrec.cpp) and sends them after the play log, to
// /ds/log/<id>/<token>/ink; kept as <data>/replays/<id>.ink, drawn by static/replay.js.
//
//	"INK1", u16 cells per side, u16 pictures; per picture: u16 frame, u32 bytes, runs of cells from left to right and top to
//	bottom: length << 2 | what (7 bits at a time, lowest first), what: 0 no ink, 1 / 2 a team's, 3 as in the picture before
//
// Every console has the whole ink: one player's pictures are enough for a battle.

import (
	"encoding/binary"
	"errors"
	"fmt"
	"log"
	"net/http"
	"os"
	"regexp"
	"strconv"
	"strings"
)

const inkMaxFile = 1 << 20

var teamColours = regexp.MustCompile(`^[0-9A-F]{6} [0-9A-F]{6}$`)

// uploadColours: POST /ds/log/<id>/<token>/colours, "RRGGBB RRGGBB"
func (s *replayStore) uploadColours(rw http.ResponseWriter, r *http.Request) {
	id, _ := strconv.ParseUint(r.PathValue("id"), 10, 64)
	body, err := readUpload(r, 64)
	s.mu.Lock()
	defer s.mu.Unlock()
	u := s.all[id]
	if u == nil || r.PathValue("token") != u.Token {
		http.Error(rw, "no such object", http.StatusNotFound)
		return
	}
	if err != nil || !teamColours.Match(body) {
		http.Error(rw, "bad upload", http.StatusBadRequest)
		return
	}
	u.Colours = string(body)
	s.save(u)
	rw.WriteHeader(http.StatusNoContent)
}

// coloursOf: a battle's two ink colours, "#rrggbb" for team 0 and 1 (nil: not known). A console with the game's colour lock shows its
// own ones: what most of them saw.
func coloursOf(ups []replayUpload) []string {
	n, best := map[string]int{}, ""
	for _, u := range ups {
		if u.Colours == "" {
			continue
		}
		if n[u.Colours]++; n[u.Colours] > n[best] {
			best = u.Colours
		}
	}
	if best == "" {
		return nil
	}
	a, b, _ := strings.Cut(strings.ToLower(best), " ")
	return []string{"#" + a, "#" + b}
}

// inkArea: what the pictures cover of the stage, in the game's units (x to the right, z down)
var inkArea = [4]float64{-1000, -1000, 1000, 1000}

// checkInk reads the whole file as the page will, and counts its pictures.
func checkInk(b []byte) (int, error) {
	if len(b) < 8 || string(b[:4]) != "INK1" {
		return 0, errors.New("ink: not an ink file")
	}
	side, n := int(binary.LittleEndian.Uint16(b[4:])), int(binary.LittleEndian.Uint16(b[6:]))
	if side < 16 || side > 1600 || n == 0 || n > 1000 {
		return 0, fmt.Errorf("ink: %d pictures of %d cells a side", n, side)
	}
	b = b[8:]
	last := -1
	for i := 0; i < n; i++ {
		if len(b) < 6 {
			return 0, errors.New("ink: short")
		}
		frame, size := int(binary.LittleEndian.Uint16(b)), int(binary.LittleEndian.Uint32(b[2:]))
		if frame < last || size > len(b)-6 {
			return 0, fmt.Errorf("ink: picture %d at frame %d, %d bytes", i, frame, size)
		}
		last = frame
		cells := uint64(0)
		for runs := b[6 : 6+size]; len(runs) > 0; {
			v, k := binary.Uvarint(runs)
			if k <= 0 {
				return 0, fmt.Errorf("ink: picture %d: bad run", i)
			}
			runs = runs[k:]
			if cells += v >> 2; v>>2 == 0 || cells > uint64(side*side) {
				return 0, fmt.Errorf("ink: picture %d: bad length", i)
			}
		}
		if cells != uint64(side*side) {
			return 0, fmt.Errorf("ink: picture %d has %d cells", i, cells)
		}
		b = b[6+size:]
	}
	if len(b) != 0 {
		return 0, errors.New("ink: more than its pictures")
	}
	return n, nil
}

// inkOf: the upload of a battle whose ink is kept (nil: none)
func inkOf(ups []replayUpload) *replayUpload {
	var best *replayUpload
	for i := range ups {
		if u := &ups[i]; u.Ink > 0 && (best == nil || u.Ink > best.Ink) {
			best = u
		}
	}
	return best
}

func (s *replayStore) uploadInk(rw http.ResponseWriter, r *http.Request) {
	id, _ := strconv.ParseUint(r.PathValue("id"), 10, 64)
	s.mu.Lock()
	u := s.all[id]
	ok := u != nil && r.PathValue("token") == u.Token && u.Ink == 0
	s.mu.Unlock()
	if !ok {
		http.Error(rw, "no such object", http.StatusNotFound)
		return
	}
	body, err := readUpload(r, inkMaxFile)
	n := 0
	if err == nil {
		n, err = checkInk(body)
	}
	if err != nil {
		log.Printf("[replay] ink of play log %d refused: %v", id, err)
		http.Error(rw, "bad upload", http.StatusBadRequest)
		return
	}
	s.mu.Lock()
	defer s.mu.Unlock()
	for _, v := range s.all {
		if v.Uploaded && v.Ink >= n && sameBattle(u, v) { // (another player's console was first; without its play log, its ink shows nowhere)
			rw.WriteHeader(http.StatusNoContent)
			return
		}
	}
	if err := os.WriteFile(s.path(id, "ink"), body, 0o600); err != nil {
		http.Error(rw, "storage", http.StatusInternalServerError)
		return
	}
	for _, v := range s.all { // (a longer one: the others are not needed any more)
		if v.Ink > 0 && sameBattle(u, v) {
			v.Ink = 0
			os.Remove(s.path(v.ID, "ink"))
			s.save(v)
		}
	}
	u.Ink = n
	s.save(u)
	log.Printf("[replay] play log %d: %d pictures of its ink, %d bytes", id, n, len(body))
	rw.WriteHeader(http.StatusNoContent)
}
