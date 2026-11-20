#pragma once

#include "engine/scene/stage.hpp"

namespace fv::doc {

/// The scene being worked on, as Figure Viewer saves it: so far its stage (the view, the look, the
/// light). Its props come next, held as versions that each edit makes anew (undo), sharing what an
/// edit leaves alone.
struct Document {
  scene::Stage stage;
};

}  // namespace fv::doc
