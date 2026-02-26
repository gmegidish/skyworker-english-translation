# RIB Image Format

File format used by **Skyworker** (1994, BMWi / Y&R Interactive Media / The Art Department), a DOS point-and-click adventure game. Files use the `.RAW` extension but contain a proprietary compressed image format with the magic bytes `RIB`.

## Header

| Offset | Size | Description |
|--------|------|-------------|
| 0 | 4 | Magic: `RIB\0` (52 49 42 00) |
| 4 | 2 | Uncompressed size (uint16 little-endian) |
| 6 | 2 | Reserved (always 0 for full-screen images) |

For full-screen 320x200 images (NR*.RAW, INT*.RAW), the uncompressed size is `0xFD00` = 64768 = 64000 pixels + 768 bytes palette. Smaller images (MOD*.RAW, sprites) have varying sizes.

## Uncompressed Data Layout

The decompressed output contains:

1. **Pixel data** (first 64000 bytes): VGA mode 13h linear framebuffer, 320x200, one byte per pixel as a palette index.
2. **VGA palette** (last 768 bytes): 256 entries of 3 bytes each (R, G, B), using VGA 6-bit color range (0-63). Multiply each component by 4 to convert to 8-bit RGB.

## Compression

The compression is a custom LZ-style scheme. The key characteristic is that it decompresses **backwards**: the decoder reads from the end of the compressed data toward the beginning, and writes from the end of the output buffer toward the beginning. This allows in-place decompression where the compressed and decompressed data share the same memory buffer.

The decompression routine in GAME.EXE uses x86 string instructions with the direction flag set (STD): `LODSB`/`LODSW` decrement SI, `STOSB` decrements DI, and `REP MOVSB` copies in descending order.

### Opcode Encoding

Each iteration reads one command byte. The high nibble determines the operation:

#### RLE Fill (high nibble 0x0)
Bytes `0x00`-`0x0F`. Fills a run of identical bytes.
- Count = low_nibble + 4 (range: 4-19)
- Next byte read = fill value
- Total: 2 bytes consumed

#### RLE Fill Extended (high nibble 0x1)
Bytes `0x10`-`0x1F`. Fills a longer run of identical bytes.
- Next byte read = count_lo
- Count = (low_nibble << 8 | count_lo) + 20 (range: 20-4115)
- Next byte read = fill value
- Total: 3 bytes consumed

#### Literal Copy (high nibble 0x2)
Bytes `0x20`-`0x2F`. Copies literal bytes from the compressed stream.
- Count = low_nibble + 1 (range: 1-16)
- Total: 1 + count bytes consumed

#### Literal Copy Extended (high nibble 0x3)
Bytes `0x30`-`0x3F`. Copies a longer run of literal bytes.
- Next byte read = count_lo
- Count = (low_nibble << 8 | count_lo) + 17 (range: 17-4112)
- Total: 2 + count bytes consumed

#### Sub-dispatched Operations (high nibble 0x4)
Bytes `0x40`-`0x4F`. The low nibble selects a sub-operation:

**0x40** — Long literal copy:
- Reads a 16-bit word = count
- Copies that many literal bytes from the compressed stream
- Uses DEC SI; LODSW; INC SI pattern (reads the 2 bytes at [SI-1..SI], net SI -= 2)

**0x41** — Long back-reference (offset + count as words):
- Reads a 16-bit word = offset (DEC SI; LODSW)
- Reads a second 16-bit word = count (LODSW; INC SI)
- Offset is masked: high byte AND 0x0F, then +2
- Copies `count` bytes from output[dst_pos + offset + 2] going backward

**0x42** — Back-reference with peeked count:
- Reads a 16-bit word = offset (DEC SI; LODSW)
- Count = byte peeked at [SI+1] + 17 (reads without advancing the stream pointer)
- Offset is masked: high byte AND 0x0F, then +2

**0x43-0x4F** — Short back-reference:
- Count = low_nibble + 1 (range: 4-16)
- Reads 2 bytes: offset_hi (AND 0x0F), offset_lo
- Offset = (offset_hi << 8 | offset_lo) + 2

#### Back-reference, 3-byte (high nibble 0x5)
Bytes `0x50`-`0x5F`.
- Reads byte1 = offset low byte
- Reads byte2 = count raw value
- Offset = (low_nibble << 8 | byte1) + 2
- Count = byte2 + 14
- Total: 3 bytes consumed

#### Back-reference, 2-byte (high nibbles 0x6-0xF)
Bytes `0x60`-`0xFF`. The most common opcode for pattern matching.
- Reads 1 byte = offset low byte
- Offset = (low_nibble << 8 | byte) + 2 (range: 2-4097)
- Count = high_nibble - 2 (range: 4-13)
- Total: 2 bytes consumed

### Back-reference Details

All back-references copy from already-decompressed data at a positive offset from the current write position. Since decompression proceeds backward (from high addresses to low), "already decompressed" data is at higher addresses. The source position is calculated as `dst_pos + offset + 2`, and both source and destination pointers decrement during the copy.

## File Inventory

The DAT directory contains 87 `.RAW` files:

| Pattern | Count | Description |
|---------|-------|-------------|
| NR*.RAW | 35 | Background scenes (full 320x200 + palette) |
| INT*.RAW | 4 | Intro/cutscene images (full 320x200 + palette) |
| MOD*.RAW | 21 | Partial/overlay images (varying sizes) |
| Other | 27 | UI elements, sprites, menus |

## Building the Converter

```sh
# macOS with Homebrew
cc -O2 -o rib2png rib2png.c \
   -I$(brew --prefix libpng)/include \
   -L$(brew --prefix libpng)/lib -lpng

# Linux
cc -O2 -o rib2png rib2png.c -lpng

# Usage
./rib2png NR21.RAW              # outputs NR21.png
./rib2png NR21.RAW output.png   # explicit output path

# Batch convert all full-screen images
for f in NR*.RAW INT*.RAW; do ./rib2png "$f"; done
```

## References

- Game: Skyworker (1994), German educational adventure game
- Publisher: BMWi (German Federal Ministry for Economic Affairs)
- Developer: Y&R Interactive Media / The Art Department
- Platform: MS-DOS, 286+, VGA (mode 13h, 320x200x256)
- Decompression routine found at file offset `0x13200`-`0x133B0` in GAME.EXE
