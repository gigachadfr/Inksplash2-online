package main

// A made-up server to look at the website and the launcher with: players, friends, battles, shifts, drawings, replays.
//
//	INKSPLASH_DEMO_DATA=<new folder> go test -run TestDemoData ./cmd/inksplash2-server
//	inksplash2-server -data <folder> -listen 127.0.0.1:8444 -behind-proxy -dev-login
//
// <folder>/credentials.txt: the players' credentials (inksplash2-login's file "credential").

import (
	"bytes"
	"compress/zlib"
	"encoding/binary"
	"encoding/json"
	"fmt"
	"image"
	"image/color"
	"image/jpeg"
	"math"
	"math/rand"
	"os"
	"path/filepath"
	"strconv"
	"strings"
	"testing"
	"time"
)

type wr struct{ b []byte }

func (w *wr) u8(v uint8)   { w.b = append(w.b, v) }
func (w *wr) u16(v uint16) { w.b = binary.LittleEndian.AppendUint16(w.b, v) }
func (w *wr) u32(v uint32) { w.b = binary.LittleEndian.AppendUint32(w.b, v) }
func (w *wr) u64(v uint64) { w.b = binary.LittleEndian.AppendUint64(w.b, v) }
func (w *wr) str(s string) { w.u16(uint16(len(s) + 1)); w.b = append(append(w.b, s...), 0) }
func (w *wr) list(l []uint32) {
	w.u32(uint32(len(l)))
	for _, v := range l {
		w.u32(v)
	}
}
func (w *wr) body(v uint8, f func(w *wr)) {
	in := &wr{}
	f(in)
	w.u8(v)
	w.u32(uint32(len(in.b)))
	w.b = append(w.b, in.b...)
}
func nexTime(t time.Time) uint64 {
	t = t.UTC()
	return uint64(t.Year())<<26 | uint64(t.Month())<<22 | uint64(t.Day())<<17 | uint64(t.Hour())<<12 | uint64(t.Minute())<<6 | uint64(t.Second())
}

func encodeVS(v *VSResult) []byte {
	rec := func(w *wr, p vsPlayer) {
		w.body(0, func(w *wr) {
			w.body(0, func(w *wr) {
				w.u64(p.Account)
				w.str(p.Name)
				w.u8(p.Level)
				for range 4 {
					w.u32(0)
				}
				w.u32(p.Weapon)
				for _, g := range p.Gear {
					w.u32(g.ID)
					w.list(g.Abilities)
				}
			})
			for _, n := range []uint32{p.Kills, p.Assists, p.Deaths, p.Special, p.Inked, 0} {
				w.u32(n)
			}
		})
		w.u8(0)
		w.u32(0)
		w.u32(0)
		w.u32(0)
	}
	w := &wr{}
	w.body(0, func(w *wr) {
		w.u32(0)
		w.u32(1)
		w.u8(map[bool]uint8{true: 1, false: 2}[v.Win])
		w.u32(uint32(v.Stage))
		rec(w, v.Me)
		for _, l := range [][]vsPlayer{v.Team, v.Opponents} {
			w.u32(uint32(len(l)))
			for _, p := range l {
				rec(w, p)
			}
		}
		w.u32(0)
		w.u64(nexTime(v.Start))
		for range 4 {
			w.u32(0)
		}
	})
	w.body(0, func(w *wr) { w.u32(v.MyScore); w.u32(v.TheirScore); w.u32(0) })
	return w.b
}

func encodeCoop(c *CoopResult) []byte {
	pairs := func(w *wr, m map[int]uint32) {
		w.u32(uint32(len(m)))
		for k, v := range m {
			w.u32(uint32(k))
			w.u32(v)
		}
	}
	player := func(w *wr, p coopPlayer) {
		w.body(1, func(w *wr) {
			w.u64(p.ID)
			w.str(p.Name)
			for _, n := range []uint32{p.GoldenEggs, p.PowerEggs, p.Raw1, p.Raw2, p.Special} {
				w.u32(n)
			}
			w.list(p.Weapons)
			w.list(p.SpecialUses)
			pairs(w, p.Kills)
		})
	}
	w := &wr{}
	w.body(0, func(w *wr) {
		w.u32(c.Job)
		w.u64(nexTime(c.ShiftStart))
		w.u64(nexTime(c.ShiftEnd))
		w.u64(nexTime(c.PlayedAt))
		w.u8(0)
		for _, n := range []uint32{c.Grade, c.GradePoints, uint32(c.GradeChange), c.Score, c.PayGrade, 0} {
			w.u32(n)
		}
		w.u8(uint8(c.Stage - 5000))
		w.u32(c.HazardRaw)
		pairs(w, c.Appeared)
		w.u32(uint32(len(c.Waves)))
		for _, l := range c.Waves {
			w.body(0, func(w *wr) {
				for _, v := range l {
					w.u32(v)
				}
			})
		}
		player(w, c.Me)
		w.u32(uint32(len(c.Team)))
		for _, p := range c.Team {
			player(w, p)
		}
	})
	return w.b
}

func TestDemoData(t *testing.T) {
	dir := os.Getenv("INKSPLASH_DEMO_DATA")
	if dir == "" {
		t.Skip("INKSPLASH_DEMO_DATA not set")
	}
	check := func(err error) {
		t.Helper()
		if err != nil {
			t.Fatal(err)
		}
	}
	if l, _ := os.ReadDir(dir); len(l) > 0 {
		t.Fatal(dir + " is not empty")
	}
	check(os.MkdirAll(dir, 0o700))
	rng := rand.New(rand.NewSource(7))
	now := time.Now().UTC()
	store, err := OpenStore(dir)
	check(err)
	type demo struct {
		name string
		col  color.RGBA
	}
	people := []demo{{"Calamarin", color.RGBA{198, 244, 50, 255}}, {"Mérou", color.RGBA{255, 79, 163, 255}}, {"イカちゃん", color.RGBA{122, 92, 255, 255}}, {"Tentaküla", color.RGBA{60, 200, 230, 255}},
		{"Осьминог", color.RGBA{255, 150, 50, 255}}, {"PinceDeCrabe", color.RGBA{230, 70, 70, 255}}, {"Oursin77", color.RGBA{80, 90, 200, 255}}, {"Seiche", color.RGBA{40, 180, 120, 255}},
		{"Un pseudo vraiment long", color.RGBA{180, 180, 190, 255}}, {"Bulot", color.RGBA{250, 220, 80, 255}}}
	var acc []*Account
	var creds strings.Builder
	os.MkdirAll(filepath.Join(dir, "avatars"), 0o700)
	for i, p := range people {
		a, err := store.Ensure(fmt.Sprintf("discord:10000000000000000%d", i), p.name, "")
		check(err)
		store.Update(a.PID, func(x *Account) {
			x.Created = now.AddDate(0, 0, -40+i)
			x.LastSeen = now.Add(-time.Duration(i*i) * 47 * time.Minute)
			x.ProfileAt = now
			x.KBM = i == 1
		})
		store.FriendCode(a.PID)
		fmt.Fprintf(&creds, "%s\t%d\t%s\n", p.name, a.PID, store.IssueCredential(a, 90*24*time.Hour))
		img := image.NewRGBA(image.Rect(0, 0, 256, 256))
		for y := range 256 {
			for x := range 256 {
				c := p.col
				d := math.Hypot(float64(x-128), float64(y-140))
				if e := math.Hypot(float64(x-92), float64(y-128)); d < 88 && d > 80 || e < 20 || math.Hypot(float64(x-164), float64(y-128)) < 20 {
					c = color.RGBA{25, 18, 40, 255}
				} else if k := 1 - float64(y)/600; true {
					c = color.RGBA{uint8(float64(c.R) * k), uint8(float64(c.G) * k), uint8(float64(c.B) * k), 255}
				}
				img.Set(x, y, c)
			}
		}
		var b bytes.Buffer
		check(jpeg.Encode(&b, img, nil))
		check(os.WriteFile(store.avatarPath(a.NSAID), b.Bytes(), 0o600))
		acc = append(acc, a)
	}
	check(os.WriteFile(filepath.Join(dir, "credentials.txt"), []byte(creds.String()), 0o600))
	g, err := openFriendGraph(dir)
	check(err)
	me := acc[0].PID
	for _, i := range []int{1, 2, 3, 4, 8} {
		_, err := g.Request(me, acc[i].PID)
		check(err)
		check(g.Accept(acc[i].PID, me))
	}
	g.Request(acc[5].PID, me)
	g.Request(acc[6].PID, me)
	g.Request(me, acc[7].PID)

	nsa := func(i int) uint64 { v, _ := strconv.ParseUint(acc[i].NSAID, 16, 64); return v }
	names := nameTable{}
	if b, err := os.ReadFile(os.Getenv("INKSPLASH_TEST_NAMES")); err == nil {
		os.WriteFile(filepath.Join(dir, "names.json"), b, 0o600)
		json.Unmarshal(b, &names)
	}
	ids := func(m map[string]string, below int) []uint32 {
		var out []uint32
		for k := range m {
			if n, err := strconv.Atoi(k); err == nil && n < below {
				out = append(out, uint32(n))
			}
		}
		if len(out) == 0 {
			out = []uint32{0, 10, 40}
		}
		for i := range out { // (sorted: the same data each time)
			for j := i; j > 0 && out[j] < out[j-1]; j-- {
				out[j], out[j-1] = out[j-1], out[j]
			}
		}
		return out
	}
	weapons, head, clothes, shoes := ids(names.Weapons, 9000), ids(names.Head, 20000), ids(names.Clothes, 20000), ids(names.Shoes, 20000)
	pick := func(l []uint32) uint32 { return l[rng.Intn(len(l))] }
	gear := func() (g [3]vsGear) {
		for i, l := range [][]uint32{head, clothes, shoes} {
			g[i] = vsGear{ID: pick(l), Abilities: []uint32{uint32(rng.Intn(14)), uint32(rng.Intn(14)), uint32(rng.Intn(14)), []uint32{255, uint32(rng.Intn(14))}[rng.Intn(2)]}}
		}
		return
	}
	outfits := make([]vsPlayer, len(acc))
	for i := range outfits {
		outfits[i] = vsPlayer{Account: nsa(i), Name: acc[i].Name, Level: uint8(5 + i*4), Weapon: pick(weapons), Gear: gear()}
	}
	results := func(i int, at time.Time, method int, raw []byte) {
		d := filepath.Join(dir, "results", fmt.Sprint(acc[i].PID))
		os.MkdirAll(d, 0o700)
		check(os.WriteFile(filepath.Join(d, at.Format("20060102-150405.000")+fmt.Sprintf("-%d-Upload.bin", method)), raw, 0o600))
	}
	maps, _ := filepath.Glob(filepath.Join(os.Getenv("INKSPLASH_DEMO_MAPS"), "*.png"))
	mapOf := map[string]string{}
	for _, f := range maps {
		if n, _, ok := strings.Cut(filepath.Base(f), "@"); ok && !strings.HasSuffix(n, ".relief") {
			mapOf[n] = f
		}
	}
	replays := openReplayStore(filepath.Join(dir, "replays"))
	for k := range 14 {
		at := now.Add(-time.Duration(k*k*37+k*9+4) * time.Minute).Truncate(time.Second)
		method := []int{61, 61, 62, 61, 63, 68, 61}[k%7]
		size := []int{8, 4, 8, 2, 8, 8, 6}[k%7]
		who := rng.Perm(len(acc) - 1)
		for i := range who {
			who[i]++
		}
		pl := []vsPlayer{}
		for i, j := range append([]int{0}, who[:size-1]...) {
			p := outfits[j]
			p.Kills, p.Assists, p.Deaths, p.Special, p.Inked = uint32(rng.Intn(14)), uint32(rng.Intn(5)), uint32(rng.Intn(10)), uint32(rng.Intn(5)), uint32(300+rng.Intn(1300))
			if i == size/2 && size == 8 { // (somebody who is not on this server)
				p.Account, p.Name = 99, "Visiteur"
			}
			pl = append(pl, p)
		}
		v := &VSResult{Method: method, Win: k%3 != 1, Start: at, Stage: int64(rng.Intn(20)), Me: pl[0], Team: pl[1 : size/2], Opponents: pl[size/2:]}
		hi, lo := uint32(430+rng.Intn(150)), uint32(250+rng.Intn(150))
		if method == 62 || method == 63 {
			hi, lo = 100, uint32(rng.Intn(90))
		}
		v.MyScore, v.TheirScore = hi, lo
		if !v.Win {
			v.MyScore, v.TheirScore = lo, hi
		}
		stage, code := int64(-1), ""
		if k < 8 { // a replay goes with it
			for c, id := range names.Codes {
				if mapOf[c] != "" && (id+int64(k))%5 == 0 && (stage < 0 || id < stage) {
					stage, code = id, c
				}
			}
		}
		if code != "" {
			v.Stage = stage
			demoReplay(t, dir, replays, store, acc[0], v, code, mapOf[code], rng)
		}
		results(0, at.Add(3*time.Minute), method, encodeVS(v))
		if size > 2 { // (another player's upload of the same battle)
			o := *v
			o.Me, o.Team = v.Team[0], append([]vsPlayer{v.Me}, v.Team[1:]...)
			for i := range acc {
				if nsa(i) == o.Me.Account {
					results(i, at.Add(3*time.Minute+time.Second), method, encodeVS(&o))
				}
			}
		}
	}
	for k := range 6 {
		at := now.Add(-time.Duration(k*k*150+k*21+70) * time.Minute).Truncate(time.Second)
		c := &CoopResult{Job: uint32(20 - k), ShiftStart: at.Add(-5 * time.Hour), ShiftEnd: at.Add(20 * time.Hour), PlayedAt: at, Grade: 4, GradePoints: uint32(60 + 20*k), GradeChange: []int32{20, -10, 20, 0, 20, -20}[k],
			Score: uint32(40 + k*13), PayGrade: 220, Stage: 5000 + int64(k%5), Waves: make([][]uint32, []int{3, 1, 3, 2, 3, 3}[k])}
		eggs := func(i int) coopPlayer {
			p := coopPlayer{ID: nsa(i), Name: acc[i].Name, GoldenEggs: uint32(8 + rng.Intn(25)), PowerEggs: uint32(400 + rng.Intn(900)), Special: []uint32{2, 7, 8, 9}[rng.Intn(4)], Kills: map[int]uint32{}, SpecialUses: []uint32{1, 0, 1}}
			for range c.Waves {
				p.Weapons = append(p.Weapons, pick(weapons))
			}
			for _, b := range coopBosses {
				if n := rng.Intn(6); n > 1 {
					p.Kills[b] = uint32(n)
				}
			}
			return p
		}
		c.Me = eggs(0)
		for _, i := range []int{1, 3, 4}[:3-k%2] {
			c.Team = append(c.Team, eggs(i))
		}
		results(0, at, 69, encodeCoop(c))
	}

	// drawings
	ds := openDataStore(filepath.Join(dir, "datastore"))
	for k := range 11 {
		bits := make([]byte, 320*120/8)
		dot := func(x, y, r float64) {
			for j := int(y - r); j <= int(y+r); j++ {
				for i := int(x - r); i <= int(x+r); i++ {
					if i >= 0 && j >= 0 && i < 320 && j < 120 && math.Hypot(float64(i)-x, float64(j)-y) <= r {
						bits[j*40+i/8] |= 1 << (i % 8)
					}
				}
			}
		}
		for s := range 2 + k%3 {
			px, py, a, b := 40+rng.Float64()*240, 30+rng.Float64()*60, 1+rng.Float64()*3, 1+rng.Float64()*3
			for u := 0.0; u < 6.28; u += .004 {
				dot(px+55*math.Sin(a*u+float64(s)), py+30*math.Cos(b*u), 1+float64(k%3))
			}
		}
		var z bytes.Buffer
		zw := zlib.NewWriter(&z)
		zw.Write(bits)
		zw.Close()
		o := &dsObject{ID: uint64(k + 1), Owner: acc[k%len(acc)].PID, Size: uint32(z.Len()), Created: now.Add(-time.Duration(k*k*3+1) * time.Hour), Uploaded: true, Completed: true}
		ds.save(o)
		check(os.WriteFile(filepath.Join(ds.dir, fmt.Sprintf("%d.bin", o.ID)), z.Bytes(), 0o600))
		check(os.WriteFile(filepath.Join(ds.dir, fmt.Sprintf("%d.post", o.ID)), append([]byte{0, 4, 0, 0, 0, 1, 2, 3, 4}, 5, 0, 'h', 't', 't', 'p', 0), 0o600))
	}
	league := openLeagueStore(filepath.Join(dir, "league.json"))
	teams := map[string]*leagueTeam{}
	for k := range 5 {
		tm := &leagueTeam{TagID: uint64(900 + k), Point: uint32(2150 - 87*k), Updated: now.Add(-time.Duration(k) * time.Hour), Matches: 7}
		for m := range []int{4, 2, 4, 2, 4}[k] {
			tm.Members = append(tm.Members, leagueMember{acc[(k+m*3)%len(acc)].PID, int32(pick(weapons))})
		}
		teams[fmt.Sprint(tm.TagID)] = tm
	}
	league.Leagues[now.Format("06010215")+"T"] = teams
	league.saveLocked()
	news := []map[string]any{{"id": 2, "at": now.Add(-5 * time.Hour), "title": "Mise à jour Inksplash2", "text": "✨ Nouveautés\n• Mode clavier et souris\n• Déplacer l'installation"}, {"id": 1, "at": now.AddDate(0, 0, -3), "title": "Splatfest", "text": "Le Splatfest commence ce soir."}}
	b, _ := json.Marshal(news)
	check(os.WriteFile(filepath.Join(dir, "news.json"), b, 0o600))
	if len(maps) > 0 {
		os.Symlink(os.Getenv("INKSPLASH_DEMO_MAPS"), filepath.Join(dir, "stage-maps"))
	}
	t.Logf("%d players, %d replays", len(acc), len(replays.all))
}

// demoReplay: every player runs between its base and the middle; the ink follows them
func demoReplay(t *testing.T, dir string, s *replayStore, store *Store, owner *Account, v *VSResult, code, mapFile string, rng *rand.Rand) {
	t.Helper()
	f := &replayFile{Version: 1, App: 5, StageID: int32(v.Stage), Rule: map[int]int{61: 0, 68: 0, 62: 1, 63: 2}[v.Method], Recorder: v.Me.Account, Frames: 60 * 190, Stage: "Fld_" + code + "_Vss", Session: uint32(v.Start.Unix()), Start: 1}
	u := &replayUpload{ID: s.next, Owner: owner.PID, Token: "demo", Received: v.Start.Add(4 * time.Minute), Start: v.Start, Session: f.Session, Mode: 1, Rule: f.Rule, StageID: v.Stage, Stage: f.Stage, Uploaded: true}
	ground := demoGround(t, mapFile)
	area := [4]float64{-1000, -1000, 1000, 1000}
	fmt.Sscanf(strings.TrimSuffix(filepath.Base(mapFile)[strings.Index(filepath.Base(mapFile), "@")+1:], ".png"), "%g,%g,%g,%g", &area[0], &area[1], &area[2], &area[3])
	onGround := func(x, z float64) bool {
		b := ground.Bounds()
		px, py := (x-area[0])/(area[2]-area[0])*float64(b.Dx()), (z-area[1])/(area[3]-area[1])*float64(b.Dy())
		if px < 0 || py < 0 || int(px) >= b.Dx() || int(py) >= b.Dy() {
			return false
		}
		_, _, _, a := ground.At(b.Min.X+int(px), b.Min.Y+int(py)).RGBA()
		return a > 0x8000
	}
	all := append(append([]vsPlayer{v.Me}, v.Team...), v.Opponents...)
	const side = 400
	cells := make([]byte, side*side)
	var pictures [][]byte
	var prev []byte
	type run struct{ x, z, dx, dz float64 }
	pos := make([]run, len(all))
	for i, p := range all {
		team := 0
		if i > len(v.Team) {
			team = 1
		}
		tr := replayTrack{Team: team, Account: p.Account, Slot: i, Weapon: p.Weapon, Gear: [3]uint32{p.Gear[0].ID, p.Gear[1].ID, p.Gear[2].ID}}
		f.Players = append(f.Players, tr)
		u.Slots = append(u.Slots, replaySlot{Account: p.Account, Name: p.Name, Saved: true})
		z := area[3] * .8 * float64(1-2*team)
		pos[i] = run{float64(i%4-2) * 30, z, 0, 0}
		if area[2] > area[3] {
			pos[i] = run{area[2] * .8 * float64(1-2*team), float64(i%4-2) * 30, 0, 0}
		}
		for k := 0; k < 40 && !onGround(pos[i].x, pos[i].z); k++ { // (the start: the first ground on the way to the middle)
			pos[i].x, pos[i].z = pos[i].x*.95, pos[i].z*.95
		}
	}
	for fr := 0; fr < f.Frames; fr += 30 {
		for i := range all {
			r, tr := &pos[i], &f.Players[i]
			for range 6 {
				if r.dx == 0 && r.dz == 0 || rng.Float64() < .08 {
					a := rng.Float64() * 2 * math.Pi
					to := math.Atan2(-r.z, -r.x)
					if rng.Float64() < .45 {
						a = to + rng.Float64() - .5
					}
					r.dx, r.dz = 45*math.Cos(a), 45*math.Sin(a)
				}
				if onGround(r.x+r.dx, r.z+r.dz) || fr == 0 {
					break
				}
				r.dx, r.dz = 0, 0
			}
			if fr > 60 {
				r.x, r.z = r.x+r.dx, r.z+r.dz
			}
			tr.Pos = append(tr.Pos, replayKey{F: fr, X: r.x, Y: 10, Z: r.z})
			cx, cz := int((r.x+1000)/2000*side), int((r.z+1000)/2000*side)
			for y := -7; y <= 7; y++ {
				for x := -7; x <= 7; x++ {
					if a, b := cx+x, cz+y; x*x+y*y < 30+rng.Intn(24) && a >= 0 && b >= 0 && a < side && b < side && onGround(float64(a)/side*2000-1000, float64(b)/side*2000-1000) {
						cells[b*side+a] = byte(1 + tr.Team)
					}
				}
			}
			if fr%240 == 0 {
				tr.Special = append(tr.Special, replayVal{F: fr, V: float64(fr/240%9) / 8})
				tr.Painted = append(tr.Painted, replayVal{F: fr, V: float64(fr / 60 * 5 / 10 * 10)})
				tr.Ink = append(tr.Ink, replayVal{F: fr, V: float64((fr/240+i)%5) / 4})
			}
		}
		if fr%60 == 0 {
			var r []byte
			for k := 0; k < len(cells); {
				same := prev != nil && prev[k] == cells[k]
				n := k
				for n < len(cells) && (same && prev[n] == cells[n] || !same && cells[n] == cells[k] && !(prev != nil && prev[n] == cells[n])) {
					n++
				}
				what := uint64(cells[k])
				if same {
					what = 3
				}
				r = binary.AppendUvarint(r, uint64(n-k)<<2|what)
				k = n
			}
			p := binary.LittleEndian.AppendUint16(nil, uint16(fr))
			p = binary.LittleEndian.AppendUint32(p, uint32(len(r)))
			pictures = append(pictures, append(p, r...))
			prev = append([]byte(nil), cells...)
		}
	}
	at := func(slot, fr int) replayKey { return f.Players[slot].Pos[min(fr/30, len(f.Players[slot].Pos)-1)] }
	for fr := 400; fr < f.Frames-300; fr += 200 + rng.Intn(700) {
		a := rng.Intn(len(all))
		b := rng.Intn(len(all))
		if f.Players[a].Team == f.Players[b].Team {
			f.Events = append(f.Events, replayEvent{F: fr, Type: []string{"water", "out", "special"}[rng.Intn(3)], Slot: a, Other: -1, At: at(a, fr)})
			continue
		}
		f.Events = append(f.Events, replayEvent{F: fr, Type: "hit", Slot: a, Other: b, Cause: 3<<24 | all[a].Weapon, Value: 480, At: at(b, fr)}, replayEvent{F: fr + 20, Type: "death", Slot: b, Other: a, Cause: 3<<24 | all[a].Weapon, At: at(b, fr+20)})
	}
	bin := madeReplay(f)
	if _, err := decodeReplay(bin); err != nil {
		t.Fatal(err)
	}
	ink := binary.LittleEndian.AppendUint16([]byte("INK1"), side)
	ink = binary.LittleEndian.AppendUint16(ink, uint16(len(pictures)))
	for _, p := range pictures {
		ink = append(ink, p...)
	}
	n, err := checkInk(ink)
	if err != nil {
		t.Fatal(err)
	}
	u.Ink, u.Size = n, uint32(len(bin))
	s.next++
	s.all[u.ID] = u
	s.save(u)
	os.WriteFile(s.path(u.ID, "bin"), bin, 0o600)
	os.WriteFile(s.path(u.ID, "ink"), ink, 0o600)
}

func demoGround(t *testing.T, file string) image.Image {
	t.Helper()
	r, err := os.Open(file)
	if err != nil {
		t.Fatal(err)
	}
	defer r.Close()
	img, _, err := image.Decode(r)
	if err != nil {
		t.Fatal(err)
	}
	return img
}
