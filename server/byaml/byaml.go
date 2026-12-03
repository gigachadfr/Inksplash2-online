// Package byaml reads little-endian BYAML (versions 1-4): the Splatoon 2 BCAT files (VSSetting, CoopSetting,
// Festival). Values come back as map[string]any, []any, string, bool, int32, uint32, float32, int64, uint64,
// float64 or nil.
package byaml

import (
	"encoding/binary"
	"errors"
	"fmt"
	"math"
	"time"
)

var le = binary.LittleEndian

type reader struct {
	b          []byte
	keys, strs []string
	depth      int
}

// Parse returns the root node.
func Parse(b []byte) (any, error) {
	if len(b) < 16 || b[0] != 'Y' || b[1] != 'B' {
		return nil, errors.New("byaml: not a little-endian BYAML file")
	}
	r := &reader{b: b}
	keyOff, strOff, rootOff := le.Uint32(b[4:]), le.Uint32(b[8:]), le.Uint32(b[12:])
	var err error
	if r.keys, err = r.strtab(keyOff); err != nil {
		return nil, err
	}
	if r.strs, err = r.strtab(strOff); err != nil {
		return nil, err
	}
	if rootOff == 0 {
		return nil, nil
	}
	return r.node(rootOff)
}

func (r *reader) u24(o uint32) uint32 {
	return uint32(r.b[o]) | uint32(r.b[o+1])<<8 | uint32(r.b[o+2])<<16
}

func (r *reader) check(o, n uint32) error {
	if uint64(o)+uint64(n) > uint64(len(r.b)) {
		return fmt.Errorf("byaml: offset %#x out of range", o)
	}
	return nil
}

func (r *reader) strtab(o uint32) ([]string, error) {
	if o == 0 {
		return nil, nil
	}
	if err := r.check(o, 4); err != nil {
		return nil, err
	}
	n := r.u24(o + 1)
	if err := r.check(o+4, 4*(n+1)); err != nil {
		return nil, err
	}
	out := make([]string, n)
	for i := uint32(0); i < n; i++ {
		s, e := o+le.Uint32(r.b[o+4+4*i:]), o+le.Uint32(r.b[o+8+4*i:])
		if s > e || r.check(s, e-s) != nil {
			return nil, errors.New("byaml: bad string table")
		}
		str := r.b[s:e]
		for j, c := range str {
			if c == 0 {
				str = str[:j]
				break
			}
		}
		out[i] = string(str)
	}
	return out, nil
}

func (r *reader) value(t byte, v uint32) (any, error) {
	switch t {
	case 0xA0:
		if int(v) >= len(r.strs) {
			return nil, errors.New("byaml: bad string index")
		}
		return r.strs[v], nil
	case 0xD0:
		return v != 0, nil
	case 0xD1:
		return int32(v), nil
	case 0xD2:
		return math.Float32frombits(v), nil
	case 0xD3:
		return v, nil
	case 0xD4, 0xD5, 0xD6:
		if err := r.check(v, 8); err != nil {
			return nil, err
		}
		x := le.Uint64(r.b[v:])
		switch t {
		case 0xD4:
			return int64(x), nil
		case 0xD5:
			return x, nil
		}
		return math.Float64frombits(x), nil
	case 0xFF:
		return nil, nil
	case 0xC0, 0xC1:
		return r.node(v)
	}
	return nil, fmt.Errorf("byaml: node type %#x", t)
}

func (r *reader) node(o uint32) (any, error) {
	if r.depth > 64 {
		return nil, errors.New("byaml: too deep")
	}
	r.depth++
	defer func() { r.depth-- }()
	if err := r.check(o, 4); err != nil {
		return nil, err
	}
	t, n := r.b[o], r.u24(o+1)
	switch t {
	case 0xC0:
		vo := o + 4 + (n+3)&^3
		if err := r.check(vo, 4*n); err != nil {
			return nil, err
		}
		out := make([]any, n)
		for i := uint32(0); i < n; i++ {
			v, err := r.value(r.b[o+4+i], le.Uint32(r.b[vo+4*i:]))
			if err != nil {
				return nil, err
			}
			out[i] = v
		}
		return out, nil
	case 0xC1:
		if err := r.check(o+4, 8*n); err != nil {
			return nil, err
		}
		out := make(map[string]any, n)
		for i := uint32(0); i < n; i++ {
			e := o + 4 + 8*i
			k := r.u24(e)
			if int(k) >= len(r.keys) {
				return nil, errors.New("byaml: bad key index")
			}
			v, err := r.value(r.b[e+3], le.Uint32(r.b[e+4:]))
			if err != nil {
				return nil, err
			}
			out[r.keys[k]] = v
		}
		return out, nil
	}
	return r.value(t, o)
}

// ---- helpers to walk parsed nodes

func Map(v any) map[string]any { m, _ := v.(map[string]any); return m }
func List(v any) []any         { l, _ := v.([]any); return l }
func Str(v any) string         { s, _ := v.(string); return s }

func Int(v any) int64 {
	switch x := v.(type) {
	case int32:
		return int64(x)
	case uint32:
		return int64(x)
	case int64:
		return x
	case uint64:
		return int64(x)
	case float32:
		return int64(x)
	case float64:
		return int64(x)
	case bool:
		if x {
			return 1
		}
	}
	return 0
}

func Float(v any) float64 {
	switch x := v.(type) {
	case float32:
		return float64(x)
	case float64:
		return x
	}
	return float64(Int(v))
}

// Time parses the files' date strings ("2026-12-04T12:00:00", UTC, or with an offset).
func Time(v any) time.Time {
	s := Str(v)
	for _, f := range []string{time.RFC3339, "2006-01-02T15:04:05"} {
		if t, err := time.Parse(f, s); err == nil {
			return t.UTC()
		}
	}
	return time.Time{}
}
