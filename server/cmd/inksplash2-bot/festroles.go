package main

// Temporary Splatfest team roles: when a festival is announced, one role per team ("Team <name>", in the team's
// colour); a player who voted gets their team's role (the server sees the vote in the game's presence: festvotes.go,
// so the first time the player is online after voting); both roles are deleted 48 hours after the festival ends.
// Needs the bot's "Manage Roles" permission (the roles are created under the bot's own role). State: festival id ->
// the two role ids, the festival's end and who got which role (bot-state.json).

import (
	"log"
	"strconv"
	"strings"
	"time"

	"github.com/bwmarrin/discordgo"
)

const festRoleKeep = 48 * time.Hour

type festRoles struct {
	Roles   [2]string      `json:"roles"`
	End     time.Time      `json:"end"`
	Given   map[string]int `json:"given"` // Discord user id -> team (-1: not on the server)
	Deleted bool           `json:"deleted"`
}

func teamRoleName(name string) string {
	if strings.HasPrefix(strings.ToLower(name), "team ") {
		return name
	}
	return "Team " + name
}

func (b *bot) checkFestRoles() {
	if b.cfg.guild == "" {
		return
	}
	now := time.Now()
	// 1. the current festival: its roles, then the voters
	if sc, err := b.api.schedule(); err == nil && sc.Fest != nil && len(sc.Fest.Teams) == 2 {
		f := sc.Fest
		id := strconv.FormatInt(f.ID, 10)
		live := f.State == "announced" || f.State == "running" || f.State == "counting" || f.State == "results"
		b.mu.Lock()
		fr := b.state.FestRoles[id]
		b.mu.Unlock()
		if live && now.Before(f.End.Add(festRoleKeep)) && (fr == nil || !fr.Deleted) {
			if fr == nil {
				fr = &festRoles{End: f.End, Given: map[string]int{}}
				for i, t := range f.Teams {
					r, err := b.dg.GuildRoleCreate(b.cfg.guild, &discordgo.RoleParams{Name: teamRoleName(t.Name), Color: intPtr(hexColor(t.Color))})
					if err != nil {
						log.Printf("[roles] create %q: %v", t.Name, err)
						for _, made := range fr.Roles[:i] {
							b.dg.GuildRoleDelete(b.cfg.guild, made)
						}
						return
					}
					fr.Roles[i] = r.ID
				}
				log.Printf("[roles] festival %s: roles %s, %s", id, teamRoleName(f.Teams[0].Name), teamRoleName(f.Teams[1].Name))
				b.mu.Lock()
				if b.state.FestRoles == nil {
					b.state.FestRoles = map[string]*festRoles{}
				}
				b.state.FestRoles[id] = fr
				b.mu.Unlock()
				b.saveState()
			}
			b.mu.Lock()
			fr.End = f.End // (dates moved on the website)
			b.mu.Unlock()
			if v, err := b.api.festVotes(); err == nil && strconv.FormatInt(v.Festival, 10) == id {
				changed := false
				for _, vt := range v.Votes {
					if vt.Team < 0 || vt.Team > 1 {
						continue
					}
					b.mu.Lock()
					old, had := fr.Given[vt.Discord]
					b.mu.Unlock()
					if had && (old == vt.Team || old == -1) {
						continue
					}
					if had && old >= 0 {
						b.dg.GuildMemberRoleRemove(b.cfg.guild, vt.Discord, fr.Roles[old])
					}
					if err := b.dg.GuildMemberRoleAdd(b.cfg.guild, vt.Discord, fr.Roles[vt.Team]); err != nil {
						if re, ok := err.(*discordgo.RESTError); ok && re.Response != nil && re.Response.StatusCode == 404 {
							b.mu.Lock()
							fr.Given[vt.Discord] = -1 // (not on this Discord server)
							b.mu.Unlock()
							changed = true
						} else {
							log.Printf("[roles] give %s: %v", vt.Discord, err)
						}
						continue
					}
					b.mu.Lock()
					fr.Given[vt.Discord] = vt.Team
					b.mu.Unlock()
					changed = true
				}
				if changed {
					b.saveState()
				}
			}
		}
	}
	// 2. roles of ended festivals: deleted 48 hours after the end
	b.mu.Lock()
	var due []string
	for id, fr := range b.state.FestRoles {
		if !fr.Deleted && !fr.End.IsZero() && now.After(fr.End.Add(festRoleKeep)) {
			due = append(due, id)
		}
	}
	b.mu.Unlock()
	for _, id := range due {
		b.mu.Lock()
		fr := b.state.FestRoles[id]
		b.mu.Unlock()
		ok := true
		for _, r := range fr.Roles {
			if r == "" {
				continue
			}
			if err := b.dg.GuildRoleDelete(b.cfg.guild, r); err != nil {
				if re, isRest := err.(*discordgo.RESTError); !isRest || re.Response == nil || re.Response.StatusCode != 404 {
					log.Printf("[roles] delete %s: %v", r, err)
					ok = false
				}
			}
		}
		if ok {
			b.mu.Lock()
			fr.Deleted, fr.Given = true, nil
			b.mu.Unlock()
			b.saveState()
			log.Printf("[roles] festival %s: team roles deleted", id)
		}
	}
}

func intPtr(v int) *int { return &v }
