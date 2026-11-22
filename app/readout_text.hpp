#pragma once

#include "engine/render/surface_sample.hpp"

#include <glm/glm.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace fv::app {

// --- the stats overlay's frame graph (the old app's lib/frameTimes.ts)

/// Frames the graph shows, a pixel each
inline constexpr size_t kGraphFrames = 240;
/// The graph's top, ms: the first of these at or above the slowest frame shown, so a spike stays in view
inline constexpr std::array<double, 10> kGraphScales = {8.33,  16.67, 33.33,  50.0,   100.0,
                                                        200.0, 500.0, 1000.0, 2000.0, 5000.0};

/// The graph's top for `frames` (ms): the first of kGraphScales at or above the slowest, the last past it
double graphScale(std::span<const double> frames);
/// `kept` with `added` after it, its last `cap`
void appendFrames(std::vector<double>& kept, std::span<const double> added, size_t cap = kGraphFrames);
/// A time as the stats show it: two decimals under 10 ms, one from there
std::string formatMs(double ms);

// --- the pixel readout's card (the old app's lib/native/pixelReadout.svelte.ts)

/// A row of the card: a label, its value, and a swatch for a colour (linear, 0 to 1)
struct ReadoutRow {
  std::string              label;
  std::string              value;
  std::optional<glm::vec3> swatch;
};

/// The brightness line: cd/m2, stops from mid grey on screen, and how settled the reading is
struct Brightness {
  std::string candelas;
  std::string stops;
  std::string note;
};

/// Rec. 709 luminance of a linear colour
double luminance(const glm::vec3& rgb);
/// cd/m2 of a radiance in the scene's light: the inverse of scene::kScenePerNit, by which every
/// photometric value comes into the scene (a DAZ light's, an emitter's in nits, an IES web's candela),
/// so an emitter of so many nits reads as that many. The old card took 18,000 cd/m2 a unit (its sky's
/// calibration, src/lib/camera.ts's CD_PER_UNIT), which read the same emitter 3.2 times too bright.
double candelasOf(const glm::vec3& radiance);
/// Stops from mid grey (0.18) of an exposed luminance, as the exposure's false colour bands them; none
/// for black
std::optional<double> stopsFromGrey(double exposed);
/// A number in three significant figures, without an exponent: 0.0123, 1.23, 123, 12,300
std::string figures(double value);

/// The brightness of `radiance` (the scene's light at the pixel), `exposed` its luminance after the
/// look's exposure and white balance, from `samples` of the still, or a moving view's single one
Brightness brightness(const glm::vec3& radiance, double exposed, uint32_t samples, bool moving);
/// The material's rows as the card lists them: its colour, roughness and metal always, the rest where
/// the surface has them (an IOR where it reflects, a second specular, emission in cd/m2, opacity under
/// 1, the face seen from behind)
std::vector<ReadoutRow> materialRows(const render::SurfaceSample& surface);
/// The stage's ground as the path tracer draws it, of `color` (linear) and `roughness`: a surface for
/// the card's rows (materialRows), as the old card read the ground
render::SurfaceSample groundSurface(const glm::vec3& color, float roughness);

}  // namespace fv::app
