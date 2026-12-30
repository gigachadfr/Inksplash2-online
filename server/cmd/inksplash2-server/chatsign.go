package main

// The GIFs of Discord messages, for the game's chat. An attachment opens only with a signature that Discord makes and that ends after a
// day; a link copied without it, or yesterday's, is dead. The bot (DISCORD_BOT_TOKEN) asks Discord for a new one, for any
// attachment, and the games load the picture from Discord itself. Without the bot these GIFs do not show.

import (
	"bytes"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"log"
	"net/http"
	"net/url"
	"os"
	"regexp"
	"strconv"
	"strings"
	"sync"
	"time"
)

const (
	signMost  = 500              // addresses remembered
	signPause = 30 * time.Second // before Discord is asked again about one it refused
	signRate  = 60               // questions to Discord per minute,
	signOne   = 20               // and for one player
)

type signedURL struct {
	url   string // "": refused
	until time.Time
}

type chatSigner struct {
	mu    sync.Mutex // (one question at a time: a new message makes everyone's game ask for the same picture)
	known map[string]signedURL
	asked []signAsk
}

type signAsk struct {
	at  time.Time
	pid uint64
}

var signature = regexp.MustCompile(`^ex=([0-9a-f]{1,12})&is=[0-9a-f]{1,12}&hm=[0-9a-f]{16,128}&?$`)

func (s *chatSigner) get(u string, pid uint64) (string, error) {
	s.mu.Lock()
	defer s.mu.Unlock()
	now := time.Now()
	if k, ok := s.known[u]; ok && now.Before(k.until) {
		if k.url == "" {
			return "", errors.New("refused a moment ago")
		}
		return k.url, nil
	}
	for len(s.asked) > 0 && now.Sub(s.asked[0].at) > time.Minute {
		s.asked = s.asked[1:]
	}
	mine := 0
	for _, a := range s.asked {
		if a.pid == pid {
			mine++
		}
	}
	if len(s.asked) >= signRate || mine >= signOne {
		return "", errors.New("too many at once")
	}
	s.asked = append(s.asked, signAsk{now, pid})
	if s.known == nil {
		s.known = map[string]signedURL{}
	}
	for k, v := range s.known { // (the old ones; then any)
		if now.After(v.until) || len(s.known) >= signMost {
			delete(s.known, k)
		}
	}
	signed, until, err := discordSign(u)
	if err != nil {
		s.known[u] = signedURL{until: now.Add(signPause)}
		return "", err
	}
	s.known[u] = signedURL{signed, until.Add(-time.Hour)}
	return signed, nil
}

// discordSign asks Discord for an attachment's address of today.
func discordSign(u string) (string, time.Time, error) {
	token := os.Getenv("DISCORD_BOT_TOKEN")
	if token == "" {
		return "", time.Time{}, errors.New("no bot token")
	}
	body, _ := json.Marshal(map[string][]string{"attachment_urls": {u}})
	req, err := http.NewRequest("POST", discordAPI+"/attachments/refresh-urls", bytes.NewReader(body))
	if err != nil {
		return "", time.Time{}, err
	}
	req.Header.Set("Authorization", "Bot "+token)
	req.Header.Set("Content-Type", "application/json")
	req.Header.Set("User-Agent", "DiscordBot (https://discord.com, 1.0)")
	resp, err := avatarHTTP.Do(req)
	if err != nil {
		return "", time.Time{}, err
	}
	defer resp.Body.Close()
	if resp.StatusCode != 200 {
		return "", time.Time{}, fmt.Errorf("HTTP %d", resp.StatusCode)
	}
	var a struct {
		URLs []struct {
			Refreshed string `json:"refreshed"`
		} `json:"refreshed_urls"`
	}
	if err := json.NewDecoder(io.LimitReader(resp.Body, 1<<16)).Decode(&a); err != nil {
		return "", time.Time{}, err
	}
	if len(a.URLs) != 1 {
		return "", time.Time{}, errors.New("no address")
	}
	q, ok := strings.CutPrefix(a.URLs[0].Refreshed, u+"?")
	m := signature.FindStringSubmatch(q)
	if !ok || m == nil {
		return "", time.Time{}, errors.New("unexpected address")
	}
	ex, _ := strconv.ParseInt(m[1], 16, 64)
	return a.URLs[0].Refreshed, time.Unix(ex, 0), nil
}

// GET /api/chat/media?u=<attachment without its signature>: {"url": the address that opens}
func (h *chatHub) serveSigned(rw http.ResponseWriter, r *http.Request) {
	a := h.w.gameAccount(rw, r)
	if a == nil {
		return
	}
	g := chatGIF{URL: r.URL.Query().Get("u")}
	if u, err := url.Parse(g.URL); err != nil || u.Host != "cdn.discordapp.com" || !g.ok() {
		http.NotFound(rw, r)
		return
	}
	signed, err := h.sign.get(g.URL, uint64(a.PID))
	if err != nil {
		log.Printf("[chat] Discord's signature: %v", err) // (the address is a message's: not in the log)
		http.Error(rw, "not available", http.StatusBadGateway)
		return
	}
	rw.Header().Set("Content-Type", "application/json")
	rw.Header().Set("Cache-Control", "no-store")
	json.NewEncoder(rw).Encode(map[string]string{"url": signed})
}
