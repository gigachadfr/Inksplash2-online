package main

// SplatNet gear orders, as the original SplatNet 2 shop did: a player orders on the website a piece of gear seen on someone's
// profile (with that player's main ability), then picks it up in the game from Murch in the Square (pays its shop price).
//
// DataStore (Splatoon 2):
//
//	55 GetOrderedGear() -> OrderedInfo{s32 gearKind; s32 gearId; s32 skillId; s32 price}
//	56 PurchaseGear(OrderedInfo) -> nothing (Murch handed the gear over: the order is done)
//
// The game (main 5.5.2, Murch's cAnemoReceiptCheckServerVender 0x116ec0c, conversion 0x37d400) takes an order only when the
// four fields are >= 0 and the gear exists in its tables; anything else is "no order" (cAnemoReceiptNoOrderVender), so
// no order = all -1. gearKind: 0 head, 1 clothes, 2 shoes; skillId: the ability ids of the match results (0..13, 100..111).
// One order per player (a new one replaces it, as on SplatNet); kept in <data>/orders.json.

import (
	"encoding/json"
	"errors"
	"fmt"
	"log"
	"net/http"
	"os"
	"strconv"
	"sync"
	"time"

	"inksplash2/server/nex"
	"inksplash2/server/prudp"
)

type gearOrder struct {
	Kind  int       `json:"kind"`
	ID    int       `json:"id"`
	Skill int       `json:"skill"`
	Price int       `json:"price"`
	From  uint64    `json:"from"` // (the player whose gear it was seen on)
	At    time.Time `json:"at"`
}

type orderStore struct {
	mu     sync.Mutex
	path   string
	Orders map[uint64]gearOrder
}

func openOrderStore(path string) *orderStore {
	s := &orderStore{path: path, Orders: map[uint64]gearOrder{}}
	if b, err := os.ReadFile(path); err == nil {
		json.Unmarshal(b, &s.Orders)
	}
	return s
}

func (s *orderStore) saveLocked() {
	if b, err := json.Marshal(s.Orders); err == nil {
		if os.WriteFile(s.path+".tmp", b, 0o600) == nil {
			os.Rename(s.path+".tmp", s.path)
		}
	}
}

func (s *orderStore) Get(pid uint64) (gearOrder, bool) {
	if s == nil {
		return gearOrder{}, false
	}
	s.mu.Lock()
	defer s.mu.Unlock()
	o, ok := s.Orders[pid]
	return o, ok
}

func (s *orderStore) Set(pid uint64, o gearOrder) {
	s.mu.Lock()
	defer s.mu.Unlock()
	s.Orders[pid] = o
	s.saveLocked()
}

func (s *orderStore) Clear(pid uint64) bool {
	s.mu.Lock()
	defer s.mu.Unlock()
	if _, ok := s.Orders[pid]; !ok {
		return false
	}
	delete(s.Orders, pid)
	s.saveLocked()
	return true
}

func writeOrderedInfo(w *nex.Writer, o gearOrder, ok bool) {
	w.Struct(0, func(s *nex.Writer) {
		if !ok {
			s.S32(-1)
			s.S32(-1)
			s.S32(-1)
			s.S32(-1)
			return
		}
		s.S32(int32(o.Kind))
		s.S32(int32(o.ID))
		s.S32(int32(o.Skill))
		s.S32(int32(o.Price))
	})
}

func (a *App) registerOrders(s *orderStore) {
	a.orders = s
	a.handle(protoDataStore, 55, "DataStore.GetOrderedGear", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		o, ok := s.Get(c.PID)
		if ok {
			log.Printf("[order] pid %d asks Murch for the order: gear kind %d id %d, ability %d, %d coins", c.PID, o.Kind, o.ID, o.Skill, o.Price)
		} else {
			log.Printf("[order] pid %d asks Murch for the order: none", c.PID)
		}
		writeOrderedInfo(w, o, ok)
		return nex.ResultSuccess
	})
	a.handle(protoDataStore, 56, "DataStore.PurchaseGear", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		_, b := r.Struct()
		kind, id, skill, price := b.S32(), b.S32(), b.S32(), b.S32()
		o, ok := s.Get(c.PID)
		if ok && int(kind) == o.Kind && int(id) == o.ID {
			s.Clear(c.PID)
		}
		log.Printf("[order] pid %d picked up gear kind %d id %d (ability %d, %d coins)%s", c.PID, kind, id, skill, price,
			map[bool]string{true: "", false: " (not its current order)"}[ok && int(kind) == o.Kind && int(id) == o.ID])
		return nex.ResultSuccess
	})
}

// ---- website: POST /commander (op "order": pid + kind, the gear of that player's newest battle; op "cancel")

type orderView struct {
	Name, Slot, Ability, Image, From string
	Price                            int
	At                               time.Time
}

// orderViewOf: the viewer's current order, as the website shows it ("" names when unknown)
func (w *Web) orderViewOf(pid uint64, lang string) *orderView {
	if w.app == nil {
		return nil
	}
	o, ok := w.app.orders.Get(pid)
	if !ok {
		return nil
	}
	n := w.sched.NamesFor(lang)
	en := siteNames("en-US")
	tables := []map[string]string{n.Head, n.Clothes, n.Shoes}
	v := &orderView{Price: o.Price, At: o.At, Ability: nameOr(n.Abilities, o.Skill, fmt.Sprint("Bonus ", o.Skill))}
	if o.Kind >= 0 && o.Kind < 3 {
		v.Slot = tr(lang, []string{"gear.head", "gear.clothes", "gear.shoes"}[o.Kind])
		v.Name = nameOr(tables[o.Kind], o.ID, fmt.Sprint("Équipement ", o.ID))
		_, v.Image = gearWiki([]string{"Headgear", "Clothing", "Shoes"}[o.Kind], nameOr([]map[string]string{en.Head, en.Clothes, en.Shoes}[o.Kind], o.ID, ""))
	}
	if a := w.store.ByPID(o.From); a != nil {
		v.From = a.Name
	}
	return v
}

var errNoOrder = errors.New("this gear cannot be ordered")

// placeOrder: me orders the gear (kind 0 head, 1 clothes, 2 shoes) owner wore in their newest battle: as the server knows it,
// never ids from the request. The website and the launcher (app.go).
func (w *Web) placeOrder(me, owner *Account, kind int, lang string) (gearView, error) {
	if w.app == nil || w.app.orders == nil || owner == nil || kind < 0 || kind > 2 {
		return gearView{}, errNoOrder
	}
	vs := w.vsResults(owner.PID, 1, lang)
	if len(vs) == 0 || len(vs[0].Gear) != 3 || vs[0].Gear[kind].Price <= 0 || vs[0].Gear[kind].Skill < 0 {
		return gearView{}, errNoOrder
	}
	g := vs[0].Gear[kind]
	w.app.orders.Set(me.PID, gearOrder{Kind: kind, ID: g.ID, Skill: g.Skill, Price: g.Price, From: owner.PID, At: time.Now().UTC()})
	log.Printf("[order] %s (pid %d) ordered %s (kind %d id %d, ability %d, %d coins) seen on %s", me.Name, me.PID, g.Name, kind, g.ID, g.Skill, g.Price, owner.Name)
	return g, nil
}

func (w *Web) cancelOrder(me *Account) bool {
	return w.app != nil && w.app.orders != nil && w.app.orders.Clear(me.PID)
}

func (w *Web) postOrder(rw http.ResponseWriter, r *http.Request) {
	me := w.checkForm(rw, r)
	if me == nil {
		return
	}
	lang := langOf(r)
	back := "/profil/" + fmt.Sprint(me.PID)
	if r.PostFormValue("op") == "cancel" {
		if w.cancelOrder(me) {
			w.flash(rw, tr(lang, "order.cancelled"))
		}
		http.Redirect(rw, r, back, http.StatusSeeOther)
		return
	}
	pid, _ := strconv.ParseUint(r.PostFormValue("pid"), 10, 64)
	kind, err := strconv.Atoi(r.PostFormValue("kind"))
	owner := w.profileAccount(me, pid)
	if owner == nil || err != nil || kind < 0 || kind > 2 {
		http.Error(rw, tr(lang, "order.impossible"), http.StatusBadRequest)
		return
	}
	back = "/profil/" + fmt.Sprint(owner.PID)
	if g, err := w.placeOrder(me, owner, kind, lang); err != nil {
		w.flash(rw, "❌ "+tr(lang, "order.impossible"))
	} else {
		w.flash(rw, tr(lang, "order.done", g.Name))
	}
	http.Redirect(rw, r, back, http.StatusSeeOther)
}
