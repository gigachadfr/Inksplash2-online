package main

// Edited saves. A save.dat is only as honest as the tool that wrote it, so the server keeps, per account, the fingerprints of the
// saves the game itself wrote and a few facts of the last one it read (weapons owned, gear, ranks, money...).
//
//	POST /api/save/guard   (the game's token; hle_saveguard.cpp)
//	  "check <sha256>\n"           at the start of the game: "ok\n" (a known one), "ok send\n" (known, the facts are old: send the file
//	                               when there is time) or "send\n" (never seen: send the file, the game waits for it)
//	  "file <sha256>\n" + save.dat "ok\n", or "fixed <what>\n" + the save.dat to play with
//	  "seal <sha256> <sha256>\n"   the game wrote the first one after it had started from / written the second one
//
// A save nobody knows is not a wrong one: played offline, from a backup, on an old version, after a power cut. It is compared with
// the facts, with wide limits, and only what cannot have been earned since goes back to what it was; the rest of the save stays.
// Saves the launcher sends (saves.go) pass the same test. Nothing but fingerprints and facts is kept here.
//
// The keys of the save format are not in this repository: <data>/savekey.bin (256 bytes: the game's table of 64 words). Without
// that file nothing is ever compared or changed.

import (
	"bytes"
	"crypto/aes"
	"crypto/cipher"
	"crypto/sha256"
	"encoding/binary"
	"encoding/hex"
	"encoding/json"
	"errors"
	"flag"
	"fmt"
	"hash/crc32"
	"io"
	"log"
	"math/bits"
	mrand "math/rand/v2"
	"net/http"
	"os"
	"path/filepath"
	"slices"
	"strconv"
	"strings"
	"sync"
	"time"
)

// ---------------------------------------------------------------- the file: 16 bytes, the body, 48 bytes (iv, seed, mac)

const saveBody = saveDatSize - 0x40

type saveKeys [64]uint32
type seadRand [4]uint32

func seadSeed(s uint32) *seadRand {
	r := &seadRand{}
	for i := range r {
		s = 0x6C078965*(s^(s>>30)) + uint32(i) + 1
		r[i] = s
	}
	return r
}

func (r *seadRand) u32() uint32 {
	a := r[0] ^ r[0]<<11
	b := r[3]
	c := a ^ a>>8 ^ b ^ b>>19
	r[0], r[1], r[2], r[3] = r[1], r[2], r[3], c
	return c
}

func (r *seadRand) below(n uint32) uint32 { return uint32(uint64(n) * uint64(r.u32()) >> 32) }

func (r *seadRand) key(t *saveKeys) []byte {
	k := make([]byte, 16)
	for i := 0; i < 4; i++ {
		v := uint32(0)
		for j := 0; j < 4; j++ {
			a := r.u32() >> 26
			v = v<<8 | t[a]>>(r.u32()>>27&0x18)&0xff
		}
		binary.LittleEndian.PutUint32(k[4*i:], v)
	}
	return k
}

func cbc(key, iv, dst, src []byte, enc bool) {
	c, _ := aes.NewCipher(key)
	if enc {
		cipher.NewCBCEncrypter(c, iv).CryptBlocks(dst, src)
	} else {
		cipher.NewCBCDecrypter(c, iv).CryptBlocks(dst, src)
	}
}

// saveShuffle: the body cut in pieces, each with its own key, in another order
func saveShuffle(t *saveKeys, d []byte, seed uint32, enc bool) []byte {
	r := seadSeed(seed)
	total := uint32(len(d))
	lo, hi := total/16, total/16*2
	type piece struct{ size, at uint32 }
	var p []piece
	at := uint32(0)
	for total-at > lo {
		hi = min(hi, total-at)
		n := (r.below(hi&^15-lo&^15+1) + lo&^15) &^ 15
		p = append(p, piece{n, at})
		at += n
	}
	if total > at {
		p = append(p, piece{total - at, at})
	}
	for n := len(p); n > 1; n-- {
		f := r.below(uint32(n))
		p[f], p[n-1] = p[n-1], p[f]
	}
	out := make([]byte, total)
	at = 0
	for _, x := range p {
		k := seadSeed(x.size)
		iv := make([]byte, 16)
		for i := 0; i < 16; i += 8 { // (64-bit numbers, the high half first)
			h := k.u32()
			binary.LittleEndian.PutUint32(iv[i+4:], h)
			binary.LittleEndian.PutUint32(iv[i:], k.u32())
		}
		plain, shut := x.at, at
		if enc {
			cbc(k.key(t), iv, out[shut:shut+x.size], d[plain:plain+x.size], true)
		} else {
			cbc(k.key(t), iv, out[plain:plain+x.size], d[shut:shut+x.size], false)
		}
		at += x.size
	}
	return out
}

func cmac(key, d []byte) []byte {
	c, _ := aes.NewCipher(key)
	dbl := func(b []byte) []byte {
		o := make([]byte, 16)
		for i := range o {
			o[i] = b[i] << 1
			if i < 15 {
				o[i] |= b[i+1] >> 7
			}
		}
		if b[0]&0x80 != 0 {
			o[15] ^= 0x87
		}
		return o
	}
	l := make([]byte, 16)
	c.Encrypt(l, l)
	k := dbl(l) // (whole blocks only: the body always is)
	x := make([]byte, 16)
	for i := 0; i < len(d); i += 16 {
		for j := range x {
			x[j] ^= d[i+j]
			if i+16 >= len(d) {
				x[j] ^= k[j]
			}
		}
		c.Encrypt(x, x)
	}
	return x
}

func footSeed(f []byte) *seadRand {
	r := &seadRand{}
	for i := range r {
		r[i] = binary.LittleEndian.Uint32(f[len(f)-32+4*i:])
	}
	return r
}

func (t *saveKeys) open(f []byte) ([]byte, error) {
	if len(f) != saveDatSize || binary.LittleEndian.Uint32(f) != 8 {
		return nil, errors.New("not a save of this version")
	}
	crc := binary.LittleEndian.Uint32(f[8:])
	s, r := bits.Reverse32(crc), footSeed(f)
	d := saveShuffle(t, f[16:16+saveBody], s, false)
	cbc(r.key(t), f[len(f)-48:len(f)-32], d, d, false)
	d = saveShuffle(t, d, ^s, false)
	if !bytes.Equal(cmac(r.key(t), d), f[len(f)-16:]) || crc32.ChecksumIEEE(d) != crc {
		return nil, errors.New("damaged")
	}
	return d, nil
}

func (t *saveKeys) shut(d, like []byte) []byte { // like: the file it came from (its header, iv and seed)
	f := slices.Clone(like)
	crc := crc32.ChecksumIEEE(d)
	binary.LittleEndian.PutUint32(f[8:], crc)
	s, r := bits.Reverse32(crc), footSeed(f)
	e := saveShuffle(t, d, ^s, true)
	cbc(r.key(t), f[len(f)-48:len(f)-32], e, e, true)
	copy(f[16:], saveShuffle(t, e, s, true))
	copy(f[len(f)-16:], cmac(r.key(t), d))
	return f
}

// ---------------------------------------------------------------- what is in it (offsets in the body)

const (
	svWeapon, svWeaponN, svWeaponSize = 0x28, 256, 0x130 // {id, sub, special, turf inked, ...}; the first one is the Splattershot Jr.
	svHeld                            = 0x14             // a copy of the first four words of the weapon in hand
	svWorn                            = 0x13028          // shoes, clothes, head
	svGear, svGearN, svGearSize       = 0x13038, 512, 0x30
	svMoney, svSnails                 = 0x25778, 0x2577c
	svLevel                           = 0x2b210 // level, experience, star
	svRank, svPower                   = 0x2b228, 0x2b280
	svShop, svShopMax                 = 0x40bc0, 256 // {id, flags, 0}
	svFirst                           = 10           // Splattershot Jr.
	svNone                            = 0xffffffff
	rankS0, rankX                     = 10, 20
	gearSkills                        = 14
)

type saveBytes []byte

func (b saveBytes) u(o int) uint32 { return binary.LittleEndian.Uint32(b[o:]) }
func (b saveBytes) set(o int, v ...uint32) {
	for i, x := range v {
		binary.LittleEndian.PutUint32(b[o+4*i:], x)
	}
}

type saveFacts struct {
	Weapons []uint32 `json:"weapons"`
	Triples []uint32 `json:"triples"` // gear with the same bonus three times, all shown: kind << 24 | id
	Gear    int      `json:"gear"`
	Ranks   [4]int32 `json:"ranks"` // -1: never played
	Money   uint32   `json:"money"`
	Snails  uint32   `json:"snails"`
	Level   uint32   `json:"level"`
}

func (b saveBytes) weapons() (ids []uint32) {
	for i := 0; i < svWeaponN; i++ {
		if id := b.u(svWeapon + i*svWeaponSize); id != svNone {
			ids = append(ids, id)
		}
	}
	return
}

func (b saveBytes) shopIDs() (ids []uint32) {
	for i := 0; i < svShopMax; i++ {
		if b.u(svShop+12*i) == svNone || b.u(svShop+12*i+4)&1 == 0 {
			break
		}
		ids = append(ids, b.u(svShop+12*i))
	}
	return
}

func (b saveBytes) triple(o int) bool {
	s := b.u(o + 16)
	return b.u(o) != svNone && b.u(o+4) >= 4 && s < gearSkills && s == b.u(o+20) && s == b.u(o+24)
}

func (b saveBytes) eachGear(f func(kind, o int, name uint32)) {
	for k := 0; k < 3; k++ {
		for i := 0; i < svGearN; i++ {
			if o := svGear + (k*svGearN+i)*svGearSize; b.u(o) != svNone {
				f(k, o, uint32(k)<<24|b.u(o)&0xffffff)
			}
		}
	}
}

func (b saveBytes) facts() saveFacts {
	f := saveFacts{Weapons: b.weapons(), Money: b.u(svMoney), Snails: b.u(svSnails), Level: b.u(svLevel)}
	b.eachGear(func(_, o int, name uint32) {
		f.Gear++
		if b.triple(o) {
			f.Triples = append(f.Triples, name)
		}
	})
	for i := range f.Ranks {
		f.Ranks[i] = int32(b.u(svRank + 12*i))
	}
	return f
}

// everyWeapon: all there is, which takes a very long time; an edited save
func (b saveBytes) everyWeapon() bool {
	own, shop := b.weapons(), b.shopIDs()
	return len(shop) >= 100 && !slices.ContainsFunc(shop, func(id uint32) bool { return !slices.Contains(own, id) })
}

func newOnes(now, before []uint32) (n []uint32) {
	for _, x := range now {
		if !slices.Contains(before, x) {
			n = append(n, x)
		}
	}
	return
}

func (b saveBytes) dropWeapons(drop func(id uint32) bool) (n int) {
	kept := []byte{}
	for i := 0; i < svWeaponN; i++ {
		e := b[svWeapon+i*svWeaponSize:][:svWeaponSize]
		id := binary.LittleEndian.Uint32(e)
		if id == svNone {
			continue
		}
		if id != svFirst && drop(id) {
			n++
			for j := range b.shopIDs() { // (as one never had; the shop finds what the level allows by itself)
				if b.u(svShop+12*j) == id {
					b.set(svShop+12*j+4, 1)
				}
			}
			if b.u(svHeld) == id {
				copy(b[svHeld:], b[svWeapon:svWeapon+16])
			}
			continue
		}
		kept = append(kept, e...)
	}
	copy(b[svWeapon:], kept)
	for i := len(kept) / svWeaponSize; i < svWeaponN; i++ {
		clear(b[svWeapon+i*svWeaponSize:][:svWeaponSize])
		b.set(svWeapon+i*svWeaponSize, svNone, svNone, svNone)
	}
	return
}

func (b saveBytes) clearTriples(which func(name uint32) bool) (n int) {
	b.eachGear(func(_, o int, name uint32) {
		if !b.triple(o) || !which(name) {
			return
		}
		s := [3]uint32{mrand.Uint32N(gearSkills), mrand.Uint32N(gearSkills), mrand.Uint32N(gearSkills)}
		if s[0] == s[1] && s[1] == s[2] {
			s[2] = (s[2] + 1) % gearSkills
		}
		b.set(o+4, 1) // (nothing shown yet; the slots and the main bonus stay)
		b.set(o+16, s[0], s[1], s[2], 0)
		n++
	})
	return
}

func (b saveBytes) setRank(mode int, r int32) {
	b.set(svRank+12*mode, uint32(r), 0, 0)
	if r < rankX {
		b.set(svPower+16*mode, 0x44c80000, 0x437a0000, 0x3d75c28f, 0) // 1600, 250, 0.06, not played
	}
}

// Wide limits: what a player could have earned, and then some, between two saves the server has read
const (
	mostWeapons, mostTriples, mostRanks = 12, 2, 8
	mostMoney, mostSnails, mostLevels   = 3_000_000, 60, 15
)

// repair looks at a save and puts back what cannot have been earned since `was` (nil: this account's first one, then only what is
// beyond doubt). It returns what it did, nothing for a normal save.
func (b saveBytes) repair(was *saveFacts) (did []string) {
	f := b.facts()
	say := func(s string, a ...any) { did = append(did, fmt.Sprintf(s, a...)) }
	if was == nil {
		every := b.everyWeapon()
		if every {
			say("weapons %d", b.dropWeapons(func(uint32) bool { return true }))
			b.set(svWeapon+12, 0) // (and the ink the first one is said to have spread)
			b.set(svHeld+12, 0)
		}
		if len(f.Triples) > mostTriples {
			say("gear %d", b.clearTriples(func(uint32) bool { return true }))
		}
		if len(did) > 0 {
			for i, r := range f.Ranks {
				if r >= rankX {
					b.setRank(i, -1)
					say("rank %d", i)
				}
			}
		}
		return
	}
	if n := newOnes(f.Weapons, was.Weapons); len(n) > mostWeapons {
		say("weapons %d", b.dropWeapons(func(id uint32) bool { return slices.Contains(n, id) }))
	}
	if n := newOnes(f.Triples, was.Triples); len(n) > mostTriples {
		say("gear %d", b.clearTriples(func(x uint32) bool { return slices.Contains(n, x) }))
	}
	for i, r := range f.Ranks {
		if old := was.Ranks[i]; r > old+mostRanks || (r >= rankX && old < rankS0) {
			b.setRank(i, old)
			say("rank %d", i)
		}
	}
	if f.Money > was.Money+mostMoney {
		b.set(svMoney, was.Money)
		say("money")
	}
	if f.Snails > was.Snails+mostSnails {
		b.set(svSnails, was.Snails)
		say("snails")
	}
	if f.Level > was.Level+mostLevels {
		b.set(svLevel, was.Level, 0, 0)
		say("level")
	}
	return
}

// with: both, whichever is more (two devices may be at different points)
func (f saveFacts) with(o *saveFacts) saveFacts {
	if o == nil {
		return f
	}
	f.Weapons = append(slices.Clone(f.Weapons), newOnes(o.Weapons, f.Weapons)...)
	f.Triples = append(slices.Clone(f.Triples), newOnes(o.Triples, f.Triples)...)
	f.Gear = max(f.Gear, o.Gear)
	for i := range f.Ranks {
		f.Ranks[i] = max(f.Ranks[i], o.Ranks[i])
	}
	f.Money, f.Snails, f.Level = max(f.Money, o.Money), max(f.Snails, o.Snails), max(f.Level, o.Level)
	return f
}

// ---------------------------------------------------------------- what is known of each account: <data>/saveguard/<pid>.json

const guardKnown = 400

type guardAccount struct {
	Known []string   `json:"known"` // fingerprints, oldest first
	Facts *saveFacts `json:"facts,omitempty"`
	Of    string     `json:"of"` // the save the facts come from
	At    time.Time  `json:"at"`
	Fixed []string   `json:"fixed,omitempty"` // when, what
}

func (g *guardAccount) knows(sha string) bool { return slices.Contains(g.Known, sha) }
func (g *guardAccount) add(sha string) {
	if i := slices.Index(g.Known, sha); i >= 0 {
		g.Known = slices.Delete(g.Known, i, i+1)
	}
	g.Known = append(g.Known, sha)
	g.Known = g.Known[max(0, len(g.Known)-guardKnown):]
}

type saveGuard struct {
	dir  string
	keys *saveKeys // null: off
	mu   sync.Mutex
	day  string
	n    map[uint64]int
}

func openGuard(data string) *saveGuard {
	g := &saveGuard{dir: filepath.Join(data, "saveguard"), n: map[uint64]int{}}
	b, err := os.ReadFile(filepath.Join(data, "savekey.bin"))
	if err != nil || len(b) != 256 {
		log.Print("[guard] no savekey.bin: saves are not compared")
		return g
	}
	g.keys = &saveKeys{}
	for i := range g.keys {
		g.keys[i] = binary.LittleEndian.Uint32(b[4*i:])
	}
	return g
}

func (g *saveGuard) path(pid uint64) string {
	return filepath.Join(g.dir, strconv.FormatUint(pid, 10)+".json")
}

func (g *saveGuard) load(pid uint64) *guardAccount {
	a := &guardAccount{}
	if b, err := os.ReadFile(g.path(pid)); err == nil {
		if json.Unmarshal(b, a) != nil {
			return &guardAccount{}
		}
	}
	return a
}

func (g *saveGuard) store(pid uint64, a *guardAccount) {
	b, _ := json.Marshal(a)
	err := os.MkdirAll(g.dir, 0o700)
	if err == nil {
		err = writeSynced(g.path(pid), b)
	}
	if err != nil {
		log.Printf("[guard] pid %d: %v", pid, err)
	}
}

func shaOf(b []byte) string { s := sha256.Sum256(b); return hex.EncodeToString(s[:]) }

// look: a save.dat of this account. fixed: the one to play with instead (nil: this one is fine), did: what was put back.
func (g *saveGuard) look(pid uint64, file []byte) (fixed []byte, did []string) {
	if g == nil || g.keys == nil {
		return nil, nil
	}
	d, err := g.keys.open(file)
	if err != nil { // (the game does not take it either)
		log.Printf("[guard] pid %d: a save that does not open: %v", pid, err)
		return nil, nil
	}
	sha, b := shaOf(file), saveBytes(d)
	g.mu.Lock()
	defer g.mu.Unlock()
	a := g.load(pid)
	if !a.knows(sha) {
		if did = b.repair(a.Facts); len(did) > 0 {
			fixed = g.keys.shut(b, file)
			sha = shaOf(fixed)
			a.Fixed = append(a.Fixed, time.Now().UTC().Format(time.RFC3339)+" "+strings.Join(did, ", "))
			a.Fixed = a.Fixed[max(0, len(a.Fixed)-50):]
			log.Printf("[guard] pid %d: an edited save, put back: %s", pid, strings.Join(did, ", "))
		}
	}
	f := b.facts().with(a.Facts)
	a.Facts, a.Of, a.At = &f, sha, time.Now().UTC().Truncate(time.Second)
	a.add(sha)
	g.store(pid, a)
	return
}

func isSHA(s string) bool {
	b, err := hex.DecodeString(s)
	return err == nil && len(b) == 32 && s == strings.ToLower(s)
}

func (w *Web) guardPost(rw http.ResponseWriter, r *http.Request) {
	me := w.gameAccount(rw, r)
	if me == nil {
		return
	}
	g := w.guard
	b, err := io.ReadAll(io.LimitReader(r.Body, saveDatSize+300))
	line, rest, ok := bytes.Cut(b, []byte("\n"))
	f := strings.Fields(string(line[:min(len(line), 200)]))
	if err != nil || !ok || len(f) < 2 || !isSHA(f[1]) {
		http.Error(rw, "bad request", 400)
		return
	}
	g.mu.Lock()
	if d := time.Now().UTC().Format("2006-01-02"); g.day != d {
		g.day, g.n = d, map[uint64]int{}
	}
	g.n[me.PID]++
	many := g.n[me.PID] > 5000
	g.mu.Unlock()
	if many {
		http.Error(rw, "too many", 429)
		return
	}
	answer := func(s string, file []byte) {
		out := append([]byte(s+"\n"), file...)
		rw.Header().Set("Content-Type", "application/octet-stream")
		rw.Header().Set("Content-Length", strconv.Itoa(len(out)))
		rw.Write(out)
	}
	switch {
	case g.keys == nil:
		answer("ok", nil)
	case f[0] == "check":
		g.mu.Lock()
		a := g.load(me.PID)
		g.mu.Unlock()
		switch {
		case !a.knows(f[1]):
			answer("send", nil)
		case a.Of != f[1] && time.Since(a.At) > 24*time.Hour:
			answer("ok send", nil)
		default:
			answer("ok", nil)
		}
	case f[0] == "file" && len(rest) == saveDatSize && shaOf(rest) == f[1]:
		if fixed, did := g.look(me.PID, rest); fixed != nil {
			answer("fixed "+strings.Join(did, ", "), fixed)
			return
		}
		answer("ok", nil)
	case f[0] == "seal" && len(f) == 3 && isSHA(f[2]):
		g.mu.Lock()
		defer g.mu.Unlock()
		a := g.load(me.PID)
		if !a.knows(f[2]) {
			answer("unknown", nil)
			return
		}
		a.add(f[1])
		g.store(me.PID, a)
		answer("ok", nil)
	default:
		http.Error(rw, "bad request", 400)
	}
}

// ---------------------------------------------------------------- the saves the launcher sends (saves.go)

// packedSave: the save.dat in a launcher's file (checkSave has passed), and the file with another one in its place
func packedSave(b []byte) (dat []byte, with func(dat []byte) []byte) {
	for p := 8; p+2 <= len(b); {
		n := int(binary.LittleEndian.Uint16(b[p:]))
		if n == 0 || p+2+n+8 > len(b) {
			return nil, nil
		}
		name, h := string(b[p+2:p+2+n]), p+2+n
		size, stored := int(binary.LittleEndian.Uint32(b[h:])), int(binary.LittleEndian.Uint32(b[h+4:]))
		end := h + 8 + stored
		if stored < 0 || end > len(b) {
			return nil, nil
		}
		if filepath.Base(name) == "save.dat" && size == saveDatSize {
			d, err := unpacked(b[h+8:end], size)
			if err != nil {
				return nil, nil
			}
			return d, func(dat []byte) []byte {
				o := slices.Clone(b[:h])
				o = binary.LittleEndian.AppendUint32(o, uint32(len(dat)))
				o = binary.LittleEndian.AppendUint32(o, uint32(len(dat)))
				return append(append(o, dat...), b[end:]...)
			}
		}
		p = end
	}
	return nil, nil
}

// guardVersion: a version that just came in. An edited one gets a put-right successor, which the launcher then brings back like a
// save from another device, and leaves the list (kept apart, in case it was a mistake).
func (w *Web) guardVersion(pid uint64, v saveVersion, b []byte) {
	if w.guard == nil || w.guard.keys == nil {
		return
	}
	dat, with := packedSave(b)
	if dat == nil {
		return
	}
	fixed, _ := w.guard.look(pid, dat)
	if fixed == nil {
		return
	}
	n, err := w.saves.put(pid, v.Rev, with(fixed), "Inksplash2", time.Now())
	if err != nil {
		log.Printf("[guard] pid %d: %v", pid, err)
		return
	}
	w.saves.putAside(pid, v.Rev)
	log.Printf("[guard] pid %d: version %d put right as version %d", pid, v.Rev, n.Rev)
}

// putAside: out of the versions a player can take, into <data>/saves-edited/
func (s *saveStore) putAside(pid uint64, revs ...int64) error {
	s.mu.Lock()
	defer s.mu.Unlock()
	v := s.versionsLocked(pid)
	keep := slices.DeleteFunc(slices.Clone(v), func(x saveVersion) bool { return slices.Contains(revs, x.Rev) })
	if len(keep) == len(v) {
		return nil
	}
	dir := filepath.Join(filepath.Dir(s.dir), "saves-edited", strconv.FormatUint(pid, 10))
	if err := os.MkdirAll(dir, 0o700); err != nil {
		return err
	}
	b, _ := json.MarshalIndent(keep, "", " ")
	if err := writeSynced(s.path(pid, "index.json"), b); err != nil {
		return err
	}
	for _, r := range revs {
		n := fmt.Sprintf("%d.sav", r)
		if err := os.Rename(s.path(pid, n), filepath.Join(dir, n)); err != nil && !os.IsNotExist(err) {
			return err
		}
	}
	return nil
}

// ---------------------------------------------------------------- once, with the server stopped: the saves already there
//
//	inksplash2-server saveguard [-data DIR] [-apply]
//
// Each account's versions, oldest first: the normal ones become its facts and fingerprints, the edited ones (every weapon, or
// several pieces of gear with one bonus three times) are put aside, and when the newest is one of them its put-right successor is made.
func cmdSaveGuard(args []string) {
	fs := flag.NewFlagSet("saveguard", flag.ExitOnError)
	data := fs.String("data", "data", "data directory")
	apply := fs.Bool("apply", false, "write (without: only say what would be done)")
	fs.Parse(args)
	g, s := openGuard(*data), &saveStore{dir: filepath.Join(*data, "saves")}
	if g.keys == nil {
		os.Exit(1)
	}
	dirs, _ := os.ReadDir(s.dir)
	for _, e := range dirs {
		pid, err := strconv.ParseUint(e.Name(), 10, 64)
		if err != nil {
			continue
		}
		v := s.versions(pid)
		slices.Reverse(v)
		a := g.load(pid)
		a.Facts = nil
		var edited []int64
		var last func([]byte) []byte
		var fixed []byte
		var did []string
		for _, x := range v {
			b, err := os.ReadFile(s.path(pid, fmt.Sprintf("%d.sav", x.Rev)))
			if err != nil {
				log.Printf("pid %d: %v", pid, err)
				continue
			}
			dat, with := packedSave(b)
			if dat == nil {
				log.Printf("pid %d version %d: no save.dat", pid, x.Rev)
				continue
			}
			d, err := g.keys.open(dat)
			if err != nil {
				log.Printf("pid %d version %d: %v", pid, x.Rev, err)
				continue
			}
			fixed = nil
			sb := saveBytes(d)
			if did = sb.repair(nil); len(did) > 0 {
				edited, last, fixed = append(edited, x.Rev), with, g.keys.shut(d, dat)
				continue
			}
			f := sb.facts().with(a.Facts)
			a.Facts, a.Of, a.At = &f, shaOf(dat), x.At
			a.add(a.Of)
		}
		if fixed != nil {
			d, _ := g.keys.open(fixed)
			f := saveBytes(d).facts()
			a.Facts, a.Of, a.At = &f, shaOf(fixed), time.Now().UTC().Truncate(time.Second)
			a.add(a.Of)
			a.Fixed = append(a.Fixed, a.At.Format(time.RFC3339)+" "+strings.Join(did, ", "))
		}
		if a.Facts == nil {
			continue
		}
		fmt.Printf("pid %d: %d versions, edited: %v", pid, len(v), edited)
		if fixed != nil {
			fmt.Printf(", the newest one too: %s", strings.Join(did, ", "))
		}
		fmt.Printf("; now %d weapons, %d gear, %d triples, ranks %v, level %d, money %d\n", len(a.Facts.Weapons), a.Facts.Gear, len(a.Facts.Triples), a.Facts.Ranks, a.Facts.Level+1, a.Facts.Money)
		if !*apply {
			continue
		}
		if fixed != nil {
			n, err := s.put(pid, v[len(v)-1].Rev, last(fixed), "Inksplash2", time.Now())
			if err != nil {
				log.Fatalf("pid %d: %v", pid, err)
			}
			fmt.Printf("pid %d: version %d made\n", pid, n.Rev)
		}
		if err := s.putAside(pid, edited...); err != nil {
			log.Fatalf("pid %d: %v", pid, err)
		}
		g.store(pid, a)
	}
}
