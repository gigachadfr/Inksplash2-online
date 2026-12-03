package main

// The status message: one embed in BOT_STATUS_CHANNEL, edited every BOT_STATUS_EVERY seconds (its id in the state
// file; posted again only if it was deleted). Services (internal API, public site through the tunnel, Discord login,
// BCAT files), the machine (/proc: CPU, RAM, disk, load, uptime) and the players.

import (
	"fmt"
	"log"
	"net/http"
	"os"
	"strconv"
	"strings"
	"syscall"
	"time"

	"github.com/bwmarrin/discordgo"
)

const (
	colGreen  = 0x3ddc84
	colOrange = 0xf5a623
	colRed    = 0xe5484d
)

type cpuSampler struct{ idle, total uint64 }

// percent: CPU use since the previous call (first call: since boot).
func (c *cpuSampler) percent() float64 {
	raw, err := os.ReadFile("/proc/stat")
	if err != nil {
		return -1
	}
	line, _, _ := strings.Cut(string(raw), "\n")
	f := strings.Fields(line)
	if len(f) < 5 || f[0] != "cpu" {
		return -1
	}
	var idle, total uint64
	for i, s := range f[1:] {
		v, _ := strconv.ParseUint(s, 10, 64)
		total += v
		if i == 3 || i == 4 { // idle, iowait
			idle += v
		}
	}
	di, dt := idle-c.idle, total-c.total
	c.idle, c.total = idle, total
	if dt == 0 {
		return 0
	}
	return 100 * float64(dt-di) / float64(dt)
}

func memInfo() (usedMB, totalMB uint64) {
	raw, err := os.ReadFile("/proc/meminfo")
	if err != nil {
		return
	}
	var total, avail uint64
	for _, l := range strings.Split(string(raw), "\n") {
		f := strings.Fields(l)
		if len(f) < 2 {
			continue
		}
		v, _ := strconv.ParseUint(f[1], 10, 64)
		switch f[0] {
		case "MemTotal:":
			total = v
		case "MemAvailable:":
			avail = v
		}
	}
	return (total - avail) / 1024, total / 1024
}

func diskInfo(path string) (usedGB, totalGB float64) {
	var st syscall.Statfs_t
	if syscall.Statfs(path, &st) != nil {
		return
	}
	total := float64(st.Blocks) * float64(st.Bsize)
	free := float64(st.Bavail) * float64(st.Bsize)
	return (total - free) / 1e9, total / 1e9
}

func loadAvg() string {
	raw, _ := os.ReadFile("/proc/loadavg")
	f := strings.Fields(string(raw))
	if len(f) < 3 {
		return "?"
	}
	return f[0] + " · " + f[1] + " · " + f[2]
}

func sysUptime() time.Duration {
	raw, _ := os.ReadFile("/proc/uptime")
	f := strings.Fields(string(raw))
	if len(f) == 0 {
		return 0
	}
	s, _ := strconv.ParseFloat(f[0], 64)
	return time.Duration(s) * time.Second
}

func fmtDur(d time.Duration) string {
	d = d.Round(time.Minute)
	days := int(d.Hours()) / 24
	h := int(d.Hours()) % 24
	m := int(d.Minutes()) % 60
	switch {
	case days > 0:
		return fmt.Sprintf("%d j %d h", days, h)
	case h > 0:
		return fmt.Sprintf("%d h %02d", h, m)
	}
	return fmt.Sprintf("%d min", m)
}

func bar(pct float64) string {
	n := int(pct/10 + 0.5)
	n = min(10, max(0, n))
	return strings.Repeat("▰", n) + strings.Repeat("▱", 10-n)
}

func checkHTTP(url string) (ok bool, ms int64) {
	cl := &http.Client{Timeout: 8 * time.Second}
	t := time.Now()
	resp, err := cl.Get(url)
	ms = time.Since(t).Milliseconds()
	if err != nil {
		return false, ms
	}
	resp.Body.Close()
	return resp.StatusCode == 200, ms
}

func dot(ok bool) string {
	if ok {
		return "🟢"
	}
	return "🔴"
}

func (b *bot) statusEmbed() *discordgo.MessageEmbed {
	now := time.Now()
	t := time.Now()
	st, apiErr := b.api.status()
	apiMS := time.Since(t).Milliseconds()
	siteOK, siteMS := checkHTTP(b.cfg.site + "/api/config")

	var svc strings.Builder
	if apiErr == nil {
		fmt.Fprintf(&svc, "%s **Serveur de jeu** · %d ms · en ligne depuis %s\n", dot(true), apiMS, fmtDur(time.Duration(st.UptimeSec)*time.Second))
	} else {
		fmt.Fprintf(&svc, "%s **Serveur de jeu** · injoignable\n", dot(false))
	}
	fmt.Fprintf(&svc, "%s **Site et connexion du jeu** (%s) · %d ms\n", dot(siteOK), strings.TrimPrefix(b.cfg.site, "https://"), siteMS)
	if apiErr == nil {
		fmt.Fprintf(&svc, "%s **Connexion Discord**\n", dot(st.DiscordLogin))
		bcat := "🟢"
		if st.BCATFiles == 0 {
			bcat = "🔴"
		} else if st.BCATFiles < 3 {
			bcat = "🟠"
		}
		fmt.Fprintf(&svc, "%s **Rotations / BCAT** · %d/3 fichiers\n", bcat, st.BCATFiles)
	}

	cpu := b.cpu.percent()
	used, total := memInfo()
	home, _ := os.UserHomeDir()
	dUsed, dTotal := diskInfo(home)
	var mach strings.Builder
	fmt.Fprintf(&mach, "**CPU** `%s` %.0f %%\n", bar(cpu), cpu)
	if total > 0 {
		pct := 100 * float64(used) / float64(total)
		fmt.Fprintf(&mach, "**RAM** `%s` %.0f %% · %.1f / %.1f Go\n", bar(pct), pct, float64(used)/1024, float64(total)/1024)
	}
	if dTotal > 0 {
		pct := 100 * dUsed / dTotal
		fmt.Fprintf(&mach, "**Disque** `%s` %.0f %% · %.0f / %.0f Go\n", bar(pct), pct, dUsed, dTotal)
	}
	fmt.Fprintf(&mach, "**Charge** %s · **allumée depuis** %s", loadAvg(), fmtDur(sysUptime()))

	color := colGreen
	switch {
	case apiErr != nil:
		color = colRed
	case !siteOK || !st.DiscordLogin || st.BCATFiles < 3:
		color = colOrange
	}
	title := "✅ Tout fonctionne"
	if color == colOrange {
		title = "⚠️ Service partiellement dégradé"
	} else if color == colRed {
		title = "❌ Serveur de jeu hors ligne"
	}
	e := &discordgo.MessageEmbed{
		Title: "Statut d'Inksplash2 · " + title, Color: color, URL: b.cfg.site,
		Fields: []*discordgo.MessageEmbedField{
			{Name: "Services", Value: svc.String()},
			{Name: "Machine", Value: mach.String()},
		},
		Footer:    &discordgo.MessageEmbedFooter{Text: "Mis à jour toutes les " + fmtDur(b.cfg.statusEvery)},
		Timestamp: now.Format(time.RFC3339),
	}
	if apiErr == nil {
		e.Fields = append(e.Fields, &discordgo.MessageEmbedField{Name: "Joueurs",
			Value: fmt.Sprintf("**%d** en ligne · **%d** en partie · **%d** salles ouvertes\n%d comptes · %d posts · version `%s`",
				st.Online, st.Playing, st.Sessions, st.Accounts, st.Posts, st.Version)})
	}
	e.Fields = append(e.Fields, &discordgo.MessageEmbedField{Name: "Dernière vérification", Value: fmt.Sprintf("<t:%d:R>", now.Unix())})
	return e
}

func (b *bot) updateStatus() {
	if b.cfg.statusCh == "" {
		return
	}
	e := b.statusEmbed()
	b.mu.Lock()
	id := b.state.StatusMsg
	b.mu.Unlock()
	if id != "" {
		_, err := b.dg.ChannelMessageEditEmbed(b.cfg.statusCh, id, e)
		if err == nil {
			return
		}
		if re, ok := err.(*discordgo.RESTError); !ok || re.Response == nil || re.Response.StatusCode != 404 {
			log.Printf("[status] edit: %v", err)
			return
		}
		log.Printf("[status] message deleted: posting it again")
	}
	m, err := b.dg.ChannelMessageSendEmbed(b.cfg.statusCh, e)
	if err != nil {
		log.Printf("[status] post: %v", err)
		return
	}
	b.mu.Lock()
	b.state.StatusMsg = m.ID
	b.mu.Unlock()
	b.saveState()
}

func (b *bot) statusLoop() {
	b.cpu.percent()
	time.Sleep(2 * time.Second)
	for {
		b.updateStatus()
		time.Sleep(b.cfg.statusEvery)
	}
}
