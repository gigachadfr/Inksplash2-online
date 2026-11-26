package main

import (
	"log"

	"inksplash2/server/nex"
	"inksplash2/server/prudp"
)

const protoUtility = 110

func writeUniqueID(w *nex.Writer, u UniqueID) {
	w.Struct(0, func(s *nex.Writer) { s.U64(u.ID); s.U64(u.Password) })
}
func readUniqueID(r *nex.Reader) UniqueID {
	_, s := r.Struct()
	return UniqueID{s.U64(), s.U64()}
}

func (a *App) registerUtility() {
	a.handle(protoUtility, 1, "Utility.AcquireNexUniqueId", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		w.U64(a.store.NewUniqueID())
		return nex.ResultSuccess
	})
	a.handle(protoUtility, 2, "Utility.AcquireNexUniqueIdWithPassword", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		u := UniqueID{a.store.NewUniqueID(), a.store.NewUniqueID()}
		writeUniqueID(w, u)
		return nex.ResultSuccess
	})
	assoc := func(c *prudp.Conn, ids []UniqueID) {
		a.store.Update(c.PID, func(acc *Account) { acc.UniqueIDs = ids })
		log.Printf("[utility] pid %d: unique ids %v", c.PID, ids)
	}
	a.handle(protoUtility, 3, "Utility.AssociateNexUniqueIdWithMyPrincipalId", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		assoc(c, []UniqueID{readUniqueID(r)})
		return nex.ResultSuccess
	})
	a.handle(protoUtility, 4, "Utility.AssociateNexUniqueIdsWithMyPrincipalId", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		n := int(r.U32())
		var ids []UniqueID
		for i := 0; i < n && r.Err() == nil; i++ {
			ids = append(ids, readUniqueID(r))
		}
		assoc(c, ids)
		return nex.ResultSuccess
	})
	a.handle(protoUtility, 5, "Utility.GetAssociatedNexUniqueIdWithMyPrincipalId", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		u := UniqueID{}
		if acc := a.store.ByPID(c.PID); acc != nil && len(acc.UniqueIDs) > 0 {
			u = acc.UniqueIDs[0]
		}
		writeUniqueID(w, u)
		return nex.ResultSuccess
	})
	a.handle(protoUtility, 6, "Utility.GetAssociatedNexUniqueIdsWithMyPrincipalId", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		var ids []UniqueID
		if acc := a.store.ByPID(c.PID); acc != nil {
			ids = acc.UniqueIDs
		}
		w.U32(uint32(len(ids)))
		for _, u := range ids {
			writeUniqueID(w, u)
		}
		return nex.ResultSuccess
	})
	a.handle(protoUtility, 7, "Utility.GetIntegerSettings", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		log.Printf("[utility] integer settings %d requested", r.U32())
		w.U32(0) // empty map
		return nex.ResultSuccess
	})
	a.handle(protoUtility, 8, "Utility.GetStringSettings", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		log.Printf("[utility] string settings %d requested", r.U32())
		w.U32(0)
		return nex.ResultSuccess
	})
	// Splatoon 2
	a.handle(protoUtility, 9, "Utility.AcquireTagId", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		ids := r.Bytes(0)
		_ = ids
		var tag uint64
		a.store.Update(c.PID, func(acc *Account) {
			if acc.TagID == 0 {
				acc.TagID = a.store.NewUniqueID()
			}
			tag = acc.TagID
		})
		w.U64(tag)
		return nex.ResultSuccess
	})
	a.handle(protoUtility, 10, "Utility.UpdateCurrentUser", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		_, p := r.Struct()
		u := readUniqueID(p)
		region := p.U8()
		log.Printf("[utility] pid %d: current user unique id %d, region %d", c.PID, u.ID, region)
		a.store.Update(c.PID, func(acc *Account) { acc.Region = region })
		return nex.ResultSuccess
	})
}
