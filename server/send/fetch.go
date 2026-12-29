package send

// fetch.go: the phone's side of proto.go

import (
	"bufio"
	"crypto/sha256"
	"encoding/binary"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"hash"
	"io"
	"os"
	"path/filepath"
	"strings"
	"time"
)

// Phone: the game's folder, and what is known of the files in it (<state>/got.json: path -> SHA-256 and size, once complete and checked).
type Phone struct {
	Dir, State, Name string
	ABI              int
	Space            func(dir string) int64 // free bytes, < 0: unknown
	got              map[string]known
	saved            time.Time
}

func (p *Phone) load() {
	p.got = map[string]known{}
	if b, err := os.ReadFile(filepath.Join(p.State, "got.json")); err == nil {
		json.Unmarshal(b, &p.got)
	}
}

func (p *Phone) save(now bool) {
	if !now && time.Since(p.saved) < 3*time.Second {
		return
	}
	p.saved = time.Now()
	b, _ := json.Marshal(p.got)
	writeAtomic(filepath.Join(p.State, "got.json"), b)
}

func (p *Phone) at(path string) string { return filepath.Join(p.Dir, filepath.FromSlash(path)) }

// complete: is this file there already? One that nobody noted (sent with adb) is read once.
func (p *Phone) complete(f *File, buf []byte) bool {
	i, err := os.Stat(p.at(f.Path))
	if err != nil || i.Size() != f.Size {
		return false
	}
	t := i.ModTime().UnixNano()
	g, ok := p.got[f.Path]
	if !ok || g.Size != f.Size || g.Time != t {
		h, err := hashFile(p.at(f.Path), buf)
		if err != nil {
			return false
		}
		g = known{f.Size, t, h}
		p.got[f.Path] = g
		p.save(false)
	}
	return g.Hash == f.Hash
}

// Fetch: brings the folder to what the PC has, on one connection. nil: everything is there.
func (p *Phone) Fetch(conn io.ReadWriter, checking func(done, total int64), progress Progress) error {
	if p.got == nil {
		p.load()
	}
	in, out := bufio.NewReaderSize(conn, 1<<18), bufio.NewWriter(conn)
	out.WriteString(magic)
	if err := writeJSON(out, hello{p.Name, p.ABI}); err != nil {
		return err
	}
	if err := out.Flush(); err != nil {
		return err
	}
	var m Manifest
	if err := readJSON(in, &m); err != nil {
		return err
	}
	if m.ABI != p.ABI {
		writeJSON(out, need{})
		out.Flush()
		answer(in) // (until the PC has read it and leaves)
		return ErrABI
	}
	total := m.Total()
	names := map[string]bool{}
	for _, f := range m.Files {
		if !allowed(f.Path) || f.Size < 0 || len(f.Hash) != 64 || names[f.Path] {
			return errors.New("bad list of files")
		}
		names[f.Path] = true
	}
	// what is there, whole or in part
	type want struct {
		k  int
		at int64
	}
	var list []want
	var have, seen, bytes int64
	buf, last := make([]byte, 1<<20), time.Now()
	for k := range m.Files {
		f := &m.Files[k]
		if p.complete(f, buf) {
			have += f.Size
		} else {
			w := want{k, 0}
			if i, err := os.Stat(p.part(f)); err == nil && i.Size() <= f.Size {
				w.at = i.Size()
				have += w.at
			}
			list = append(list, w)
			bytes += f.Size - w.at
		}
		if seen += f.Size; time.Since(last) > tick {
			last = time.Now()
			checking(seen, total)
		}
	}
	p.save(true)
	if p.Space != nil {
		if free := p.Space(p.Dir); free >= 0 && free < bytes+300<<20 {
			return fmt.Errorf("%w: %d", ErrSpace, bytes+300<<20-free)
		}
	}
	if err := writeJSON(out, need{total, have, true}); err != nil {
		return err
	}
	progress(have, total)
	asked, listed := make(chan error, 1), false
	go func() { // (thousands of requests: written while the answers already come)
		for _, w := range list {
			b := binary.BigEndian.AppendUint64(binary.BigEndian.AppendUint32(nil, uint32(w.k)), uint64(w.at))
			if _, err := out.Write(b); err != nil {
				asked <- err
				return
			}
		}
		out.Write(binary.BigEndian.AppendUint32(nil, endOfList))
		asked <- out.Flush()
	}()
	for _, w := range list {
		f := &m.Files[w.k]
		if err := p.one(in, f, w.k, w.at, buf, func(n int64) {
			if have += n; time.Since(last) > tick {
				last = time.Now()
				progress(have, total)
				if !listed {
					select {
					case err := <-asked:
						asked <- err
						listed = err == nil
					default:
					}
				}
				if listed { // (the PC shows it; a dead connection is seen by the reads)
					out.Write(binary.BigEndian.AppendUint64(binary.BigEndian.AppendUint32(nil, inPlace), uint64(have)))
					out.Flush()
				}
			}
		}); err != nil {
			p.save(true)
			return err
		}
	}
	p.save(true)
	if err := <-asked; err != nil {
		return err
	}
	p.clean(names)
	progress(total, total)
	out.Write(binary.BigEndian.AppendUint32(nil, allDone))
	if err := out.Flush(); err != nil {
		return err
	}
	answer(in) // (without it, everything is there all the same)
	return nil
}

// answer: waits a moment for the PC's last word, or for its end
func answer(in io.Reader) {
	c := make(chan struct{})
	go func() { io.ReadFull(in, make([]byte, 4)); close(c) }()
	select {
	case <-c:
	case <-time.After(2 * time.Second):
	}
}

// part: a file on its way, named after its content: a changed one starts again
func (p *Phone) part(f *File) string { return p.at(f.Path) + "." + f.Hash[:8] + ".part" }

func (p *Phone) one(in io.Reader, f *File, k int, at int64, buf []byte, count func(int64)) error {
	var head struct {
		K uint32
		N uint64
	}
	if err := binary.Read(in, binary.BigEndian, &head); err != nil {
		return err
	}
	if head.N == ^uint64(0) {
		return fmt.Errorf("%s: %w", f.Path, ErrChanged)
	}
	if int(head.K) != k || head.N != uint64(f.Size-at) {
		return errors.New("bad answer")
	}
	part := p.part(f)
	if err := os.MkdirAll(filepath.Dir(part), 0o770); err != nil {
		return err
	}
	o, err := os.OpenFile(part, os.O_RDWR|os.O_CREATE, 0o660)
	if err != nil {
		return err
	}
	defer o.Close()
	h := sha256.New()
	if at > 0 { // (the part that came before)
		if n, err := io.CopyBuffer(struct{ io.Writer }{h}, io.LimitReader(o, at), buf); err != nil || n != at {
			return fmt.Errorf("%s: cannot read what came before (%v)", f.Path, err)
		}
	}
	if err := copyCount(o, h, in, f.Size-at, buf, count); err != nil {
		return err
	}
	if err := o.Close(); err != nil {
		return err
	}
	if hex.EncodeToString(h.Sum(nil)) != f.Hash {
		os.Remove(part)
		return fmt.Errorf("%s: damaged, asked again", f.Path)
	}
	if err := os.Rename(part, p.at(f.Path)); err != nil {
		return err
	}
	i, err := os.Stat(p.at(f.Path))
	if err != nil {
		return err
	}
	p.got[f.Path] = known{f.Size, i.ModTime().UnixNano(), f.Hash}
	p.save(false)
	return nil
}

func copyCount(o io.Writer, h hash.Hash, in io.Reader, n int64, buf []byte, count func(int64)) error {
	for n > 0 {
		k, err := in.Read(buf[:min(int64(len(buf)), n)])
		if k > 0 {
			if _, e := o.Write(buf[:k]); e != nil {
				return e
			}
			h.Write(buf[:k])
			n -= int64(k)
			count(int64(k))
		} else if err != nil {
			return err
		}
	}
	return nil
}

// clean: what an older version of the game left (only in the folders the PC fills)
func (p *Phone) clean(names map[string]bool) {
	for _, sub := range []string{"img", "romfs", "aoc"} {
		filepath.WalkDir(filepath.Join(p.Dir, "data", sub), func(path string, d os.DirEntry, err error) error {
			if err != nil || d.IsDir() {
				return nil
			}
			if r, err := filepath.Rel(p.Dir, path); err == nil && !names[filepath.ToSlash(r)] {
				os.Remove(path)
			}
			return nil
		})
	}
	if l, err := os.ReadDir(p.Dir); err == nil {
		for _, f := range l {
			if strings.HasPrefix(f.Name(), "libgame.so.") && strings.HasSuffix(f.Name(), ".part") {
				os.Remove(filepath.Join(p.Dir, f.Name()))
			}
		}
	}
	for path := range p.got {
		if !names[path] {
			delete(p.got, path)
		}
	}
	p.save(true)
}
