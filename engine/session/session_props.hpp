#pragma once

#include "engine/doc/document.hpp"
#include "engine/scene/light_mix.hpp"
#include "engine/scene/math.hpp"
#include "engine/scene/scene.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace fv::daz {
class EditableFigure;
}

/// What the session makes of the props it draws and saves beyond their models (session.cpp's, beside
/// session_props.cpp's edits of what is in the scene)
namespace fv::session::detail {

/// A light prop's model: one node, its light at it, shining down its -Z
std::shared_ptr<const scene::Model> lightModel(const std::string& name, const scene::Light& light);

/// The light mix's lamp level `level` on the lights `into` holds from `first` on (one prop's, flattened)
void mixLights(scene::RenderScene& into, size_t first, const scene::MixLevel& level);
/// The light mix's glow level `level` on what every material of `into` gives off
void mixGlow(scene::RenderScene& into, const scene::MixLevel& level);

/// Whether `prop` is drawn with `isolated` isolated (Session::setIsolated): when it stands in one of
/// them, or none of them is in `scene`
bool isolatedIn(const doc::Scene& scene, const doc::Prop& prop, const std::vector<uint32_t>& isolated);

/// What each prop placed in `scene` draws, in the world (scene::Placement::prop's; RenderScene::bounds'
/// way, a part's vertices counted once for each place it stands), by prop id
std::map<uint32_t, scene::Bounds> boundsByProp(const scene::RenderScene& scene);

/// What a scene file's DAZ prop of kind `kindName`, the asset at library path `asset` (read as `figure`,
/// none when it isn't read or has none), is treated as, as a scene file names it: its own kind where it
/// is one of "character", "creature", "vehicle", "set" and "prop"; else (a version 2 file's "figure") as
/// the old renderer's classifyDaz took it as it loaded: a character from People or of a Genesis rig, a
/// creature from Animals, a vehicle from Vehicles, a set from Environments or Scenes, else a prop, or
/// `hint` for one (what the Library reads it as, which makes a prop more exact: KindInput::hint's)
std::string dazKindName(const std::string&         kindName,
                        const std::string&         asset,
                        const daz::EditableFigure* figure,
                        const std::string&         hint = {});

}  // namespace fv::session::detail
