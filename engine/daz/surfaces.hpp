#pragma once

#include "engine/daz/preset.hpp"
#include "engine/scene/material_edits.hpp"

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace fv::daz {

/// What a surface's mesh belongs to, which decides what its name can mean: a "Body" is flesh only on a
/// body, on a shirt or a chair it is theirs (the old renderer's mat::Context)
enum class SurfaceContext : uint8_t {
  Body,  ///< a figure, or what is part of one (its eyes, mouth, lashes, a graft)
  Hair,  ///< a hair: its "Cap" is a hair cap, its "Head" no flesh
  Item,  ///< anything else: clothing, a prop
};

/// What a surface's name says it is ("Face", "Eye Moisture Left", "Eyelashes"), by whole words: "Pearl"
/// has no ear, "Armor" no arm, "Brown Leather" no brow. A name splits at its capitals, digits and
/// punctuation ("EyeMoisture_L", "3_Fingernail"). On an item, flesh is what says it is skin ("Skin_Mat").
scene::SurfaceKind classify(std::string_view name, SurfaceContext context = SurfaceContext::Body);

/// The shader a surface's channels are, as the Material tab names it: "Iray Uber", "PBRSkin", "DAZ
/// Default (3Delight)"...
std::string shaderLabel(std::string_view shader);

/// What each of a loaded asset's surfaces is (scene::SurfaceFacts), one a surface, its maps left for the
/// lowering: the asset's own surfaces are its body; an item it wears is part of the body (its eyes,
/// mouth, lashes, a graft) when every surface of it a body's names, a hair when each is hair (its brows
/// and lashes the body's still), and something worn otherwise, its names read as an item's
std::vector<scene::SurfaceFacts> factsOf(std::span<const Surface> surfaces);

/// Whether a surface is one of the eyes a choice of eyes changes: an eye's, or its cornea's and
/// moisture's, but not a tear's
bool isEyeSurface(const scene::SurfaceFacts& facts, std::string_view name);
/// The surfaces a choice of eyes changes, by index
std::vector<size_t> eyeSurfaces(std::span<const scene::SurfaceFacts> facts, std::span<const Surface> surfaces);
/// The surfaces a choice of skin or makeup changes, by index: the body's, but for its eyes
std::vector<size_t> skinSurfaces(std::span<const scene::SurfaceFacts> facts, std::span<const Surface> surfaces);

}  // namespace fv::daz
