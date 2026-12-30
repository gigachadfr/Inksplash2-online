package main

// The players' saves, for those who play on several devices: the launcher sends its save after a game and takes the newest one
// before the next (launcher/cloud.cpp). <data>/saves/<pid>/<rev>.sav and index.json.
//
//	GET    /api/app/save             {"pid":whose,"rev":n,"versions":[{"rev","at","size","sha","device"},...]}, newest first; rev 0: none yet
//	GET    /api/app/save/{rev}       that version
//	PUT    /api/app/save             the file, "If-Match: <rev it was made from>" (0: the first one), "X-Inksplash-Device: <name>";
//	                                 409 with the newest version when another device sent one meanwhile
//	DELETE /api/app/save             all of them
//
// The file (written by cloud.cpp): "INKSAV1\n", then per file u16 path length, path, u32 size, u32 stored size (zlib; the same:
// as it is), data; a zero length ends it. save.dat has to be there with its own size and some content: an empty or cut save never
// replaces a good one. Kept: the 10 newest versions, and one per day for 7 days.

import (
	"bytes"
	"compress/zlib"
	"crypto/sha256"
	"encoding/binary"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"log"
	"net/http"
	"os"
	"path/filepath"
	"strconv"
	"strings"
	"sync"
	"time"
	"unicode/utf8"
)

const saveMaxBytes = 4 << 20
const saveDatSize = 560528 // (Splatoon 2's save.dat)
const saveKeep, saveDays = 10, 7
const savesPerDay = 200

type saveVersion struct {
	Rev    int64     `json:"rev"`
	At     time.Time `json:"at"`
	Size   int       `json:"size"`
	SHA    string    `json:"sha"`
	Device string    `json:"device"`
}

type saveStore struct {
	dir string
	mu  sync.Mutex
	day string
	n   map[uint64]int
}

func (s *saveStore) path(pid uint64, name string) string {
	return filepath.Join(s.dir, strconv.FormatUint(pid, 10), name)
}

func (s *saveStore) versionsLocked(pid uint64) []saveVersion { // newest first
	v := []saveVersion{}
	if b, err := os.ReadFile(s.path(pid, "index.json")); err == nil {
		json.Unmarshal(b, &v)
	}
	return v
}

func (s *saveStore) versions(pid uint64) []saveVersion {
	s.mu.Lock()
	defer s.mu.Unlock()
	return s.versionsLocked(pid)
}

func (s *saveStore) rev(pid uint64) int64 {
	if s == nil {
		return 0
	}
	if v := s.versions(pid); len(v) > 0 {
		return v[0].Rev
	}
	return 0
}

var errSaveOld = errors.New("another device sent a save meanwhile")

func (s *saveStore) put(pid uint64, from int64, data []byte, device string, now time.Time) (saveVersion, error) {
	s.mu.Lock()
	defer s.mu.Unlock()
	v := s.versionsLocked(pid)
	last := int64(0)
	if len(v) > 0 {
		last = v[0].Rev
	}
	sum := sha256.Sum256(data)
	n := saveVersion{Rev: last + 1, At: now.UTC().Truncate(time.Second), Size: len(data), SHA: hex.EncodeToString(sum[:]), Device: device}
	if last > 0 && v[0].SHA == n.SHA { // (the same file again: an answer that got lost)
		return v[0], nil
	}
	if from != last {
		return n, errSaveOld
	}
	if err := os.MkdirAll(s.path(pid, ""), 0o700); err != nil {
		return n, err
	}
	f := s.path(pid, fmt.Sprintf("%d.sav", n.Rev))
	if err := writeSynced(f, data); err != nil {
		return n, err
	}
	v = append([]saveVersion{n}, v...)
	keep, gone := saveKept(v, now)
	b, _ := json.MarshalIndent(keep, "", " ")
	if err := writeSynced(s.path(pid, "index.json"), b); err != nil {
		os.Remove(f)
		return n, err
	}
	for _, g := range gone {
		os.Remove(s.path(pid, fmt.Sprintf("%d.sav", g.Rev)))
	}
	return n, nil
}

func writeSynced(path string, data []byte) error {
	f, err := os.OpenFile(path+".tmp", os.O_CREATE|os.O_TRUNC|os.O_WRONLY, 0o600)
	if err != nil {
		return err
	}
	_, err = f.Write(data)
	if e := f.Sync(); err == nil {
		err = e
	}
	if e := f.Close(); err == nil {
		err = e
	}
	if err != nil {
		os.Remove(path + ".tmp")
		return err
	}
	return os.Rename(path+".tmp", path)
}

// saveKept: the newest saveKeep versions, then the newest one of each of the last saveDays days
func saveKept(v []saveVersion, now time.Time) (keep, gone []saveVersion) {
	days := map[string]bool{}
	for i, x := range v {
		day := x.At.Format("2006-01-02")
		if i < saveKeep || (!days[day] && now.Sub(x.At) < saveDays*24*time.Hour) {
			keep = append(keep, x)
		} else {
			gone = append(gone, x)
		}
		days[day] = true
	}
	return
}

func unpacked(d []byte, size int) ([]byte, error) {
	if len(d) == size {
		return d, nil
	}
	z, err := zlib.NewReader(bytes.NewReader(d))
	if err != nil {
		return nil, err
	}
	if d, err = io.ReadAll(io.LimitReader(z, int64(size)+1)); err == nil && len(d) != size {
		err = errors.New("another size")
	}
	return d, err
}

// checkSave: a file the launcher could put back
func checkSave(b []byte) error {
	bad := errors.New("not a save")
	if !bytes.HasPrefix(b, []byte("INKSAV1\n")) {
		return bad
	}
	r, found, total := bytes.NewReader(b[8:]), false, 0
	for {
		var n uint16
		if binary.Read(r, binary.LittleEndian, &n) != nil {
			return bad
		}
		if n == 0 {
			break
		}
		name := make([]byte, n)
		var size, stored uint32
		if _, err := io.ReadFull(r, name); err != nil || binary.Read(r, binary.LittleEndian, &size) != nil || binary.Read(r, binary.LittleEndian, &stored) != nil {
			return bad
		}
		p := string(name)
		total += int(size)
		if !utf8.ValidString(p) || strings.Contains(p, "..") || strings.HasPrefix(p, "/") || strings.ContainsAny(p, "\\:") || int64(stored) > int64(r.Len()) || size > 16<<20 || total > 64<<20 {
			return bad
		}
		d := make([]byte, stored)
		io.ReadFull(r, d)
		d, err := unpacked(d, int(size))
		if err != nil {
			return bad
		}
		if filepath.Base(p) == "save.dat" {
			if size != saveDatSize || len(bytes.Trim(d, "\x00")) == 0 {
				return errors.New("this save is empty or damaged")
			}
			found = true
		}
	}
	if !found || r.Len() != 0 {
		return bad
	}
	return nil
}

func (w *Web) saveRoutes(mux *http.ServeMux) {
	need := func(f func(rw http.ResponseWriter, r *http.Request, me *Account)) http.HandlerFunc {
		return func(rw http.ResponseWriter, r *http.Request) {
			me, err := w.appAccount(r)
			if err != nil || w.saves == nil {
				appAnswer(rw, r, nil, appError{401, "sign in"})
				return
			}
			f(rw, r, me)
		}
	}
	state := func(pid uint64) map[string]any {
		v := w.saves.versions(pid)
		rev := int64(0)
		if len(v) > 0 {
			rev = v[0].Rev
		}
		return map[string]any{"pid": pid, "rev": rev, "versions": v}
	}
	mux.HandleFunc("GET /api/app/save", need(func(rw http.ResponseWriter, r *http.Request, me *Account) { appAnswer(rw, r, state(me.PID), nil) }))
	mux.HandleFunc("GET /api/app/save/{rev}", need(func(rw http.ResponseWriter, r *http.Request, me *Account) {
		rev, _ := strconv.ParseInt(r.PathValue("rev"), 10, 64)
		for _, v := range w.saves.versions(me.PID) {
			if v.Rev == rev {
				rw.Header().Set("Content-Type", "application/octet-stream")
				rw.Header().Set("Cache-Control", "private, no-store")
				rw.Header().Set("X-Inksplash-SHA256", v.SHA)
				http.ServeFile(rw, r, w.saves.path(me.PID, fmt.Sprintf("%d.sav", rev)))
				return
			}
		}
		appAnswer(rw, r, nil, appError{404, "not found"})
	}))
	mux.HandleFunc("PUT /api/app/save", need(func(rw http.ResponseWriter, r *http.Request, me *Account) {
		w.saves.mu.Lock()
		if d := time.Now().UTC().Format("2006-01-02"); w.saves.day != d {
			w.saves.day, w.saves.n = d, map[uint64]int{}
		}
		w.saves.n[me.PID]++
		n := w.saves.n[me.PID]
		w.saves.mu.Unlock()
		if n > savesPerDay {
			appAnswer(rw, r, nil, appError{429, "too many saves today"})
			return
		}
		from, err := strconv.ParseInt(strings.Trim(strings.TrimPrefix(r.Header.Get("If-Match"), "W/"), `"`), 10, 64)
		if err != nil {
			appAnswer(rw, r, nil, appError{428, "If-Match missing"})
			return
		}
		b, err := io.ReadAll(io.LimitReader(r.Body, saveMaxBytes+1))
		if err != nil || len(b) > saveMaxBytes {
			appAnswer(rw, r, nil, appError{413, "too large"})
			return
		}
		if err := checkSave(b); err != nil {
			log.Printf("[save] pid %d: refused (%v, %d bytes)", me.PID, err, len(b))
			appAnswer(rw, r, nil, appError{400, err.Error()})
			return
		}
		device := r.Header.Get("X-Inksplash-Device")
		if len(device) > 60 || !utf8.ValidString(device) {
			device = ""
		}
		v, err := w.saves.put(me.PID, from, b, device, time.Now())
		if errors.Is(err, errSaveOld) {
			rw.Header().Set("Content-Type", "application/json")
			rw.WriteHeader(http.StatusConflict)
			x := state(me.PID)
			x["error"] = err.Error()
			json.NewEncoder(rw).Encode(x)
			return
		}
		if err != nil {
			log.Printf("[save] pid %d: %v", me.PID, err)
			appAnswer(rw, r, nil, appError{500, "storage"})
			return
		}
		log.Printf("[save] pid %d: version %d (%d KB)", me.PID, v.Rev, (len(b)+1023)/1024)
		now := state(me.PID)
		w.guardVersion(me.PID, v, b) // (a put-right one comes after this one: the launcher sees a newer version and takes it)
		appAnswer(rw, r, now, nil)
	}))
	mux.HandleFunc("DELETE /api/app/save", need(func(rw http.ResponseWriter, r *http.Request, me *Account) {
		w.saves.mu.Lock()
		err := os.RemoveAll(w.saves.path(me.PID, ""))
		w.saves.mu.Unlock()
		if err != nil {
			appAnswer(rw, r, nil, appError{500, "storage"})
			return
		}
		log.Printf("[save] pid %d: deleted at the player's request", me.PID)
		appAnswer(rw, r, state(me.PID), nil)
	}))
}
