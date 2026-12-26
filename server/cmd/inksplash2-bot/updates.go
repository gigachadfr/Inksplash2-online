package main

// The updates channel (BOT_UPDATES_CHANNEL):
//   - announcements on request: "inksplash2-bot -env FILE announce -title T -file message.md [-ping] [-color hex]",
//     or /announce (admin role); the game's releases are announced this way, by hand (no automatic "new version" post);
//   - Splatfest steps from the schedules (announced, started, results); "announced" (the vote opens) mentions
//     BOT_FEST_ROLE. Discord server events for the festivals: festevents.go.
// The state (last Splatfest step, festival events) is in the state file; the first run only records it.

import (
	"flag"
	"fmt"
	"io"
	"log"
	"os"
	"regexp"
	"strconv"
	"strings"
	"time"

	"github.com/bwmarrin/discordgo"
)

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
		desc = fmt.Sprintf("%s\nStarts <t:%d:F> (<t:%d:R>), ends <t:%d:F>.\nGo vote in the game! You get your team's role here "+
			"the next time you play online (it goes away 2 days after the Splatfest).", vs, f.Start.Unix(), f.Start.Unix(), f.End.Unix())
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
		b.checkFestival()
		b.checkFestEvents()
		b.checkFestRoles()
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

var (
	mdLink = regexp.MustCompile(`\[([^\]]*)\]\([^)]*\)`)
	mdMark = regexp.MustCompile("(?m)^#+ +|^> ?|^-# +|\\*\\*|__|~~|`")
	mdTag  = regexp.MustCompile(`<(@&?|#|a?:\w+:)\d+>`)
)

// newsText: the same announcement for the launchers' notifications: no Markdown, the first lines only.
func newsText(title, body string) (string, string) {
	e := announceEmbed(title, body, 0)
	plain := func(s string) string {
		return strings.TrimSpace(mdMark.ReplaceAllString(mdTag.ReplaceAllString(mdLink.ReplaceAllString(s, "$1"), ""), ""))
	}
	var lines []string
	n := 0
	for _, l := range strings.Split(plain(e.Description), "\n") {
		l = strings.TrimSpace(l)
		if l == "" {
			continue
		}
		if r := []rune(l); n+len(r) > 260 {
			if len(lines) == 0 {
				lines = append(lines, string(r[:min(len(r), 259)])+"…")
			}
			break
		}
		lines = append(lines, l)
		n += len([]rune(l))
	}
	return plain(strings.TrimPrefix(e.Title, "📣 ")), strings.Join(lines, "\n")
}

func (b *bot) cmdAnnounce(args []string) {
	fs := flag.NewFlagSet("announce", flag.ExitOnError)
	noLauncher := fs.Bool("no-launcher", false, "only on Discord: not in the launchers' notifications")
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
	var newsTitle, newsBody string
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
			newsTitle, newsBody = newsText(t, string(raw))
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
	if ch == b.cfg.updatesCh && !*plain && !*noLauncher && newsTitle != "" { // (rules and other channels: Discord only)
		if err := b.api.news(newsTitle, newsBody); err != nil {
			log.Printf("the launchers did not get it: %v", err)
		}
	}
}

// cmdDM: "inksplash2-bot -env ... dm -to <Discord user id> [-text ...]" sends one private message (text from -text or
// stdin) and exits; for scripts on the server (e.g. ~/oracle/retry.sh when an Oracle instance is created).
func (b *bot) cmdDM(args []string) {
	fs := flag.NewFlagSet("dm", flag.ExitOnError)
	to := fs.String("to", "", "Discord user id")
	text := fs.String("text", "", "message (default: stdin)")
	fs.Parse(args)
	msg := *text
	if msg == "" {
		raw, err := io.ReadAll(os.Stdin)
		if err != nil {
			log.Fatal(err)
		}
		msg = string(raw)
	}
	msg = strings.TrimSpace(msg)
	if *to == "" || msg == "" {
		log.Fatal("dm: -to and a message are needed")
	}
	ch, err := b.dg.UserChannelCreate(*to)
	if err == nil {
		_, err = b.dg.ChannelMessageSend(ch.ID, msg)
	}
	if err != nil {
		log.Fatalf("dm to %s: %v (DMs closed?)", *to, err)
	}
	log.Printf("dm sent to %s", *to)
}
