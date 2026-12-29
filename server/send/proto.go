// Package send carries the player's own copy of the game from their PC to their phone (the launcher's "Play on a phone").
//
// proto.go: what is said on the connection, whatever carries it (link.go: a direct one, the USB cable, or the server's relay).
// All numbers big-endian.
//
//	phone  "INKGET1\n", u32 length, JSON hello
//	PC     u32 length, JSON manifest: every file, with its size and SHA-256
//	phone  u32 length, JSON need: how much is missing; then for each file it asks for: u32 index, u64 offset; 0xffffffff ends the list
//	PC     for each, in the same order: u32 index, u64 length, the bytes from the offset to the end. A length of 2^64-1: the file changed
//	phone  meanwhile, now and then: 0xfffffffd, u64 how much it has (for the PC to show)
//	phone  0xfffffffe when everything is in its place; the PC answers with the same
//
// A connection that breaks loses nothing: the next one starts with what the phone has, to the byte.
package send

import (
	"bufio"
	"crypto/sha256"
	"encoding/binary"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"os"
	"path/filepath"
	"runtime"
	"strings"
	"sync"
	"time"
)

const magic = "INKGET1\n"
const endOfList, allDone, inPlace = 0xffffffff, 0xfffffffe, 0xfffffffd
const maxJSON = 32 << 20

var tick = 250 * time.Millisecond // between two reports of the progress

type File struct {
	Path string `json:"p"` // with "/"
	Size int64  `json:"s"`
	Hash string `json:"h"`
	src  string
}

type Manifest struct {
	ABI   int    `json:"abi"` // which app fits this library (android/game/game_abi.h)
	Files []File `json:"files"`
}

type hello struct {
	Name string `json:"name"`
	ABI  int    `json:"abi"`
}

type need struct {
	Total int64 `json:"total"`
	Have  int64 `json:"have"`
	ABI   bool  `json:"abi"` // false: the phone's app does not fit, nothing will be asked
}

func (m *Manifest) Total() (n int64) {
	for _, f := range m.Files {
		n += f.Size
	}
	return
}

// allowed: the only places of the game's folder that the PC may write to
func allowed(p string) bool {
	if p == "libgame.so" {
		return true
	}
	if p == "" || len(p) > 300 || strings.ContainsAny(p, "\\:\x00") || strings.HasPrefix(p, "/") {
		return false
	}
	for _, part := range strings.Split(p, "/") {
		if part == "" || part == "." || part == ".." {
			return false
		}
	}
	return strings.HasPrefix(p, "data/img/") || strings.HasPrefix(p, "data/romfs/") || strings.HasPrefix(p, "data/aoc/")
}

// Scan: the files to send: lib, and game/data. Their SHA-256 are kept in the file cache (by size and date).
func Scan(game, lib, cache string, abi int, progress func(done, total int64)) (*Manifest, error) {
	m := &Manifest{ABI: abi}
	add := func(p, src string) error {
		i, err := os.Stat(src)
		if err != nil {
			return err
		}
		m.Files = append(m.Files, File{Path: p, Size: i.Size(), src: src})
		return nil
	}
	for _, sub := range []string{"romfs", "aoc", "img"} {
		root := filepath.Join(game, "data", sub)
		real, err := filepath.EvalSymlinks(root) // (a folder put on another disk)
		if i, e := os.Stat(root); err != nil && e == nil && i.IsDir() {
			real, err = root, nil // (Windows cannot tell on every kind of disk)
		}
		if err != nil {
			if sub == "aoc" { // (no DLC)
				continue
			}
			return nil, err
		}
		err = filepath.WalkDir(real, func(p string, d os.DirEntry, err error) error {
			if err != nil || d.IsDir() {
				return err
			}
			r, err := filepath.Rel(real, p)
			if err != nil {
				return err
			}
			if r = "data/" + sub + "/" + filepath.ToSlash(r); !allowed(r) {
				return fmt.Errorf("unexpected file %s", r)
			}
			return add(r, p)
		})
		if err != nil {
			return nil, err
		}
	}
	// (the images, then the program itself, last: a phone that has it has the rest)
	if err := add("libgame.so", lib); err != nil {
		return nil, err
	}
	return m, m.hash(cache, progress)
}

type known struct {
	Size int64  `json:"s"`
	Time int64  `json:"t"`
	Hash string `json:"h"`
}

func (m *Manifest) hash(cache string, progress func(done, total int64)) error {
	had, now := map[string]known{}, map[string]known{}
	if b, err := os.ReadFile(cache); err == nil {
		json.Unmarshal(b, &had)
	}
	var mu sync.Mutex
	var wg sync.WaitGroup
	var first error
	var done int64
	total, last := m.Total(), time.Time{}
	work := make(chan int)
	for range min(4, runtime.NumCPU()) {
		wg.Go(func() {
			buf := make([]byte, 1<<20)
			for k := range work {
				f := &m.Files[k]
				i, err := os.Stat(f.src)
				if err == nil {
					if o, ok := had[f.src]; ok && o.Size == i.Size() && o.Time == i.ModTime().UnixNano() {
						f.Hash = o.Hash
					} else {
						f.Hash, err = hashFile(f.src, buf)
					}
				}
				mu.Lock()
				if err != nil && first == nil {
					first = err
				} else if err == nil {
					now[f.src] = known{f.Size, i.ModTime().UnixNano(), f.Hash}
				}
				if done += f.Size; progress != nil && time.Since(last) > 200*time.Millisecond {
					last = time.Now()
					progress(done, total)
				}
				mu.Unlock()
			}
		})
	}
	for k := range m.Files {
		work <- k
	}
	close(work)
	wg.Wait()
	if first == nil && cache != "" {
		b, _ := json.Marshal(now)
		writeAtomic(cache, b)
	}
	return first
}

func hashFile(path string, buf []byte) (string, error) {
	f, err := os.Open(path)
	if err != nil {
		return "", err
	}
	defer f.Close()
	h := sha256.New()
	if _, err := io.CopyBuffer(struct{ io.Writer }{h}, struct{ io.Reader }{f}, buf); err != nil {
		return "", err
	}
	return hex.EncodeToString(h.Sum(nil)), nil
}

func writeAtomic(path string, b []byte) error {
	if err := os.WriteFile(path+".new", b, 0o600); err != nil {
		return err
	}
	return os.Rename(path+".new", path)
}

func writeJSON(w io.Writer, v any) error {
	b, err := json.Marshal(v)
	if err != nil {
		return err
	}
	_, err = w.Write(append(binary.BigEndian.AppendUint32(nil, uint32(len(b))), b...))
	return err
}

func readJSON(r io.Reader, v any) error {
	var n uint32
	if err := binary.Read(r, binary.BigEndian, &n); err != nil {
		return err
	}
	if n > maxJSON {
		return errors.New("too long")
	}
	b := make([]byte, n)
	if _, err := io.ReadFull(r, b); err != nil {
		return err
	}
	return json.Unmarshal(b, v)
}

// Progress of a transfer: bytes in place on the phone, of how many
type Progress func(have, total int64)

var ErrABI = errors.New("the app and the game do not fit together")
var ErrChanged = errors.New("a file changed on the PC")
var ErrReplaced = errors.New("another PC of this player shows a code")
var ErrSpace = errors.New("not enough free space")

// Serve: the PC's side, on one connection. nil: the phone has everything.
func Serve(conn io.ReadWriter, m *Manifest, greet func(name string), progress Progress, hold func()) error {
	in, out := bufio.NewReader(conn), bufio.NewWriterSize(conn, 1<<18)
	head := make([]byte, len(magic))
	if _, err := io.ReadFull(in, head); err != nil {
		return err
	}
	if string(head) != magic {
		return errors.New("not our phone app")
	}
	var h hello
	if err := readJSON(in, &h); err != nil {
		return err
	}
	greet(h.Name)
	if err := writeJSON(out, m); err != nil {
		return err
	}
	if err := out.Flush(); err != nil {
		return err
	}
	var n need
	if err := readJSON(in, &n); err != nil {
		return err
	}
	if !n.ABI {
		return ErrABI
	}
	progress(n.Have, n.Total)
	type ask struct {
		k  uint32
		at uint64
	}
	var list []ask
	for {
		var a ask
		if err := binary.Read(in, binary.BigEndian, &a.k); err != nil {
			return err
		}
		if a.k == endOfList {
			break
		}
		if err := binary.Read(in, binary.BigEndian, &a.at); err != nil {
			return err
		}
		if int(a.k) >= len(m.Files) || a.at > uint64(m.Files[a.k].Size) || len(list) > len(m.Files) {
			return errors.New("bad request")
		}
		list = append(list, a)
	}
	// the phone says what it has: what left the PC may still be on its way, or lost (a paused phone behind a cable)
	end := make(chan error, 1)
	var mu sync.Mutex
	over := false
	defer func() { mu.Lock(); over = true; mu.Unlock() }()
	go func() {
		for {
			var a ask
			err := binary.Read(in, binary.BigEndian, &a.k)
			if err == nil && a.k == allDone {
				end <- nil
				return
			}
			if err == nil && a.k != inPlace {
				err = errors.New("bad end")
			}
			if err == nil {
				err = binary.Read(in, binary.BigEndian, &a.at)
			}
			if err != nil {
				end <- err
				return
			}
			mu.Lock()
			if !over {
				progress(int64(min(a.at, uint64(m.Total()))), m.Total())
			}
			mu.Unlock()
		}
	}()
	buf := make([]byte, 1<<18)
	one := func(a ask) error {
		f := m.Files[a.k]
		n := f.Size - int64(a.at)
		src, err := os.Open(f.src)
		var i os.FileInfo
		if err == nil {
			defer src.Close()
			if i, err = src.Stat(); err == nil && i.Size() == f.Size {
				_, err = src.Seek(int64(a.at), io.SeekStart)
			} else if err == nil {
				err = ErrChanged
			}
		}
		size := uint64(n)
		if err != nil {
			size = ^uint64(0)
		}
		if e := binary.Write(out, binary.BigEndian, struct {
			K uint32
			N uint64
		}{a.k, size}); e != nil {
			return e
		}
		if err != nil {
			out.Flush()
			return fmt.Errorf("%s: %w", f.Path, ErrChanged)
		}
		for n > 0 {
			if hold != nil {
				hold()
			}
			k, err := src.Read(buf[:min(int64(len(buf)), n)])
			if k > 0 {
				if _, e := out.Write(buf[:k]); e != nil {
					return e
				}
				n -= int64(k)
			} else if err != nil {
				return fmt.Errorf("%s: %w", f.Path, err)
			}
		}
		return nil
	}
	for _, a := range list {
		if err := one(a); err != nil {
			return err
		}
	}
	if err := out.Flush(); err != nil {
		return err
	}
	if err := <-end; err != nil {
		return err
	}
	progress(m.Total(), m.Total())
	return binary.Write(conn, binary.BigEndian, uint32(allDone))
}
