package main

// DataStore objects (Splatoon 2 plaza posts, "Coconut"): the game prepares a post (DataStore method 24 here, a
// DataStorePreparePostParam), gets back an upload URL, sends the data there over HTTPS, then completes the post.
// Objects live in <data>/datastore: <id>.bin (the uploaded data) and <id>.json (owner, type, name, extra data, times).
// The upload URL is on a *.nintendo.net host: the runtime sends those names to this server.

import (
	"crypto/rand"
	"encoding/binary"
	"encoding/hex"
	"encoding/json"
	"fmt"
	"io"
	"log"
	"mime/multipart"
	"net/http"
	"os"
	"path/filepath"
	"sort"
	"strconv"
	"strings"
	"sync"
	"time"

	"inksplash2/server/nex"
	"inksplash2/server/prudp"
)

const dsUploadHost = "https://inksplash2-ds.lp1.srv.nintendo.net"
const dsMaxObject = 4 << 20

type dsObject struct {
	ID        uint64    `json:"id"`
	Owner     uint64    `json:"owner"`
	Name      string    `json:"name,omitempty"`
	DataType  uint16    `json:"data_type"`
	Size      uint32    `json:"size"`
	Meta      []byte    `json:"meta,omitempty"`
	Extra     []string  `json:"extra,omitempty"`
	Period    uint16    `json:"period_days"`
	Created   time.Time `json:"created"`
	Token     string    `json:"token"`
	Uploaded  bool      `json:"uploaded"`
	Completed bool      `json:"completed"`
}

type dataStore struct {
	mu   sync.Mutex
	dir  string
	next uint64
	objs map[uint64]*dsObject

	near func() map[uint64]bool // who is in the Square with others now (town.go): their posts first
}

func openDataStore(dir string) *dataStore {
	ds := &dataStore{dir: dir, next: 1, objs: map[uint64]*dsObject{}}
	os.MkdirAll(dir, 0o700)
	files, _ := filepath.Glob(filepath.Join(dir, "*.json"))
	for _, f := range files {
		b, err := os.ReadFile(f)
		if err != nil {
			continue
		}
		var o dsObject
		if json.Unmarshal(b, &o) == nil && o.ID != 0 {
			ds.objs[o.ID] = &o
			if o.ID >= ds.next {
				ds.next = o.ID + 1
			}
		}
	}
	return ds
}

func (ds *dataStore) save(o *dsObject) {
	b, _ := json.MarshalIndent(o, "", " ")
	os.WriteFile(filepath.Join(ds.dir, fmt.Sprintf("%d.json", o.ID)), b, 0o600)
}

// prepare: DataStorePreparePostParam -> a new object and its upload URL
func (ds *dataStore) prepare(owner uint64, r *nex.Reader) (*dsObject, error) {
	_, p := r.Struct()
	o := &dsObject{Owner: owner, Created: time.Now().UTC()}
	o.Size = p.U32()
	o.Name = p.String()
	o.DataType = p.U16()
	o.Meta = append([]byte(nil), p.QBuffer()...)
	p.Struct() // permission
	p.Struct() // delete permission
	p.U32()    // flag
	o.Period = p.U16()
	p.U32()                                          // refer data id
	p.ListString()                                   // tags
	for n := p.U32(); n > 0 && p.Err() == nil; n-- { // rating init params
		p.Struct()
	}
	p.Struct() // persistence init param
	if p.Remaining() >= 4 {
		o.Extra = p.ListString()
	}
	if err := p.Err(); err != nil {
		return nil, err
	}
	if o.Size > dsMaxObject {
		return nil, fmt.Errorf("object of %d bytes", o.Size)
	}
	t := make([]byte, 16)
	rand.Read(t)
	o.Token = hex.EncodeToString(t)
	ds.mu.Lock()
	o.ID = ds.next
	ds.next++
	ds.objs[o.ID] = o
	ds.save(o)
	ds.mu.Unlock()
	return o, nil
}

func (a *App) registerPosts(ds *dataStore) {
	a.registerCompletePost(ds)
	a.registerCoconutPost(ds)
	a.registerCoconutGet(ds)
	a.handle(protoDataStore, 24, "DataStore.PreparePostObject", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		o, err := ds.prepare(c.PID, r)
		if err != nil {
			log.Printf("[datastore] pid %d PreparePostObject: %v", c.PID, err)
			return nex.CoreInvalidArgument
		}
		log.Printf("[datastore] pid %d PreparePostObject -> object %d (%d bytes, type %d, %d days, extra %q)", c.PID, o.ID, o.Size,
			o.DataType, o.Period, o.Extra)
		w.Struct(0, func(w *nex.Writer) { // DataStoreReqPostInfo
			w.U64(o.ID)
			w.String(fmt.Sprintf("%s/ds/up/%d/%s", dsUploadHost, o.ID, o.Token))
			w.U32(0) // request headers
			w.U32(0) // form fields
			w.Buffer(nil)
		})
		return nex.ResultSuccess
	})
}

// Method 47 (Splatoon 2, after CompletePostObject): the post's details (data id, language, poster name, ...). Kept
// raw in <id>.post until its layout is known (it is what the plaza lists of other players will need).
func (a *App) registerCoconutPost(ds *dataStore) {
	a.handle(protoDataStore, 47, "DataStore.CoconutRegisterPost", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		raw := r.Rest()
		var id uint64
		if len(raw) >= 13 {
			id = binary.LittleEndian.Uint64(raw[5:13])
		}
		ds.mu.Lock()
		o := ds.objs[id]
		if o != nil && o.Owner == c.PID {
			os.WriteFile(filepath.Join(ds.dir, fmt.Sprintf("%d.post", id)), raw, 0o600)
		}
		ds.mu.Unlock()
		log.Printf("[datastore] pid %d CoconutRegisterPost object %d (%d bytes): %x", c.PID, id, len(raw), raw)
		if o == nil || o.Owner != c.PID {
			return nex.CoreInvalidArgument
		}
		return nex.ResultSuccess
	})
}

func (a *App) registerCompletePost(ds *dataStore) {
	// DataStoreCompletePostParam {u64 data id, bool success}
	a.handle(protoDataStore, 26, "DataStore.CompletePostObject", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		_, p := r.Struct()
		id, ok := p.U64(), p.Bool()
		if p.Err() != nil {
			return nex.CoreInvalidArgument
		}
		ds.mu.Lock()
		o := ds.objs[id]
		if o != nil && o.Owner == c.PID {
			if ok && o.Uploaded {
				o.Completed = true
				ds.save(o)
			} else if !ok { // (the upload failed on the game's side: drop it)
				delete(ds.objs, id)
				os.Remove(filepath.Join(ds.dir, fmt.Sprintf("%d.json", id)))
				os.Remove(filepath.Join(ds.dir, fmt.Sprintf("%d.bin", id)))
			}
		}
		ds.mu.Unlock()
		if o == nil || o.Owner != c.PID {
			log.Printf("[datastore] pid %d CompletePostObject %d: no such object of this player", c.PID, id)
			return nex.CoreInvalidArgument
		}
		log.Printf("[datastore] pid %d CompletePostObject %d (success %v, uploaded %v)", c.PID, id, ok, o.Uploaded)
		return nex.ResultSuccess
	})
}

// readUpload: the uploaded file (the raw body, or the file part of a multipart form), at most max bytes
func readUpload(r *http.Request, max int64) ([]byte, error) {
	var body []byte
	var err error
	if ct := r.Header.Get("Content-Type"); strings.HasPrefix(ct, "multipart/") {
		var mr *multipart.Reader
		if mr, err = r.MultipartReader(); err == nil {
			for {
				part, perr := mr.NextPart()
				if perr != nil {
					break
				}
				b, _ := io.ReadAll(io.LimitReader(part, max+1))
				if part.FileName() != "" || part.FormName() == "file" {
					body = b
				}
			}
		}
	} else {
		body, err = io.ReadAll(io.LimitReader(r.Body, max+1))
	}
	if err == nil && int64(len(body)) > max {
		err = fmt.Errorf("more than %d bytes", max)
	}
	return body, err
}

// HTTP side: PUT or POST (raw body or a multipart form with a file part) to /ds/up/<id>/<token>
func (ds *dataStore) upload(rw http.ResponseWriter, r *http.Request) {
	id, _ := strconv.ParseUint(r.PathValue("id"), 10, 64)
	ds.mu.Lock()
	o := ds.objs[id]
	ds.mu.Unlock()
	if o == nil || r.PathValue("token") != o.Token {
		http.Error(rw, "no such object", http.StatusNotFound)
		return
	}
	body, err := readUpload(r, dsMaxObject)
	if err != nil {
		http.Error(rw, "bad upload", http.StatusBadRequest)
		return
	}
	if err := os.WriteFile(filepath.Join(ds.dir, fmt.Sprintf("%d.bin", id)), body, 0o600); err != nil {
		http.Error(rw, "storage", http.StatusInternalServerError)
		return
	}
	ds.mu.Lock()
	o.Uploaded = true
	ds.save(o)
	ds.mu.Unlock()
	log.Printf("[datastore] object %d uploaded: %d bytes (%s %s, %s)", id, len(body), r.Method, r.Header.Get("Content-Type"), r.UserAgent())
	rw.WriteHeader(http.StatusNoContent)
}

// ---- other players' posts in the game (the plaza shows their posters with their drawing over their heads)

const coconutMaxPosts = 20

// coconutPost: a completed post with its CoconutMeta (method 47, <id>.post) and its uploaded data (<id>.bin)
type coconutPost struct {
	ID   uint64
	Size int
	Meta []byte // (the CoconutMeta structure as the game sent it: version, length, body)
}

// metaOf: the CoconutMeta structure at the start of a kept method-47 request (then comes the upload URL)
func metaOf(raw []byte) []byte {
	if len(raw) < 5 {
		return nil
	}
	n := int(binary.LittleEndian.Uint32(raw[1:5]))
	if n < 0 || 5+n > len(raw) {
		return nil
	}
	return raw[:5+n]
}

func (ds *dataStore) coconutPost(o *dsObject) (coconutPost, bool) {
	if !o.Completed || !o.Uploaded || o.Size <= 64 {
		return coconutPost{}, false
	}
	raw, err := os.ReadFile(filepath.Join(ds.dir, fmt.Sprintf("%d.post", o.ID)))
	if err != nil {
		return coconutPost{}, false
	}
	meta := metaOf(raw)
	st, err := os.Stat(filepath.Join(ds.dir, fmt.Sprintf("%d.bin", o.ID)))
	if meta == nil || err != nil {
		return coconutPost{}, false
	}
	return coconutPost{ID: o.ID, Size: int(st.Size()), Meta: meta}, true
}

// coconutPosts: the given posts, or else the newest post of each other player (who is in the Square first, then the newest, at most max)
func (ds *dataStore) coconutPosts(me uint64, ids []uint64, max int) []coconutPost {
	ds.mu.Lock()
	defer ds.mu.Unlock()
	var out []coconutPost
	if len(ids) > 0 {
		for _, id := range ids {
			if o := ds.objs[id]; o != nil {
				if p, ok := ds.coconutPost(o); ok && len(out) < max {
					out = append(out, p)
				}
			}
		}
		return out
	}
	newest := map[uint64]*dsObject{}
	for _, o := range ds.objs {
		if o.Owner == me || !o.Completed || !o.Uploaded {
			continue
		}
		if n := newest[o.Owner]; n == nil || o.Created.After(n.Created) {
			newest[o.Owner] = o
		}
	}
	var objs []*dsObject
	for _, o := range newest {
		objs = append(objs, o)
	}
	var near map[uint64]bool
	if ds.near != nil {
		near = ds.near()
	}
	sort.Slice(objs, func(i, j int) bool {
		if a, b := near[objs[i].Owner], near[objs[j].Owner]; a != b {
			return a
		}
		return objs[i].Created.After(objs[j].Created)
	})
	for _, o := range objs {
		if p, ok := ds.coconutPost(o); ok && len(out) < max {
			out = append(out, p)
		}
	}
	return out
}

// Method 49 CoconutGetObjectInfos(CoconutGetParam {List<u64> uniqueIds, u8 getType, u8 region, u32 festivalId})
//
//	-> List<CoconutGetInfo {DataStoreReqGetInfo info, CoconutMeta meta}>, List<Result>
//
// (NintendoClients wiki, Data Store Protocol (Splatoon 2)); the data is downloaded from /ds/obj/<id>.
func (a *App) registerCoconutGet(ds *dataStore) {
	a.handle(protoDataStore, 49, "DataStore.CoconutGetObjectInfos", func(c *prudp.Conn, r *nex.Reader, w *nex.Writer) uint32 {
		_, p := r.Struct()
		var ids []uint64
		for n := p.U32(); n > 0 && n < 1000 && p.Err() == nil; n-- {
			ids = append(ids, p.U64())
		}
		getType, region, fest := p.U8(), p.U8(), p.U32()
		posts := ds.coconutPosts(c.PID, ids, coconutMaxPosts)
		log.Printf("[datastore] pid %d CoconutGetObjectInfos (ids %v, type %d, region %d, festival %d): %d posts", c.PID, ids, getType,
			region, int32(fest), len(posts))
		w.U32(uint32(len(posts)))
		for _, pp := range posts {
			pp := pp
			w.Struct(0, func(w *nex.Writer) {
				w.Struct(0, func(w *nex.Writer) { // DataStoreReqGetInfo
					w.String(fmt.Sprintf("%s/ds/obj/%d", dsUploadHost, pp.ID))
					w.U32(0) // request headers
					w.U32(uint32(pp.Size))
					w.Buffer(nil) // root CA
					w.U64(pp.ID)
				})
				w.Bytes(pp.Meta)
			})
		}
		w.U32(uint32(len(posts)))
		for range posts {
			w.Result(nex.ResultSuccess)
		}
		return nex.ResultSuccess
	})
}

// download: GET /ds/obj/<id>, a completed post's data (web.go)
func (ds *dataStore) download(rw http.ResponseWriter, r *http.Request) {
	id, _ := strconv.ParseUint(r.PathValue("id"), 10, 64)
	ds.mu.Lock()
	o := ds.objs[id]
	ok := o != nil && o.Completed && o.Uploaded
	ds.mu.Unlock()
	if !ok {
		http.NotFound(rw, r)
		return
	}
	b, err := os.ReadFile(filepath.Join(ds.dir, fmt.Sprintf("%d.bin", id)))
	if err != nil {
		http.NotFound(rw, r)
		return
	}
	rw.Header().Set("Content-Type", "application/octet-stream")
	rw.Header().Set("Content-Length", strconv.Itoa(len(b)))
	rw.Write(b)
	log.Printf("[datastore] object %d downloaded (%d bytes, %s)", id, len(b), r.UserAgent())
}
