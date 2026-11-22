#pragma once

#include "engine/doc/document.hpp"

#include <memory>
#include <string>

namespace fv::daz {
class AssetStore;
class EditableFigure;
struct FigureClip;
}  // namespace fv::daz
namespace fv::io {
struct SceneAnimation;
struct SceneProp;
}  // namespace fv::io

/// What the session's timeline (session_animation.cpp) makes of the document and its scene files
namespace fv::session::detail {

/// `scene` as its timeline stands it at `time` (seconds): each prop that moves (doc::animated) posed by
/// the clip of its model that plays, placed by its placement keys, a DAZ figure posed and its dials set
/// by its bones' keys (each within its limits, daz::applyPose); none when nothing differs from `scene`
/// @param figures whether a figure's DAZ animation is put at `time` too, beneath its keys (the timeline
///   moved), its FigureAnimation::time with it; else each figure stays as `scene` poses it
std::shared_ptr<const doc::Scene> animatedAt(const doc::Scene& scene, float time, bool figures);
/// A scene file's prop's animation as the document's: the clip of its model that plays, its keys, and a
/// figure's DAZ animation as the file has it, not read yet (Session::readAnimations reads it once its
/// figure is; a VaM clip, never); none for nothing
std::shared_ptr<const doc::Animation> animationOf(const io::SceneProp& prop);
/// `prop`'s animation as a scene file keeps it, a DAZ animation at its own time and playing or not (one
/// not read as the file had it); none for nothing
std::shared_ptr<const io::SceneAnimation> sceneAnimationOf(const doc::Prop& prop, bool playing);
/// The pose preset at library path `file` as keys on `figure` when they are what goes on of it: when they
/// run over time (an animation, held on the figure), or were made for another Genesis (retargeted); none
/// for a still pose of the figure's own, or one that can't be read (applyPreset reads it as it is)
std::shared_ptr<const daz::FigureClip> presetClip(daz::AssetStore& store, const std::string& file, const daz::EditableFigure& figure);

}  // namespace fv::session::detail
