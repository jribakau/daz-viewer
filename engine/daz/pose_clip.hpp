#pragma once

#include "engine/daz/editable.hpp"
#include "engine/daz/library.hpp"
#include "engine/scene/clip.hpp"

#include <expected>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace fv::daz {

/// A channel of a bone over time: the bone by its id or name (empty: the figure's own bone, its root),
/// which of its channels, and its keys
struct BoneCurve {
  std::string  bone;                       ///< its id or name; empty for the figure's own bone
  Motion       motion = Motion::Rotation;  ///< which of its channels: a rotation, a translation, a scale
  int          axis   = 0;                 ///< 0 to 2, or kGeneralAxis for a general scale
  scene::Curve curve;                      ///< its keys: degrees, centimetres or a factor
};

/// What a DAZ pose preset's `scene.animations` hold, read as keys over time (as DAZ Studio saves an
/// animated pose: a key a frame, [seconds, value], the third a key's interpolation): its bones' channels
/// and its dials, each by what its url names, the keys in time order
struct PoseFile {
  std::vector<BoneCurve>                            bones;  ///< its bones' channels, by what its urls name
  std::vector<std::pair<std::string, scene::Curve>> dials;  ///< by modifier id
  /// A dial of another node's (a worn item's: a hair's style, "name://<node>#<modifier>:?value")
  struct NodeDial {
    std::string  node;      ///< the node's name or label, as the url names it
    std::string  modifier;  ///< the dial's modifier id
    scene::Curve curve;
  };
  std::vector<NodeDial> nodeDials;
  size_t                unread   = 0;  ///< channels of a url not read, or of another node's but a dial's (its bones')
  bool                  animated = false;  ///< a channel has keys at two times or more
};

/// Reads the pose preset at library path `file`: its channels of numbers (not a node's visibility)
/// @return them, or why it can't be read: it isn't in the library, isn't DSON, or has no animations
std::expected<PoseFile, std::string> readPoseFile(AssetStore& store, const std::string& file);

/// A pose preset's keys on a figure: its bones' channels the figure poses (by the bone's id), and its
/// dials (by the name a scene file gives each; one the figure hasn't, the first worn item's own of that
/// name: a hair's style; another node's, the dial of the worn item of that node's name or label), as the
/// old app's loadPoseClip resolved them and applyPosePreset its worn items' dials; a file made
/// for another Genesis retargeted from the skeleton of the figure it was made for (retarget.hpp)
struct FigureClip {
  std::vector<BoneCurve>                            bones;  ///< the figure's bones' channels, each by the bone's id
  std::vector<std::pair<std::string, scene::Curve>> dials;  ///< its dials, by the name a scene file gives each
  float                                             duration = 0.0f;  ///< its last key's time, seconds
  size_t skipped  = 0;      ///< what it moves that the figure hasn't (the old app's skipped)
  bool   animated = false;  ///< its keys run over time
  std::string madeFor;  ///< the figure it was made for and retargeted from ("Genesis 8 Female"); empty for the figure's own

  /// Its bones' channels' and dials' values at `time`
  std::vector<PoseValue>                     poseAt(float time) const;
  std::vector<std::pair<std::string, float>> dialsAt(float time) const;
};

/// Puts `read` (the pose preset at library path `file`) on `figure`: its channels resolved against the
/// figure's bones and dials (a channel of no bone is its own bone's, its root's; one it doesn't pose is
/// left out, and one of a bone or a dial it hasn't, skipped); when most of the bones it names aren't the
/// figure's, its bones' channels retargeted from the skeleton of the Genesis it was made for (its base
/// figure read from `store`), its dials as they are. None of it reaching the figure: an empty clip.
FigureClip clipOnFigure(AssetStore& store, const PoseFile& read, std::string_view file, const EditableFigure& figure);

}  // namespace fv::daz
