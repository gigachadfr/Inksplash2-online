package main

// Slash commands (registered on DISCORD_GUILD_ID, so they appear at once):
//   /friend add|accept|decline|remove|list|requests|code      friend lists (the game sees only accepted friends)
//   /online /rotation /salmon /splatfest /profile /status      server information
//   /announce (BOT_ADMIN_ROLE)                                 a message in the updates channel
// Texts are in English (the server's own error texts are French, for the website: mapped by code, friendError).
// A friend request also sends the asked player a DM with Accept / Decline buttons (custom ids "fr:<op>:<asker id>").

import (
	"errors"
	"fmt"
	"log"
	"strings"
	"time"

	"github.com/bwmarrin/discordgo"
)

func (b *bot) registerCommands() error {
	member := func(desc string, required bool) *discordgo.ApplicationCommandOption {
		return &discordgo.ApplicationCommandOption{Type: discordgo.ApplicationCommandOptionUser, Name: "member", Description: desc, Required: required}
	}
	sub := func(name, desc string, opts ...*discordgo.ApplicationCommandOption) *discordgo.ApplicationCommandOption {
		return &discordgo.ApplicationCommandOption{Type: discordgo.ApplicationCommandOptionSubCommand, Name: name, Description: desc, Options: opts}
	}
	adminPerm := int64(discordgo.PermissionManageMessages)
	cmds := []*discordgo.ApplicationCommand{
		{Name: "friend", Description: "Your Inksplash2 friends (the ones you see and join in the game)", Options: []*discordgo.ApplicationCommandOption{
			sub("add", "Send a friend request", member("The player to add", false),
				&discordgo.ApplicationCommandOption{Type: discordgo.ApplicationCommandOptionString, Name: "code", Description: "Or their friend code (SW-1234-5678-9012)"}),
			sub("accept", "Accept a request", member("Who asked you", true)),
			sub("decline", "Decline a request (or cancel yours)", member("The player", true)),
			sub("remove", "Remove a friend", member("The friend to remove", true)),
			sub("list", "Your friends and what they are doing"),
			sub("requests", "Requests received and sent"),
			sub("code", "Your friend code"),
		}},
		{Name: "online", Description: "Who is playing right now"},
		{Name: "rotation", Description: "Turf War stages now and next"},
		{Name: "salmon", Description: "Salmon Run: stage, weapons and times"},
		{Name: "splatfest", Description: "The current or announced Splatfest"},
		{Name: "profile", Description: "A player's profile", Options: []*discordgo.ApplicationCommandOption{member("The player (you by default)", false)}},
		{Name: "status", Description: "Inksplash2 server status"},
		{Name: "announce", Description: "Post an announcement in the updates channel (admin)", DefaultMemberPermissions: &adminPerm,
			Options: []*discordgo.ApplicationCommandOption{
				{Type: discordgo.ApplicationCommandOptionString, Name: "title", Description: "Title", Required: true},
				{Type: discordgo.ApplicationCommandOptionString, Name: "text", Description: "Text (\\n for a line break)", Required: true},
				{Type: discordgo.ApplicationCommandOptionBoolean, Name: "ping", Description: "Mention @everyone"},
			}},
	}
	app := b.dg.State.User.ID
	_, err := b.dg.ApplicationCommandBulkOverwrite(app, b.cfg.guild, cmds)
	return err
}

func ephemeral(s *discordgo.Session, i *discordgo.InteractionCreate, content string, embeds ...*discordgo.MessageEmbed) {
	err := s.InteractionRespond(i.Interaction, &discordgo.InteractionResponse{Type: discordgo.InteractionResponseChannelMessageWithSource,
		Data: &discordgo.InteractionResponseData{Content: content, Embeds: embeds, Flags: discordgo.MessageFlagsEphemeral,
			AllowedMentions: &discordgo.MessageAllowedMentions{}}})
	if err != nil {
		log.Printf("[bot] respond: %v", err)
	}
}

func public(s *discordgo.Session, i *discordgo.InteractionCreate, embeds ...*discordgo.MessageEmbed) {
	err := s.InteractionRespond(i.Interaction, &discordgo.InteractionResponse{Type: discordgo.InteractionResponseChannelMessageWithSource,
		Data: &discordgo.InteractionResponseData{Embeds: embeds, AllowedMentions: &discordgo.MessageAllowedMentions{}}})
	if err != nil {
		log.Printf("[bot] respond: %v", err)
	}
}

func interactionUser(i *discordgo.InteractionCreate) *discordgo.User {
	if i.Member != nil && i.Member.User != nil {
		return i.Member.User
	}
	return i.User
}

func (b *bot) noAccount(who string) string {
	if who == "" {
		return "You don't have an Inksplash2 account yet: sign in once from the game launcher (Play.bat / inksplash2.sh) or on " + b.cfg.site + "."
	}
	return who + " doesn't have an Inksplash2 account yet (they need to sign in once from the game launcher)."
}

func (b *bot) apiFail(s *discordgo.Session, i *discordgo.InteractionCreate, err error) {
	var ae *apiError
	if errors.As(err, &ae) {
		ephemeral(s, i, "❌ "+friendError(ae))
		return
	}
	if errors.Is(err, errNoAccount) {
		ephemeral(s, i, b.noAccount(""))
		return
	}
	log.Printf("[bot] api: %v", err)
	ephemeral(s, i, "❌ The game server is not answering right now.")
}

func statusIcon(st string) string {
	switch st {
	case "playing":
		return "🟣"
	case "online":
		return "🟢"
	}
	return "⚫"
}

func playerLine(p PlayerView) string {
	who := p.Name
	if p.Discord != "" {
		who += " (<@" + p.Discord + ">)"
	}
	line := statusIcon(p.Status) + " **" + who + "** · " + activityEN(p.Status)
	if p.Status == "offline" && !p.LastSeen.IsZero() {
		line += fmt.Sprintf(" · seen <t:%d:R>", p.LastSeen.Unix())
	}
	return line
}

func (b *bot) onInteraction(s *discordgo.Session, i *discordgo.InteractionCreate) {
	switch i.Type {
	case discordgo.InteractionApplicationCommand:
		b.onCommand(s, i)
	case discordgo.InteractionMessageComponent:
		b.onButton(s, i)
	}
}

func (b *bot) onCommand(s *discordgo.Session, i *discordgo.InteractionCreate) {
	d := i.ApplicationCommandData()
	u := interactionUser(i)
	if u == nil {
		return
	}
	switch d.Name {
	case "friend":
		b.cmdFriend(s, i, u, d.Options[0])
	case "online":
		v, err := b.api.online()
		if err != nil {
			b.apiFail(s, i, err)
			return
		}
		e := &discordgo.MessageEmbed{Title: fmt.Sprintf("🦑 %d player(s) online", len(v)), Color: colGreen}
		var lines []string
		for _, p := range v {
			lines = append(lines, playerLine(p))
		}
		if len(lines) == 0 {
			lines = []string{"Nobody right now."}
		}
		e.Description = strings.Join(lines, "\n")
		public(s, i, e)
	case "rotation", "salmon", "splatfest":
		sc, err := b.api.schedule()
		if err != nil {
			b.apiFail(s, i, err)
			return
		}
		switch d.Name {
		case "rotation":
			public(s, i, b.turfEmbeds(sc)...)
		case "salmon":
			public(s, i, b.coopEmbed(sc))
		default:
			if e := b.festEmbed(sc); e != nil {
				public(s, i, e)
			} else {
				ephemeral(s, i, "No Splatfest running or announced.")
			}
		}
	case "profile":
		target := u
		if len(d.Options) > 0 {
			target = d.Options[0].UserValue(s)
		}
		p, n, err := b.api.player(target.ID)
		if errors.Is(err, errNoAccount) {
			who := ""
			if target.ID != u.ID {
				who = "<@" + target.ID + ">"
			}
			ephemeral(s, i, b.noAccount(who))
			return
		}
		if err != nil {
			b.apiFail(s, i, err)
			return
		}
		e := &discordgo.MessageEmbed{Title: p.Name, Color: 0xc6f432, URL: b.cfg.site + "/profil/" + fmt.Sprint(p.PID),
			Fields: []*discordgo.MessageEmbedField{
				{Name: "Status", Value: statusIcon(p.Status) + " " + activityEN(p.Status), Inline: true},
				{Name: "Friends", Value: fmt.Sprint(n), Inline: true},
				{Name: "Friend code", Value: "`" + p.FriendCode + "`", Inline: true},
				{Name: "Joined", Value: fmt.Sprintf("<t:%d:D>", p.Created.Unix()), Inline: true},
			}}
		if !p.LastSeen.IsZero() && p.Status == "offline" {
			e.Fields = append(e.Fields, &discordgo.MessageEmbedField{Name: "Last seen", Value: fmt.Sprintf("<t:%d:R>", p.LastSeen.Unix()), Inline: true})
		}
		if p.AvatarURL != "" {
			e.Thumbnail = &discordgo.MessageEmbedThumbnail{URL: p.AvatarURL}
		}
		public(s, i, e)
	case "status":
		ephemeral(s, i, "", b.statusEmbed())
	case "announce":
		if !b.isAdmin(i) {
			ephemeral(s, i, "Admins only.")
			return
		}
		var title, text string
		ping := false
		for _, o := range d.Options {
			switch o.Name {
			case "title":
				title = o.StringValue()
			case "text":
				text = strings.ReplaceAll(o.StringValue(), `\n`, "\n")
			case "ping":
				ping = o.BoolValue()
			}
		}
		msg := &discordgo.MessageSend{Embeds: []*discordgo.MessageEmbed{announceEmbed(title, text, 0)}}
		if ping {
			msg.Content = "@everyone"
			msg.AllowedMentions = &discordgo.MessageAllowedMentions{Parse: []discordgo.AllowedMentionType{discordgo.AllowedMentionTypeEveryone}}
		}
		if _, err := s.ChannelMessageSendComplex(b.cfg.updatesCh, msg); err != nil {
			ephemeral(s, i, "❌ "+err.Error())
			return
		}
		note := ""
		if err := b.api.news(newsText(title, text)); err != nil {
			log.Printf("announce: launchers: %v", err)
			note = " (not sent to the launchers: " + err.Error() + ")"
		}
		ephemeral(s, i, "✅ Announcement posted in <#"+b.cfg.updatesCh+">."+note)
	}
}

func (b *bot) isAdmin(i *discordgo.InteractionCreate) bool {
	if i.Member == nil {
		return false
	}
	if i.Member.Permissions&discordgo.PermissionAdministrator != 0 {
		return true
	}
	for _, r := range i.Member.Roles {
		if r == b.cfg.adminRole && r != "" {
			return true
		}
	}
	return false
}

func (b *bot) cmdFriend(s *discordgo.Session, i *discordgo.InteractionCreate, u *discordgo.User, o *discordgo.ApplicationCommandInteractionDataOption) {
	var target *discordgo.User
	code := ""
	for _, opt := range o.Options {
		switch opt.Name {
		case "member":
			target = opt.UserValue(s)
		case "code":
			code = opt.StringValue()
		}
	}
	switch o.Name {
	case "list", "requests", "code":
		v, err := b.api.friends(u.ID)
		if err != nil {
			b.apiFail(s, i, err)
			return
		}
		switch o.Name {
		case "code":
			ephemeral(s, i, "Your friend code: **`"+v.Me.FriendCode+"`**\nGive it to someone so they can add you with `/friend add code:` or on the website.")
		case "list":
			e := &discordgo.MessageEmbed{Title: fmt.Sprintf("Your friends (%d)", len(v.Friends)), Color: colGreen}
			var lines []string
			for _, p := range v.Friends {
				lines = append(lines, playerLine(p))
			}
			if len(lines) == 0 {
				lines = []string{"No friends yet: `/friend add`."}
			}
			e.Description = truncate(strings.Join(lines, "\n"), 4000)
			ephemeral(s, i, "", e)
		default:
			var in, out []string
			for _, p := range v.Incoming {
				in = append(in, fmt.Sprintf("• **%s** <t:%d:R>", mentionName(p), p.At.Unix()))
			}
			for _, p := range v.Outgoing {
				out = append(out, fmt.Sprintf("• **%s** <t:%d:R>", mentionName(p), p.At.Unix()))
			}
			e := &discordgo.MessageEmbed{Title: "Friend requests", Color: 0xff4fa3, Fields: []*discordgo.MessageEmbedField{
				{Name: fmt.Sprintf("Received (%d)", len(in)), Value: orNone(in) + "\n`/friend accept` or `/friend decline`"},
				{Name: fmt.Sprintf("Sent (%d)", len(out)), Value: orNone(out)}}}
			ephemeral(s, i, "", e)
		}
		return
	}
	if target == nil && (o.Name != "add" || code == "") {
		ephemeral(s, i, "Pick a member (or give a friend code for `/friend add`).")
		return
	}
	op := map[string]string{"add": "request", "accept": "accept", "decline": "decline", "remove": "remove"}[o.Name]
	to := ""
	if target != nil {
		to = target.ID
		code = ""
	}
	res, other, err := b.api.friendOp(op, u.ID, to, code)
	if errors.Is(err, errNoAccount) {
		ephemeral(s, i, b.noAccount(""))
		return
	}
	if err != nil {
		b.apiFail(s, i, err)
		return
	}
	switch res {
	case "sent":
		ephemeral(s, i, "📨 Request sent to **"+mentionName(other)+"**.")
		b.dmRequest(u, other)
	case "accepted":
		ephemeral(s, i, "🤝 You and **"+mentionName(other)+"** are now friends! You will see each other in the game.")
		b.dmText(other.Discord, "🤝 You and **"+u.Username+"** are now friends on Inksplash2.")
	case "declined":
		ephemeral(s, i, "Request removed.")
	case "removed":
		ephemeral(s, i, "**"+other.Name+"** was removed from your friends.")
	}
}

func mentionName(p PlayerView) string {
	if p.Discord != "" {
		return p.Name + " (<@" + p.Discord + ">)"
	}
	return p.Name
}

func orNone(l []string) string {
	if len(l) == 0 {
		return "None"
	}
	return truncate(strings.Join(l, "\n"), 1000)
}

func truncate(s string, n int) string {
	if len(s) <= n {
		return s
	}
	return s[:n-1] + "…"
}

func (b *bot) dmText(discordID, text string) {
	if discordID == "" {
		return
	}
	ch, err := b.dg.UserChannelCreate(discordID)
	if err == nil {
		_, err = b.dg.ChannelMessageSend(ch.ID, text)
	}
	if err != nil {
		log.Printf("[bot] DM to %s: %v (DMs closed?)", discordID, err)
	}
}

// dmRequest: the asked player gets a DM with buttons (if their DMs are open; otherwise /ami demandes and the site).
func (b *bot) dmRequest(from *discordgo.User, to PlayerView) {
	if to.Discord == "" {
		return
	}
	ch, err := b.dg.UserChannelCreate(to.Discord)
	if err != nil {
		return
	}
	_, err = b.dg.ChannelMessageSendComplex(ch.ID, &discordgo.MessageSend{
		Content: "📨 **" + from.Username + "** wants to be your friend on Inksplash2.",
		Components: []discordgo.MessageComponent{discordgo.ActionsRow{Components: []discordgo.MessageComponent{
			discordgo.Button{Label: "Accept", Style: discordgo.SuccessButton, CustomID: "fr:accept:" + from.ID},
			discordgo.Button{Label: "Decline", Style: discordgo.DangerButton, CustomID: "fr:decline:" + from.ID},
		}}},
	})
	if err != nil {
		log.Printf("[bot] DM request to %s: %v (DMs closed?)", to.Discord, err)
	}
}

func (b *bot) onButton(s *discordgo.Session, i *discordgo.InteractionCreate) {
	parts := strings.Split(i.MessageComponentData().CustomID, ":")
	u := interactionUser(i)
	if len(parts) != 3 || parts[0] != "fr" || u == nil {
		return
	}
	res, other, err := b.api.friendOp(parts[1], u.ID, parts[2], "")
	text := ""
	switch {
	case err != nil:
		text = "❌ " + errText(err)
		if errors.Is(err, errNoAccount) {
			text = b.noAccount("")
		}
	case res == "accepted":
		text = "🤝 You and **" + other.Name + "** are now friends!"
		b.dmText(other.Discord, "🤝 **"+u.Username+"** accepted your friend request on Inksplash2.")
	default:
		text = "Request from **" + other.Name + "** declined."
	}
	s.InteractionRespond(i.Interaction, &discordgo.InteractionResponse{Type: discordgo.InteractionResponseUpdateMessage,
		Data: &discordgo.InteractionResponseData{Content: text, Components: []discordgo.MessageComponent{}}})
}

// ---- rotation embeds

func span(a, b time.Time) string {
	if b.IsZero() {
		return fmt.Sprintf("since <t:%d:d>", a.Unix())
	}
	return fmt.Sprintf("<t:%d:f> → <t:%d:f>", a.Unix(), b.Unix())
}

// turfEmbeds: the rotation, with the current stages' pictures. Embeds sharing the same URL are shown by Discord as
// one message with an image gallery (up to 4).
func (b *bot) turfEmbeds(sc schedule) []*discordgo.MessageEmbed {
	e := b.turfEmbed(sc)
	out := []*discordgo.MessageEmbed{e}
	if len(sc.Turf) == 0 {
		return out
	}
	for k, st := range sc.Turf[0].Stages {
		if st.Image == "" {
			continue
		}
		img := &discordgo.MessageEmbedImage{URL: b.cfg.site + st.Image}
		if k == 0 && e.Image == nil {
			e.Image = img
			continue
		}
		out = append(out, &discordgo.MessageEmbed{URL: e.URL, Image: img})
	}
	return out
}

func (b *bot) turfEmbed(sc schedule) *discordgo.MessageEmbed {
	e := &discordgo.MessageEmbed{Title: "🗺️ Rotations", Color: 0xc6f432, URL: b.cfg.site + "/rotations"}
	for k, p := range sc.Turf {
		name := "Now"
		if k > 0 {
			name = "Next"
		}
		var st []string
		for _, s := range p.Stages {
			st = append(st, s.Name)
		}
		e.Fields = append(e.Fields, &discordgo.MessageEmbedField{Name: name + " · " + p.Mode,
			Value: "**" + strings.Join(st, "** and **") + "**\n" + span(p.Start, p.End)})
	}
	if f := sc.Fest; f != nil && f.State == "running" {
		e.Fields = append([]*discordgo.MessageEmbedField{{Name: "🎆 Splatfest running", Value: f.Teams[0].Name + " vs " + f.Teams[1].Name}}, e.Fields...)
	}
	// Ranked and League: the current phase of each (as the players' games drew them: server ranked.go)
	for _, k := range []struct {
		name string
		ph   []phaseView
	}{{"🏆 Ranked", sc.Ranked}, {"🤝 League", sc.League}} {
		if len(k.ph) == 0 {
			continue
		}
		p := k.ph[0]
		var st []string
		for _, s := range p.Stages {
			st = append(st, s.Name)
		}
		e.Fields = append(e.Fields, &discordgo.MessageEmbedField{Name: k.name + " · " + p.Mode,
			Value: "**" + strings.Join(st, "** and **") + "**\n" + span(p.Start, p.End)})
	}
	if len(sc.Ranked) == 0 {
		e.Footer = &discordgo.MessageEmbedFooter{Text: "Ranked and League: shown as soon as a player has played online with the latest version"}
	}
	return e
}

func (b *bot) coopEmbed(sc schedule) *discordgo.MessageEmbed {
	e := &discordgo.MessageEmbed{Title: "🐟 Salmon Run", Color: 0xff7a00, URL: b.cfg.site + "/rotations"}
	now := time.Now()
	for k, p := range sc.Coop {
		if k == 3 {
			break
		}
		name := "Next shift"
		if !p.Start.After(now) {
			name = fmt.Sprintf("🟢 Open · closes <t:%d:R>", p.End.Unix())
		} else {
			name += fmt.Sprintf(" · <t:%d:R>", p.Start.Unix())
		}
		var w []string
		for _, x := range p.Weapons {
			w = append(w, x.Name)
		}
		e.Fields = append(e.Fields, &discordgo.MessageEmbedField{Name: name,
			Value: "**" + p.Stage.Name + "**\n" + strings.Join(w, " · ") + "\n" + span(p.Start, p.End)})
	}
	if len(e.Fields) == 0 {
		e.Description = "No shift scheduled."
	} else if img := sc.Coop[0].Stage.Image; img != "" {
		e.Image = &discordgo.MessageEmbedImage{URL: b.cfg.site + img}
	}
	return e
}

func (b *bot) festEmbed(sc schedule) *discordgo.MessageEmbed {
	f := sc.Fest
	if f == nil || len(f.Teams) < 2 || f.State == "past" || f.State == "upcoming" {
		return nil
	}
	state := map[string]string{"announced": fmt.Sprintf("Announced · starts <t:%d:R>", f.Start.Unix()),
		"running": fmt.Sprintf("🎆 Running · ends <t:%d:R>", f.End.Unix()), "counting": "Counting the votes…",
		"results": "Results out in the game"}[f.State]
	e := &discordgo.MessageEmbed{Title: "🎉 Splatfest: " + f.Teams[0].Name + " vs " + f.Teams[1].Name, Color: hexColor(f.Teams[0].Color),
		URL: b.cfg.site + "/festival", Description: state,
		Fields: []*discordgo.MessageEmbedField{
			{Name: "Starts", Value: fmt.Sprintf("<t:%d:F>", f.Start.Unix()), Inline: true},
			{Name: "Ends", Value: fmt.Sprintf("<t:%d:F>", f.End.Unix()), Inline: true},
		}}
	if f.Stage != nil {
		e.Fields = append(e.Fields, &discordgo.MessageEmbedField{Name: "Special stage", Value: f.Stage.Name, Inline: true})
	}
	return e
}

// activityEN: the player's state in English (the server's own text is French, for the website)
func activityEN(status string) string {
	switch status {
	case "playing":
		return "Playing"
	case "online":
		return "Online"
	}
	return "Offline"
}

// friendError / errText: the server's friend errors by code (its texts are French, for the website)
var friendErrorsEN = map[string]string{
	"self": "That's you.", "already": "You are already friends.", "pending": "Request already sent.",
	"too_many": "Too many pending requests.", "full": "Friend list full.", "no_request": "No request from this player.",
	"not_friend": "Not in your friends.", "not_found": "Player not found (they need to sign in to the server once).",
}

func friendError(ae *apiError) string {
	if t, ok := friendErrorsEN[ae.Code]; ok {
		return t
	}
	return ae.Msg
}

func errText(err error) string {
	var ae *apiError
	if errors.As(err, &ae) {
		return friendError(ae)
	}
	if errors.Is(err, errNoAccount) {
		return "You don't have an Inksplash2 account yet."
	}
	return "The game server is not answering right now."
}
