package main

// Profile images: the game asks the friends service for each friend's (Friend::GetProfileImage: a JPEG). The player's Discord avatar
// (the default Discord avatar without one; a plain colour for local accounts), 256x256.
//
// Discord drops a picture's address when its owner changes avatar, and accounts only learn the new one at the next sign-in: on
// 2026-12-23, 9 of the 15 stored addresses were dead and those friends showed as a plain colour. So the bot (DISCORD_BOT_TOKEN) asks
// Discord for the current avatar every few hours, and the last good picture stays in <data>/avatars/<nsa>.jpg.

import (
	"bytes"
	"encoding/json"
	"errors"
	"fmt"
	"hash/fnv"
	"image"
	"image/color"
	"image/draw"
	"image/jpeg"
	_ "image/png"
	"io"
	"log"
	"net/http"
	"os"
	"path/filepath"
	"strconv"
	"strings"
	"sync"
	"time"
)

const avatarEvery = 6 * time.Hour

var (
	discordAPI = "https://discord.com/api/v10" // (tests)
	discordCDN = "https://cdn.discordapp.com"
	avatarHTTP = &http.Client{Timeout: 10 * time.Second}
	avatarMu   sync.Mutex // one refresh at a time
)

func (s *Store) avatarPath(nsa string) string { return filepath.Join(s.dir, "avatars", nsa+".jpg") }

// SetAvatar records a player's current Discord avatar hash.
func (s *Store) SetAvatar(nsa, hash string) error {
	s.mu.Lock()
	defer s.mu.Unlock()
	a := s.byNSA[nsa]
	if a == nil || a.Avatar == hash {
		return nil
	}
	a.Avatar = hash
	return s.saveLocked()
}

// avatarJPEG: the kept picture; without one it is fetched now.
func (w *Web) avatarJPEG(a *Account) []byte {
	if b, err := os.ReadFile(w.store.avatarPath(a.NSAID)); err == nil && len(b) > 4 {
		return b
	}
	w.refreshAvatar(*a)
	if b, err := os.ReadFile(w.store.avatarPath(a.NSAID)); err == nil && len(b) > 4 {
		return b
	}
	return encodeAvatar(nil, a.NSAID) // (not kept: tried again at the next request)
}

// refreshAvatar updates the kept picture; on any failure the one there stays.
func (w *Web) refreshAvatar(a Account) {
	id, ok := strings.CutPrefix(a.DiscordID, "discord:")
	if !ok {
		return
	}
	avatarMu.Lock()
	defer avatarMu.Unlock()
	hash, err := currentAvatar(id)
	if err != nil {
		hash = a.Avatar
	} else if err := w.store.SetAvatar(a.NSAID, hash); err != nil {
		log.Printf("[avatar] save: %v", err)
	}
	u := ""
	if hash != "" {
		u = discordCDN + "/avatars/" + id + "/" + hash + ".png?size=256"
	} else if n, err := strconv.ParseUint(id, 10, 64); err == nil {
		u = fmt.Sprintf("%s/embed/avatars/%d.png", discordCDN, (n>>22)%6)
	}
	src, err := fetchImage(u)
	if err != nil {
		log.Printf("[avatar] pid %d: %v", a.PID, err)
		return
	}
	path := w.store.avatarPath(a.NSAID)
	if err = os.MkdirAll(filepath.Dir(path), 0o700); err == nil {
		if err = os.WriteFile(path+".tmp", encodeAvatar(src, a.NSAID), 0o600); err == nil {
			err = os.Rename(path+".tmp", path)
		}
	}
	if err != nil {
		log.Printf("[avatar] save: %v", err)
	}
}

// avatarLoop keeps every player's picture current.
func (w *Web) avatarLoop() {
	for {
		for _, a := range w.store.All() {
			if strings.HasPrefix(a.DiscordID, "discord:") {
				w.refreshAvatar(a)
				time.Sleep(2 * time.Second) // (Discord's rate limits)
			}
		}
		time.Sleep(avatarEvery)
	}
}

// currentAvatar: the avatar hash Discord has now for a user ("" = none set).
func currentAvatar(id string) (string, error) {
	token := os.Getenv("DISCORD_BOT_TOKEN")
	if token == "" {
		return "", errors.New("no bot token")
	}
	req, err := http.NewRequest("GET", discordAPI+"/users/"+id, nil)
	if err != nil {
		return "", err
	}
	req.Header.Set("Authorization", "Bot "+token)
	req.Header.Set("User-Agent", "DiscordBot (https://discord.com, 1.0)")
	resp, err := avatarHTTP.Do(req)
	if err != nil {
		return "", err
	}
	defer resp.Body.Close()
	if resp.StatusCode != 200 {
		return "", fmt.Errorf("user: HTTP %d", resp.StatusCode)
	}
	var u struct {
		ID     string `json:"id"`
		Avatar string `json:"avatar"`
	}
	if err := json.NewDecoder(io.LimitReader(resp.Body, 1<<20)).Decode(&u); err != nil {
		return "", err
	}
	if u.ID != id {
		return "", errors.New("user: unexpected answer")
	}
	return u.Avatar, nil
}

func fetchImage(u string) (image.Image, error) {
	resp, err := avatarHTTP.Get(u)
	if err != nil {
		return nil, err
	}
	defer resp.Body.Close()
	if resp.StatusCode != 200 {
		return nil, fmt.Errorf("picture: HTTP %d", resp.StatusCode)
	}
	img, _, err := image.Decode(io.LimitReader(resp.Body, 4<<20))
	return img, err
}

// encodeAvatar: 256x256 JPEG of src, or a plain colour of the account without one.
func encodeAvatar(src image.Image, nsa string) []byte {
	const S = 256
	dst := image.NewRGBA(image.Rect(0, 0, S, S))
	if src != nil {
		b := src.Bounds()
		for y := 0; y < S; y++ {
			for x := 0; x < S; x++ {
				c := color.RGBAModel.Convert(src.At(b.Min.X+x*b.Dx()/S, b.Min.Y+y*b.Dy()/S)).(color.RGBA)
				// transparent pixels (round avatars) over white (RGBA is premultiplied)
				w := 255 - c.A
				dst.Set(x, y, color.RGBA{c.R + w, c.G + w, c.B + w, 255})
			}
		}
	} else {
		h := fnv.New32a()
		h.Write([]byte(nsa))
		v := h.Sum32()
		draw.Draw(dst, dst.Bounds(), &image.Uniform{color.RGBA{uint8(v), uint8(v >> 8), uint8(v >> 16), 255}}, image.Point{}, draw.Src)
	}
	var buf bytes.Buffer
	jpeg.Encode(&buf, dst, &jpeg.Options{Quality: 88})
	return buf.Bytes()
}
