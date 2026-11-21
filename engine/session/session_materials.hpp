#pragma once

#include "engine/doc/document.hpp"
#include "engine/io/scene_file.hpp"

#include <memory>
#include <string>
#include <vector>

/// What the session's loads and saves make of a prop's materials (session.cpp's, beside
/// session_materials.cpp's Material tab edits)
namespace fv::session::detail {

/// A prop's materials as `prop` of a scene file has them: its presets chosen (a DAZ figure's, which
/// `model` was read with) and its edits, by its materials' keys; an edit a glTF's material doesn't take,
/// or of a material it hasn't, is a line of `notes`. None when the file changes nothing of them.
std::shared_ptr<const doc::PropMaterials> fileMaterials(const scene::Model&       model,
                                                        const io::SceneProp&      prop,
                                                        std::vector<std::string>& notes);

/// `prop`'s materials as a scene file keeps them, into `out`: its edits by its materials' keys and a
/// DAZ figure's presets chosen. A prop not read keeps its record's as they are (SceneProp::keepMaterials).
void saveMaterials(const doc::Prop& prop, io::SceneProp& out);

}  // namespace fv::session::detail
