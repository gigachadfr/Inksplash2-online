package main

import (
	"encoding/binary"
	"os"
	"path/filepath"
	"testing"
)

// A made-up 1-vs-1 battle: the stage follows the result byte (what comes before the scores is the header of their structure).
func TestVSResultLayout(t *testing.T) {
	u32 := func(b []byte, l ...uint32) []byte {
		for _, v := range l {
			b = binary.LittleEndian.AppendUint32(b, v)
		}
		return b
	}
	body := func(b []byte) []byte { return append(u32([]byte{0}, uint32(len(b))), b...) }
	record := func(account uint64, name string, weapon, kills uint32) []byte {
		p := binary.LittleEndian.AppendUint64(nil, account)
		p = append(binary.LittleEndian.AppendUint16(p, uint16(len(name)+1)), name+"\x00"...)
		p = append(p, 20)
		p = u32(p, 0, 0, 0, 0xffffffff, weapon)
		for gear := uint32(1); gear <= 3; gear++ {
			p = u32(p, gear, 0) // (no abilities)
		}
		r := u32(body(p), kills, 1, 2, 3, 640, 0)
		return append(u32(append(body(r), 0), 0), u32(nil, 0, 0)...)
	}
	b := u32(nil, 0, 1)
	b = append(b, 2) // (lost)
	b = u32(b, 9)
	b = append(b, record(1001, "Ann", 40, 5)...)
	b = u32(b, 0, 1)
	b = append(b, record(1002, "Bob", 0, 7)...)
	b = u32(b, 0)
	b = binary.LittleEndian.AppendUint64(b, 2026<<26|12<<22|24<<17|5<<12|30<<6|15)
	b = u32(b, 0, 0, 0, 0)
	raw := append(body(b), body(u32(nil, 412, 503, 0))...)
	v, err := decodeVSResult(raw, 61)
	if err != nil {
		t.Fatal(err)
	}
	if v.Stage != 9 || v.Rule != 0 || v.Win || v.MyScore != 412 || v.TheirScore != 503 || v.Me.Name != "Ann" || v.Me.Kills != 5 ||
		len(v.Team) != 0 || len(v.Opponents) != 1 || v.Opponents[0].Weapon != 0 || v.Start.Minute() != 30 {
		t.Errorf("%+v", v)
	}
	if v, err = decodeVSResult(raw, 62); err != nil || v.Rule != -1 {
		t.Errorf("a ranked battle's rule is not in the file: %+v %v", v, err)
	}
	if _, err = decodeVSResult(raw[:len(raw)-20], 61); err == nil {
		t.Error("a cut file was read")
	}
}

// INKSPLASH_TEST_RESULTS=<results dir> (copies of real uploads: <pid>/<time>-61-UploadRegularMatchResultV2.bin)
func TestDecodeVSResults(t *testing.T) {
	dir := os.Getenv("INKSPLASH_TEST_RESULTS")
	if dir == "" {
		t.Skip("INKSPLASH_TEST_RESULTS not set")
	}
	files, _ := filepath.Glob(filepath.Join(dir, "*", "*-61-*.bin"))
	if len(files) == 0 {
		t.Skip("no battle uploads")
	}
	for _, f := range files {
		raw, _ := os.ReadFile(f)
		v, err := decodeVSResult(raw, 61)
		if err != nil {
			t.Fatalf("%s: %v", f, err)
		}
		t.Logf("%s: win %v %s rule %d stage %d %d-%d me %+v team %d opponents %d raw %v", filepath.Base(f), v.Win, v.Start,
			v.Rule, v.Stage, v.MyScore, v.TheirScore, v.Me, len(v.Team), len(v.Opponents), v.Raw)
		for _, o := range v.Opponents {
			t.Logf("  opponent %+v", o)
		}
	}
}
