package nex

import "errors"

// RMC request / response framing (inside PRUDP DATA payloads).
type Request struct {
	Protocol uint16
	CallID   uint32
	Method   uint32
	Params   []byte
}

func ParseRequest(b []byte) (Request, error) {
	r := NewReader(b)
	size := int(r.U32())
	if r.Err() != nil || size != r.Remaining() {
		return Request{}, errors.New("rmc: bad size")
	}
	p := uint16(r.U8())
	if p&0x80 == 0 {
		return Request{}, errors.New("rmc: not a request")
	}
	p &^= 0x80
	if p == 0x7F {
		p = r.U16()
	}
	q := Request{Protocol: p, CallID: r.U32(), Method: r.U32()}
	q.Params = r.Rest()
	return q, r.Err()
}

func header(w *Writer, protocol uint16, request bool) {
	f := uint8(0)
	if request {
		f = 0x80
	}
	if protocol < 0x7F {
		w.U8(uint8(protocol) | f)
	} else {
		w.U8(0x7F | f)
		w.U16(protocol)
	}
}

func finish(body []byte) []byte {
	var w Writer
	w.U32(uint32(len(body)))
	w.Bytes(body)
	return w.B
}

func Success(protocol uint16, callID, method uint32, data []byte) []byte {
	var w Writer
	header(&w, protocol, false)
	w.U8(1)
	w.U32(callID)
	w.U32(method | 0x8000)
	w.Bytes(data)
	return finish(w.B)
}

func Error(protocol uint16, callID, code uint32) []byte {
	var w Writer
	header(&w, protocol, false)
	w.U8(0)
	w.U32(code)
	w.U32(callID)
	return finish(w.B)
}

// Notification-style request sent by the server (e.g. NotificationEvent protocol 14).
func NewRequest(protocol uint16, callID, method uint32, data []byte) []byte {
	var w Writer
	header(&w, protocol, true)
	w.U32(callID)
	w.U32(method)
	w.Bytes(data)
	return finish(w.B)
}
