# Rengoku II (PSP, `ULUS-10127`): file formats

What Cyborg Kitty knows about Rengoku II's disc. The other pages in this folder are Ocean Crab's (SpongeBob). All integers
are little-endian unless stated.

## Layout of the disc

```
PSP_GAME/
  PARAM.SFO, ICON0.PNG, PIC0.PNG, PIC1.PNG     the XMB's look (no ICON1.PMF, no SND0.AT3)
  SYSDIR/EBOOT.BIN                             the program (encrypted on the disc)
  USRDIR/DATA000.BIN                           the archive's index ("MCD3")
  USRDIR/DATA001.BIN ... DATA005.BIN           the archive: everything else
  USRDIR/DLL/*.prx                             Sony's libraries (ATRAC3plus, MPEG, fonts...)
```

## The archive (`DATA000.BIN`, "MCD3")

Reference: `profiles/rengoku2/launcher/archive.cpp`.

| Offset | Size | |
|---|---|---|
| 0x00 | 4 | where the entries start (0x60) |
| 0x04 | 4 | number of parts (5) |
| 0x08 | 4 | number of entries (3155) |
| 0x0C | 4 | `MCD3` |
| 0x10 | 16 × parts | the parts' file names, zero-padded (`DATA001.BIN`...) |

Then 16 bytes per entry:

| Offset | Size | |
|---|---|---|
| 0x0 | 2 | flags (always 0x8000) |
| 0x2 | 2 | part: 0 = `DATA001.BIN` ... 4 = `DATA005.BIN` |
| 0x4 | 4 | size |
| 0x8 | 4 | offset in the part (a multiple of 2048) |
| 0xC | 4 | size again (no entry is compressed) |

Files have no names: the game asks for them by number. By their first bytes:

| First bytes | Files | What |
|---|---|---|
| `00 00 00 00` | 2952 | not identified yet (many small files) |
| `MIG.` | 46 | GIM pictures (below) |
| `MSCR` | 45 | scripts |
| `RIFF` | 44 | the music: ATRAC3plus in WAV (format 0xFFFE), 44.1 kHz stereo, all with a loop (`smpl`). Entry 13 is the title theme |
| `PSMF` | 21 | the movies (below) |
| `OMG.` | 21 | not identified yet |
| `.TDL` | 12 | not identified yet |
| PNG | 8 | pictures |
| `PACK` | 2 | not identified yet |
| `VAGp` | 1 | PSP ADPCM sound |

## Pictures (GIM)

Reference: `profiles/rengoku2/launcher/textures.cpp`. To get them all as PNG (with the music and the movies):
`CyborgKitty --extract <folder>`.

Sony's texture format. 46 archive files are one GIM each (the logos, the gallery's art, the title screens); many more are
packed inside the scenes (`MSCR`, the textures of each floor), the models (`OMG.`, the androids' skins), `.TDL` (fonts,
menus, effects) and `PACK` files: 672 different pictures in all (2,300 counting copies).

A 16-byte header, `MIG.00.1PSP` and zeros, then blocks: u16 id, u16 (0), u32 size (with this header), u32 offset to the next
(the same), u32 where the block's own data starts (0x10). Block 0x02 is the file and holds the rest; 0x03 a picture, holding
0x04 (image) and 0x05 (palette); 0xFF the file information (four strings: name, user, date, `gimconv` version), in
only one file (`konami.tm2`).

Image and palette data (offsets from the start of that data):

| Offset | Size | |
|---|---|---|
| 0x04 | 2 | format: 0 RGBA 5650, 1 RGBA 5551, 2 RGBA 4444, 3 RGBA 8888, 4 4-bit index, 5 8-bit index |
| 0x06 | 2 | 1 when swizzled (stored in tiles of 16 bytes by 8 rows) |
| 0x08, 0x0A | 2, 2 | width, height |
| 0x0E | 2 | row alignment in bytes (16) |
| 0x18 | 4 | offset of a table whose first entry is where the pixels start (0x40) |

Images are 4-bit (1062) or 8-bit (194) with a 32-bit (or 5551) palette, or 5551 colours (36). The gallery's art is kept in
512 × 512 textures with black rows under the picture.

## Movies (PSMF)

Reference: `launcher/media.cpp` (`Movie`), `host/rengoku_mpeg.cpp` (the game's own player).

Header (big-endian): `PSMF` and a version (`0014`); 0x08 where the stream starts (0x800); 0x0C its size; 0x54 and 0x5A the
first and last time stamps, 6 bytes each at 90 kHz (the difference is the length). The stream is an MPEG-2 program stream in
2048-byte packs: H.264 video (480 × 272, 29.97 fps) in PES packets `0xE0`, which FFmpeg's `mpeg` demuxer reads, and
ATRAC3plus sound in private stream 1 (`0xBD`), which it does not: after the PES header come a sub-stream id and 3 more bytes,
then frames, each behind an 8-byte header that starts `0F D0` and whose bytes 2-3 give the frame's size
(`((b2 & 3) << 8 | b3) × 8 + 8`) and channels (`(b2 >> 2) & 7`).

| Entries | What |
|---|---|
| 3–7 | the opening (one copy per language, same picture); the game plays 3 at boot |
| 70–74 | "Open your eyes...": English, French, Italian, German, Spanish |
| 75 | an A.D.A.M. in the dark, then before the round tower |
| 76, 77 | the ending with the staff credits (twice) |
| 78–82 | the prologue ("Could a legacy of slaughter..."): English, French, Italian, German, Spanish |
| 83 | a trailer in Japanese, left from the Japanese release |
| 84 | a trailer: "Hudson presents" ... "Game development by Neverland Company" |
| 85 | the full staff credits on black |

## Packed files (the game's LZ)

Most models are packed: inside the scenes (`MSCR`) and in file 25 (the robots' parts, one after another). The game's
own routine is at `0x0887BA24`; `launcher/lz.cpp` does the same.

    0x34, u32 unpacked size, control byte, stream...

- A byte below `0x80` is itself.
- Any other asks the control byte for a bit, lowest first. When its eight bits are spent the next control byte is
  read **at once**, wherever the stream is (so control bytes turn up in the middle of a copy's bytes).
  - bit 0: the byte itself.
  - bit 1: a copy from what was unpacked before; a second bit says which kind:
    - 0, short: one more byte `b2`. From `((byte - 256) << 4 | b2 >> 4)` back (up to 2048 bytes), `(b2 & 15) + 3` bytes.
    - 1, long: two more bytes `b2 b3`. From `((byte - 256) << 8 | b2)` back (up to 32768), `b3 + 4` bytes.

All 1226 packed models in the archive unpack whole with this.

## Models (GMO)

Sony's GMO ("OMG.00.1PSP"), `launcher/gmo.cpp`. 1716 in the archive: 1498 in the scenes, 186 robot parts, the
bosses (`BossH01_ALL`... `BossT10_ALL`, files 3136-3154, loose, with their animations), items (`PACK`).

After the 16-byte header come blocks: u16 kind, u16 header size, u32 size; a named block has its name at +0x10.
File (0x02) > model (0x03) > bones (0x04), parts (0x05: meshes 0x06, vertex arrays 0x07), materials (0x08, layers
0x09), textures (0x0A), motions (0x0B, curves 0x0C). Kinds from 0x8000 are commands; they name blocks as
`kind << 16 | 0x1000 | index` (vertex arrays: their index in the part).

| Command | Where | Arguments |
|---|---|---|
| 8015 | model | how vertices are packed: flags 0x180 position (centre xyz, size xyz), flags 3 uv (offset, scale) |
| 8041 / 8048 / 804B / 804C | bone | parent; move; turn (quaternion x y z w); scale |
| 8044 / 8045 | bone | the bones it blends; their offset (inverse bind) matrices, 4x4 floats |
| 804E | bone | the part it draws |
| 8061 / 8062 | mesh | material; which of the drawing bone's blend bones the weights are for |
| 8066 | mesh | draw: arrays, primitive (3 triangles, 4 strip; +0x100 no indices, a first vertex instead), count, how many, indices |
| 8091 | layer | texture |
| 8012 / 8013 | texture | file name; the GIM's size (u32) and the GIM |
| 80B1 / 80B3 | motion | first and last frame; animate: bone, channel (0x48 move, 0x4B turn, 0x4C scale), 0, curve |

Vertex arrays: u32 GE vertex format (its top byte is the vertex size), u32 count, u32 morphs, u32, then the vertices
in the GE's order (weights, uv, colour, normal, position, each aligned to its own size). Curves: u32 kind (0 one
value, 1 linear, 4 spherical), u32 values per key, u32 keys, u32; the keys at +0x2C: frame, values.

Textures: the bosses and items carry theirs; the levels name theirs (`map_wall02.tm2`) and find them in their scene's
picture list (`.TDL`: u32 count, u32 size, then 24 bytes each, name[16], size, where from the list). The robot parts
name `dmy.bmp`, a stand-in: file 25 holds the 186 packed parts, then 186 packed picture lists (`.TDL`) in the same
order, the k-th list being the k-th part's textures in order (`ch00_00B_1`, `ch00_00B_2`). Their 16/256-colour
palettes are gold; the game presumably swaps them to paint the robot. A level's model (`R2_F1_map01`) is
followed in its scene by its shadow (`sR2_F1_map01`), laid over it.

## Text

UTF-16 tables, `launcher/texts.cpp`: u32 0, u32 count, where each record starts; a record: u32 1, u32 groups, where
each group starts; a group: u32 kind (2 text), u32 count, where each string starts; a string: u16 length, UTF-16.
Each table comes twice: English only, and in five languages (English, French, German, Italian, Spanish) as five
groups or ten strings (each with a second, mostly "OK"). Files: 0 language choice, 9/10 system, 17/18 tutorial,
22/23 dialogue, 26/29 robot parts, 27/30 weapons and terms, 28/31 manual, 66/67 network, 1089/1090 story scripts
(`#start 2F`, `#bgm 21`...).

Characters of the game's own font: `Ś`/`Ě` circle, `ľ` cross, `š` triangle, `ş` square, `ŧ` the arrow between
buttons, `ģ` …, `ą`/`Ā` bullets, `ɺ` ™, `ɻ ɼ` « », `0x84` „, `0x9C` œ. The first line of file 28 is Japanese, in the
Japanese font's codes.

## Sounds

File 16: 119 sound effects, VAG (Sony's ADPCM) one after another, each with its "VAGp" header (big-endian data size
at +0x0C, rate at +0x10, file name at +0x20, cut to 16 characters: `001_decision.wav`). The music: the 44 RIFF files
(ATRAC3plus).

The program names every track: a table of 44 pairs (u32 `0x0064nnnn`, whose low half is the archive file, then the
address of the name) at file offset `0x11D554` of the decrypted EBOOT, names at `0x1157D0` on. 13 is `BGM_HK_OPEN`
(the title), 131–139 `BGM_0F`–`BGM_8F`, 140–153 the bosses' (`MIDBOSS`, `BOSS`, `GOD`, `PRE_`/`POST_` of each,
`OLD_BOSS`), the credits (`STAFFROLL`) and `BEATRICE1–3`, 154 `BGM_HK_8F`, 130 `BGM_VS_1`, and 155–172
`BGM_BGM_R1_MAIN_01–04`, `_BATTLE_01–06`, `_EVENT_01–08` ("R1": most likely the first Rengoku's music).

## The program's text

The EBOOT's strings are UTF-8: error messages, 54 source paths (`h:/PRJ/Ren592/eu/src/...`: the American build came
from a folder called `eu`), the module and music names, the messages for the player in English, French, German,
Italian and Spanish, and five in Japanese (the original's, `煉獄弐の実行に問題が発生しました。`).

## Game Sharing

Files 68 and 69 are PBP files, the programs a PSP sends to a friend's (Game Sharing): ULUS10127 v1.02 and the
European release's, ULES00437 v1.00. File 12 is the European title logo (`tlogo_eu`), file 11 the American one.
2935 of the index's 3155 numbers are empty.

## The DLC

A save folder, `PSP/SAVEDATA/ULUS10127_DATA0000` (with the underscore: the game opens `ms0:/PSP/SAVEDATA/ULUS10127%s`), with
`R592D101.BIN`–`R592D108.BIN` (768 bytes each) and `R592D201.BIN`, `R592D202.BIN`. Not decoded yet.
