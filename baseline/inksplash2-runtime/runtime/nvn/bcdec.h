// BC4, BC5, BC6H and BC7 decoders, for GPUs without them (phones: Samsung's Xclipse driver has BC1 to BC3 only).
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef enum { BCDEC_NONE, BCDEC_BC4U, BCDEC_BC4S, BCDEC_BC5U, BCDEC_BC5S, BCDEC_BC6S, BCDEC_BC6U, BCDEC_BC7 } BcDecKind;

uint32_t bcdec_block_bytes(BcDecKind k);   // 8 or 16
uint32_t bcdec_texel_bytes(BcDecKind k);   // of the result: R8 1, RG8 2, RGBA16F 8, RGBA8 4
// blocks: row-major blocks covering ceil(w/4) x ceil(h/4). out: w*h texels, tightly packed rows.
void bcdec_decode(BcDecKind k, const uint8_t *blocks, uint32_t w, uint32_t h, uint8_t *out);
