package main

// Client of the server's internal API (cmd/inksplash2-server/internal.go). The types mirror its JSON.

import (
	"bytes"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"net/http"
	"time"
)

type apiClient struct {
	base, key string
}

var errNoAccount = errors.New("no account")

type apiError struct {
	Status int
	Code   string // (friend errors: "self", "already"... see commands.go friendErrorsEN)
	Msg    string
}

func (e *apiError) Error() string { return e.Msg }

func (c *apiClient) do(method, path string, body any, out any) error {
	var rd io.Reader
	if body != nil {
		raw, _ := json.Marshal(body)
		rd = bytes.NewReader(raw)
	}
	req, err := http.NewRequest(method, c.base+path, rd)
	if err != nil {
		return err
	}
	req.Header.Set("X-Inksplash-Bot-Key", c.key)
	if body != nil {
		req.Header.Set("Content-Type", "application/json")
	}
	cl := &http.Client{Timeout: 8 * time.Second}
	resp, err := cl.Do(req)
	if err != nil {
		return err
	}
	defer resp.Body.Close()
	raw, _ := io.ReadAll(io.LimitReader(resp.Body, 4<<20))
	if resp.StatusCode != 200 {
		var e struct{ Error, Code string }
		json.Unmarshal(raw, &e)
		if e.Error == "no account" {
			return errNoAccount
		}
		if e.Error == "" {
			e.Error = fmt.Sprintf("HTTP %d", resp.StatusCode)
		}
		return &apiError{resp.StatusCode, e.Code, e.Error}
	}
	if out != nil {
		return json.Unmarshal(raw, out)
	}
	return nil
}

type PlayerView struct {
	Name       string            `json:"name"`
	PID        uint64            `json:"pid"`
	Discord    string            `json:"discord_id"`
	FriendCode string            `json:"friend_code"`
	Status     string            `json:"status"`
	App        map[string]string `json:"app"`
	Activity   string            `json:"activity"`
	Created    time.Time         `json:"created"`
	LastSeen   time.Time         `json:"last_seen"`
	Since      time.Time         `json:"friends_since"`
	At         time.Time         `json:"requested_at"`
	AvatarURL  string            `json:"avatar_url"`
}

type friendsView struct {
	Me       PlayerView   `json:"me"`
	Friends  []PlayerView `json:"friends"`
	Incoming []PlayerView `json:"incoming"`
	Outgoing []PlayerView `json:"outgoing"`
}

type serverStatus struct {
	Version      string    `json:"version"`
	Started      time.Time `json:"started"`
	UptimeSec    int64     `json:"uptime_s"`
	Accounts     int       `json:"accounts"`
	Online       int       `json:"online"`
	Playing      int       `json:"playing"`
	Sessions     int       `json:"sessions"`
	Posts        int       `json:"posts"`
	CrashesToday int       `json:"crashes_today"`
	BCATFiles    int       `json:"bcat_files"`
	DiscordLogin bool      `json:"discord_login"`
}

type Stage struct {
	ID    int64  `json:"id"`
	Name  string `json:"name"`
	Image string `json:"image"` // (site path, /stage/<id>.jpg)
}

// phaseView: a Turf War, Ranked or League period
type phaseView struct {
	Start  time.Time `json:"start"`
	End    time.Time `json:"end"`
	Mode   string    `json:"mode"`
	Stages []Stage   `json:"stages"`
}

type schedule struct {
	Turf   []phaseView `json:"turf"`
	Ranked []phaseView `json:"ranked"`
	League []phaseView `json:"league"`
	Coop   []struct {
		Start   time.Time `json:"start"`
		End     time.Time `json:"end"`
		Stage   Stage     `json:"stage"`
		Weapons []Stage   `json:"weapons"`
	} `json:"coop"`
	Fest *struct {
		ID       int64     `json:"id"`
		Announce time.Time `json:"announce"`
		Start    time.Time `json:"start"`
		End      time.Time `json:"end"`
		Result   time.Time `json:"result"`
		Teams    []struct {
			Name  string `json:"name"`
			Color string `json:"color"`
		} `json:"teams"`
		Mode  string `json:"mode"`
		Stage *Stage `json:"special_stage"`
		State string `json:"state"`
	} `json:"festival"`
}

func (c *apiClient) status() (st serverStatus, err error) {
	err = c.do("GET", "/internal/status", nil, &st)
	return
}
func (c *apiClient) schedule() (s schedule, err error) {
	err = c.do("GET", "/internal/schedule", nil, &s)
	return
}

// festVotes: the current Splatfest's player teams (server festvotes.go)
type festVotes struct {
	Festival int64 `json:"festival"`
	Votes    []struct {
		Discord string `json:"discord"`
		Team    int    `json:"team"`
	} `json:"votes"`
}

func (c *apiClient) festVotes() (v festVotes, err error) {
	err = c.do("GET", "/internal/festvotes", nil, &v)
	return
}
func (c *apiClient) online() (v []PlayerView, err error) {
	err = c.do("GET", "/internal/online", nil, &v)
	return
}
func (c *apiClient) friends(discord string) (v friendsView, err error) {
	err = c.do("GET", "/internal/friends/"+discord, nil, &v)
	return
}
func (c *apiClient) player(discord string) (v PlayerView, friends int, err error) {
	var out struct {
		Player  PlayerView `json:"player"`
		Friends int        `json:"friends"`
	}
	err = c.do("GET", "/internal/player/"+discord, nil, &out)
	return out.Player, out.Friends, err
}

// news: an announcement for the launchers' notifications.
func (c *apiClient) news(title, text string) error {
	return c.do("POST", "/internal/news", map[string]string{"title": title, "text": text}, nil)
}

// friendOp: request / accept / decline / remove. to is a Discord id, or code a friend code.
func (c *apiClient) friendOp(op, from, to, code string) (result string, other PlayerView, err error) {
	var out struct {
		Result string     `json:"result"`
		Other  PlayerView `json:"other"`
	}
	err = c.do("POST", "/internal/friends/"+op, map[string]string{"from": from, "to": to, "code": code}, &out)
	return out.Result, out.Other, err
}
