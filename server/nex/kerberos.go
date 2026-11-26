package nex

import (
	"crypto/hmac"
	"crypto/md5"
	"crypto/rand"
	"crypto/rc4"
	"errors"
	"time"
)

const SessionKeySize = 32 // Switch

// KerberosEncrypt: RC4(key) then HMAC-MD5(key, encrypted) appended.
func KerberosEncrypt(key, data []byte) []byte {
	c, _ := rc4.NewCipher(key)
	out := make([]byte, len(data), len(data)+16)
	c.XORKeyStream(out, data)
	m := hmac.New(md5.New, key)
	m.Write(out)
	return m.Sum(out)
}

func KerberosDecrypt(key, data []byte) ([]byte, error) {
	if len(data) < 16 {
		return nil, errors.New("kerberos: buffer too short")
	}
	enc, mac := data[:len(data)-16], data[len(data)-16:]
	m := hmac.New(md5.New, key)
	m.Write(enc)
	if !hmac.Equal(m.Sum(nil), mac) {
		return nil, errors.New("kerberos: bad checksum")
	}
	c, _ := rc4.NewCipher(key)
	out := make([]byte, len(enc))
	c.XORKeyStream(out, enc)
	return out, nil
}

func RandomBytes(n int) []byte { b := make([]byte, n); rand.Read(b); return b }

// ServerTicket is what the secure server receives back (ticket version 1: random per-ticket key).
type ServerTicket struct {
	Issued     time.Time
	SourcePID  uint64
	SessionKey []byte
}

// SealServerTicket encrypts the internal ticket with the secure server's key.
func SealServerTicket(serverKey []byte, t ServerTicket) []byte {
	var info Writer
	info.DateTime(t.Issued)
	info.PID(t.SourcePID)
	info.Bytes(t.SessionKey)
	tk := RandomBytes(16)
	h := md5.Sum(append(append([]byte{}, serverKey...), tk...))
	var w Writer
	w.Buffer(tk)
	w.Buffer(KerberosEncrypt(h[:], info.B))
	return w.B
}

func OpenServerTicket(serverKey, data []byte) (ServerTicket, error) {
	r := NewReader(data)
	tk := r.Buffer()
	enc := r.Buffer()
	if r.Err() != nil {
		return ServerTicket{}, r.Err()
	}
	h := md5.Sum(append(append([]byte{}, serverKey...), tk...))
	dec, err := KerberosDecrypt(h[:], enc)
	if err != nil {
		return ServerTicket{}, err
	}
	ir := NewReader(dec)
	t := ServerTicket{Issued: FromDateTime(ir.U64()), SourcePID: ir.PID(), SessionKey: ir.Bytes(SessionKeySize)}
	return t, ir.Err()
}

// ClientTicket: what the client decrypts with its source key.
func SealClientTicket(sourceKey, sessionKey []byte, targetPID uint64, internal []byte) []byte {
	var w Writer
	w.Bytes(sessionKey)
	w.PID(targetPID)
	w.Buffer(internal)
	return KerberosEncrypt(sourceKey, w.B)
}
