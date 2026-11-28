package main

// Coral: the Nintendo Switch Online app's game API (api-lp1.znc.srv.nintendo.net, the runtime sends it here). Splatoon 2
// calls it for a private battle room made "with the app" (online lounge, voice chat; presence CoralJoinRoom=1): POST
// /v1/NX/<getToken|joinRoom|leaveRoom|activateRoom|deactivateRoom|ping|setVoiceChatChannel|setRoomStatus>, JSON body
// {"requestId": n, "parameter": {...}}. A failed call ends the room creation with 2306-0524. There is no app here:
// every call succeeds with the fields the game reads (main 0x1a4b620 / 0x1a4c404 / 0x1a4ce08 / 0x1a4e070):
//   {"status": 0, "result": {"token": ...}}                getToken
//   {"status": 0, "result": {"interval": s, "roomId": ...}} joinRoom
//   {"status": 0, "result": {"interval": s}}                ping
//   {"status": 0}                                           the others

import (
	"crypto/rand"
	"encoding/hex"
	"encoding/json"
	"io"
	"log"
	"net/http"
	"path"
	"strings"
)

func (w *Web) coral(rw http.ResponseWriter, r *http.Request) {
	api := path.Base(r.URL.Path)
	var req struct {
		RequestID json.RawMessage            `json:"requestId"`
		Parameter map[string]json.RawMessage `json:"parameter"`
	}
	body, _ := io.ReadAll(io.LimitReader(r.Body, 64<<10))
	json.Unmarshal(body, &req)
	keys := make([]string, 0, len(req.Parameter))
	for k := range req.Parameter {
		if k != "nsaIdToken" { // (a credential: not logged)
			keys = append(keys, k+"="+string(req.Parameter[k]))
		}
	}
	if api != "ping" {
		log.Printf("[coral] %s %s", api, strings.Join(keys, " "))
	}
	resp := map[string]any{"status": 0}
	switch api {
	case "getToken":
		b := make([]byte, 24)
		rand.Read(b)
		resp["result"] = map[string]any{"token": hex.EncodeToString(b)}
	case "joinRoom":
		room := "1"
		if v, ok := req.Parameter["roomId"]; ok {
			var s string
			if json.Unmarshal(v, &s) == nil && s != "" {
				room = s
			} else if len(v) > 0 && string(v) != "null" {
				room = strings.Trim(string(v), `"`)
			}
		} else if v, ok := req.Parameter["sessionId"]; ok {
			room = strings.Trim(string(v), `"`)
		}
		resp["result"] = map[string]any{"interval": 30, "roomId": room}
	case "ping":
		resp["result"] = map[string]any{"interval": 30}
	}
	rw.Header().Set("Content-Type", "application/json")
	json.NewEncoder(rw).Encode(resp)
}
