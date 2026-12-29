package main

import (
	"bytes"
	"context"
	"crypto/rand"
	"crypto/sha256"
	"encoding/hex"
	"errors"
	"net/http"
	"net/http/httptest"
	"net/netip"
	"os"
	"path/filepath"
	"strings"
	"sync/atomic"
	"testing"
	"time"

	"inksplash2/server/send"
)

func none(string) []netip.Addr { return nil } // (tests ask nobody outside)

func fakeGame(t *testing.T, big int) (game, lib string) {
	game = t.TempDir()
	lib = filepath.Join(t.TempDir(), "libgame.so")
	put := func(p string, n int) {
		b := make([]byte, n)
		rand.Read(b)
		os.MkdirAll(filepath.Dir(p), 0o755)
		if err := os.WriteFile(p, b, 0o644); err != nil {
			t.Fatal(err)
		}
	}
	put(filepath.Join(game, "data/img/main.bin"), 300000)
	put(filepath.Join(game, "data/romfs/Model/a b é.szs"), big)
	put(filepath.Join(game, "data/romfs/empty"), 0)
	for k := range 300 {
		put(filepath.Join(game, "data/romfs/Many", hex.EncodeToString([]byte{byte(k), byte(k >> 8)})), 100+k*37)
	}
	put(filepath.Join(game, "data/aoc/1/x.bin"), 70000)
	put(lib, 500000)
	return
}

func sameTree(t *testing.T, game, lib, phone string) {
	t.Helper()
	n := 0
	filepath.WalkDir(filepath.Join(game, "data"), func(p string, d os.DirEntry, _ error) error {
		if d.IsDir() {
			return nil
		}
		r, _ := filepath.Rel(game, p)
		a, _ := os.ReadFile(p)
		b, err := os.ReadFile(filepath.Join(phone, r))
		if err != nil || !bytes.Equal(a, b) {
			t.Fatalf("%s differs (%v)", r, err)
		}
		n++
		return nil
	})
	a, _ := os.ReadFile(lib)
	b, _ := os.ReadFile(filepath.Join(phone, "libgame.so"))
	if n < 300 || !bytes.Equal(a, b) {
		t.Fatalf("libgame.so differs, or %d files only", n)
	}
	filepath.WalkDir(phone, func(p string, d os.DirEntry, _ error) error {
		if strings.HasSuffix(p, ".part") {
			t.Errorf("%s is left", p)
		}
		return nil
	})
}

type sendRun struct {
	t         *testing.T
	srv       *httptest.Server
	cred      string
	game, lib string
	code      chan string
	ways      atomic.Value
	stop      context.CancelFunc
	done      chan error
}

func (r *sendRun) host() {
	var ctx context.Context
	ctx, r.stop = context.WithTimeout(context.Background(), 25*time.Second)
	m, err := send.Scan(r.game, r.lib, filepath.Join(r.t.TempDir(), "hashes.json"), 1, nil)
	if err != nil {
		r.t.Fatal(err)
	}
	r.code, r.done = make(chan string, 9), make(chan error, 1)
	cred := r.cred // (r.cred is another player's for a moment)
	h := &send.Host{API: send.API{Base: r.srv.URL, Cred: func() string { return cred }, HTTP: r.srv.Client()}, Name: "PC", Files: m,
		Event: func(k, v string) {
			if k == "code" {
				r.code <- v
			}
		}, Progress: func(a, b int64) {}}
	done := r.done
	go func() { done <- h.Run(ctx) }()
}

func (r *sendRun) phone(dir string, direct bool, abi int, progress send.Progress) (*send.Get, *atomic.Value) {
	way := &atomic.Value{}
	way.Store("")
	if progress == nil {
		progress = func(a, b int64) {}
	}
	return &send.Get{API: send.API{Base: r.srv.URL, Cred: func() string { return r.cred }, HTTP: r.srv.Client()}, Resolve: none, NoDirect: !direct,
		Phone: &send.Phone{Dir: dir, State: dir + "-state", Name: "Phone", ABI: abi},
		Event: func(k, v string) {
			if k == "way" {
				way.Store(v)
			}
		}, Checking: func(a, b int64) {}, Progress: progress}, way
}

func TestSendGame(t *testing.T) {
	_, srv, creds := appServer(t)
	defer srv.Close()
	send.ForTests()
	was := relayRate
	relayRate = 1 << 30
	defer func() { relayRate = was }()
	var a, b string
	for _, c := range creds {
		if a == "" {
			a = c
		} else if b == "" {
			b = c
		}
	}
	ctx, stop := context.WithTimeout(context.Background(), 25*time.Second)
	defer stop()
	for _, direct := range []bool{true, false} {
		game, lib := fakeGame(t, 80<<20)
		r := &sendRun{t: t, srv: srv, cred: a, game: game, lib: lib}
		r.host()
		code := <-r.code
		dir := filepath.Join(t.TempDir(), "game")
		// a wrong code, and the right one from another account
		g, _ := r.phone(dir, direct, 1, nil)
		if err := g.Run(ctx, "ZZZZZZ"); !errors.Is(err, send.ErrCode) {
			t.Fatalf("wrong code: %v", err)
		}
		r.cred = b
		if err := g.Run(ctx, code); !errors.Is(err, send.ErrCode) {
			t.Fatalf("another account: %v", err)
		}
		r.cred = a
		// the app is closed in the middle, then goes on without the code
		half, cut := context.WithCancel(ctx)
		g, _ = r.phone(dir, direct, 1, func(have, total int64) {
			if have > total/3 {
				cut()
			}
		})
		if err := g.Run(half, strings.ToLower(code)); err == nil && half.Err() != nil {
			t.Log("(too fast to be cut)")
		}
		cut()
		var least int64 = -1
		g, way := r.phone(dir, direct, 1, func(have, total int64) {
			if least < 0 {
				least = have
			}
		})
		if _, err := os.Stat(filepath.Join(dir+"-state", "session.json")); err == nil {
			if err := g.Run(ctx, ""); err != nil {
				t.Fatalf("second part: %v", err)
			}
			if least <= 0 {
				t.Error("the second part started from nothing")
			}
			if want := map[bool]string{true: "direct", false: "relay"}[direct]; way.Load() != want {
				t.Errorf("way %v, not %s", way.Load(), want)
			}
		}
		if err := <-r.done; err != nil {
			t.Fatalf("PC: %v", err)
		}
		sameTree(t, game, lib, dir)
		// an update: one file changed, one gone: only that much is sent
		os.WriteFile(lib, bytes.Repeat([]byte("new"), 70000), 0o644)
		os.Remove(filepath.Join(game, "data/romfs/empty"))
		r.host()
		var first, last int64 = -1, 0
		g, _ = r.phone(dir, direct, 1, func(have, total int64) {
			if first < 0 {
				first = have
			}
			last = total
		})
		if err := g.Run(ctx, <-r.code); err != nil {
			t.Fatal(err)
		}
		if err := <-r.done; err != nil {
			t.Fatal(err)
		}
		if last-first != 210000 {
			t.Errorf("the update sent %d bytes, not 210000", last-first)
		}
		sameTree(t, game, lib, dir)
		if _, err := os.Stat(filepath.Join(dir, "data/romfs/empty")); err == nil {
			t.Error("a file of the older version is left")
		}
		// an app of another version
		r.host()
		g, _ = r.phone(dir, direct, 2, nil)
		if err := g.Run(ctx, <-r.code); !errors.Is(err, send.ErrABI) {
			t.Fatalf("other version: %v", err)
		}
		if err := <-r.done; !errors.Is(err, send.ErrABI) {
			t.Fatalf("PC, other version: %v", err)
		}
		// a second PC: the first one stops, and says why
		r.host()
		one := r.done
		<-r.code
		r.host()
		<-r.code
		if err := <-one; !errors.Is(err, send.ErrReplaced) {
			t.Fatalf("a second PC: %v", err)
		}
		select {
		case err := <-r.done:
			t.Fatalf("the second PC stopped too: %v", err)
		case <-time.After(300 * time.Millisecond):
		}
		r.stop()
	}
}

// What a device says is only seen by the same player's other one, and codes cannot be guessed at length.
func TestSendRights(t *testing.T) {
	_, srv, creds := appServer(t)
	defer srv.Close()
	var a, b string
	for _, c := range creds {
		if a == "" {
			a = c
		} else if b == "" {
			b = c
		}
	}
	post := func(cred, path, body string) int {
		req, _ := http.NewRequest("POST", srv.URL+path, strings.NewReader(body))
		req.Header.Set("X-Inksplash-Credential", cred)
		resp, err := srv.Client().Do(req)
		if err != nil {
			t.Fatal(err)
		}
		resp.Body.Close()
		return resp.StatusCode
	}
	h := sha256.Sum256([]byte("x"))
	pub := hex.EncodeToString(h[:])
	if c := post("", "/api/app/send", `{"pub":"`+pub+`"}`); c != 401 {
		t.Errorf("no account: %d", c)
	}
	if c := post(a, "/api/app/send", `{"pub":"short"}`); c != 400 {
		t.Errorf("bad fingerprint: %d", c)
	}
	if c := post(a, "/api/app/send/0123", `{"pub":"`+pub+`"}`); c != 404 {
		t.Errorf("no such session: %d", c)
	}
	for range 10 {
		if c := post(b, "/api/app/send/join", `{"code":"AAAAAA","pub":"`+pub+`"}`); c != 404 {
			t.Errorf("wrong code: %d", c)
		}
	}
	if c := post(b, "/api/app/send/join", `{"code":"AAAAAA","pub":"`+pub+`"}`); c != 429 {
		t.Errorf("the eleventh try: %d", c)
	}
}
