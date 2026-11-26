package prudp

import (
	"encoding/binary"
	"errors"
	"fmt"
)

const (
	TypeSyn        = 0
	TypeConnect    = 1
	TypeData       = 2
	TypeDisconnect = 3
	TypePing       = 4

	FlagAck      = 0x001
	FlagReliable = 0x002
	FlagNeedAck  = 0x004
	FlagHasSize  = 0x008
	FlagMultiAck = 0x200

	OptSupport   = 0
	OptConnSig   = 1
	OptLiteSig   = 0x80
	StreamSecure = 10
)

type Packet struct {
	SrcType, DstType uint8
	SrcPort, DstPort uint8
	Fragment         uint8
	Type             uint8
	Flags            uint16
	Seq              uint16
	Options          []Option
	Payload          []byte
}

type Option struct {
	ID    uint8
	Value []byte
}

func (p *Packet) Opt(id uint8) []byte {
	for _, o := range p.Options {
		if o.ID == id {
			return o.Value
		}
	}
	return nil
}

func (p *Packet) String() string {
	names := []string{"SYN", "CONNECT", "DATA", "DISCONNECT", "PING"}
	t := fmt.Sprint(p.Type)
	if int(p.Type) < len(names) {
		t = names[p.Type]
	}
	return fmt.Sprintf("%s flags=%#x seq=%d frag=%d port %d->%d payload=%d", t, p.Flags, p.Seq, p.Fragment, p.SrcPort, p.DstPort, len(p.Payload))
}

// decode parses every packet in one WebSocket message.
func decode(b []byte) ([]*Packet, error) {
	var out []*Packet
	for len(b) > 0 {
		if len(b) < 12 || b[0] != 0x80 {
			return out, errors.New("prudp: bad lite header")
		}
		optLen, size := int(b[1]), int(binary.LittleEndian.Uint16(b[2:]))
		if len(b) < 12+optLen+size {
			return out, errors.New("prudp: truncated packet")
		}
		tf := binary.LittleEndian.Uint16(b[8:])
		p := &Packet{SrcType: b[4] >> 4, DstType: b[4] & 15, SrcPort: b[5], DstPort: b[6], Fragment: b[7],
			Type: uint8(tf & 15), Flags: tf >> 4, Seq: binary.LittleEndian.Uint16(b[10:])}
		o := b[12 : 12+optLen]
		for len(o) >= 2 {
			id, n := o[0], int(o[1])
			if len(o) < 2+n {
				return out, errors.New("prudp: bad option")
			}
			p.Options = append(p.Options, Option{id, append([]byte(nil), o[2:2+n]...)})
			o = o[2+n:]
		}
		p.Payload = append([]byte(nil), b[12+optLen:12+optLen+size]...)
		out = append(out, p)
		b = b[12+optLen+size:]
	}
	return out, nil
}

func (p *Packet) encode() []byte {
	var opts []byte
	for _, o := range p.Options {
		opts = append(opts, o.ID, byte(len(o.Value)))
		opts = append(opts, o.Value...)
	}
	b := []byte{0x80, byte(len(opts))}
	b = binary.LittleEndian.AppendUint16(b, uint16(len(p.Payload)))
	b = append(b, p.SrcType<<4|p.DstType, p.SrcPort, p.DstPort, p.Fragment)
	b = binary.LittleEndian.AppendUint16(b, uint16(p.Type)|p.Flags<<4)
	b = binary.LittleEndian.AppendUint16(b, p.Seq)
	b = append(b, opts...)
	return append(b, p.Payload...)
}
