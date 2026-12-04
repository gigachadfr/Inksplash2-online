package main

// Discord events for the Splatfests made on the website (server festadmin.go, internal /internal/festivals):
//   - one week before a festival starts, a server event ("Événements" in Discord: external, location the website)
//     from its start to its end, with the vote panel as cover; kept in step when the festival's dates or teams change,
//     deleted when the festival is unpublished before it starts;
//   - started (Active) when the festival starts, ended (Completed) when it ends.
// The vote opening (the announce) is the "Splatfest announced" message of updates.go, which mentions
// BOT_FEST_ROLE. Needs the bot's "Manage Events" permission. State: festival id -> event id (bot-state.json).

import (
	"crypto/sha256"
	"encoding/base64"
	"encoding/hex"
	"fmt"
	"io"
	"log"
	"net/http"
	"strconv"
	"time"

	"github.com/bwmarrin/discordgo"
)

const festEventLead = 7 * 24 * time.Hour

type festPublic struct {
	Slug     string    `json:"slug"`
	ID       int       `json:"id"`
	Title    string    `json:"title"`
	Special  string    `json:"special"`
	Teams    []string  `json:"teams"`
	Colors   []string  `json:"colors"`
	Announce time.Time `json:"announce"`
	Start    time.Time `json:"start"`
	End      time.Time `json:"end"`
	Result   time.Time `json:"result"`
}

type festEvent struct {
	EventID string `json:"event_id"`
	Sum     string `json:"sum"`  // (what the event was made from: name, description, dates)
	Done    bool   `json:"done"` // completed, or deleted on Discord's side: left alone
}

func (c *apiClient) festivals() (v []festPublic, err error) {
	err = c.do("GET", "/internal/festivals", nil, &v)
	return
}

func (c *apiClient) panel(slug string) ([]byte, error) {
	req, _ := http.NewRequest("GET", c.base+"/internal/festivals/"+slug+"/panel.png", nil)
	req.Header.Set("X-Inksplash-Bot-Key", c.key)
	resp, err := (&http.Client{Timeout: 15 * time.Second}).Do(req)
	if err != nil {
		return nil, err
	}
	defer resp.Body.Close()
	if resp.StatusCode != 200 {
		return nil, fmt.Errorf("panel: HTTP %d", resp.StatusCode)
	}
	return io.ReadAll(io.LimitReader(resp.Body, 8<<20))
}

var specialFR = map[string]string{"OME": "🎄 Festival de Noël", "KAB": "🎃 Festival d'Halloween", "HAR": "🎉 Festival spécial", "SAI": "🔥 Final Fest"}

func (b *bot) festEventParams(f festPublic) *discordgo.GuildScheduledEventParams {
	teams := "?"
	if len(f.Teams) == 2 {
		teams = f.Teams[0] + " contre " + f.Teams[1]
	}
	kind := specialFR[f.Special]
	if kind == "" {
		kind = "🦑 Festival"
	}
	name := kind + " : " + teams
	if len(name) > 100 {
		name = name[:100]
	}
	desc := fmt.Sprintf("%s dans Inksplash2 !\n\nVote ouvert dès l'annonce, dans le jeu.\nFestival : du %s au %s (heure de Paris).\nRésultats : %s.\n\n%s/festival",
		teams, frTime(f.Start), frTime(f.End), frTime(f.Result), b.cfg.site)
	start, end := f.Start.UTC(), f.End.UTC()
	return &discordgo.GuildScheduledEventParams{Name: name, Description: desc, ScheduledStartTime: &start, ScheduledEndTime: &end,
		PrivacyLevel: discordgo.GuildScheduledEventPrivacyLevelGuildOnly, EntityType: discordgo.GuildScheduledEventEntityTypeExternal,
		EntityMetadata: &discordgo.GuildScheduledEventEntityMetadata{Location: b.cfg.site + "/festival"}}
}

var parisLoc = func() *time.Location {
	if l, err := time.LoadLocation("Europe/Paris"); err == nil {
		return l
	}
	return time.UTC
}()

func frTime(t time.Time) string {
	t = t.In(parisLoc)
	days := []string{"dimanche", "lundi", "mardi", "mercredi", "jeudi", "vendredi", "samedi"}
	months := []string{"janvier", "février", "mars", "avril", "mai", "juin", "juillet", "août", "septembre", "octobre", "novembre", "décembre"}
	return fmt.Sprintf("%s %d %s à %dh%02d", days[t.Weekday()], t.Day(), months[t.Month()-1], t.Hour(), t.Minute())
}

func paramsSum(p *discordgo.GuildScheduledEventParams) string {
	h := sha256.Sum256([]byte(p.Name + "\x00" + p.Description + "\x00" + p.ScheduledStartTime.String() + "\x00" + p.ScheduledEndTime.String()))
	return hex.EncodeToString(h[:8])
}

func (b *bot) checkFestEvents() {
	if b.cfg.guild == "" {
		return
	}
	list, err := b.api.festivals()
	if err != nil {
		log.Printf("[events] festivals: %v", err)
		return
	}
	now := time.Now()
	b.mu.Lock()
	if b.state.FestEvents == nil {
		b.state.FestEvents = map[string]*festEvent{}
	}
	b.mu.Unlock()
	seen := map[string]bool{}
	changed := false
	for _, f := range list {
		key := strconv.Itoa(f.ID)
		seen[key] = true
		b.mu.Lock()
		ev := b.state.FestEvents[key]
		b.mu.Unlock()
		if ev != nil && ev.Done {
			continue
		}
		p := b.festEventParams(f)
		switch {
		case ev == nil:
			// (Discord wants a start in the future: a festival already running gets no event)
			if now.Before(f.Start.Add(-festEventLead)) || !now.Before(f.Start.Add(-time.Minute)) {
				continue
			}
			if png, err := b.api.panel(f.Slug); err == nil {
				p.Image = "data:image/png;base64," + base64.StdEncoding.EncodeToString(png)
			} else {
				log.Printf("[events] %s: %v (no cover)", f.Slug, err)
			}
			e, err := b.dg.GuildScheduledEventCreate(b.cfg.guild, p)
			if err != nil {
				log.Printf("[events] create %s: %v (permission « Gérer les événements » ?)", f.Slug, err)
				continue
			}
			log.Printf("[events] festival %d: event %s created", f.ID, e.ID)
			b.mu.Lock()
			b.state.FestEvents[key] = &festEvent{EventID: e.ID, Sum: paramsSum(p)}
			b.mu.Unlock()
			changed = true
		default:
			cur, err := b.dg.GuildScheduledEvent(b.cfg.guild, ev.EventID, false)
			if err != nil {
				if isNotFound(err) {
					log.Printf("[events] festival %d: event deleted on Discord, left alone", f.ID)
					ev.Done, changed = true, true
				} else {
					log.Printf("[events] festival %d: %v", f.ID, err)
				}
				continue
			}
			sum := paramsSum(p)
			switch {
			case cur.Status == discordgo.GuildScheduledEventStatusCompleted || cur.Status == discordgo.GuildScheduledEventStatusCanceled:
				ev.Done, changed = true, true
			case !now.Before(f.End):
				if cur.Status == discordgo.GuildScheduledEventStatusScheduled {
					b.setEventStatus(ev, discordgo.GuildScheduledEventStatusActive)
				}
				if b.setEventStatus(ev, discordgo.GuildScheduledEventStatusCompleted) {
					log.Printf("[events] festival %d: event ended", f.ID)
					ev.Done, changed = true, true
				}
			case !now.Before(f.Start):
				if cur.Status == discordgo.GuildScheduledEventStatusScheduled && b.setEventStatus(ev, discordgo.GuildScheduledEventStatusActive) {
					log.Printf("[events] festival %d: event started", f.ID)
				}
			case sum != ev.Sum && cur.Status == discordgo.GuildScheduledEventStatusScheduled:
				if _, err := b.dg.GuildScheduledEventEdit(b.cfg.guild, ev.EventID, p); err != nil {
					log.Printf("[events] festival %d: update: %v", f.ID, err)
				} else {
					log.Printf("[events] festival %d: event updated", f.ID)
					ev.Sum, changed = sum, true
				}
			}
		}
	}
	// a festival unpublished (or deleted) before it started: its event goes too
	b.mu.Lock()
	var gone []string
	for key, ev := range b.state.FestEvents {
		if !seen[key] && !ev.Done {
			gone = append(gone, key)
		}
	}
	b.mu.Unlock()
	for _, key := range gone {
		b.mu.Lock()
		ev := b.state.FestEvents[key]
		b.mu.Unlock()
		cur, err := b.dg.GuildScheduledEvent(b.cfg.guild, ev.EventID, false)
		if err == nil && cur.Status == discordgo.GuildScheduledEventStatusScheduled {
			if err := b.dg.GuildScheduledEventDelete(b.cfg.guild, ev.EventID); err != nil {
				log.Printf("[events] festival %s: delete: %v", key, err)
				continue
			}
			log.Printf("[events] festival %s unpublished: event deleted", key)
		}
		if err == nil || isNotFound(err) {
			b.mu.Lock()
			delete(b.state.FestEvents, key)
			b.mu.Unlock()
			changed = true
		}
	}
	if changed {
		b.saveState()
	}
}

func isNotFound(err error) bool {
	re, ok := err.(*discordgo.RESTError)
	return ok && re.Response != nil && re.Response.StatusCode == 404
}

func (b *bot) setEventStatus(ev *festEvent, st discordgo.GuildScheduledEventStatus) bool {
	if _, err := b.dg.GuildScheduledEventEdit(b.cfg.guild, ev.EventID, &discordgo.GuildScheduledEventParams{Status: st}); err != nil {
		log.Printf("[events] status %d: %v", st, err)
		return false
	}
	return true
}

// festEventURL: the Discord event of a festival (for the vote message), "" when there is none
func (b *bot) festEventURL(id int64) string {
	b.mu.Lock()
	defer b.mu.Unlock()
	if ev := b.state.FestEvents[strconv.FormatInt(id, 10)]; ev != nil && b.cfg.guild != "" {
		return "https://discord.com/events/" + b.cfg.guild + "/" + ev.EventID
	}
	return ""
}

// checkEventPermission: logs whether the bot may create events (at start: found out before the first festival)
func (b *bot) checkEventPermission(botID string) {
	if b.cfg.guild == "" {
		return
	}
	m, err := b.dg.GuildMember(b.cfg.guild, botID)
	if err != nil {
		log.Printf("[events] permission check: %v", err)
		return
	}
	roles, err := b.dg.GuildRoles(b.cfg.guild)
	if err != nil {
		log.Printf("[events] permission check: %v", err)
		return
	}
	var perms int64
	for _, r := range roles {
		if r.ID == b.cfg.guild { // (@everyone)
			perms |= r.Permissions
		}
		for _, id := range m.Roles {
			if r.ID == id {
				perms |= r.Permissions
			}
		}
	}
	if perms&(discordgo.PermissionAdministrator|discordgo.PermissionManageEvents|discordgo.PermissionCreateEvents) == 0 {
		log.Printf("[events] MISSING PERMISSION: give the bot « Créer des événements » (or « Gérer les événements ») for the festival events")
		return
	}
	log.Printf("[events] permission to create events: ok")
}
