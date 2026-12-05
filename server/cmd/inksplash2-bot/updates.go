package main

// The updates channel (BOT_UPDATES_CHANNEL):
//   - announcements on request: "inksplash2-bot -env FILE announce -title T -file message.md [-ping] [-color hex]",
//     or /annonce (admin role);
//   - every 5 minutes: tools/install/manifest.json on the repo's main branch. When it changes (a new client build for
//     the launcher and update.bat), a "new version" message with the commit titles since the last one announced;
//   - Splatfest steps from the schedules (announced, started, results); "announced" (the vote opens) mentions
//     BOT_FEST_ROLE. Discord server events for the festivals: festevents.go.
// The state (manifest hash, last commit, last Splatfest step) is in the state file; the first run only records it.

import (
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"flag"
	"fmt"
	"io"
	"log"
	"net/http"
	"os"
	"strconv"
	"strings"
	"time"

	"github.com/bwmarrin/discordgo"
)

func httpGet(url string, limit int64) ([]byte, error) {
	req, _ := http.NewRequest("GET", url, nil)
	req.Header.Set("User-Agent", "inksplash2-bot")
	if strings.Contains(url, "api.github.com") {
		req.Header.Set("Accept", "application/vnd.github+json")
	}
	cl := &http.Client{Timeout: 15 * time.Second}
	resp, err := cl.Do(req)
	if err != nil {
		return nil, err
	}
	defer resp.Body.Close()
	if resp.StatusCode != 200 {
		return nil, fmt.Errorf("%s: HTTP %d", url, resp.StatusCode)
	}
	return io.ReadAll(io.LimitReader(resp.Body, limit))
}

type commit struct {
	SHA    string `json:"sha"`
	URL    string `json:"html_url"`
	Commit struct {
		Message string `json:"message"`
	} `json:"commit"`
}

// commitsSince: commits on main newer than last (newest first, at most 15 kept for the message).
func (b *bot) commitsSince(last string) ([]commit, string, error) {
	raw, err := httpGet("https://api.github.com/repos/"+b.cfg.repo+"/commits?sha=main&per_page=40", 4<<20)
	if err != nil {
		return nil, "", err
	}
	var all []commit
	if err := json.Unmarshal(raw, &all); err != nil || len(all) == 0 {
		return nil, "", fmt.Errorf("commits: %v", err)
	}
	var out []commit
	for _, c := range all {
		if c.SHA == last {
			break
		}
		out = append(out, c)
	}
	return out, all[0].SHA, nil
}

func (b *bot) checkManifest() {
	// tools/install/manifest.json (launcher installs and windows/setup.py); windows/manifest.json before the launcher
	raw, err := httpGet("https://raw.githubusercontent.com/"+b.cfg.repo+"/main/tools/install/manifest.json", 1<<20)
	if err != nil {
		raw, err = httpGet("https://raw.githubusercontent.com/"+b.cfg.repo+"/main/windows/manifest.json", 1<<20)
	}
	if err != nil {
		log.Printf("[updates] manifest: %v", err)
		return
	}
	sum := sha256.Sum256(raw)
	h := hex.EncodeToString(sum[:])
	b.mu.Lock()
	prev, last := b.state.ManifestHash, b.state.LastCommit
	b.mu.Unlock()
	if h == prev {
		return
	}
	commits, head, err := b.commitsSince(last)
	if err != nil {
		log.Printf("[updates] %v", err)
		return
	}
	if prev != "" {
		var lines []string
		for i, c := range commits {
			if i == 15 {
				lines = append(lines, fmt.Sprintf("… and %d more", len(commits)-15))
				break
			}
			title, _, _ := strings.Cut(c.Commit.Message, "\n")
			if len(title) > 110 {
				title = title[:107] + "…"
			}
			lines = append(lines, fmt.Sprintf("• [`%s`](%s) %s", c.SHA[:7], c.URL, title))
		}
		desc := "A new version of the game is available.\n**Launcher:** click **Mettre à jour** on the home page (or Outils → Mettre à jour). " +
			"**Older Windows install:** run `update.bat`.\n"
		if len(lines) > 0 {
			desc += "\n**Changes**\n" + strings.Join(lines, "\n")
		}
		if len(desc) > 4000 {
			desc = desc[:3990] + "…"
		}
		e := &discordgo.MessageEmbed{Title: "🆕 New client version", Description: desc, Color: 0xc6f432,
			URL: "https://github.com/" + b.cfg.repo, Timestamp: time.Now().Format(time.RFC3339)}
		if _, err := b.dg.ChannelMessageSendEmbed(b.cfg.updatesCh, e); err != nil {
			log.Printf("[updates] post: %v", err)
			return
		}
		log.Printf("[updates] new client version announced (%d commits)", len(commits))
	} else {
		log.Printf("[updates] manifest recorded (first run, no announcement)")
	}
	b.mu.Lock()
	b.state.ManifestHash, b.state.LastCommit = h, head
	b.mu.Unlock()
	b.saveState()
}

func hexColor(s string) int {
	v, _ := strconv.ParseUint(strings.TrimPrefix(s, "#"), 16, 32)
	return int(v)
}

func (b *bot) checkFestival() {
	sc, err := b.api.schedule()
	if err != nil || sc.Fest == nil || len(sc.Fest.Teams) < 2 {
		return
	}
	f := sc.Fest
	key := fmt.Sprintf("%d:%s", f.ID, f.State)
	b.mu.Lock()
	prev := b.state.FestKey
	b.mu.Unlock()
	if key == prev {
		return
	}
	var title, desc string
	vs := fmt.Sprintf("**%s** vs **%s**", f.Teams[0].Name, f.Teams[1].Name)
	switch f.State {
	case "announced":
		title = "🎉 Splatfest announced!"
		desc = fmt.Sprintf("%s\nStarts <t:%d:F> (<t:%d:R>), ends <t:%d:F>.\nGo vote in the game!", vs, f.Start.Unix(), f.Start.Unix(), f.End.Unix())
	case "running":
		title = "🎆 The Splatfest has started!"
		desc = fmt.Sprintf("%s\nIt ends <t:%d:R>.", vs, f.End.Unix())
		if f.Stage != nil {
			desc += "\nSpecial stage: **" + f.Stage.Name + "**"
		}
	case "results":
		title = "🏆 Splatfest results"
		desc = vs + "\nThe results are out in the game."
	}
	// (the first run, or a step that does not get a message: only recorded; a past festival is never announced)
	if title != "" && prev != "" && f.State != "past" {
		e := &discordgo.MessageEmbed{Title: title, Description: desc, Color: hexColor(f.Teams[0].Color), URL: b.cfg.site + "/festival",
			Timestamp: time.Now().Format(time.RFC3339)}
		msg := &discordgo.MessageSend{Embeds: []*discordgo.MessageEmbed{e}, AllowedMentions: &discordgo.MessageAllowedMentions{}}
		if f.State == "announced" { // (the vote opens: the festival role is mentioned, and the Discord event linked)
			if u := b.festEventURL(f.ID); u != "" {
				e.Description += "\n[Discord event](" + u + ")"
			}
			if b.cfg.festRole != "" {
				msg.Content = "<@&" + b.cfg.festRole + "> the vote is open!"
				msg.AllowedMentions.Roles = []string{b.cfg.festRole}
			}
		}
		if _, err := b.dg.ChannelMessageSendComplex(b.cfg.updatesCh, msg); err != nil {
			log.Printf("[updates] festival: %v", err)
			return
		}
	}
	b.mu.Lock()
	b.state.FestKey = key
	b.mu.Unlock()
	b.saveState()
}

func (b *bot) updatesLoop() {
	if b.cfg.updatesCh == "" {
		return
	}
	for {
		b.checkManifest()
		b.checkFestival()
		b.checkFestEvents()
		time.Sleep(5 * time.Minute)
	}
}

// announce: the embed for a message written on request. Markdown body; a first "# title" line is used as title when
// -title is not given.
type multiFlag []string

func (m *multiFlag) String() string     { return strings.Join(*m, ",") }
func (m *multiFlag) Set(v string) error { *m = append(*m, v); return nil }

func announceEmbed(title, body string, color int) *discordgo.MessageEmbed {
	body = strings.TrimSpace(body)
	if title == "" && strings.HasPrefix(body, "# ") {
		first, rest, _ := strings.Cut(body, "\n")
		title, body = strings.TrimPrefix(first, "# "), strings.TrimSpace(rest)
	}
	if len(body) > 4000 {
		body = body[:3990] + "…"
	}
	if color == 0 {
		color = 0xff4fa3
	}
	return &discordgo.MessageEmbed{Title: "📣 " + title, Description: body, Color: color, Timestamp: time.Now().Format(time.RFC3339)}
}

func (b *bot) cmdAnnounce(args []string) {
	fs := flag.NewFlagSet("announce", flag.ExitOnError)
	title := fs.String("title", "", "title (default: the file's first '# ' line)")
	var files multiFlag
	fs.Var(&files, "file", "message (Markdown); - for stdin; several -file: one embed each, in one message")
	channel := fs.String("channel", "", "channel id (default BOT_UPDATES_CHANNEL)")
	plain := fs.Bool("plain", false, "no 📣 before the titles (rules, info messages)")
	ping := fs.Bool("ping", false, "mention @everyone")
	mention := fs.String("mention", "", "role id to mention (only that role is pinged)")
	color := fs.String("color", "", "embed colour, hex (default pink)")
	fs.Parse(args)
	ch := *channel
	if ch == "" {
		ch = b.cfg.updatesCh
	}
	if ch == "" {
		log.Fatal("no -channel and BOT_UPDATES_CHANNEL is not set")
	}
	if len(files) == 0 {
		files = multiFlag{"-"}
	}
	msg := &discordgo.MessageSend{}
	for k, f := range files {
		var raw []byte
		var err error
		if f == "-" {
			raw, err = io.ReadAll(os.Stdin)
		} else {
			raw, err = os.ReadFile(f)
		}
		if err != nil || len(strings.TrimSpace(string(raw))) == 0 {
			log.Fatalf("message %s: %v (empty?)", f, err)
		}
		t := ""
		if k == 0 {
			t = *title
		}
		e := announceEmbed(t, string(raw), hexColor(*color))
		if *plain {
			e.Title = strings.TrimPrefix(e.Title, "📣 ")
		}
		msg.Embeds = append(msg.Embeds, e)
	}
	msg.AllowedMentions = &discordgo.MessageAllowedMentions{} // (nothing pinged unless asked)
	if *ping {
		msg.Content = "@everyone"
		msg.AllowedMentions = &discordgo.MessageAllowedMentions{Parse: []discordgo.AllowedMentionType{discordgo.AllowedMentionTypeEveryone}}
	}
	if *mention != "" {
		if _, err := strconv.ParseUint(*mention, 10, 64); err != nil {
			log.Fatalf("-mention: not a role id: %q", *mention)
		}
		msg.Content = strings.TrimSpace(msg.Content + " <@&" + *mention + ">")
		msg.AllowedMentions.Roles = append(msg.AllowedMentions.Roles, *mention)
	}
	m, err := b.dg.ChannelMessageSendComplex(ch, msg)
	if err != nil {
		log.Fatalf("post: %v", err)
	}
	fmt.Printf("posted: message %s\n", m.ID)
}
