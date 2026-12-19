#pragma once
// Rengoku II's compression (the game's own routine is at 0x0887BA24; docs/formats/rengoku2.md).
//
// A packed file starts with the byte 0x34 and its unpacked size (u32), then a
// control byte and the stream. A byte below 0x80 is itself; any other asks the
// control byte for a bit (lowest first; once its eight bits are spent the next
// control byte is read at once, wherever the stream is): 0, the byte itself;
// 1, a copy of what was unpacked before, whose kind a second bit tells:
//   0  short: one more byte b2. From ((byte - 256) << 4 | b2 >> 4) bytes back
//      (up to 2048), (b2 & 15) + 3 bytes.
//   1  long: two more bytes b2, b3. From ((byte - 256) << 8 | b2) bytes back
//      (up to 32768), b3 + 4 bytes.

#include <cstddef>
#include <cstdint>
#include <vector>

namespace spookycerberus {

// Whether `data` starts a packed file (0x34, then a size of `limit` bytes at most).
bool is_packed(const std::uint8_t *data, std::size_t size, std::size_t limit = 64u << 20);
// The unpacked file. Empty when it is not one or is cut short. `used`: how many
// bytes of `data` it took.
std::vector<std::uint8_t> unpack(const std::uint8_t *data, std::size_t size, std::size_t *used = nullptr);

}  // namespace spookycerberus
