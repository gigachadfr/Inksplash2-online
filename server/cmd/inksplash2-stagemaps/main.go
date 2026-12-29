// inksplash2-stagemaps: the stages seen from above, for the website's match replays (inksplash2-server: replayview.go).
//
//	inksplash2-stagemaps -out DATA/stage-maps ROMFS...
//
// Drawn in flat colours from the simplified model every stage has for the game's own map (Model/Fld_<code>.*.szs:
// Yaz0 > SARC > FRES, model Fld_<code>_Map: ground, slopes, walls, fences; the Salmon Run stages from their collision, kcl.go), out of the player's own game files. Like the stages'
// screenshots, the pictures stay on the server, never in git. Two pictures per map code, their area in the name (x to the
// right, z down, in the game's units: those of the replays):
//
//	<code>@<x0>,<z0>,<x1>,<z1>.png    the stage, drawn
//	<code>.relief@<the same>.png      only its relief, black and white with transparency: goes over the ink, or over one flat colour
//	ground.json                       code -> the area of its ground that takes ink, seen from above, in square units
package main

import (
	"encoding/binary"
	"encoding/json"
	"errors"
	"flag"
	"fmt"
	"image"
	"image/color"
	"image/png"
	"log"
	"math"
	"os"
	"path/filepath"
	"runtime"
	"strings"
	"sync"
)

var le = binary.LittleEndian

func yaz0(b []byte) ([]byte, error) {
	if len(b) < 16 || string(b[:4]) != "Yaz0" {
		return b, nil
	}
	size := int(binary.BigEndian.Uint32(b[4:]))
	out := make([]byte, 0, size)
	for i := 16; len(out) < size; {
		if i >= len(b) {
			return nil, errors.New("yaz0: short")
		}
		code := b[i]
		i++
		for bit := byte(0x80); bit != 0 && len(out) < size; bit >>= 1 {
			if code&bit != 0 {
				if i >= len(b) {
					return nil, errors.New("yaz0: short")
				}
				out = append(out, b[i])
				i++
				continue
			}
			if i+2 > len(b) {
				return nil, errors.New("yaz0: short")
			}
			dist := (int(b[i]&15)<<8 | int(b[i+1])) + 1
			n := int(b[i] >> 4)
			i += 2
			if n == 0 {
				if i >= len(b) {
					return nil, errors.New("yaz0: short")
				}
				n = int(b[i]) + 16
				i++
			}
			if dist > len(out) {
				return nil, errors.New("yaz0: before the start")
			}
			for n += 2; n > 0; n-- {
				out = append(out, out[len(out)-dist])
			}
		}
	}
	return out, nil
}

// inside: the archive's file that starts with magic ("FRES": the models; kclMagic: the collision)
func inside(b []byte, magic string) []byte {
	if len(b) < 0x20 || string(b[:4]) != "SARC" {
		return nil
	}
	data, n := int(le.Uint32(b[12:])), int(le.Uint16(b[0x1a:]))
	for i := 0; i < n; i++ {
		e := b[0x20+16*i:]
		if f := b[data+int(le.Uint32(e[8:])) : data+int(le.Uint32(e[12:]))]; len(f) > 0x100 && string(f[:4]) == magic {
			return f
		}
	}
	return nil
}

type vec [3]float64

// half: a float of 16 bits
func half(v int) float64 {
	e, m := v>>10&31, float64(v&1023)
	f := math.Ldexp(1024+m, e-25)
	if e == 0 {
		f = math.Ldexp(m, -24)
	}
	if v>>15 != 0 {
		return -f
	}
	return f
}

type triangle struct {
	p    [3]vec
	kind string // the material's name
}

// mapModel: the triangles of the stage's own map model, Fld_<code>_Map (some files hold small ones for the pieces a mode adds
// too: <piece>_NoFld_Map). FRES 0.8; offsets from the start of the file.
func mapModel(b []byte, code string) (out []triangle, err error) {
	defer func() { // (a file that is not laid out as expected: an error, not a crash)
		if r := recover(); r != nil {
			out, err = nil, fmt.Errorf("model: %v", r)
		}
	}()
	u16 := func(o uint64) int { return int(le.Uint16(b[o:])) }
	u32 := func(o uint64) uint64 { return uint64(le.Uint32(b[o:])) }
	u64 := func(o uint64) uint64 { return le.Uint64(b[o:]) }
	name := func(o uint64) string { return string(b[o+2 : o+2+uint64(u16(o))]) }
	buffers := u64(u64(0x90) + 8)
	for m := u64(0x28); string(b[m:m+4]) == "FMDL"; m += 0x78 {
		if name(u64(m+0x10)) != "Fld_"+code+"_Map" {
			continue
		}
		shapes, materials := u64(m+0x30), u64(m+0x40)
		for i := 0; i < u16(m+0x6a); i++ {
			s := shapes + 0x70*uint64(i)
			vtx, mesh := u64(s+0x18), u64(s+0x20)
			kind := name(u64(materials + 0xb8*uint64(u16(s+0x5e)) + 0x10))
			at := u64(vtx + 0x10) // (its first attribute, the position: 3 floats, or 4 of 16 bits)
			short := b[at+9] == 0x15
			if name(u64(at)) != "_p0" || b[at+8] != 5 || (b[at+9] != 0x18 && !short) {
				return nil, errors.New("positions in an unknown format")
			}
			pos, stride := buffers+u32(vtx+0x50), u32(u64(vtx+0x40))
			faces, format, count, first := buffers+u32(mesh+0x20), u32(mesh+0x28), u32(mesh+0x2c), u32(mesh+0x30)
			for k := uint64(0); k+2 < count; k += 3 {
				t := triangle{kind: kind}
				for c := range t.p {
					var v uint64
					if format == 1 {
						v = uint64(u16(faces + 2*(k+uint64(c))))
					} else {
						v = u32(faces + 4*(k+uint64(c)))
					}
					p := pos + (v+first)*stride
					for a := range t.p[c] {
						if short {
							t.p[c][a] = half(u16(p + 2*uint64(a)))
						} else {
							t.p[c][a] = float64(math.Float32frombits(uint32(u32(p + 4*uint64(a)))))
						}
					}
				}
				out = append(out, t)
			}
		}
		return out, nil
	}
	return nil, errors.New("no map model")
}

const (
	scale  = 1.25 // pixels per unit
	super  = 3    // samples per pixel, each way
	margin = 6    // units around the model
)

type sample struct {
	h    float32
	kind uint8 // 0 nothing, 1 ground, 2 slope, 3 wall, 4 fence, 5 sand
}

func kindOf(material string) uint8 {
	switch {
	case strings.Contains(material, "Wall"):
		return 3
	case strings.Contains(material, "Slope"):
		return 2
	case strings.Contains(material, "Fence"):
		return 4
	case material == "Sand":
		return 5
	}
	return 1
}

func draw(tris []triangle) (drawn, relief *image.NRGBA, area [4]int, ground float64) {
	x0, z0, x1, z1 := math.Inf(1), math.Inf(1), math.Inf(-1), math.Inf(-1)
	low, high := math.Inf(1), math.Inf(-1)
	for _, t := range tris {
		for _, p := range t.p {
			x0, x1, z0, z1 = min(x0, p[0]), max(x1, p[0]), min(z0, p[2]), max(z1, p[2])
			if k := kindOf(t.kind); k < 3 || k == 5 {
				low, high = min(low, p[1]), max(high, p[1])
			}
		}
	}
	area = [4]int{int(math.Floor(x0)) - margin, int(math.Floor(z0)) - margin, int(math.Ceil(x1)) + margin, int(math.Ceil(z1)) + margin}
	w, h := int(float64(area[2]-area[0])*scale), int(float64(area[3]-area[1])*scale)
	sw, sh := w*super, h*super
	top := make([]sample, sw*sh)
	k := scale * super
	for _, t := range tris {
		var px, pz [3]float64
		for i, p := range t.p {
			px[i], pz[i] = (p[0]-float64(area[0]))*k, (p[2]-float64(area[1]))*k
		}
		d := (px[1]-px[0])*(pz[2]-pz[0]) - (px[2]-px[0])*(pz[1]-pz[0])
		if math.Abs(d) < 1e-9 { // (seen edge on)
			continue
		}
		kind := kindOf(t.kind)
		for y := max(0, int(min(pz[0], pz[1], pz[2]))); y <= min(sh-1, int(max(pz[0], pz[1], pz[2]))); y++ {
			for x := max(0, int(min(px[0], px[1], px[2]))); x <= min(sw-1, int(max(px[0], px[1], px[2]))); x++ {
				fx, fy := float64(x)+.5, float64(y)+.5
				b := ((fx-px[0])*(pz[2]-pz[0]) - (px[2]-px[0])*(fy-pz[0])) / d
				c := ((px[1]-px[0])*(fy-pz[0]) - (fx-px[0])*(pz[1]-pz[0])) / d
				if b < -1e-9 || c < -1e-9 || b+c > 1+1e-9 {
					continue
				}
				v := float32(t.p[0][1] + b*(t.p[1][1]-t.p[0][1]) + c*(t.p[2][1]-t.p[0][1]))
				if s := &top[y*sw+x]; s.kind == 0 || v > s.h {
					*s = sample{v, kind}
				}
			}
		}
	}
	for _, s := range top {
		if s.kind == 1 || s.kind == 2 || s.kind == 5 {
			ground += 1 / (k * k)
		}
	}
	at := func(x, y int) sample {
		if x < 0 || y < 0 || x >= sw || y >= sh {
			return sample{}
		}
		return top[y*sw+x]
	}
	span := max(high-low, 1)
	// look: the drawn colour of a sample, and its relief alone (light: above 0 white, below black)
	look := func(x, y int) (c [3]float64, light, a float64) {
		s := at(x, y)
		if s.kind == 0 {
			return
		}
		level := math.Max(0, math.Min(1, (float64(s.h)-low)/span)) // 0 the lowest ground, 1 the highest
		ground := [3]float64{58 + 62*level, 50 + 56*level, 78 + 74*level}
		c, light = ground, .16*level-.08
		switch s.kind {
		case 3:
			c, light = [3]float64{38 + 26*level, 31 + 24*level, 55 + 34*level}, -.45
		case 4:
			if (x+y)/(2*super)%3 == 0 {
				c, light = [3]float64{150, 142, 176}, .4
			}
		case 5:
			c, light = [3]float64{86 + 50*level, 78 + 44*level, 70 + 36*level}, light-.03
		case 2: // stripes along the slope's level lines
			if int(math.Floor(float64(s.h)/7))&1 == 0 {
				c, light = [3]float64{ground[0] + 15, ground[1] + 14, ground[2] + 17}, light+.1
			}
		}
		// a dark edge under every drop, a light one on top of it
		drop, rise := false, false
		for _, d := range [8][2]int{{1, 0}, {-1, 0}, {0, 1}, {0, -1}, {1, 1}, {-1, -1}, {1, -1}, {-1, 1}} {
			n := at(x+d[0]*4, y+d[1]*4)
			if n.kind == 0 || n.h < s.h-12 {
				drop = true
			} else if n.h > s.h+12 {
				rise = true
			}
		}
		for i := range c {
			if rise {
				c[i] *= .62
			} else if drop {
				c[i] = c[i]*.8 + 45
			}
		}
		if rise {
			light = min(light, 0) - .3
		} else if drop {
			light = max(light, 0) + .3
		}
		return c, light, 1
	}
	out := image.NewNRGBA(image.Rect(0, 0, w, h))
	relief = image.NewNRGBA(out.Rect)
	for y := 0; y < h; y++ {
		for x := 0; x < w; x++ {
			var c [3]float64
			var light, a float64
			for j := 0; j < super; j++ {
				for i := 0; i < super; i++ {
					s, sl, sa := look(x*super+i, y*super+j)
					a += sa
					light += sl
					for q := range c {
						c[q] += s[q]
					}
				}
			}
			if a == 0 {
				continue
			}
			out.SetNRGBA(x, y, color.NRGBA{uint8(c[0] / a), uint8(c[1] / a), uint8(c[2] / a), uint8(255 * a / (super * super))})
			shade := color.NRGBA{A: uint8(255 * min(1, math.Abs(light)/(super*super)))}
			if light > 0 {
				shade.R, shade.G, shade.B = 255, 255, 255
			}
			relief.SetNRGBA(x, y, shade)
		}
	}
	return out, relief, area, ground
}

// save writes a picture under its final name, and removes the ones of the same code with another area
func save(out, code string, a [4]int, img image.Image) error {
	old, _ := filepath.Glob(filepath.Join(out, code+"@*.png"))
	name := filepath.Join(out, fmt.Sprintf("%s@%d,%d,%d,%d.png", code, a[0], a[1], a[2], a[3]))
	w, err := os.Create(name + ".tmp")
	if err != nil {
		return err
	}
	err = (&png.Encoder{CompressionLevel: png.BestCompression}).Encode(w, img)
	if e := w.Close(); err == nil {
		err = e
	}
	if err != nil {
		os.Remove(name + ".tmp")
		return err
	}
	for _, o := range old {
		os.Remove(o)
	}
	return os.Rename(name+".tmp", name)
}

func one(file, code, out string) (float64, error) {
	b, err := os.ReadFile(file)
	if err != nil {
		return 0, err
	}
	if b, err = yaz0(b); err != nil {
		return 0, err
	}
	f := inside(b, "FRES")
	if f == nil {
		return 0, errors.New("no model file inside")
	}
	tris, err := mapModel(f, code)
	if k := inside(b, kclMagic); err != nil && k != nil && strings.HasPrefix(code, "Shake") { // (Salmon Run)
		tris, err = collision(k)
	}
	if err != nil {
		return 0, err
	}
	if len(tris) == 0 {
		return 0, errors.New("empty map model")
	}
	img, relief, area, ground := draw(tris)
	if err := save(out, code, area, img); err != nil {
		return 0, err
	}
	if err := save(out, code+".relief", area, relief); err != nil {
		return 0, err
	}
	log.Printf("%s: %d triangles, %dx%d, %.0f square units of ground", code, len(tris), img.Rect.Dx(), img.Rect.Dy(), ground)
	return ground, nil
}

func main() {
	log.SetFlags(0)
	out := flag.String("out", "", "folder of the pictures (the server's <data>/stage-maps)")
	flag.Parse()
	if *out == "" || flag.NArg() == 0 {
		log.Fatal("inksplash2-stagemaps -out DATA/stage-maps ROMFS... (the last ones first: updates after the base game)")
	}
	if err := os.MkdirAll(*out, 0o755); err != nil {
		log.Fatal(err)
	}
	files := map[string]string{}
	for _, dir := range flag.Args() {
		l, _ := filepath.Glob(filepath.Join(dir, "Model", "Fld_*.szs"))
		for _, f := range l {
			code, _, _ := strings.Cut(strings.TrimPrefix(filepath.Base(f), "Fld_"), ".")
			files[code] = f // (a later folder replaces an earlier one)
		}
	}
	if len(files) == 0 {
		log.Fatal("no Model/Fld_*.szs in ", flag.Args())
	}
	var wg sync.WaitGroup
	var mu sync.Mutex
	ground, without := map[string]int{}, []string{}
	room := make(chan bool, max(1, runtime.NumCPU()/4)) // (each one holds an unpacked stage, up to 200 MB)
	for code, f := range files {
		wg.Add(1)
		go func() {
			defer wg.Done()
			room <- true
			area, err := one(f, code, *out)
			<-room
			mu.Lock()
			defer mu.Unlock()
			if err != nil {
				without = append(without, code+" ("+err.Error()+")")
			} else {
				ground[code] = int(math.Round(area))
			}
		}()
	}
	wg.Wait()
	log.Printf("%d maps in %s; without: %s", len(ground), *out, strings.Join(without, ", "))
	if len(ground) == 0 {
		os.Exit(1)
	}
	b, _ := json.MarshalIndent(ground, "", " ")
	if err := os.WriteFile(filepath.Join(*out, "ground.json"), append(b, '\n'), 0o644); err != nil {
		log.Fatal(err)
	}
}
