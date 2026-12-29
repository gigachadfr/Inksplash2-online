package main

import (
	"fmt"
	"math"
)

const kclMagic = "\x02\x02\x00\x00"

// The Salmon Run stages have no simplified model for the game's own map. Their collision (Fld_<code>.kcl in the same archive) has every
// surface a player can stand on: KCL version 2, a list of models, each with positions, normals and prisms (a corner, the triangle's own normal,
// the normals of its three sides and a length).
func sub(a, b vec) vec { return vec{a[0] - b[0], a[1] - b[1], a[2] - b[2]} }
func dot(a, b vec) float64 {
	return a[0]*b[0] + a[1]*b[1] + a[2]*b[2]
}
func cross(a, b vec) vec {
	return vec{a[1]*b[2] - a[2]*b[1], a[2]*b[0] - a[0]*b[2], a[0]*b[1] - a[1]*b[0]}
}

// cable: a wire (less than .8 units wide), or long, less than 4 units wide, and not level
func cable(p [3]vec) bool {
	long := 0.
	for i := range p {
		d := sub(p[(i+1)%3], p[i])
		long = max(long, dot(d, d))
	}
	n := cross(sub(p[1], p[0]), sub(p[2], p[0]))
	if long > 8*8 && dot(n, n) < .64*long {
		return true
	}
	return long > 60*60 && dot(n, n) < 16*long && max(p[0][1], p[1][1], p[2][1])-min(p[0][1], p[1][1], p[2][1]) > 12
}

// noWires: without the pieces (triangles that touch) which are long and have next to no surface: cables, ropes, handrails
func noWires(l []triangle) []triangle {
	parent := make([]int, len(l))
	var root func(i int) int
	root = func(i int) int {
		if parent[i] != i {
			parent[i] = root(parent[i])
		}
		return parent[i]
	}
	corner := map[[3]int]int{}
	for i, q := range l {
		parent[i] = i
		for _, p := range q.p {
			k := [3]int{int(math.Round(p[0])), int(math.Round(p[1])), int(math.Round(p[2]))}
			if j, ok := corner[k]; ok {
				parent[root(i)] = root(j)
			} else {
				corner[k] = i
			}
		}
	}
	type piece struct {
		low, high vec
		area      float64
	}
	all := map[int]*piece{}
	for i, q := range l {
		c := all[root(i)]
		if c == nil {
			c = &piece{low: q.p[0], high: q.p[0]}
			all[root(i)] = c
		}
		for _, p := range q.p {
			for k := range p {
				c.low[k], c.high[k] = min(c.low[k], p[k]), max(c.high[k], p[k])
			}
		}
		n := cross(sub(q.p[1], q.p[0]), sub(q.p[2], q.p[0]))
		c.area += math.Sqrt(dot(n, n)) / 2
	}
	var out []triangle
	for i, q := range l {
		c := all[root(i)]
		if d := sub(c.high, c.low); dot(d, d) > 40*40 && c.area < 5*math.Sqrt(dot(d, d)) {
			continue
		}
		out = append(out, q)
	}
	return out
}

// collision: the surfaces seen from above. The sea is a plane of its own (attribute 0, like the decor around the stage): left out; the decor
// is kept where the stage leads to it. Attribute 3 is sand: the beach, under water at high tide.
func collision(b []byte) (out []triangle, err error) {
	defer func() {
		if r := recover(); r != nil {
			out, err = nil, fmt.Errorf("collision: %v", r)
		}
	}()
	var decor []triangle
	special := map[uint32][]triangle{}
	models, n := le.Uint32(b[8:]), int(le.Uint32(b[12:]))
	for i := 0; i < n; i++ {
		m := b[le.Uint32(b[models+4*uint32(i):]):]
		u16 := func(o uint32) uint32 { return uint32(le.Uint16(m[o:])) }
		f32 := func(o uint32) float64 { return float64(math.Float32frombits(le.Uint32(m[o:]))) }
		at := func(array, k uint32) vec { return vec{f32(array + 12*k), f32(array + 12*k + 4), f32(array + 12*k + 8)} }
		pos, nor, tri, end := le.Uint32(m), le.Uint32(m[4:]), le.Uint32(m[8:]), le.Uint32(m[12:])
		for t := tri; t+20 <= end; t += 20 {
			length, p0, dir := f32(t), at(pos, u16(t+4)), at(nor, u16(t+6))
			a, c, d := at(nor, u16(t+8)), at(nor, u16(t+10)), at(nor, u16(t+12))
			ca, cb := cross(a, dir), cross(c, dir)
			da, db := dot(ca, d), dot(cb, d)
			if math.Abs(da) < 1e-6 || math.Abs(db) < 1e-6 {
				continue
			}
			if dir[1] < .3 { // (a wall or a ceiling)
				continue
			}
			q := triangle{p: [3]vec{p0, p0, p0}, kind: "Ground"}
			for k := range p0 {
				q.p[1][k] += cb[k] * length / db
				q.p[2][k] += ca[k] * length / da
			}
			attribute := u16(t + 14)
			if attribute&0x600 != 0 || cable(q.p) { // (the blocks in the sea)
				continue
			}
			switch {
			case attribute&31 == 3:
				q.kind = "Sand"
			case dir[1] < .97:
				q.kind = "Slope"
			}
			if attribute == 0 {
				if n := cross(sub(q.p[1], q.p[0]), sub(q.p[2], q.p[0])); dot(n, n) < 4*3000*3000 {
					decor = append(decor, q)
				}
				continue
			}
			if attribute&0x3000 != 0 {
				special[attribute] = append(special[attribute], q)
				continue
			}
			out = append(out, q)
		}
	}
	for _, l := range special { // (the walls' tops of a stage, or a tower far above another one)
		top := math.Inf(-1)
		for _, q := range l {
			top = max(top, q.p[0][1], q.p[1][1], q.p[2][1])
		}
		if top < 300 {
			out = append(out, l...)
		}
	}
	// decor: what the stage's own surfaces lead to, seen from above in cells of 4 units
	const side = 700
	cells := func(q triangle, each func(i int)) {
		n := int(math.Ceil(math.Sqrt(max(dot(sub(q.p[1], q.p[0]), sub(q.p[1], q.p[0])), dot(sub(q.p[2], q.p[0]), sub(q.p[2], q.p[0])))) / 3))
		for i := 0; i <= n; i++ {
			for j := 0; i+j <= n; j++ {
				u, v := float64(i)/float64(max(n, 1)), float64(j)/float64(max(n, 1))
				x := q.p[0][0] + u*(q.p[1][0]-q.p[0][0]) + v*(q.p[2][0]-q.p[0][0])
				z := q.p[0][2] + u*(q.p[1][2]-q.p[0][2]) + v*(q.p[2][2]-q.p[0][2])
				if cx, cz := int(x/4)+side/2, int(z/4)+side/2; cx > 0 && cz > 0 && cx < side-1 && cz < side-1 {
					each(cz*side + cx)
				}
			}
		}
	}
	const own, maybe = 1, 2
	grid, open := make([]uint8, side*side), []int{}
	for _, q := range decor {
		cells(q, func(i int) { grid[i] = maybe })
	}
	for _, q := range out {
		cells(q, func(i int) {
			if grid[i] != own {
				grid[i], open = own, append(open, i)
			}
		})
	}
	for len(open) > 0 {
		i := open[len(open)-1]
		open = open[:len(open)-1]
		for _, d := range [4]int{1, -1, side, -side} {
			if j := i + d; j > side && j < side*(side-1) && grid[j] == maybe {
				grid[j], open = own, append(open, j)
			}
		}
	}
	for _, q := range decor {
		in := false
		cells(q, func(i int) { in = in || grid[i] == own })
		if in {
			out = append(out, q)
		}
	}
	return noWires(out), nil
}
