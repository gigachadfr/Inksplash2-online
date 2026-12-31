package main

// -agent: stays open for the launcher (baseline/inksplash2-runtime/launcher/net.cpp) and carries its requests to the server,
// with the player's credential, compressed; what the server says is unchanged comes from the copy kept on disk (-cache).
//
// One request per line on the standard input, JSON:
//
//	{"id":N,"m":"GET","p":"/api/app/...","c":1|2,"b":"body","f":"file to write","u":"file to send","h":{"Header":"value"}}
//
// c 1: the answer is kept (ETag); c 2: the copy kept, if any, is given at once, then the server's answer. Answers, one line each,
// in the order they come: "ID STATUS FLAG JSON", FLAG "s" the copy (another line follows), "=" unchanged, "-" otherwise;
// STATUS 0: the server could not be reached. The program ends with its input. Only addresses of this server under /api/ are asked.

import (
	"bufio"
	"bytes"
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"fmt"
	"io"
	"net/http"
	"os"
	"path/filepath"
	"strings"
	"sync"
	"time"
)

type agentRequest struct {
	ID     uint64            `json:"id"`
	Method string            `json:"m"`
	Path   string            `json:"p"`
	Cached int               `json:"c"`
	Body   string            `json:"b"`
	File   string            `json:"f"`
	Upload string            `json:"u"`
	Head   map[string]string `json:"h"`
}

const agentMaxJSON = 32 << 20
const agentMaxFile = 64 << 20

func runAgent() {
	if *cache != "" {
		os.MkdirAll(*cache, 0o700)
		cleanCache(*cache, 60*24*time.Hour)
	}
	var out sync.Mutex
	answer := func(id uint64, status int, flag byte, body []byte) {
		if len(body) == 0 {
			body = []byte("null")
		}
		var one bytes.Buffer // (one line)
		if json.Compact(&one, body) != nil {
			one.Reset()
			one.WriteString("null")
		}
		out.Lock()
		defer out.Unlock()
		fmt.Fprintf(os.Stdout, "%d %d %c %s\n", id, status, flag, one.Bytes())
	}
	room := make(chan struct{}, 8) // (requests at once; the feed waits apart)
	in := bufio.NewReaderSize(os.Stdin, 1<<16)
	for {
		line, err := in.ReadBytes('\n')
		if len(bytes.TrimSpace(line)) > 0 {
			var q agentRequest
			if json.Unmarshal(line, &q) == nil {
				go func() {
					if !strings.HasPrefix(q.Path, "/api/app/feed") {
						room <- struct{}{}
						defer func() { <-room }()
					}
					agentDo(q, answer)
				}()
			}
		}
		if err != nil { // (the launcher has gone)
			return
		}
	}
}

func agentCredential() string { // (read each time: the account may sign in or out meanwhile)
	b, _ := os.ReadFile(filepath.Join(*state, "credential"))
	return string(bytes.TrimSpace(b))
}

func agentDo(q agentRequest, answer func(uint64, int, byte, []byte)) {
	if !strings.HasPrefix(q.Path, "/api/app/") && q.Path != "/api/telemetry" || strings.Contains(q.Path, "..") {
		answer(q.ID, 400, '-', nil)
		return
	}
	cred := agentCredential()
	var body io.Reader
	if q.Upload != "" {
		b, err := os.ReadFile(q.Upload)
		if err != nil {
			answer(q.ID, 400, '-', nil)
			return
		}
		body = bytes.NewReader(b)
	} else if q.Body != "" {
		body = strings.NewReader(q.Body)
	}
	req, err := http.NewRequest(q.Method, *server+q.Path, body)
	if err != nil {
		answer(q.ID, 400, '-', nil)
		return
	}
	if q.Path == "/api/telemetry" {
		cred = "" // (never with an account)
	} else if cred != "" {
		req.Header.Set("X-Inksplash-Credential", cred)
	}
	req.Header.Set("User-Agent", "Inksplash2-Launcher")
	for k, v := range q.Head {
		req.Header.Set(k, v)
	}
	// the copy kept: one per address and account
	kept, tag := "", ""
	var old []byte
	if q.Cached > 0 && *cache != "" && q.File == "" {
		h := sha256.Sum256([]byte(*server + "\n" + cred + "\n" + q.Path))
		kept = filepath.Join(*cache, hex.EncodeToString(h[:12])+".json")
		if b, err := os.ReadFile(kept); err == nil {
			if t, data, ok := bytes.Cut(b, []byte("\n")); ok && json.Valid(data) {
				tag, old = string(t), data
			}
		}
		if old != nil {
			req.Header.Set("If-None-Match", tag)
			if q.Cached == 2 {
				answer(q.ID, 200, 's', old)
			}
		}
	}
	c := *client
	if q.Upload != "" || q.File != "" {
		c.Timeout = 20 * time.Minute // (a mod of 30 MB on a slow line)
	}
	resp, err := c.Do(req)
	if err != nil {
		answer(q.ID, 0, '-', nil)
		return
	}
	defer resp.Body.Close()
	if resp.StatusCode == http.StatusNotModified && old != nil {
		now := time.Now()
		os.Chtimes(kept, now, now) // (still in use)
		if q.Cached == 2 {
			answer(q.ID, 200, '=', nil)
		} else {
			answer(q.ID, 200, '-', old)
		}
		return
	}
	if q.File != "" && resp.StatusCode == 200 {
		err := saveFile(q.File, io.LimitReader(resp.Body, agentMaxFile+1), resp.ContentLength, resp.Header.Get("X-Inksplash-SHA256"))
		if err != nil {
			answer(q.ID, 0, '-', nil)
			return
		}
		answer(q.ID, 200, '-', nil)
		return
	}
	b, err := io.ReadAll(io.LimitReader(resp.Body, agentMaxJSON))
	if err != nil {
		answer(q.ID, 0, '-', nil)
		return
	}
	if !json.Valid(b) { // (an error page of the tunnel)
		status := resp.StatusCode
		if status >= 500 || status == 200 {
			status = 0
		}
		answer(q.ID, status, '-', nil)
		return
	}
	if kept != "" && resp.StatusCode == 200 {
		if t := resp.Header.Get("ETag"); t != "" {
			writeAtomic(kept, append([]byte(t+"\n"), b...))
		}
	}
	answer(q.ID, resp.StatusCode, '-', b)
}

func writeAtomic(path string, b []byte) error {
	f, err := os.CreateTemp(filepath.Dir(path), ".tmp-*")
	if err != nil {
		return err
	}
	_, err = f.Write(b)
	if e := f.Close(); err == nil {
		err = e
	}
	if err == nil {
		err = os.Rename(f.Name(), path)
	}
	if err != nil {
		os.Remove(f.Name())
	}
	return err
}

// saveFile: the whole file or nothing
func saveFile(path string, r io.Reader, size int64, sum string) error {
	os.MkdirAll(filepath.Dir(path), 0o700)
	b, err := io.ReadAll(r)
	if err != nil {
		return err
	}
	if len(b) > agentMaxFile || (size >= 0 && int64(len(b)) != size) {
		return io.ErrUnexpectedEOF
	}
	if h := sha256.Sum256(b); sum != "" && hex.EncodeToString(h[:]) != sum {
		return io.ErrUnexpectedEOF
	}
	return writeAtomic(path, b)
}

// cleanCache: what has not been used for a while goes (answers, pictures)
func cleanCache(dir string, age time.Duration) {
	files, _ := os.ReadDir(dir)
	for _, f := range files {
		if i, err := f.Info(); err == nil && i.Mode().IsRegular() && time.Since(i.ModTime()) > age {
			os.Remove(filepath.Join(dir, f.Name()))
		}
	}
}
