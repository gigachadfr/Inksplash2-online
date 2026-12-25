// Package nex: NEX data encoding (Switch settings: 8-byte PIDs, structure headers), RMC, Kerberos.
package nex

import (
	"encoding/binary"
	"errors"
	"math"
	"time"
)

var ErrShort = errors.New("nex: stream too short")

// Reader reads little-endian NEX data.
type Reader struct {
	b   []byte
	off int
	err error
}

func NewReader(b []byte) *Reader { return &Reader{b: b} }

func (r *Reader) Err() error     { return r.err }
func (r *Reader) Remaining() int { return len(r.b) - r.off }
func (r *Reader) Rest() []byte   { v := r.b[r.off:]; r.off = len(r.b); return v }

func (r *Reader) Bytes(n int) []byte {
	if r.err != nil || n < 0 || r.off+n > len(r.b) {
		r.err = ErrShort
		return make([]byte, max(n, 0))
	}
	v := r.b[r.off : r.off+n]
	r.off += n
	return v
}
func (r *Reader) U8() uint8       { return r.Bytes(1)[0] }
func (r *Reader) Bool() bool      { return r.U8() != 0 }
func (r *Reader) U16() uint16     { return binary.LittleEndian.Uint16(r.Bytes(2)) }
func (r *Reader) U32() uint32     { return binary.LittleEndian.Uint32(r.Bytes(4)) }
func (r *Reader) U64() uint64     { return binary.LittleEndian.Uint64(r.Bytes(8)) }
func (r *Reader) S32() int32      { return int32(r.U32()) }
func (r *Reader) S64() int64      { return int64(r.U64()) }
func (r *Reader) F64() float64    { return math.Float64frombits(r.U64()) }
func (r *Reader) PID() uint64     { return r.U64() }
func (r *Reader) Buffer() []byte  { return r.Bytes(int(r.U32())) }
func (r *Reader) QBuffer() []byte { return r.Bytes(int(r.U16())) }
func (r *Reader) String() string {
	n := int(r.U16())
	if n == 0 {
		return ""
	}
	s := r.Bytes(n)
	if len(s) > 0 && s[len(s)-1] == 0 {
		s = s[:len(s)-1]
	}
	return string(s)
}

// Struct reads a structure header (version, size) and returns its body.
func (r *Reader) Struct() (version uint8, body *Reader) {
	version = r.U8()
	return version, NewReader(r.Buffer())
}

// AnyData reads an AnyDataHolder: type name and the encoded object (hierarchy of structures).
func (r *Reader) AnyData() (name string, body *Reader) {
	name = r.String()
	r.U32()
	return name, NewReader(r.Buffer())
}

func (r *Reader) ListU32() []uint32 {
	n := int(r.U32())
	if n > 1<<20 {
		r.err = ErrShort
		return nil
	}
	v := make([]uint32, 0, n)
	for i := 0; i < n && r.err == nil; i++ {
		v = append(v, r.U32())
	}
	return v
}
func (r *Reader) ListString() []string {
	n := int(r.U32())
	if n > 1<<16 {
		r.err = ErrShort
		return nil
	}
	v := make([]string, 0, n)
	for i := 0; i < n && r.err == nil; i++ {
		v = append(v, r.String())
	}
	return v
}

// Writer builds little-endian NEX data.
type Writer struct{ B []byte }

func (w *Writer) Bytes(b []byte) { w.B = append(w.B, b...) }
func (w *Writer) U8(v uint8)     { w.B = append(w.B, v) }
func (w *Writer) Bool(v bool) {
	if v {
		w.U8(1)
	} else {
		w.U8(0)
	}
}
func (w *Writer) U16(v uint16)     { w.B = binary.LittleEndian.AppendUint16(w.B, v) }
func (w *Writer) U32(v uint32)     { w.B = binary.LittleEndian.AppendUint32(w.B, v) }
func (w *Writer) U64(v uint64)     { w.B = binary.LittleEndian.AppendUint64(w.B, v) }
func (w *Writer) S32(v int32)      { w.U32(uint32(v)) }
func (w *Writer) S64(v int64)      { w.U64(uint64(v)) }
func (w *Writer) F64(v float64)    { w.U64(math.Float64bits(v)) }
func (w *Writer) PID(v uint64)     { w.U64(v) }
func (w *Writer) Buffer(b []byte)  { w.U32(uint32(len(b))); w.Bytes(b) }
func (w *Writer) QBuffer(b []byte) { w.U16(uint16(len(b))); w.Bytes(b) }
func (w *Writer) String(s string) {
	if s == "" {
		w.U16(1)
		w.U8(0)
		return
	}
	w.U16(uint16(len(s) + 1))
	w.Bytes([]byte(s))
	w.U8(0)
}
func (w *Writer) Result(code uint32)   { w.U32(code) }
func (w *Writer) DateTime(t time.Time) { w.U64(DateTime(t)) }

// Struct writes a structure header + body.
func (w *Writer) Struct(version uint8, body func(*Writer)) {
	var s Writer
	body(&s)
	w.U8(version)
	w.Buffer(s.B)
}

// AnyData writes an AnyDataHolder (the body already contains the structure hierarchy).
func (w *Writer) AnyData(name string, body func(*Writer)) {
	var s Writer
	body(&s)
	w.String(name)
	w.U32(uint32(len(s.B) + 4))
	w.Buffer(s.B)
}

func (w *Writer) ListU32(v []uint32) {
	w.U32(uint32(len(v)))
	for _, x := range v {
		w.U32(x)
	}
}

// DateTime packs a time the NEX way (UTC).
func DateTime(t time.Time) uint64 {
	t = t.UTC()
	return uint64(t.Second()) | uint64(t.Minute())<<6 | uint64(t.Hour())<<12 | uint64(t.Day())<<17 |
		uint64(t.Month())<<22 | uint64(t.Year())<<26
}
func FromDateTime(v uint64) time.Time {
	return time.Date(int(v>>26), time.Month((v>>22)&15), int((v>>17)&31), int((v>>12)&31), int((v>>6)&63), int(v&63), 0, time.UTC)
}

// Result codes (an error is the code | 0x80000000)
const (
	ResultSuccess             uint32 = 0x00010001
	CoreUnknown               uint32 = 0x80010001
	CoreNotImplemented        uint32 = 0x80010002
	CoreOperationAborted      uint32 = 0x80010004
	CoreException             uint32 = 0x80010005
	CoreAccessDenied          uint32 = 0x80010006
	CoreInvalidArgument       uint32 = 0x8001000A
	RendezVousInvalidUsername uint32 = 0x80030064
	RendezVousAccountExpired  uint32 = 0x80030068
)

// RawStruct returns a structure's version and raw body (to store and send back unchanged).
func (r *Reader) RawStruct() (uint8, []byte) {
	v := r.U8()
	return v, r.Buffer()
}

// RawStruct writes a stored structure back.
func (w *Writer) RawStruct(version uint8, body []byte) {
	w.U8(version)
	w.Buffer(body)
}

func (r *Reader) ListPID() []uint64 {
	n := int(r.U32())
	if n > 1<<16 {
		r.err = ErrShort
		return nil
	}
	v := make([]uint64, 0, n)
	for i := 0; i < n && r.err == nil; i++ {
		v = append(v, r.U64())
	}
	return v
}

func (w *Writer) ListPID(v []uint64) {
	w.U32(uint32(len(v)))
	for _, x := range v {
		w.U64(x)
	}
}

func (w *Writer) ListString(v []string) {
	w.U32(uint32(len(v)))
	for _, x := range v {
		w.String(x)
	}
}
