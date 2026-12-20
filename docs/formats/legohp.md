# LEGO Harry Potter: Years 1-4 (PSP, ULUS-10500): file formats

What Spooky Cerberus knows about the files on the disc. It was worked out by reading the files and the game's own code
(`ULUS10500` EBOOT, addresses as loaded at `0x08804000`). All integers are little-endian. The launcher's code is the
reference: `profiles/legohp/launcher/fib.cpp` and `fnmdl.cpp`.

## `USRDIR/legoharrypotterpsp.fib`: the archive ("FUSE1.00")

- Header: `"FUSE1.00"`, `u32` entries (155 083), `u32 0`, `u32` where the index starts, `u32 0x400000C6`.
- Index at the end, 12 bytes per entry, **sorted by the first field**: `u32 hash`, `u32 offset`, `u32 flags | size`
  (top two bits `01` = compressed; the rest is the size once unpacked).
- There are only **9 236 distinct files**. Each is stored several times (up to ~17 copies), so the UMD can read the copy
  nearest to where it already is. Every copy of a hash has the same size.
- **Hash** = CRC-32 of the path **in lower case with `/`**, standard table (`0xEDB88320`), **without the final xor**
  (`~zlib.crc32(path)`).
- The archive keeps no names. The launcher tries every word found in the files as `models/<w>/<w>.bfnmdl`: that finds 854
  of the 857 models found so far (the other 3 are named only in the EBOOT).

### Compression

A compressed file is a series of pieces: `u32 0x40000000 | packed size`, then that many bytes. Each piece unpacks to
32 KB (the last one to the rest). The packed size counts only the bytes after its own `u32`. Inside a piece, LZ (the
game's decompressor is at `0x088F7E9C`): each step's first byte `b0` says how many bytes follow as they are (literals),
then how many to copy from `distance` bytes back:

| `b0` | bytes | literals | length | distance |
|---|---|---|---|---|
| `0xxxxxxx` | 2 | `(b0>>2)&3` | `((b0>>4)&7)+3` | `((b0&3)<<8 \| b1)+1` |
| `10xxxxxx` | 3 | `b1>>6` | `(b0&0x3F)+4` | `((b1&0x3F)<<8 \| b2)+1` |
| `110xxxxx` | 4 | `(b0>>3)&3` | `(((b0>>1)&3)<<8 \| b3)+5` | `((b0&1)<<16 \| b1<<8 \| b2)+1` |
| `111xxxxx` | 1 | `((b0&0x1F)+1)*4`, no copy | | |
| `0xFC`-`0xFF` | 1 | `b0&3`, and the piece ends | | |

All 9 236 files unpack to their listed size (314 MB in all).

### What is inside

| Path | What |
|---|---|
| `models/<name>/<name>.bfnmdl` | a model (below) |
| `models/<name>/<name>.bfnskl`, `<name><anim>.bfnanm` | skeleton, animations (not read yet) |
| `models/textures/<name>.btga` | a texture (below). The models name them `<Name>.tga`; the PSP's copy is `.btga` |
| `levels/<name>.blvl` | a level's layout (not read yet; 391 names found) |
| `levels/<name>.cam`, `.txt`, `.bin` | cameras (`"Came…"` text), the potion book, puzzles |
| `localisation/<x>_uk.loc` | text |
| `sprites/...btga` | the interface |

The `b` before an extension (`.btga`, `.bfnmdl`, `.blvl`, `.bwav`, `.bxaml`) means the binary version that the PSP
uses. The EBOOT still names the source files (`.tga`, `.fnmdl`).

## `.bfnmdl`: models

- At the start: `u32` version (6), offsets, then the model's name (`"DA_Prop_Chest"`).
- The **materials**, in order. Each one that has a texture ends with its name: `"GL_Chestdiff32_c4x4.tga\0"`.
- The **meshes**, one per material, in the same order. Each one is:
  - a header: `u32` kind (3 or 4), `u32` its size, `u32 0x20`, `u32` the command list's size, `u32` the vertices' size,
    and more (the vertex count is a `u16` in it)
  - a **ready-made GE command list**: `VTYPE` (0x12), `BASE 0` (0x10000000), then pairs of `VADDR` (0x01, an offset into
    the vertices) and `PRIM` (0x04: kind 3 triangles, 4 strip; count), ending with `RET` (0x0B000000). Other words in it
    (`0xD038D1B7`, `0xC8…`) are filled in by the game as it draws
  - the vertices, right after the list, in the GE's own layout for that `VTYPE`
- Vertex formats in use: `0x1A2` (UV 16-bit, normal 8-bit, position float) in 5 746 lists, `0x19E` (with colour 8888),
  `0x182`, and `0x1C3A2` (8 weights of 8 bits: skinned). UV are `u16 / 32768`.
- 842 of 857 models have exactly one mesh per textured material. The others have meshes with no texture.
- Animated models (the basilisk, the Whomping Willow) keep some parts where their bone would put them, so they look
  apart until the skeleton is read.

## `.btga`: textures

A header of 0x64 bytes: `u32 3`, `u32` file size, `u32 0x50`, `u32` pixel bytes, `u32` palette bytes, `u32` format
(4: 16 colours, 5: 256 colours), …, at `0x40` `u16` width and `u16` height. Then the pixels, swizzled (blocks of
16 bytes × 8 rows), and the palette (RGBA 8888). 1 142 names found; the archive has about 5 400 textures.

About a quarter of the texture names in the models do not appear under `models/textures/` (the pumpkin's
`HW_HagridsHut_PumpkinDiff64`, the minifigures' heads). They are probably stored under the name of the level that
loads them. Not found yet.

## `USRDIR/cutscenes/*.fmv`: the cutscenes

TT's own format, read from the game's player (`0x08958B90` reads the chunks, `0x0895A208` decodes a picture,
`0x08966A80` the sound) and decoded by the launcher (`launcher/fmv.*`, no FFmpeg needed). All 50 decode.

Header (0x28 bytes): `"FMV!"`, `u16` version (0x112), `u16` frames per second (30), `u16` width (480), `u16` height
(272), `u32` frames, …, at 0x20 `u32` sound rate (44100). Then chunks of a 4-byte tag, `u32` size and the data:

| Tag | What |
|---|---|
| `FMVk` | a picture (the first ones) |
| `FMVd` | a picture (the rest) |
| `FMVn` | the same picture again (size 0) |
| `FMA\0` | 1/30 s of sound (0x5BE bytes) |

**Picture.** `s16 n`, then `n` bytes that unpack to one byte per 16×16 macroblock (30 × 17), then the picture data.

The unpacking (`0x08959EC8`): the first byte is a mark; any other byte stands for itself. After the mark comes `c`:
below 3, the mark `c+1` times; otherwise the next byte `c+1` times (with `c & 0x80`, `c` = `(c&0x7F)<<8 | next byte`).

Each macroblock's byte:

| Byte | Macroblock |
|---|---|
| 0 | as in the last picture |
| 1 | from the last picture at (x − dx, y − dy): `dx`, `dy` are 5 bits each, ≥ 16 means minus 32; chroma moves `d >> 1` |
| 2 | one colour: 8 bits Y, Cb, Cr |
| 0xFF | six 8×8 DCT blocks: four of Y (left to right, top to bottom), then Cb and Cr (4:2:0) |

The picture data:
- a quality byte `q`: JPEG's standard tables (Annex K), scaled like the IJG library (`5000/q` below 50, `200 − 2q`
  from there; clamped 1–255) and multiplied by the AAN factors of their row and column;
- in the first picture only, four Huffman tables, each written as in a JPEG DHT (16 counts, then the values): DC Y,
  AC Y, DC colour, AC colour;
- the bits, MSB first, with **no** 0xFF byte stuffing.

The blocks are baseline JPEG: DC as a difference from the last block of the same component (from 0 at the start of
each picture), then run/size AC codes (0x00 = end of block, 0xF0 = 16 zeros).

The game keeps its blocks turned: the zigzag table (EBOOT `0x089D42C0`) is JPEG's with rows and columns swapped, and
so is the quantisation table. Its VFPU IDCT (`0x0895AB1C`) is the IJG float AAN one, with the same constants. The
output is `(x + 1024) / 2040 · 255`, clamped, i.e. `x/8 + 128`. YCbCr to RGB uses the usual JFIF factors.

**Sound** (`0x08966A80`): IMA ADPCM, stereo. The first `FMA` chunk starts with each channel's state (`s16` sample,
`u8` step index, `u8` unused); after that, 4-bit codes, low half of each byte first, left and right in turn.

## `USRDIR/music/*.at3`

19 pieces of music, ATRAC3plus (`RIFF`/`WAVE`, format tag `0xFFFE`).
