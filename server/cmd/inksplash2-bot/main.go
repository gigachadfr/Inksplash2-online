// Inksplash2 Discord bot: a status message kept up to date (services, machine, players), the updates channel
// (announcements on request, automatic ones for each new client version and each Splatfest step), and slash
// commands (friends, who is online, rotations, profiles). It talks to the server's internal API (loopback,
// internal.go) and runs as its own service so it can report the server as down.
//
//	inksplash2-bot [-env FILE] [-state FILE]                     run the bot
//	inksplash2-bot [-env FILE] announce -title T -file F [-ping]  post an announcement in the updates channel
//
// Environment (the server's env file): DISCORD_BOT_TOKEN, DISCORD_GUILD_ID, BOT_STATUS_CHANNEL, BOT_UPDATES_CHANNEL,
// BOT_ADMIN_ROLE, INKSPLASH_BOT_KEY, INKSPLASH_BASE_URL; optional INKSPLASH_INTERNAL (default http://127.0.0.1:8651),
// BOT_STATUS_EVERY (seconds, default 60), BOT_REPO (default gigachadfr/Inksplash2-online).
package main

import (
	"bufio"
	"encoding/json"
	"flag"
	"log"
	"os"
	"os/signal"
	"path/filepath"
	"strconv"
	"strings"
	"sync"
	"syscall"
	"time"

	"github.com/bwmarrin/discordgo"
)

type config struct {
	token, guild, statusCh, updatesCh, adminRole string
	festRole                                     string // (mentioned when a festival's vote opens: BOT_FEST_ROLE)
	apiKey, apiBase, site, repo                  string
	statusEvery                                  time.Duration
}

type botState struct {
	StatusMsg  string                `json:"status_message"`
	FestKey    string                `json:"festival_step"`             // "<id>:<state>" last announced
	FestEvents map[string]*festEvent `json:"festival_events,omitempty"` // festival id -> Discord event (festevents.go)
	FestRoles  map[string]*festRoles `json:"festival_roles,omitempty"`  // festival id -> team roles (festroles.go)
}

type bot struct {
	cfg   config
	dg    *discordgo.Session
	api   *apiClient
	mu    sync.Mutex
	state botState
	path  string
	cpu   cpuSampler
}

// loadEnv: KEY=VALUE lines (the systemd EnvironmentFile format), without overriding variables already set.
func loadEnv(path string) {
	f, err := os.Open(path)
	if err != nil {
		log.Fatalf("env file: %v", err)
	}
	defer f.Close()
	sc := bufio.NewScanner(f)
	for sc.Scan() {
		line := strings.TrimSpace(sc.Text())
		if line == "" || line[0] == '#' {
			continue
		}
		k, v, ok := strings.Cut(line, "=")
		if !ok {
			continue
		}
		k, v = strings.TrimSpace(k), strings.Trim(strings.TrimSpace(v), `"'`)
		if _, set := os.LookupEnv(k); !set {
			os.Setenv(k, v)
		}
	}
}

func readConfig() config {
	c := config{token: os.Getenv("DISCORD_BOT_TOKEN"), guild: os.Getenv("DISCORD_GUILD_ID"),
		statusCh: os.Getenv("BOT_STATUS_CHANNEL"), updatesCh: os.Getenv("BOT_UPDATES_CHANNEL"),
		adminRole: os.Getenv("BOT_ADMIN_ROLE"), festRole: os.Getenv("BOT_FEST_ROLE"), apiKey: os.Getenv("INKSPLASH_BOT_KEY"),
		apiBase: os.Getenv("INKSPLASH_INTERNAL"), site: strings.TrimRight(os.Getenv("INKSPLASH_BASE_URL"), "/"),
		repo: os.Getenv("BOT_REPO"), statusEvery: 60 * time.Second}
	if c.apiBase == "" {
		c.apiBase = "http://127.0.0.1:8651"
	}
	if c.repo == "" {
		c.repo = "gigachadfr/Inksplash2-online"
	}
	if c.site == "" {
		c.site = "https://splat.giga-chad.eu"
	}
	if n, err := strconv.Atoi(os.Getenv("BOT_STATUS_EVERY")); err == nil && n >= 15 {
		c.statusEvery = time.Duration(n) * time.Second
	}
	if c.token == "" {
		log.Fatal("DISCORD_BOT_TOKEN is not set")
	}
	return c
}

func (b *bot) loadState() {
	if raw, err := os.ReadFile(b.path); err == nil {
		json.Unmarshal(raw, &b.state)
	}
}

func (b *bot) saveState() {
	b.mu.Lock()
	raw, _ := json.MarshalIndent(b.state, "", " ")
	b.mu.Unlock()
	tmp := b.path + ".tmp"
	if os.WriteFile(tmp, raw, 0o600) == nil {
		os.Rename(tmp, b.path)
	}
}

func main() {
	envFile := flag.String("env", "", "env file to read (KEY=VALUE lines, e.g. ~/inksplash2/inksplash2.env)")
	statePath := flag.String("state", "bot-state.json", "where the bot keeps its message ids and last announcements")
	flag.Parse()
	if *envFile != "" {
		loadEnv(*envFile)
	}
	cfg := readConfig()
	dg, err := discordgo.New("Bot " + cfg.token)
	if err != nil {
		log.Fatal(err)
	}
	b := &bot{cfg: cfg, dg: dg, api: &apiClient{base: cfg.apiBase, key: cfg.apiKey}, path: *statePath}
	if p, err := filepath.Abs(*statePath); err == nil {
		b.path = p
	}
	b.loadState()

	if flag.NArg() > 0 && flag.Arg(0) == "announce" {
		b.cmdAnnounce(flag.Args()[1:])
		return
	}
	if flag.NArg() > 0 && flag.Arg(0) == "dm" {
		b.cmdDM(flag.Args()[1:])
		return
	}

	dg.Identify.Intents = discordgo.IntentsGuilds
	dg.AddHandler(func(s *discordgo.Session, r *discordgo.Ready) {
		log.Printf("[bot] connected as %s", r.User.Username)
		s.UpdateCustomStatus("splat.giga-chad.eu")
		go b.checkEventPermission(r.User.ID)
	})
	dg.AddHandler(b.onInteraction)
	if err := dg.Open(); err != nil {
		log.Fatalf("gateway: %v", err)
	}
	defer dg.Close()
	if err := b.registerCommands(); err != nil {
		log.Printf("[bot] slash commands: %v", err)
	}

	go b.statusLoop()
	go b.updatesLoop()

	sig := make(chan os.Signal, 1)
	signal.Notify(sig, syscall.SIGINT, syscall.SIGTERM)
	<-sig
	log.Printf("[bot] stopping")
}
