#pragma once

#include "engine/daz/mesh.hpp"
#include "engine/scene/subdivision.hpp"

#include <glm/glm.hpp>

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <vector>

namespace fv::daz {

/// One edit of an HD morph: a vertex of a subdivision level, named by a cage face, the face's
/// descendant at that level (OpenSubdiv's numbering) and the descendant's corner; and its move, in the
/// frame of the cage face corner the descendant lies in (scene::frameOf), centimetres
struct HdEdit {
  uint32_t  face   = 0;
  uint32_t  sub    = 0;
  uint8_t   corner = 0;
  glm::vec3 offset = glm::vec3(0.0f);
};

/// An HD morph's detail (a .dhdm, which a morph file's `hd_url` names beside its deltas): its edits at
/// each subdivision level of the cage, the first level's first
struct HdMorph {
  uint32_t                         faceCount = 0;  ///< the cage's faces, as the file states them
  std::vector<std::vector<HdEdit>> levels;
};

/// The most levels a .dhdm holds: its 16-bit index holds two bits a level and two for the corner
constexpr uint32_t kMostHdLevels = 7;

/// Reads a .dhdm's levels up to `mostLevels` (the rest are passed over unread). DAZ doesn't document
/// the format; its layout is edolstra's reading of it (https://github.com/edolstra/dhdm, dhdm.cc), as
/// the old fv_figure read it: a header (u32 0xd0d0d0d0, u32 levels, f32 1, u32 levels), then each
/// level (u32 cage faces, u32 its number, u32 edits, u32 bytes), its edits a face at a time (u32 face,
/// u32 its edits), each an f32, a 16-bit index (the descendant, two bits a level, then the corner:
/// one byte below level 4) and two f32s.
/// @return its detail, or why it isn't one or ends early
std::expected<HdMorph, std::string> readDhdm(std::span<const std::byte> bytes, uint32_t mostLevels);

/// Adds `morph`'s edits for the levels `subdivision` makes, their offsets times `scale` (a morph's
/// weight times a centimetre's units), to `detail`: each on its level's vertex, in the frame of the
/// corner of `cage`'s face it lies in (a frame a face corner, made the first time any detail is added)
/// @return how many edits it couldn't place: for levels it doesn't make, or faces or corners it hasn't
size_t addDetail(scene::SubdivisionDetail& detail, const scene::Subdivision& subdivision, const PolygonMesh& cage, const HdMorph& morph, float scale);

}  // namespace fv::daz
