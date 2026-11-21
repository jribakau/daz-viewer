#pragma once

#include "engine/daz/formula.hpp"
#include "engine/daz/morph.hpp"
#include "engine/daz/rig.hpp"

#include <glm/glm.hpp>

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace fv::daz {

/// A general body slider: a dial for what a body is, -1 to +1, 0 the character as she loaded (the old
/// app's Shape tab). A figure's own morphs can't give them all (Genesis 9 has none for the waist or the
/// thighs): a girth is made from the body at rest, its skin and its bones' axes; a length or a size
/// the figure has a dial for drives that dial by a formula. Saved by its channel's name, as the old
/// app saved it: a recipe once released is part of the file format, and a retune takes a new name.
struct BodySlider {
  MorphDial                                   dial;      ///< its channel: its id the channel's name
  std::vector<std::pair<uint32_t, glm::vec3>> deltas;    ///< a girth's, at +1, centimetres; none for a recipe of dials
  std::vector<Formula>                        formulas;  ///< a recipe's: each dial it drives, by its share
};

/// What a bone's name says it is, whatever the Genesis or its side ("l_thigh", "lThighBend",
/// "l_forearm_twist1" are all a "thigh" or a "forearm"): Genesis 8's and 9's names for a part as one
std::string boneSlot(std::string_view name);

/// The body sliders a body has what for: each girth whose bones its skin holds, each recipe whose first
/// dial `index` has (by id)
/// @param rest the body's positions at rest, centimetres
/// @param skin each position's bones (of `rig`) and their weights
std::vector<BodySlider> bodySliders(const Skeleton&                                             rig,
                                    std::span<const glm::vec3>                                  rest,
                                    const std::vector<std::vector<std::pair<uint32_t, float>>>& skin,
                                    const MorphIndex*                                           index);

}  // namespace fv::daz
