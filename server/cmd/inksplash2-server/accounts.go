package main

import (
	"crypto/hmac"
	"crypto/rand"
	"crypto/sha256"
	"encoding/base64"
	"encoding/binary"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"os"
	"path/filepath"
	"strings"
	"sync"
	"time"
)

// Accounts: one per Discord user (or local test user). The game presents a token we signed; the NEX login
// checks it and maps it to the account's NEX PID.
type Account struct {
	NSAID     string `json:"nsa_id"` // 16 hex digits, the "network service account id" the game sees
	PID       uint64 `json:"pid"`
	Name      string `json:"name"`
	DiscordID string `json:"discord_id,omitempty"`
	// playername.go: the name Discord has for them, and whether Name is their own choice (then Discord's no longer replaces it)
	DiscordName string `json:"discord_name,omitempty"`
	OwnName     bool   `json:"own_name,omitempty"`
	Avatar      string `json:"avatar,omitempty"` // Discord avatar hash (friends' profile images)
	// last Discord sign-in that read the profile (name, avatar). Zero: the account predates avatars, and its next
	// launch is asked to sign in with Discord again (once) so its friends see its picture.
	ProfileAt time.Time `json:"profile_at,omitempty"`
	Created   time.Time `json:"created"`
	// NEX utility: unique ids handed to the game (its save keeps them), and the Splatoon 2 tag id
	UniqueIDs []UniqueID `json:"unique_ids,omitempty"`
	TagID     uint64     `json:"tag_id,omitempty"`
	// friend code (12 digits, shown as SW-1234-5678-9012): friendstore.go, made the first time it is asked for
	FriendCode string    `json:"friend_code,omitempty"`
	LastSeen   time.Time `json:"last_seen,omitzero"`
	Region     uint8     `json:"region,omitempty"`
	// controls and matchmaking (crossinput.go)
	KBM   bool   `json:"kbm,omitempty"`   // the game was last started in keyboard / mouse mode
	Cross string `json:"cross,omitempty"` // cross-device: "" automatic, "on", "off"
}

type UniqueID struct {
	ID       uint64 `json:"id"`
	Password uint64 `json:"password"`
}

type Store struct {
	dir     string
	secret  []byte
	mu      sync.Mutex
	byNSA   map[string]*Account
	nextPID uint64
}

func OpenStore(dir string) (*Store, error) {
	if err := os.MkdirAll(dir, 0o700); err != nil {
		return nil, err
	}
	s := &Store{dir: dir, byNSA: map[string]*Account{}, nextPID: 1000}
	kp := filepath.Join(dir, "secret.key")
	key, err := os.ReadFile(kp)
	if err != nil {
		key = make([]byte, 32)
		rand.Read(key)
		if err := os.WriteFile(kp, key, 0o600); err != nil {
			return nil, err
		}
	}
	s.secret = key
	if b, err := os.ReadFile(filepath.Join(dir, "accounts.json")); err == nil {
		var list []*Account
		if err := json.Unmarshal(b, &list); err != nil {
			return nil, err
		}
		for _, a := range list {
			s.byNSA[a.NSAID] = a
			s.nextPID = max(s.nextPID, a.PID+1)
		}
	}
	return s, nil
}

func (s *Store) saveLocked() error {
	list := make([]*Account, 0, len(s.byNSA))
	for _, a := range s.byNSA {
		list = append(list, a)
	}
	b, _ := json.MarshalIndent(list, "", "  ")
	tmp := filepath.Join(s.dir, "accounts.json.tmp")
	if err := os.WriteFile(tmp, b, 0o600); err != nil {
		return err
	}
	return os.Rename(tmp, filepath.Join(s.dir, "accounts.json"))
}

// Derive returns a per-purpose key from the server secret.
func (s *Store) Derive(purpose string) []byte {
	m := hmac.New(sha256.New, s.secret)
	m.Write([]byte(purpose))
	return m.Sum(nil)
}

// Ensure returns the account of a Discord user (or a named local user), creating it.
func (s *Store) Ensure(discordID, name, avatar string) (*Account, error) {
	s.mu.Lock()
	defer s.mu.Unlock()
	for _, a := range s.byNSA {
		if discordID != "" && a.DiscordID == discordID {
			a.Avatar = avatar
			if strings.HasPrefix(discordID, "discord:") {
				a.ProfileAt, a.DiscordName = time.Now().UTC(), name
			}
			if !a.OwnName {
				a.Name = name
			}
			return a, s.saveLocked()
		}
	}
	var id [8]byte
	rand.Read(id[:])
	a := &Account{NSAID: hex.EncodeToString(id[:]), PID: s.nextPID, Name: name, DiscordID: discordID, Avatar: avatar, Created: time.Now().UTC()}
	if strings.HasPrefix(discordID, "discord:") {
		a.ProfileAt, a.DiscordName = a.Created, name
	}
	s.nextPID++
	s.byNSA[a.NSAID] = a
	return a, s.saveLocked()
}

// Update changes an account and saves the store.
func (s *Store) Update(pid uint64, fn func(a *Account)) error {
	s.mu.Lock()
	defer s.mu.Unlock()
	for _, a := range s.byNSA {
		if a.PID == pid {
			fn(a)
			return s.saveLocked()
		}
	}
	return errors.New("unknown pid")
}

// NewUniqueID: a fresh 64-bit id (never 0) from the server's counter space.
func (s *Store) NewUniqueID() uint64 {
	var b [8]byte
	for {
		rand.Read(b[:])
		if v := binary.LittleEndian.Uint64(b[:]) & 0x7FFFFFFFFFFFFFFF; v != 0 {
			return v
		}
	}
}

func (s *Store) ByPID(pid uint64) *Account {
	s.mu.Lock()
	defer s.mu.Unlock()
	for _, a := range s.byNSA {
		if a.PID == pid {
			return a
		}
	}
	return nil
}

// ---- tokens: "isk1.<payload>.<mac>" (base64url, HMAC-SHA256)
type tokenBody struct {
	NSA string `json:"nsa"`
	PID uint64 `json:"pid"`
	Exp int64  `json:"exp"`
}

func (s *Store) IssueToken(a *Account, ttl time.Duration) string {
	b, _ := json.Marshal(tokenBody{a.NSAID, a.PID, time.Now().Add(ttl).Unix()})
	p := "isk1." + base64.RawURLEncoding.EncodeToString(b)
	m := hmac.New(sha256.New, s.Derive("token"))
	m.Write([]byte(p))
	return p + "." + base64.RawURLEncoding.EncodeToString(m.Sum(nil))
}

func (s *Store) CheckToken(tok string) (*Account, error) {
	i := strings.LastIndexByte(tok, '.')
	if !strings.HasPrefix(tok, "isk1.") || i < 5 {
		return nil, errors.New("not an Inksplash2 token")
	}
	m := hmac.New(sha256.New, s.Derive("token"))
	m.Write([]byte(tok[:i]))
	mac, err := base64.RawURLEncoding.DecodeString(tok[i+1:])
	if err != nil || !hmac.Equal(mac, m.Sum(nil)) {
		return nil, errors.New("bad token signature")
	}
	raw, err := base64.RawURLEncoding.DecodeString(tok[5:i])
	if err != nil {
		return nil, err
	}
	var b tokenBody
	if err := json.Unmarshal(raw, &b); err != nil {
		return nil, err
	}
	if time.Now().Unix() > b.Exp {
		return nil, errors.New("token expired")
	}
	s.mu.Lock()
	a := s.byNSA[b.NSA]
	s.mu.Unlock()
	if a == nil || a.PID != b.PID {
		return nil, errors.New("unknown account")
	}
	return a, nil
}

// ---- credentials: long-lived, kept by the launcher to get game tokens ("isr1.<payload>.<mac>")
func (s *Store) IssueCredential(a *Account, ttl time.Duration) string {
	b, _ := json.Marshal(tokenBody{a.NSAID, a.PID, time.Now().Add(ttl).Unix()})
	p := "isr1." + base64.RawURLEncoding.EncodeToString(b)
	m := hmac.New(sha256.New, s.Derive("credential"))
	m.Write([]byte(p))
	return p + "." + base64.RawURLEncoding.EncodeToString(m.Sum(nil))
}

func (s *Store) CheckCredential(c string) (*Account, error) {
	i := strings.LastIndexByte(c, '.')
	if !strings.HasPrefix(c, "isr1.") || i < 5 {
		return nil, errors.New("not a credential")
	}
	m := hmac.New(sha256.New, s.Derive("credential"))
	m.Write([]byte(c[:i]))
	mac, err := base64.RawURLEncoding.DecodeString(c[i+1:])
	if err != nil || !hmac.Equal(mac, m.Sum(nil)) {
		return nil, errors.New("bad credential")
	}
	raw, err := base64.RawURLEncoding.DecodeString(c[5:i])
	if err != nil {
		return nil, err
	}
	var b tokenBody
	if err := json.Unmarshal(raw, &b); err != nil {
		return nil, err
	}
	if time.Now().Unix() > b.Exp {
		return nil, errors.New("credential expired")
	}
	s.mu.Lock()
	a := s.byNSA[b.NSA]
	s.mu.Unlock()
	if a == nil || a.PID != b.PID {
		return nil, errors.New("unknown account")
	}
	return a, nil
}

// AccountFile is the file the game runtime reads (INKSPLASH_ACCOUNT_FILE).
func (s *Store) AccountFile(a *Account, ttl time.Duration) string {
	return fmt.Sprintf("nsa_id=%s\nname=%s\ntoken=%s\n", a.NSAID, a.Name, s.IssueToken(a, ttl))
}

// SourceKey: the Kerberos key the client uses to open its ticket (sent in the login response).
func (s *Store) SourceKey(pid uint64) []byte {
	var b [8]byte
	binary.LittleEndian.PutUint64(b[:], pid)
	return s.Derive("source:" + string(b[:]))[:16]
}
