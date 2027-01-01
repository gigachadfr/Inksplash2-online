package main

// When each player of a battle was a squid, and the super jumps. The game's own files (replay.go) only have the positions, so
// Inksplash2 notes both during the match (runtime/hle_inkrec.cpp) and sends them after the play log, to
// /ds/log/<id>/<token>/moves; kept as <data>/replays/<id>.mov. A Salmon Run recording has them in its players' states (coopreplay.go).
//
//	"MOV1"; per moment: u8 slot | what << 4 (0 squid, 1 super jump), u16 first frame, u16 last frame
//
// Every console sees them for all the players: one file is enough for a battle. Recordings made before that have none:
// guessMoves tells them by the height and the speed.

import (
	"encoding/binary"
	"errors"
	"log"
	"math"
	"net/http"
	"os"
	"sort"
	"strconv"
)

const movesMaxFile = 1 << 16

// playerMoves: what a player did, in frames
type playerMoves struct {
	Squid [][2]int // from, to
	Jumps [][3]int // the jump is asked for, the player leaves the ground, the landing
}

func decodeMoves(b []byte) (map[int]*playerMoves, error) {
	if len(b) < 9 || string(b[:4]) != "MOV1" || (len(b)-4)%5 != 0 {
		return nil, errors.New("moves: not a moves file")
	}
	m := map[int]*playerMoves{}
	for b = b[4:]; len(b) > 0; b = b[5:] {
		slot, what := int(b[0]&15), b[0]>>4
		from, to := int(binary.LittleEndian.Uint16(b[1:])), int(binary.LittleEndian.Uint16(b[3:]))
		if what > 1 || to < from {
			return nil, errors.New("moves: bad moment")
		}
		p := m[slot]
		if p == nil {
			p = &playerMoves{}
			m[slot] = p
		}
		if what == 0 {
			p.Squid = append(p.Squid, [2]int{from, to})
		} else {
			p.Jumps = append(p.Jumps, [3]int{from, from, to})
		}
	}
	return m, nil
}

// uploadMoves: POST /ds/log/<id>/<token>/moves
func (s *replayStore) uploadMoves(rw http.ResponseWriter, r *http.Request) {
	id, _ := strconv.ParseUint(r.PathValue("id"), 10, 64)
	s.mu.Lock()
	u := s.all[id]
	ok := u != nil && r.PathValue("token") == u.Token && u.Moves == 0
	s.mu.Unlock()
	if !ok {
		http.Error(rw, "no such object", http.StatusNotFound)
		return
	}
	body, err := readUpload(r, movesMaxFile)
	if err == nil {
		_, err = decodeMoves(body)
	}
	if err != nil {
		log.Printf("[replay] moves of play log %d refused: %v", id, err)
		http.Error(rw, "bad upload", http.StatusBadRequest)
		return
	}
	s.mu.Lock()
	defer s.mu.Unlock()
	if err := os.WriteFile(s.path(id, "mov"), body, 0o600); err != nil {
		http.Error(rw, "storage", http.StatusInternalServerError)
		return
	}
	u.Moves = (len(body) - 4) / 5
	s.save(u)
	rw.WriteHeader(http.StatusNoContent)
}

// movesOf: what the battle's consoles noted: the longest file (one that left early has less). nil: none
func (s *replayStore) movesOf(ups []replayUpload) map[int]*playerMoves {
	var best *replayUpload
	for i := range ups {
		if u := &ups[i]; u.Moves > 0 && (best == nil || u.Moves > best.Moves) {
			best = u
		}
	}
	if best == nil {
		return nil
	}
	b, err := os.ReadFile(s.path(best.ID, "mov"))
	if err != nil {
		return nil
	}
	m, err := decodeMoves(b)
	if err != nil {
		return nil
	}
	return m
}

// showMoves puts them in the view; a player without any: guessed when nothing was noted for the battle (all nil)
func showMoves(v *replayView, all map[int]*playerMoves) {
	for i := range v.Players {
		p := &v.Players[i]
		m := all[p.Slot]
		if all == nil {
			m = guessMoves(p.Pos, p.Ink, downTimes(v.Events, p.Slot, v.Frames))
		}
		if m == nil {
			continue
		}
		for _, j := range m.Jumps {
			j[1] = leaves(p.Pos, j[0], j[2])
			p.Jumps = append(p.Jumps, j)
		}
		for _, q := range m.Squid {
			if q[1]-q[0] >= 4 {
				p.Squid = append(p.Squid, q)
			}
		}
	}
}

// downTimes: from each splat to the return
func downTimes(events []replayEventView, slot, frames int) (out [][2]int) {
	for _, e := range events {
		if e.Slot != slot {
			continue
		}
		n := len(out)
		switch e.Type {
		case "death", "water", "out":
			if n == 0 || out[n-1][1] >= 0 {
				out = append(out, [2]int{e.F, -1})
			}
		case "spawn":
			if n > 0 && out[n-1][1] < 0 {
				out[n-1][1] = e.F
			}
		}
	}
	if n := len(out); n > 0 && out[n-1][1] < 0 {
		out[n-1][1] = frames
	}
	return
}

// leaves: the frame player leaves the ground at in a jump asked for at from, that lands at to: the charge takes a second or so
func leaves(pos [][4]float64, from, to int) int {
	i := sort.Search(len(pos), func(i int) bool { return int(pos[i][0]) > from })
	if i > 0 {
		i--
	}
	for ; i+1 < len(pos) && int(pos[i+1][0]) <= to; i++ {
		if a, b := pos[i], pos[i+1]; b[2]-a[2] > 1.2*(b[0]-a[0]) { // (a super jump rises by three units a frame)
			return min(to, max(from, int(a[0])))
		}
	}
	return min(from+60, (from+to)/2)
}

// guessMoves: a super jump goes far higher than anything else, up and down without a stop; a squid swims faster than anybody runs.
func guessMoves(pos [][4]float64, ink [][2]float64, down [][2]int) *playerMoves {
	m := &playerMoves{}
	lost := func(a, b float64) bool { // (a splat or the return between the two)
		for _, d := range down {
			if int(a) <= d[1]+2 && int(b) >= d[0]-2 {
				return true
			}
		}
		return false
	}
	for i := 0; i+1 < len(pos); i++ {
		j := i // the top of a climb that starts at i
		for j+1 < len(pos) && pos[j+1][2] > pos[j][2] && pos[j+1][0]-pos[i][0] < 200 {
			j++
		}
		if rise := pos[j][2] - pos[i][2]; j == i || rise < 130 || rise < 1.2*(pos[j][0]-pos[i][0]) {
			i = max(i, j-1)
			continue
		}
		k := j // where it comes down to
		for k+1 < len(pos) && pos[k+1][2] < pos[k][2] {
			k++
		}
		if pos[j][2]-pos[k][2] > 100 && pos[k][0]-pos[i][0] < 320 && !lost(pos[i][0], pos[k][0]) {
			m.Jumps = append(m.Jumps, [3]int{int(pos[i][0]), int(pos[i][0]), int(pos[k][0])})
		}
		i = max(i, k-1)
	}
	tank := func(f float64) float64 {
		i := sort.Search(len(ink), func(i int) bool { return ink[i][0] > f })
		if i == 0 || i == len(ink) {
			return 1
		}
		a, b := ink[i-1], ink[i]
		return a[1] + (b[1]-a[1])*(f-a[0])/math.Max(1, b[0]-a[0])
	}
	for i := 0; i+1 < len(pos); i++ {
		a, b := pos[i], pos[i+1]
		d := b[0] - a[0]
		if d <= 0 || lost(a[0], b[0]) {
			continue
		}
		if v := math.Hypot(b[1]-a[1], b[3]-a[3]) / d; v < 1.45 || v > 4 || tank(b[0]) < tank(a[0])-.01 { // (runs up to 1.2; a brush or a roller that goes that fast uses ink)
			continue
		}
		in := false
		for _, j := range m.Jumps {
			in = in || int(b[0]) > j[0] && int(a[0]) < j[2]
		}
		if in {
			continue
		}
		if n := len(m.Squid); n > 0 && int(a[0])-m.Squid[n-1][1] <= 20 {
			m.Squid[n-1][1] = int(b[0])
		} else {
			m.Squid = append(m.Squid, [2]int{int(a[0]), int(b[0])})
		}
	}
	return m
}
