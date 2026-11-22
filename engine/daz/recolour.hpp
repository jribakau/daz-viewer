#pragma once

#include "engine/scene/scene.hpp"

#include <glm/glm.hpp>

namespace fv::daz {

/// A tint over a surface's colour (the Wardrobe tab's, a material's recolor and recolorStrength): its
/// colour's mean moved to `color`, its detail kept, by `strength`
struct Recolour {
  glm::vec3 color    = glm::vec3(0.0f);  ///< linear
  float     strength = 0.0f;             ///< 0 to 1: none to all of it
};

/// `image` (RGBA8, sRGB-encoded when `srgb`; every level) tinted as the old app baked a tint into a
/// texture (texcache.rs's recolour): in Oklab, each texel's lightness the target's plus its departure
/// from the image's mean (weighed by its alpha) times the target's over the mean, held to kRecolourGain;
/// its hue and chroma the target's plus kRecolourVariation of its own departure, scaled by its lightness
/// over the target's (to kRecolourChromaMost), so a hair's strands, roots and highlights and a fabric's
/// weave stay; then blended in by the strength in linear light. Its alpha is left as it is; an image of
/// another format, or one all transparent, as it is.
void recolourImage(scene::Image& image, const Recolour& recolour, bool srgb);

/// A strand hair's colours root to tip (hairImage's, sRGB) tinted as the old app tinted a fibre's root and
/// tip (recolorFibre): each channel scaled so their mean goes to the target, so a dark root and a light
/// tip stay apart, blended in by the strength
void recolourGradient(scene::Image& image, const Recolour& recolour);

/// A flat colour (a surface with no map) towards the tint: blended to it by the strength, linear
glm::vec3 recolourFlat(const glm::vec3& color, const Recolour& recolour);

}  // namespace fv::daz
