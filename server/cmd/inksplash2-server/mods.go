package main

// The players' mods (sounds of the game replaced: baseline/inksplash2-runtime/runtime/modpack.h). A player sends one from the
// launcher; nobody else sees it before an administrator has listened to it (/admin/mods). What is sent is taken apart and written
// again from its checked pieces: nothing else of the file goes on. A new version waits the same way, the accepted one stays meanwhile.
//
//	<data>/mods/<id>/mod.json      modEntry
//	<data>/mods/<id>/<rev>.inkmod  the accepted version and the one that waits
//
//	GET    /api/app/mods                the accepted ones, mine; for an administrator, how many wait
//	GET    /api/app/mods/{id}/file      the accepted version (its author: ?wait=1, the one that waits)
//	GET    /api/app/mods/{id}/icon
//	PUT    /api/app/mods                a new one, or a new version of mine
//	DELETE /api/app/mods/{id}           mine goes away
//	POST   /api/app/mods/{id}/report    {"text":..}

import (
	"archive/zip"
	"bytes"
	"crypto/sha256"
	"encoding/binary"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"hash/crc32"
	"image"
	_ "image/jpeg"
	"image/png"
	"io"
	"log"
	"math"
	"net/http"
	"os"
	"path/filepath"
	"regexp"
	"sort"
	"strconv"
	"strings"
	"sync"
	"time"
	"unicode"
	"unicode/utf8"
)

const (
	modMaxBytes  = 30 << 20
	modMaxSounds = 400
	modMaxIcon   = 1 << 20
	modsPerDay   = 10       // sent by one player
	modsPerOwner = 30       // kept
	modsDisk     = 20 << 30 // all of them
)

type modSound struct {
	Name      string  `json:"name"`
	File      string  `json:"file,omitempty"`
	Gain      float64 `json:"gain"`
	LoopStart uint32  `json:"loop_start"`
	LoopEnd   uint32  `json:"loop_end"`
	Seconds   float64 `json:"seconds,omitempty"` // (the lists)
}
type modJSON struct {
	Format  int        `json:"format"`
	Kind    string     `json:"kind"`
	ID      string     `json:"id"`
	Name    string     `json:"name"`
	Author  string     `json:"author"`
	Version string     `json:"version"`
	About   string     `json:"description"`
	Sounds  []modSound `json:"sounds"`
}

var modID = regexp.MustCompile(`^[0-9a-f]{16}$`)
var modSoundName = regexp.MustCompile(`^[A-Za-z0-9_\-]{1,100}$`)

func modText(s string, most int, lines bool) string {
	s = strings.Map(func(c rune) rune {
		if c == '\n' && lines {
			return c
		}
		if !unicode.IsPrint(c) && c != ' ' { // (control characters, invisible ones, changes of direction)
			return -1
		}
		return c
	}, strings.ToValidUTF8(s, ""))
	s = strings.TrimSpace(s)
	for len(s) > most {
		_, n := utf8.DecodeLastRuneInString(s)
		s = s[:len(s)-n]
	}
	return s
}

// qoaSeconds: a whole and well-formed QOA file (runtime/qoa.h)
func qoaSeconds(b []byte) (samples uint32, seconds float64, err error) {
	bad := errors.New("a sound is damaged")
	if len(b) < 16 || string(b[:4]) != "qoaf" {
		return 0, 0, bad
	}
	samples = binary.BigEndian.Uint32(b[4:])
	ch, rate := int(b[8]), int(b[9])<<16|int(b[10])<<8|int(b[11])
	if samples == 0 || ch < 1 || ch > 2 || rate < 4000 || rate > 96000 {
		return 0, 0, bad
	}
	at := 8
	for left := samples; left > 0; {
		n := min(left, 5120)
		size := 8 + 16*ch + 8*ch*int((n+19)/20)
		if at+size > len(b) || int(b[at]) != ch || int(b[at+1])<<16|int(b[at+2])<<8|int(b[at+3]) != rate ||
			uint32(binary.BigEndian.Uint16(b[at+4:])) != n || int(binary.BigEndian.Uint16(b[at+6:])) != size {
			return 0, 0, bad
		}
		at += size
		left -= n
	}
	if at != len(b) {
		return 0, 0, bad
	}
	return samples, float64(samples) / float64(rate), nil
}

type modFile struct {
	modJSON
	icon  []byte   // PNG
	files [][]byte // the sound files, each one once
	uses  []int    // as in Sounds: which of them (several sounds of the game may be replaced by the same file)
}

func readMod(b []byte) (*modFile, error) {
	z, err := zip.NewReader(bytes.NewReader(b), int64(len(b)))
	if err != nil {
		return nil, errors.New("not a mod")
	}
	if len(z.File) > modMaxSounds+8 {
		return nil, errors.New("too many files")
	}
	get := func(name string, most int) ([]byte, error) {
		for _, f := range z.File {
			if f.Name != name {
				continue
			}
			if f.Method != zip.Store || f.UncompressedSize64 != f.CompressedSize64 || f.UncompressedSize64 > uint64(most) {
				return nil, errors.New("a file of this mod is too large, or packed")
			}
			r, err := f.Open()
			if err != nil {
				return nil, errors.New("not a mod")
			}
			defer r.Close()
			d, err := io.ReadAll(io.LimitReader(r, int64(most)+1))
			if err != nil || len(d) > most {
				return nil, errors.New("a file of this mod is damaged")
			}
			return d, nil
		}
		return nil, os.ErrNotExist
	}
	j, err := get("mod.json", 256<<10)
	if err != nil {
		return nil, errors.New("not a mod")
	}
	m := &modFile{}
	if json.Unmarshal(j, &m.modJSON) != nil || m.Format != 1 || m.Kind != "audio" || !modID.MatchString(m.ID) {
		return nil, errors.New("not a mod")
	}
	m.Name, m.About = modText(m.Name, 60, false), modText(m.About, 2000, true)
	if utf8.RuneCountInString(m.Name) < 3 {
		return nil, errors.New("this mod has no name")
	}
	if len(m.Sounds) == 0 || len(m.Sounds) > modMaxSounds {
		return nil, errors.New("no sound, or too many")
	}
	type sound struct {
		at      int
		samples uint32
		seconds float64
	}
	seen, read := map[string]bool{}, map[string]sound{}
	for i := range m.Sounds {
		s := &m.Sounds[i]
		if !modSoundName.MatchString(s.Name) || seen[s.Name] {
			return nil, errors.New("a sound has no valid name")
		}
		seen[s.Name] = true
		f, ok := read[s.File]
		if !ok {
			d, err := get(s.File, modMaxBytes)
			if err != nil {
				return nil, errors.New("a sound is missing")
			}
			f.at = len(m.files)
			if f.samples, f.seconds, err = qoaSeconds(d); err != nil {
				return nil, err
			}
			m.files = append(m.files, d)
			read[s.File] = f
		}
		if math.IsNaN(s.Gain) || s.Gain < 0 || s.Gain > 4 {
			s.Gain = 1
		}
		if s.LoopEnd > f.samples || s.LoopEnd < s.LoopStart+32 {
			s.LoopStart, s.LoopEnd = 0, 0
		}
		s.Seconds = math.Round(f.seconds*100) / 100
		m.uses = append(m.uses, f.at)
	}
	for _, f := range []string{"icon.png", "icon.jpg"} {
		d, err := get(f, modMaxIcon)
		if errors.Is(err, os.ErrNotExist) {
			continue
		}
		if err != nil {
			return nil, err
		}
		if c, _, err := image.DecodeConfig(bytes.NewReader(d)); err != nil || c.Width < 1 || c.Height < 1 || c.Width > 512 || c.Height > 512 {
			return nil, errors.New("the picture of this mod is not valid")
		}
		img, _, err := image.Decode(bytes.NewReader(d))
		if err != nil {
			return nil, errors.New("the picture of this mod is not valid")
		}
		var o bytes.Buffer
		if png.Encode(&o, img) == nil && o.Len() <= modMaxIcon {
			m.icon = o.Bytes()
		}
		break
	}
	return m, nil
}

// write: the file given to the players, made of what was checked
func (m *modFile) write() []byte {
	var o bytes.Buffer
	z := zip.NewWriter(&o)
	add := func(name string, d []byte) {
		w, err := z.CreateRaw(&zip.FileHeader{Name: name, Method: zip.Store, CRC32: crc32.ChecksumIEEE(d), CompressedSize64: uint64(len(d)), UncompressedSize64: uint64(len(d))})
		if err == nil {
			w.Write(d)
		}
	}
	j := m.modJSON
	j.Sounds = append([]modSound(nil), m.Sounds...)
	for i := range j.Sounds {
		j.Sounds[i].File, j.Sounds[i].Seconds = fmt.Sprintf("sounds/%d.qoa", m.uses[i]), 0
	}
	b, _ := json.Marshal(j)
	add("mod.json", b)
	if m.icon != nil {
		add("icon.png", m.icon)
	}
	for i, d := range m.files {
		add(fmt.Sprintf("sounds/%d.qoa", i), d)
	}
	z.Close()
	return o.Bytes()
}

// ---- what is kept

type modVersion struct {
	Rev    int        `json:"rev"`
	Name   string     `json:"name"`
	About  string     `json:"about,omitempty"`
	Sounds []modSound `json:"sounds"`
	Icon   bool       `json:"icon,omitempty"`
	Size   int        `json:"size"`
	SHA    string     `json:"sha"`
	At     time.Time  `json:"at"`
}
type modReport struct {
	PID  uint64    `json:"pid"`
	Text string    `json:"text,omitempty"`
	At   time.Time `json:"at"`
}
type modEntry struct {
	ID        string      `json:"id"`
	Owner     uint64      `json:"owner"`
	Created   time.Time   `json:"created"`
	Last      int         `json:"last"`              // the highest rev given
	Live      *modVersion `json:"live,omitempty"`    // accepted
	Wait      *modVersion `json:"wait,omitempty"`    // to be listened to
	Refused   string      `json:"refused,omitempty"` // why the last one was
	RefusedAt time.Time   `json:"refused_at,omitzero"`
	RefName   string      `json:"refused_name,omitempty"`
	Downloads int         `json:"downloads"`
	Reports   []modReport `json:"reports,omitempty"`
}

type modStore struct {
	mu    sync.Mutex
	dir   string
	all   map[string]*modEntry
	day   string
	sent  map[uint64]int
	taken map[string]bool // id/rev/pid: counted once while the server runs
	icons map[string][]byte
}

func openMods(dir string) *modStore {
	s := &modStore{dir: dir, all: map[string]*modEntry{}, sent: map[uint64]int{}, taken: map[string]bool{}, icons: map[string][]byte{}}
	files, _ := filepath.Glob(filepath.Join(dir, "*", "mod.json"))
	for _, f := range files {
		b, err := os.ReadFile(f)
		var e modEntry
		if err == nil && json.Unmarshal(b, &e) == nil && modID.MatchString(e.ID) && filepath.Base(filepath.Dir(f)) == e.ID {
			s.all[e.ID] = &e
		} else {
			log.Printf("[mods] %s: not read", f)
		}
	}
	return s
}
func (s *modStore) path(id string, rev int) string {
	return filepath.Join(s.dir, id, strconv.Itoa(rev)+".inkmod")
}

// keep (mu held): writes the entry, and removes the versions it no longer has
func (s *modStore) keep(e *modEntry) error {
	b, _ := json.MarshalIndent(e, "", " ")
	d := filepath.Join(s.dir, e.ID)
	t := filepath.Join(d, "mod.json.new")
	if err := os.MkdirAll(d, 0o700); err != nil {
		return err
	}
	if err := os.WriteFile(t, b, 0o600); err != nil {
		return err
	}
	if err := os.Rename(t, filepath.Join(d, "mod.json")); err != nil {
		return err
	}
	files, _ := filepath.Glob(filepath.Join(d, "*.inkmod"))
	for _, f := range files {
		if !(e.Live != nil && f == s.path(e.ID, e.Live.Rev)) && !(e.Wait != nil && f == s.path(e.ID, e.Wait.Rev)) {
			os.Remove(f)
		}
	}
	return nil
}

func (s *modStore) submit(pid uint64, author string, b []byte, now time.Time) (*modEntry, error) {
	m, err := readMod(b)
	if err != nil {
		return nil, appError{400, err.Error()}
	}
	s.mu.Lock()
	defer s.mu.Unlock()
	if d := now.UTC().Format("2006-01-02"); s.day != d {
		s.day, s.sent = d, map[uint64]int{}
	}
	if s.sent[pid] >= modsPerDay {
		return nil, appError{429, "too many mods today"}
	}
	e, mine, disk := s.all[m.ID], 0, 0
	for _, x := range s.all {
		if x.Owner == pid {
			mine++
		}
		for _, v := range []*modVersion{x.Live, x.Wait} {
			if v != nil {
				disk += v.Size
			}
		}
	}
	if e != nil && e.Owner != pid {
		return nil, appError{409, "this mod belongs to somebody else"}
	}
	if e == nil && mine >= modsPerOwner || disk+len(b) > modsDisk {
		return nil, appError{429, "too many mods"}
	}
	n := modEntry{ID: m.ID, Owner: pid, Created: now}
	if e != nil {
		n = *e
	}
	n.Last++
	n.Refused, n.RefusedAt, n.RefName = "", time.Time{}, ""
	m.Author, m.Version = modText(author, 40, false), strconv.Itoa(n.Last)
	out := m.write()
	sum := sha256.Sum256(out)
	for i := range m.Sounds {
		m.Sounds[i].File = ""
	}
	n.Wait = &modVersion{Rev: n.Last, Name: m.Name, About: m.About, Sounds: m.Sounds, Icon: m.icon != nil, Size: len(out), SHA: hex.EncodeToString(sum[:]), At: now}
	if err := os.MkdirAll(filepath.Join(s.dir, n.ID), 0o700); err != nil {
		return nil, err
	}
	if err := os.WriteFile(s.path(n.ID, n.Last), out, 0o600); err != nil {
		return nil, err
	}
	if err := s.keep(&n); err != nil {
		return nil, err
	}
	s.all[n.ID] = &n
	s.sent[pid]++
	log.Printf("[mods] %s rev %d from pid %d: %d sounds, %d KB, waits", n.ID, n.Last, pid, len(m.Sounds), len(out)>>10)
	return &n, nil
}

// decide: accepts or refuses the version that waits (rev: the one that was listened to)
func (s *modStore) decide(id string, rev int, ok bool, why string, now time.Time) error {
	s.mu.Lock()
	defer s.mu.Unlock()
	e := s.all[id]
	if e == nil || e.Wait == nil || e.Wait.Rev != rev {
		return errors.New("cette version n'attend plus")
	}
	n := *e
	if ok {
		n.Live = n.Wait
	} else {
		n.Refused, n.RefusedAt = modText(why, 300, false), now
		if n.Refused == "" {
			n.Refused = "-"
		}
		n.RefName = n.Wait.Name
	}
	n.Wait = nil
	if err := s.keep(&n); err != nil {
		return err
	}
	s.all[id] = &n
	return nil
}
func (s *modStore) remove(id string) error {
	s.mu.Lock()
	defer s.mu.Unlock()
	if s.all[id] == nil {
		return os.ErrNotExist
	}
	delete(s.all, id)
	return os.RemoveAll(filepath.Join(s.dir, id))
}
func (s *modStore) get(id string) *modEntry {
	s.mu.Lock()
	defer s.mu.Unlock()
	if e := s.all[id]; e != nil {
		c := *e
		return &c
	}
	return nil
}
func (s *modStore) list() []modEntry {
	s.mu.Lock()
	defer s.mu.Unlock()
	out := []modEntry{}
	for _, e := range s.all {
		out = append(out, *e)
	}
	sort.Slice(out, func(i, j int) bool { return out[i].ID < out[j].ID })
	return out
}
func (s *modStore) icon(id string, rev int) []byte {
	k := s.path(id, rev)
	s.mu.Lock()
	b, ok := s.icons[k]
	s.mu.Unlock()
	if ok {
		return b
	}
	if z, err := zip.OpenReader(k); err == nil {
		if f, err := z.Open("icon.png"); err == nil {
			b, _ = io.ReadAll(io.LimitReader(f, modMaxIcon))
			f.Close()
		}
		z.Close()
	}
	s.mu.Lock()
	if len(s.icons) > 300 {
		clear(s.icons)
	}
	s.icons[k] = b
	s.mu.Unlock()
	return b
}

// ---- the launcher

type appMod struct {
	ID        string     `json:"id"`
	Rev       int        `json:"rev"`
	Name      string     `json:"name"`
	By        string     `json:"by"`
	PID       uint64     `json:"pid"`
	About     string     `json:"about"`
	Sounds    []modSound `json:"sounds"`
	Icon      bool       `json:"icon"`
	Size      int        `json:"size"`
	At        time.Time  `json:"at"`
	Downloads int        `json:"downloads"`
	State     string     `json:"state,omitempty"` // mine: live, wait, refused
	Why       string     `json:"why,omitempty"`
}

func (w *Web) modView(e *modEntry, v *modVersion) appMod {
	m := appMod{ID: e.ID, Rev: v.Rev, Name: v.Name, PID: e.Owner, About: v.About, Sounds: v.Sounds, Icon: v.Icon, Size: v.Size, At: v.At, Downloads: e.Downloads}
	if a := w.store.ByPID(e.Owner); a != nil {
		m.By = a.Name
	}
	return m
}
func (w *Web) appMods(_ *http.Request, me *Account) (any, error) {
	live, mine, waiting := []appMod{}, []appMod{}, 0
	for _, e := range w.mods.list() {
		if e.Live != nil {
			live = append(live, w.modView(&e, e.Live))
		}
		if e.Wait != nil {
			waiting++
		}
		if e.Owner == me.PID {
			var m appMod
			switch {
			case e.Wait != nil:
				m = w.modView(&e, e.Wait)
				m.State = "wait"
			case e.Refused != "":
				if m = (appMod{ID: e.ID, PID: me.PID, By: me.Name, Rev: e.Last, At: e.RefusedAt, Sounds: []modSound{}}); e.Live != nil {
					m = w.modView(&e, e.Live)
				}
				m.Name = e.RefName
				m.State, m.Why = "refused", strings.TrimPrefix(e.Refused, "-")
			case e.Live != nil:
				m = w.modView(&e, e.Live)
				m.State = "live"
			default:
				continue
			}
			mine = append(mine, m)
		}
	}
	sort.SliceStable(live, func(i, j int) bool { return live[i].At.After(live[j].At) })
	sort.SliceStable(mine, func(i, j int) bool { return mine[i].At.After(mine[j].At) })
	out := map[string]any{"mods": live, "mine": mine, "max_bytes": modMaxBytes}
	if w.isAdmin(me) {
		out["waiting"] = waiting
	}
	return out, nil
}

// modFeed: what became of mine, and how many wait for an administrator
func (w *Web) modFeed(me *Account) any {
	mine, waiting := map[string]string{}, 0
	for _, e := range w.mods.list() {
		if e.Wait != nil {
			waiting++
		}
		if e.Owner != me.PID {
			continue
		}
		if e.Refused != "" {
			mine[e.ID] = "refused " + strconv.Itoa(e.Last) + " " + e.RefName
		} else if e.Wait == nil && e.Live != nil {
			mine[e.ID] = "live " + strconv.Itoa(e.Live.Rev) + " " + e.Live.Name
		}
	}
	out := map[string]any{"mine": mine}
	if w.isAdmin(me) {
		out["waiting"] = waiting
	}
	return out
}

func (w *Web) serveMod(rw http.ResponseWriter, r *http.Request, id string, v *modVersion) {
	rw.Header().Set("Content-Type", "application/octet-stream")
	rw.Header().Set("Content-Disposition", `attachment; filename="`+id+`.inkmod"`)
	rw.Header().Set("X-Content-Type-Options", "nosniff")
	rw.Header().Set("Cache-Control", "private, no-cache")
	rw.Header().Set("X-Inksplash-SHA256", v.SHA)
	http.ServeFile(rw, r, w.mods.path(id, v.Rev))
}

func (w *Web) modRoutes(mux *http.ServeMux, mine func(string, func(*http.Request, *Account) (any, error))) {
	mine("GET /api/app/mods", w.appMods)
	mux.HandleFunc("GET /api/app/mods/{id}/file", func(rw http.ResponseWriter, r *http.Request) {
		me, err := w.appAccount(r)
		if err != nil {
			appAnswer(rw, r, nil, appError{401, "sign in"})
			return
		}
		e := w.mods.get(r.PathValue("id"))
		if e == nil || (e.Live == nil && e.Owner != me.PID) {
			appAnswer(rw, r, nil, appError{404, "not found"})
			return
		}
		v := e.Live
		if e.Owner == me.PID && (v == nil || r.URL.Query().Get("wait") != "") {
			v = e.Wait
		}
		if v == nil {
			appAnswer(rw, r, nil, appError{404, "not found"})
			return
		}
		if v == e.Live && e.Owner != me.PID {
			s, k := w.mods, fmt.Sprintf("%s/%d", e.ID, me.PID)
			s.mu.Lock()
			if x := s.all[e.ID]; x != nil && !s.taken[k] {
				if len(s.taken) > 100000 {
					clear(s.taken)
				}
				s.taken[k] = true
				n := *x
				n.Downloads++
				if s.keep(&n) == nil {
					s.all[e.ID] = &n
				}
			}
			s.mu.Unlock()
		}
		w.serveMod(rw, r, e.ID, v)
	})
	mux.HandleFunc("GET /api/app/mods/{id}/icon", func(rw http.ResponseWriter, r *http.Request) {
		me, err := w.appAccount(r)
		e := w.mods.get(r.PathValue("id"))
		if err != nil || e == nil {
			http.NotFound(rw, r)
			return
		}
		v := e.Live
		if e.Owner == me.PID && e.Wait != nil && (v == nil || r.URL.Query().Get("wait") != "") {
			v = e.Wait
		}
		w.serveModIcon(rw, r, e.ID, v)
	})
	mux.HandleFunc("PUT /api/app/mods", func(rw http.ResponseWriter, r *http.Request) {
		me, err := w.appAccount(r)
		if err != nil {
			appAnswer(rw, r, nil, appError{401, "sign in"})
			return
		}
		b, err := io.ReadAll(io.LimitReader(r.Body, modMaxBytes+1))
		if err != nil || len(b) > modMaxBytes {
			appAnswer(rw, r, nil, appError{413, "too large"})
			return
		}
		e, err := w.mods.submit(me.PID, me.Name, b, time.Now())
		if err != nil {
			log.Printf("[mods] pid %d: refused (%v, %d KB)", me.PID, err, len(b)>>10)
			if _, known := err.(appError); !known {
				err = appError{500, "storage"}
			}
			appAnswer(rw, r, nil, err)
			return
		}
		appAnswer(rw, r, map[string]any{"id": e.ID, "rev": e.Wait.Rev, "state": "wait"}, nil)
	})
	mine("DELETE /api/app/mods/{id}", func(r *http.Request, me *Account) (any, error) {
		e := w.mods.get(r.PathValue("id"))
		if e == nil || e.Owner != me.PID {
			return nil, appError{404, "not found"}
		}
		if w.mods.remove(e.ID) != nil {
			return nil, appError{500, "storage"}
		}
		log.Printf("[mods] %s: taken away by its author", e.ID)
		return map[string]bool{"ok": true}, nil
	})
	mine("POST /api/app/mods/{id}/report", func(r *http.Request, me *Account) (any, error) {
		var q struct{ Text string }
		if err := appBody(r, &q); err != nil {
			return nil, err
		}
		s := w.mods
		s.mu.Lock()
		defer s.mu.Unlock()
		e := s.all[r.PathValue("id")]
		if e == nil || e.Live == nil || len(e.Reports) >= 200 {
			return nil, appError{404, "not found"}
		}
		n := *e
		n.Reports = nil
		for _, x := range e.Reports { // (one by player, the last)
			if x.PID != me.PID {
				n.Reports = append(n.Reports, x)
			}
		}
		n.Reports = append(n.Reports, modReport{me.PID, modText(q.Text, 300, false), time.Now()})
		if s.keep(&n) != nil {
			return nil, appError{500, "storage"}
		}
		s.all[e.ID] = &n
		return map[string]bool{"ok": true}, nil
	})
	mux.HandleFunc("GET /admin/mods", w.pageAdminMods)
	mux.HandleFunc("POST /admin/mods", w.postAdminMods)
	mux.HandleFunc("GET /admin/mods/{id}/{rev}/{what}", func(rw http.ResponseWriter, r *http.Request) { // (file, icon: of any version)
		if w.admin(rw, r) == nil {
			return
		}
		rev, _ := strconv.Atoi(r.PathValue("rev"))
		if e := w.mods.get(r.PathValue("id")); e != nil {
			for _, v := range []*modVersion{e.Live, e.Wait} {
				if v != nil && v.Rev == rev {
					if r.PathValue("what") == "icon" {
						w.serveModIcon(rw, r, e.ID, v)
					} else {
						w.serveMod(rw, r, e.ID, v)
					}
					return
				}
			}
		}
		http.NotFound(rw, r)
	})
}
func (w *Web) serveModIcon(rw http.ResponseWriter, r *http.Request, id string, v *modVersion) {
	if v == nil || !v.Icon {
		http.NotFound(rw, r)
		return
	}
	b := w.mods.icon(id, v.Rev)
	if len(b) == 0 {
		http.NotFound(rw, r)
		return
	}
	rw.Header().Set("Content-Type", "image/png")
	rw.Header().Set("X-Content-Type-Options", "nosniff")
	rw.Header().Set("Cache-Control", "private, max-age=86400")
	rw.Write(b)
}

// ---- the administrators' page

type adminMod struct {
	appMod
	Live, Wait bool
	Reports    []modReport
	Names      []string // who reported
	MB         float64
}

func (w *Web) pageAdminMods(rw http.ResponseWriter, r *http.Request) {
	if w.admin(rw, r) == nil {
		return
	}
	var wait, live []adminMod
	for _, e := range w.mods.list() {
		row := func(v *modVersion) adminMod {
			return adminMod{appMod: w.modView(&e, v), Live: e.Live != nil, Wait: v == e.Wait, MB: float64(v.Size) / (1 << 20)}
		}
		if e.Wait != nil {
			wait = append(wait, row(e.Wait))
		}
		if e.Live != nil {
			m := row(e.Live)
			m.Reports = e.Reports
			for _, x := range e.Reports {
				n := "?"
				if a := w.store.ByPID(x.PID); a != nil {
					n = a.Name
				}
				m.Names = append(m.Names, n)
			}
			live = append(live, m)
		}
	}
	sort.SliceStable(wait, func(i, j int) bool { return wait[i].At.Before(wait[j].At) })
	sort.SliceStable(live, func(i, j int) bool { // (the reported ones first, then the newest)
		if a, b := len(live[i].Reports), len(live[j].Reports); a != b {
			return a > b
		}
		return live[i].At.After(live[j].At)
	})
	w.render(rw, r, "admin-mods", "Mods", "admin", map[string]any{"Wait": wait, "Live": live})
}

func (w *Web) postAdminMods(rw http.ResponseWriter, r *http.Request) {
	a := w.checkForm(rw, r)
	if a == nil {
		return
	}
	if !w.isAdmin(a) {
		http.NotFound(rw, r)
		return
	}
	id, op := r.PostFormValue("id"), r.PostFormValue("op")
	rev, _ := strconv.Atoi(r.PostFormValue("rev"))
	var err error
	switch op {
	case "accept", "refuse":
		err = w.mods.decide(id, rev, op == "accept", r.PostFormValue("why"), time.Now())
	case "remove":
		err = w.mods.remove(id)
	case "clear": // the reports were looked at
		s := w.mods
		s.mu.Lock()
		if e := s.all[id]; e != nil {
			n := *e
			n.Reports = nil
			if err = s.keep(&n); err == nil {
				s.all[id] = &n
			}
		}
		s.mu.Unlock()
	default:
		err = errors.New("?")
	}
	if err != nil {
		http.Error(rw, "Impossible : "+err.Error(), 409)
		return
	}
	log.Printf("[mods] %s: %s by pid %d", id, op, a.PID)
	http.Redirect(rw, r, "/admin/mods", http.StatusSeeOther)
}
