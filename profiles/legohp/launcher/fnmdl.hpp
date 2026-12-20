#pragma once
// LEGO Harry Potter's models and textures, as the PSP version keeps them in the
// archive (docs/formats/fnmdl.md):
//   .bfnmdl  a model: its materials (each may name a texture, "GL_Leech01Diff32_c4x4.tga",
//            kept in the archive as models/textures/gl_leech01diff32_c4x4.btga), then its
//            meshes, each a small header and a ready-made list of commands for the PSP's
//            graphics chip (GE) followed by the vertices it draws
//   .btga    a texture: a header, the pixels (16 or 256 colours, in the PSP's swizzled
//            order) and the palette
// The meshes of a model use its materials in order.

#include "gmo.hpp"

#include <cstdint>
#include <optional>
#include <string>

namespace spookycerberus {

std::optional<Image> decode_btga(const std::uint8_t *data, std::size_t size);
std::optional<Model> decode_fnmdl(const std::uint8_t *data, std::size_t size, const TextureLookup &lookup, std::string &error);

}  // namespace spookycerberus
