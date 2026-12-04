package main

// Slash commands (registered on DISCORD_GUILD_ID, so they appear at once):
//   /ami ajouter|accepter|refuser|retirer|liste|demandes|code   friend lists (the game sees only accepted friends)
//   /enligne /rotation /saumon /festival /profil /statut        server information
//   /annonce (BOT_ADMIN_ROLE)                                    a message in the updates channel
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
		return &discordgo.ApplicationCommandOption{Type: discordgo.ApplicationCommandOptionUser, Name: "membre", Description: desc, Required: required}
	}
	sub := func(name, desc string, opts ...*discordgo.ApplicationCommandOption) *discordgo.ApplicationCommandOption {
		return &discordgo.ApplicationCommandOption{Type: discordgo.ApplicationCommandOptionSubCommand, Name: name, Description: desc, Options: opts}
	}
	adminPerm := int64(discordgo.PermissionManageMessages)
	cmds := []*discordgo.ApplicationCommand{
		{Name: "ami", Description: "Tes amis Inksplash2 (ceux que tu vois et rejoins en jeu)", Options: []*discordgo.ApplicationCommandOption{
			sub("ajouter", "Envoyer une demande d'ami", member("Le joueur à ajouter", false),
				&discordgo.ApplicationCommandOption{Type: discordgo.ApplicationCommandOptionString, Name: "code", Description: "Ou son code ami (SW-1234-5678-9012)"}),
			sub("accepter", "Accepter une demande", member("Qui t'a demandé", true)),
			sub("refuser", "Refuser une demande (ou annuler la tienne)", member("Le joueur", true)),
			sub("retirer", "Retirer un ami", member("L'ami à retirer", true)),
			sub("liste", "Tes amis et ce qu'ils font"),
			sub("demandes", "Demandes reçues et envoyées"),
			sub("code", "Ton code ami"),
		}},
		{Name: "enligne", Description: "Qui joue en ce moment"},
		{Name: "rotation", Description: "Stages de Guerre de territoire en ce moment et ensuite"},
		{Name: "saumon", Description: "Salmon Run : stage, armes et horaires"},
		{Name: "festival", Description: "Le Festival en cours ou annoncé"},
		{Name: "profil", Description: "Profil d'un joueur", Options: []*discordgo.ApplicationCommandOption{member("Le joueur (toi par défaut)", false)}},
		{Name: "statut", Description: "État du serveur Inksplash2"},
		{Name: "annonce", Description: "Publier une annonce dans le channel d'updates (admin)", DefaultMemberPermissions: &adminPerm,
			Options: []*discordgo.ApplicationCommandOption{
				{Type: discordgo.ApplicationCommandOptionString, Name: "titre", Description: "Titre", Required: true},
				{Type: discordgo.ApplicationCommandOptionString, Name: "texte", Description: "Texte (\\n pour un retour à la ligne)", Required: true},
				{Type: discordgo.ApplicationCommandOptionBoolean, Name: "ping", Description: "Mentionner @everyone"},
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
		return "Tu n'as pas encore de compte Inksplash2 : connecte-toi une fois depuis le lanceur du jeu (Play.bat / inksplash2.sh) ou sur " + b.cfg.site + "."
	}
	return who + " n'a pas encore de compte Inksplash2 (il doit se connecter une fois depuis le lanceur du jeu)."
}

func (b *bot) apiFail(s *discordgo.Session, i *discordgo.InteractionCreate, err error) {
	var ae *apiError
	if errors.As(err, &ae) {
		ephemeral(s, i, "❌ "+ae.Msg)
		return
	}
	if errors.Is(err, errNoAccount) {
		ephemeral(s, i, b.noAccount(""))
		return
	}
	log.Printf("[bot] api: %v", err)
	ephemeral(s, i, "❌ Le serveur de jeu ne répond pas pour le moment.")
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
	line := statusIcon(p.Status) + " **" + who + "** · " + p.Activity
	if p.Status == "offline" && !p.LastSeen.IsZero() {
		line += fmt.Sprintf(" · vu <t:%d:R>", p.LastSeen.Unix())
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
	case "ami":
		b.cmdFriend(s, i, u, d.Options[0])
	case "enligne":
		v, err := b.api.online()
		if err != nil {
			b.apiFail(s, i, err)
			return
		}
		e := &discordgo.MessageEmbed{Title: fmt.Sprintf("🦑 %d joueur(s) en ligne", len(v)), Color: colGreen}
		var lines []string
		for _, p := range v {
			lines = append(lines, playerLine(p))
		}
		if len(lines) == 0 {
			lines = []string{"Personne pour le moment."}
		}
		e.Description = strings.Join(lines, "\n")
		public(s, i, e)
	case "rotation", "saumon", "festival":
		sc, err := b.api.schedule()
		if err != nil {
			b.apiFail(s, i, err)
			return
		}
		switch d.Name {
		case "rotation":
			public(s, i, b.turfEmbeds(sc)...)
		case "saumon":
			public(s, i, b.coopEmbed(sc))
		default:
			if e := b.festEmbed(sc); e != nil {
				public(s, i, e)
			} else {
				ephemeral(s, i, "Aucun Festival en cours ou annoncé.")
			}
		}
	case "profil":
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
				{Name: "Statut", Value: statusIcon(p.Status) + " " + p.Activity, Inline: true},
				{Name: "Amis", Value: fmt.Sprint(n), Inline: true},
				{Name: "Code ami", Value: "`" + p.FriendCode + "`", Inline: true},
				{Name: "Inscrit", Value: fmt.Sprintf("<t:%d:D>", p.Created.Unix()), Inline: true},
			}}
		if !p.LastSeen.IsZero() && p.Status == "offline" {
			e.Fields = append(e.Fields, &discordgo.MessageEmbedField{Name: "Vu", Value: fmt.Sprintf("<t:%d:R>", p.LastSeen.Unix()), Inline: true})
		}
		if p.AvatarURL != "" {
			e.Thumbnail = &discordgo.MessageEmbedThumbnail{URL: p.AvatarURL}
		}
		public(s, i, e)
	case "statut":
		ephemeral(s, i, "", b.statusEmbed())
	case "annonce":
		if !b.isAdmin(i) {
			ephemeral(s, i, "Réservé aux admins.")
			return
		}
		var title, text string
		ping := false
		for _, o := range d.Options {
			switch o.Name {
			case "titre":
				title = o.StringValue()
			case "texte":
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
		ephemeral(s, i, "✅ Annonce publiée dans <#"+b.cfg.updatesCh+">.")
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
		case "membre":
			target = opt.UserValue(s)
		case "code":
			code = opt.StringValue()
		}
	}
	switch o.Name {
	case "liste", "demandes", "code":
		v, err := b.api.friends(u.ID)
		if err != nil {
			b.apiFail(s, i, err)
			return
		}
		switch o.Name {
		case "code":
			ephemeral(s, i, "Ton code ami : **`"+v.Me.FriendCode+"`**\nDonne-le à quelqu'un pour qu'il t'ajoute avec `/ami ajouter code:` ou sur le site.")
		case "liste":
			e := &discordgo.MessageEmbed{Title: fmt.Sprintf("Tes amis (%d)", len(v.Friends)), Color: colGreen}
			var lines []string
			for _, p := range v.Friends {
				lines = append(lines, playerLine(p))
			}
			if len(lines) == 0 {
				lines = []string{"Aucun ami pour l'instant : `/ami ajouter`."}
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
			e := &discordgo.MessageEmbed{Title: "Demandes d'ami", Color: 0xff4fa3, Fields: []*discordgo.MessageEmbedField{
				{Name: fmt.Sprintf("Reçues (%d)", len(in)), Value: orNone(in) + "\n`/ami accepter` ou `/ami refuser`"},
				{Name: fmt.Sprintf("Envoyées (%d)", len(out)), Value: orNone(out)}}}
			ephemeral(s, i, "", e)
		}
		return
	}
	if target == nil && (o.Name != "ajouter" || code == "") {
		ephemeral(s, i, "Indique un membre (ou un code ami pour `/ami ajouter`).")
		return
	}
	op := map[string]string{"ajouter": "request", "accepter": "accept", "refuser": "decline", "retirer": "remove"}[o.Name]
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
		ephemeral(s, i, "📨 Demande envoyée à **"+mentionName(other)+"**.")
		b.dmRequest(u, other)
	case "accepted":
		ephemeral(s, i, "🤝 Toi et **"+mentionName(other)+"** êtes maintenant amis ! Vous vous verrez en jeu.")
		b.dmText(other.Discord, "🤝 **"+u.Username+"** et toi êtes maintenant amis sur Inksplash2.")
	case "declined":
		ephemeral(s, i, "Demande supprimée.")
	case "removed":
		ephemeral(s, i, "**"+other.Name+"** a été retiré de tes amis.")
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
		return "Aucune"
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
		Content: "📨 **" + from.Username + "** veut être ton ami sur Inksplash2.",
		Components: []discordgo.MessageComponent{discordgo.ActionsRow{Components: []discordgo.MessageComponent{
			discordgo.Button{Label: "Accepter", Style: discordgo.SuccessButton, CustomID: "fr:accept:" + from.ID},
			discordgo.Button{Label: "Refuser", Style: discordgo.DangerButton, CustomID: "fr:decline:" + from.ID},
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
		text = "❌ " + err.Error()
		if errors.Is(err, errNoAccount) {
			text = b.noAccount("")
		}
	case res == "accepted":
		text = "🤝 Toi et **" + other.Name + "** êtes maintenant amis !"
		b.dmText(other.Discord, "🤝 **"+u.Username+"** a accepté ta demande d'ami sur Inksplash2.")
	default:
		text = "Demande de **" + other.Name + "** refusée."
	}
	s.InteractionRespond(i.Interaction, &discordgo.InteractionResponse{Type: discordgo.InteractionResponseUpdateMessage,
		Data: &discordgo.InteractionResponseData{Content: text, Components: []discordgo.MessageComponent{}}})
}

// ---- rotation embeds

func span(a, b time.Time) string {
	if b.IsZero() {
		return fmt.Sprintf("depuis <t:%d:d>", a.Unix())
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
		name := "Maintenant"
		if k > 0 {
			name = "Ensuite"
		}
		var st []string
		for _, s := range p.Stages {
			st = append(st, s.Name)
		}
		e.Fields = append(e.Fields, &discordgo.MessageEmbedField{Name: name + " · " + p.Mode,
			Value: "**" + strings.Join(st, "** et **") + "**\n" + span(p.Start, p.End)})
	}
	if f := sc.Fest; f != nil && f.State == "running" {
		e.Fields = append([]*discordgo.MessageEmbedField{{Name: "🎆 Festival en cours", Value: f.Teams[0].Name + " contre " + f.Teams[1].Name}}, e.Fields...)
	}
	e.Footer = &discordgo.MessageEmbedFooter{Text: "Matchs Pro et Ligue : tirés par le jeu, bientôt affichés ici"}
	return e
}

func (b *bot) coopEmbed(sc schedule) *discordgo.MessageEmbed {
	e := &discordgo.MessageEmbed{Title: "🐟 Salmon Run", Color: 0xff7a00, URL: b.cfg.site + "/rotations"}
	now := time.Now()
	for k, p := range sc.Coop {
		if k == 3 {
			break
		}
		name := "Prochaine session"
		if !p.Start.After(now) {
			name = fmt.Sprintf("🟢 En cours · se termine <t:%d:R>", p.End.Unix())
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
		e.Description = "Aucune session prévue."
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
	state := map[string]string{"announced": fmt.Sprintf("Annoncé · début <t:%d:R>", f.Start.Unix()),
		"running": fmt.Sprintf("🎆 En cours · fin <t:%d:R>", f.End.Unix()), "counting": "Dépouillement en cours…",
		"results": "Résultats disponibles en jeu"}[f.State]
	e := &discordgo.MessageEmbed{Title: "🎉 Festival : " + f.Teams[0].Name + " contre " + f.Teams[1].Name, Color: hexColor(f.Teams[0].Color),
		URL: b.cfg.site + "/festival", Description: state,
		Fields: []*discordgo.MessageEmbedField{
			{Name: "Début", Value: fmt.Sprintf("<t:%d:F>", f.Start.Unix()), Inline: true},
			{Name: "Fin", Value: fmt.Sprintf("<t:%d:F>", f.End.Unix()), Inline: true},
		}}
	if f.Stage != nil {
		e.Fields = append(e.Fields, &discordgo.MessageEmbedField{Name: "Stage spécial", Value: f.Stage.Name, Inline: true})
	}
	return e
}
