#pragma once

#include "engine/scene/camera.hpp"

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <vector>

namespace fv::session {

/// The standard views (the old app's camera.view, View › Views and the axis gizmo's ends): the target
/// seen along an axis, or from the front's right and a little above
enum class ViewPreset : uint8_t { Front, Back, Right, Left, Top, Bottom, ThreeQuarter };

/// Every preset, in the order the View menu lists them
inline constexpr std::array<ViewPreset, 7> kViewPresets = {ViewPreset::Front,       ViewPreset::Back,
                                                           ViewPreset::Right,       ViewPreset::Left,
                                                           ViewPreset::Top,         ViewPreset::Bottom,
                                                           ViewPreset::ThreeQuarter};

/// The way from the target to the eye in `preset`, unit length: +Z the front (glTF's), +Y up. A top or
/// bottom view leans a hair toward the front, so its up stays the world's (the old renderer's)
glm::vec3 presetDirection(ViewPreset preset);

/// `view` turned to see its target from `preset`'s side, as far off as it was (a metre when it stood
/// on it), its lens kept
scene::CameraView presetView(const scene::CameraView& view, ViewPreset preset);

/// A turntable's views (the old app's turntableViews): `frames` (at least one) about `view`'s target,
/// turning about the world's up in equal steps from `view` itself, the first, each as far off and as
/// high, its lens kept
std::vector<scene::CameraView> turntableViews(const scene::CameraView& view, uint32_t frames);

}  // namespace fv::session
