package main

// Splatfest calls of the game: the Ranking protocol's methods 19, 20, 24, 25 and 26 (names: NintendoClients wiki,
// "Ranking Protocol (Splatoon 2)"; the layouts of 24-26 are not documented there, they were read in the game's code, 5.5.2):
//
//	19 UploadFestivalVote(FestivalUploadVoteParam{u32 festivalId; u8 themeId})
//	20 UploadFestivalScore(FestivalUploadScoreParam{u64 uniqueId; u8 region; u32 festivalId; u8 teamId; u32 score;
//	                       u32 battleGatheringId; u32 battleResult; qBuffer applicationBuffer})
//	24 UploadEventMatchResult(EventMatchResult)
//	25 GetEventMatchResult(u32 festivalId) -> List<EventMatchResult>
//	26 AcquireEventMatchRight({u32 festivalId; u8 kind; List<u64> pids})
//
//	EventMatchResult{u32 festivalId; u8 kind (1 = x10, 2 = x100); List<{String name; qBuffer player}> winners; DateTime time;
//	                 String}
//
// 25 is asked when the lobby opens during a Splatfest: an error there closes the connection (2306-0103), so nobody could
// play (2026-12-25). An empty list is a normal answer (no x10 / x100 battle won yet). The game draws the special battles
// itself (weights in Festival.byaml) and asks 26 only for x100; refused, the battle is a normal one.
//
// 18 GetFestivalResult(u32 festivalId) -> FestivalResult, version 1 {u32 festivalId; u32 numParticipants;
// List<u32> teamParticipants (2); List<u32> teamScores (4); DateTime updated; u8; List<u64> totals (4)}: asked in town once
// the festival's result time has passed. The game reads that many entries without checking the lists' sizes, and ignores
// another festival's answer. It compares three things and the team that wins two of them wins the festival: the votes
// (teamParticipants), the normal battles (totals[2] / [3]) and the challenge ones (totals[0] / [1]), first / second team; teamScores (wins, before 4.0) is not read.
//
// 20 carries no points in a normal battle: a battle's contribution is in the result each player sends to DataStore (68).
//
// Votes go to festvotes.go's store. Contributions, scores and special battles are kept in
// <data>/festscores/<festival>.jsonl, one per line.

import (
	"bytes"
	"encoding/json"
	"fmt"
	"log"
	"os"
	"path/filepath"
	"sync"
	"time"

	"inksplash2/server/nex"
	"inksplash2/server/prudp"
)

type festScore struct {
	Time      time.Time `json:"time"`
	Kind      string    `json:"kind"` // battle (a player's contribution: what the results add up), score, event
	PID       uint64    `json:"pid"`
	Team      uint8     `json:"team"`
	Score     uint32    `json:"score,omitempty"`
	Gathering uint32    `json:"gathering,omitempty"`
	Result    uint32    `json:"result,omitempty"`
	Mode      uint8     `json:"mode,omitempty"`   // battle: 1 = normal, 2 = challenge
	Points    uint32    `json:"points,omitempty"` // battle: contribution
	Total     uint32    `json:"total,omitempty"`  // battle: the player's contribution so far
	Event     uint8     `json:"event,omitempty"`  // 1 = x10, 2 = x100
	Winners   []string  `json:"winners,omitempty"`
	Raw       []byte    `json:"raw,omitempty"` // the game's own data (application buffer, or the whole EventMatchResult)
}

type festScores struct {
	dir string
	mu  sync.Mutex
}

func (f *festScores) add(festival uint32, s festScore) {
	b, err := json.Marshal(s)
	if err != nil {
		return
	}
	f.mu.Lock()
	defer f.mu.Unlock()
	os.MkdirAll(f.dir, 0o700)
	h, err := os.OpenFile(filepath.Join(f.dir, fmt.Sprintf("%d.jsonl", festival)), os.O_CREATE|os.O_APPEND|os.O_WRONLY, 0o600)
	if err == nil {
		_, err = h.Write(append(b, '\n'))
		if e := h.Close(); err == nil {
			err = e
		}
	}
	if err != nil {
		log.Printf("[fest] score of festival %d: %v", festival, err)
	}
}

// the battle modes of a Splatfest: the two menus of the lobby
const (
	festNormal = 0
	festPro    = 1
)

// the four totals of FestivalResult: two teams per mode, challenge first (seen in the results show, 2026-12-25)
var festTotalsOrder = [2]int{festPro, festNormal}

func (s festScore) mode() int {
	if s.Mode == 2 {
		return festPro
	}
	return festNormal
}

// totals: the contribution of every battle of a festival added up, [mode][team]
func (f *festScores) totals(festival uint32) (sum [2][2]uint64, battles int) {
	f.mu.Lock()
	b, err := os.ReadFile(filepath.Join(f.dir, fmt.Sprintf("%d.jsonl", festival)))
	f.mu.Unlock()
	if err != nil {
		return
	}
	type key struct {
		pid                 uint64
		mode, points, total uint32
	}
	seen := map[key]bool{} // a player's own total (one per mode) grows with each battle: the same one twice was sent again
	for _, l := range bytes.Split(b, []byte("\n")) {
		var s festScore
		if json.Unmarshal(l, &s) != nil || s.Kind != "battle" || s.Team > 1 {
			continue
		}
		k := key{s.PID, uint32(s.Mode), s.Points, s.Total}
		if seen[k] {
			continue
		}
		seen[k] = true
		sum[s.mode()][s.Team] += uint64(s.Points)
		battles++
	}
	return
}

// readFestBattle reads a battle's result as each player sends it (DataStore 68, UploadFesMatchResultV4). Four structures in
// a row (writers 0x1928560 .. 0x19287b8 in the game, checked with a real battle, 2026-12-25): the battle and its players;
// {u32 painted by each team, in 0.1 %; u32 winner}; {u32 festival; u8 team; u32[4]; u32 estimated power of both teams; u8};
// {u8 mode (1 normal, 2 challenge); u32 contribution of this battle; u32 the player's contribution so far in this mode; u32 wins in a row; u32 the same for the
// team; String[2]; u8 special battle; u32 bonus, in tenths}.
func readFestBattle(raw []byte) (fest uint32, s festScore, err error) {
	r := nex.NewReader(raw)
	r.Struct()
	r.Struct()
	_, c := r.Struct()
	fest, s.Team = c.U32(), c.U8()
	_, d := r.Struct()
	s.Kind, s.Mode, s.Points, s.Total = "battle", d.U8(), d.U32(), d.U32()
	d.U32()
	d.U32()
	_, _ = d.String(), d.String()
	s.Event = d.U8()
	for _, x := range []*nex.Reader{r, c, d} {
		if err == nil {
			err = x.Err()
		}
	}
	if err == nil && s.Team > 1 {
		err = fmt.Errorf("team %d", s.Team)
	}
	return
}

// battle keeps a player's contribution to the festival.
func (f *festScores) battle(pid uint64, raw []byte) {
	fest, s, err := readFestBattle(raw)
	if err != nil {
		log.Printf("[fest] pid %d: battle result not understood: %v", pid, err)
		return
	}
	s.Time, s.PID = time.Now().UTC(), pid
	f.add(fest, s)
	log.Printf("[fest] pid %d: festival %d, team %d, mode %d, special %d: contribution %d (%d so far)", pid, fest, s.Team, s.Mode, s.Event, s.Points, s.Total)
}

type eventMatch struct {
	Festival uint32
	Kind     uint8
	Winners  []string
}

func readEventMatch(r *nex.Reader) (eventMatch, error) {
	_, p := r.Struct()
	e := eventMatch{Festival: p.U32(), Kind: p.U8()}
	n := int(p.U32())
	if n > 8 {
		return e, fmt.Errorf("%d winners", n)
	}
	for i := 0; i < n && p.Err() == nil; i++ {
		_, m := p.Struct()
		e.Winners = append(e.Winners, m.String())
		m.QBuffer()
		if m.Err() != nil {
			return e, m.Err()
		}
	}
	p.U64()
	_ = p.String()
	return e, p.Err()
}

func (a *App) registerFestival(votes *festVotes, scores *festScores) {
	a.fest = scores
	a.handle(protoRanking, 19, "Ranking.UploadFestivalVote", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		_, p := r.Struct()
		fest, team := p.U32(), p.U8()
		if p.Err() != nil || team > 1 {
			log.Printf("[fest] pid %d: vote not understood (team %d): %v", c.PID, team, p.Err())
			return nex.ResultSuccess
		}
		votes.set(int64(fest), c.PID, int(team))
		return nex.ResultSuccess
	})
	a.handle(protoRanking, 18, "Ranking.GetFestivalResult", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		fest := r.U32()
		if r.Err() != nil {
			return nex.CoreInvalidArgument
		}
		v := votes.count(int64(fest))
		sum, battles := scores.totals(fest)
		log.Printf("[fest] pid %d: results of festival %d: votes %v, normal %v, pro %v (%d battles)", c.PID, fest, v, sum[festNormal], sum[festPro], battles)
		w.Struct(1, func(w *nex.Writer) {
			w.U32(fest)
			w.U32(v[0] + v[1])
			w.ListU32(v[:])
			w.ListU32([]uint32{0, 0, 0, 0})
			w.DateTime(time.Now())
			w.U8(0)
			w.U32(4)
			for _, m := range festTotalsOrder {
				w.U64(sum[m][0])
				w.U64(sum[m][1])
			}
		})
		return nex.ResultSuccess
	})
	a.handle(protoRanking, 20, "Ranking.UploadFestivalScore", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		raw := r.Rest()
		_, p := nex.NewReader(raw).Struct()
		p.U64()
		p.U8()
		fest := p.U32()
		s := festScore{Time: time.Now().UTC(), Kind: "score", PID: c.PID, Team: p.U8(), Score: p.U32(), Gathering: p.U32(), Result: p.U32()}
		s.Raw = p.QBuffer()
		if p.Err() != nil {
			log.Printf("[fest] pid %d: score not understood: %v (%x)", c.PID, p.Err(), raw)
			return nex.ResultSuccess
		}
		scores.add(fest, s)
		log.Printf("[fest] pid %d: festival %d, team %d, score %d, battle %d, result %d", c.PID, fest, s.Team, s.Score, s.Gathering, s.Result)
		return nex.ResultSuccess
	})
	a.handle(protoRanking, 24, "Ranking.UploadEventMatchResult", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		raw := r.Rest()
		e, err := readEventMatch(nex.NewReader(raw))
		if err != nil {
			log.Printf("[fest] pid %d: special battle not understood: %v (%x)", c.PID, err, raw)
			return nex.ResultSuccess
		}
		scores.add(e.Festival, festScore{Time: time.Now().UTC(), Kind: "event", PID: c.PID, Event: e.Kind, Winners: e.Winners, Raw: raw})
		log.Printf("[fest] pid %d: festival %d, special battle %d won (%d winners)", c.PID, e.Festival, e.Kind, len(e.Winners))
		return nex.ResultSuccess
	})
	a.handle(protoRanking, 25, "Ranking.GetEventMatchResult", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		w.U32(0) // (no special battle to show in the lobby; the kept ones are not sent back until that was tried in the game)
		return nex.ResultSuccess
	})
	a.handle(protoRanking, 26, "Ranking.AcquireEventMatchRight", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		log.Printf("[fest] pid %d: x100 battle granted (%x)", c.PID, r.Rest())
		return nex.ResultSuccess
	})
}
