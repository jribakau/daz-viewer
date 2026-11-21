#include "engine/library/kind.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <optional>
#include <vector>

namespace fv::library {

namespace {
// the Library's names for the kinds, in their order
constexpr std::array<std::string_view, kKindCount> kLabels = {
    "Characters", "Wardrobe", "Hair",    "Poses",           "Shapes",    "Materials", "Props",
    "Sets",       "Lights",   "Cameras", "Render settings", "Utilities", "Other"};

// What a file's name says it is a note about the product, not content
constexpr std::string_view kNoteWords[] = {"readme", "read me", "documentation"};

// Folders a library lays its content out in, lowercase: a figure's category under People/<figure>/
// (People/Genesis 9/Hair/...), or the library's own top folders
constexpr std::string_view kPeople             = "people";
constexpr std::string_view kHairFolders[]      = {"hair"};
constexpr std::string_view kWardrobeFolders[]  = {"clothing", "wardrobe", "accessories",
                                                  "shoes",    "anatomy",  "attachments"};
constexpr std::string_view kCharacterFolders[] = {"characters", "character"};
constexpr std::string_view kPoseFolders[]      = {"poses", "pose", "expressions", "aniblocks", "animations"};
constexpr std::string_view kShapeFolders[]     = {"morphs", "shapes"};
constexpr std::string_view kPropFolders[]      = {"props", "vehicles", "animals"};
constexpr std::string_view kSetFolders[]       = {"environments", "scenes", "scene builder", "sets"};
constexpr std::string_view kLightFolders[]     = {"light presets", "lights"};
constexpr std::string_view kCameraFolders[]    = {"camera presets", "cameras"};
constexpr std::string_view kRenderFolders[]    = {"render presets", "render settings"};
constexpr std::string_view kUtilityFolders[] = {"scripts", "documentation", "documents", "readme's", "daz studio tutorials"};
// Folders of material presets: Materials, and the names products give theirs
constexpr std::string_view kMaterialFolders[]    = {"materials", "material",       "colors", "iray materials",
                                                    "mats xp",   "shader presets", "shaders"};
constexpr std::string_view kMaterialFolderEnds[] = {" colors", " material presets", " materials"};

std::string lowered(std::string_view text) {
  std::string out(text);
  std::ranges::transform(out, out.begin(), [](char c) { return char(std::tolower(static_cast<unsigned char>(c))); });
  return out;
}

bool startsWith(std::string_view text, std::string_view start) {
  return text.starts_with(start);
}

bool oneOf(std::string_view text, std::span<const std::string_view> list) {
  return std::ranges::contains(list, text);
}

// A lowercase library path's folders, and its file's name without its extension
struct Parts {
  std::vector<std::string_view> folders;
  std::string_view              name;

  /// The folder a figure's content is sorted by: People/<figure>/<category>/..., else the first
  std::string_view category() const {
    if(folders.size() >= 3 && folders[0] == kPeople)
      return folders[2];
    return folders.empty() ? std::string_view() : folders[0];
  }
  bool under(std::span<const std::string_view> list) const {
    return std::ranges::any_of(folders, [&](std::string_view folder) { return oneOf(folder, list); });
  }
};

Parts partsOf(std::string_view path) {
  Parts out;
  for(size_t start = 0; start <= path.size();) {
    const size_t           slash = std::min(path.find('/', start), path.size());
    const std::string_view part  = path.substr(start, slash - start);
    if(slash == path.size())
      out.name = part.substr(0, part.rfind('.'));
    else if(!part.empty())
      out.folders.push_back(part);
    start = slash + 1;
  }
  return out;
}

bool hasCategory(std::span<const std::string> categories, std::string_view part) {
  return std::ranges::any_of(categories, [&](const std::string& category) {
    return lowered(category).find(part) != std::string::npos;
  });
}

// By the product's content type, as DAZ's content database has it
std::optional<Kind> byContentType(std::string_view type, const Parts& parts, std::span<const std::string> categories) {
  if(type.empty())
    return std::nullopt;
  if(type == "actor/character" || type == "character")
    return Kind::Figure;
  if(type == "actor" || startsWith(type, "actor/")) {
    if(parts.under(kSetFolders))
      return Kind::Set;
    return !parts.folders.empty() && parts.folders[0] == kPeople ? Kind::Figure : Kind::Prop;  // an animal, a vehicle
  }
  if(startsWith(type, "follower/hair"))
    return Kind::Hair;
  if(startsWith(type, "follower") || startsWith(type, "preset/wearables"))
    return hasCategory(categories, "/hair") ? Kind::Hair : Kind::Wardrobe;
  if(startsWith(type, "prop"))
    return Kind::Prop;
  if(type == "set")
    return Kind::Set;
  if(type == "scene" || startsWith(type, "scene/"))
    return parts.under(kWardrobeFolders) ? Kind::Wardrobe : Kind::Set;  // an outfit saved as a scene subset
  if(startsWith(type, "preset/pose") || startsWith(type, "preset/animation"))
    return Kind::Pose;
  if(startsWith(type, "preset/morph/remove"))
    return Kind::Utility;
  if(startsWith(type, "preset/morph") || startsWith(type, "modifier/shape"))
    return Kind::Shape;
  if(startsWith(type, "modifier"))
    return Kind::Utility;
  if(startsWith(type, "preset/materials") || startsWith(type, "preset/layered-image") || startsWith(type, "preset/shader"))
    return Kind::Material;
  if(startsWith(type, "preset/light"))
    return Kind::Light;
  if(startsWith(type, "preset/camera"))
    return Kind::Camera;
  if(startsWith(type, "preset/render"))
    return Kind::Render;
  if(startsWith(type, "script") || type == "support" || startsWith(type, "preset/properties") || startsWith(type, "preset/simulation")
     || startsWith(type, "preset/visibility") || startsWith(type, "preset/deformer") || startsWith(type, "preset/puppeteer"))
    return Kind::Utility;
  return std::nullopt;
}

// By the type the file declares in its asset_info
std::optional<Kind> byDeclaredType(std::string_view type, const Parts& parts) {
  if(type == "character")
    return Kind::Figure;
  if(type == "figure" || type == "wearable") {
    if(parts.under(kHairFolders))
      return Kind::Hair;
    if(type == "wearable" || parts.under(kWardrobeFolders))
      return Kind::Wardrobe;
    return Kind::Figure;
  }
  if(type == "prop")
    return Kind::Prop;
  if(type == "scene" || type == "scene_subset") {
    if(parts.under(kWardrobeFolders))
      return Kind::Wardrobe;
    return oneOf(parts.category(), kLightFolders) ? Kind::Light : Kind::Set;
  }
  if(type == "preset_pose" || type == "preset_hierarchical_pose" || type == "preset_animation")
    return Kind::Pose;
  if(type == "preset_shape" || type == "preset_morph")
    return Kind::Shape;
  if(type == "preset_material" || type == "preset_hierarchical_material" || type == "preset_layered_image" || type == "preset_shader")
    return Kind::Material;
  if(type == "preset_light")
    return Kind::Light;
  if(type == "preset_camera")
    return Kind::Camera;
  if(type == "preset_render_settings")
    return Kind::Render;
  if(type == "preset_properties" || type == "preset_simulation_settings" || type == "preset_dform"
     || type == "preset_deformer" || type == "preset_puppeteer" || type == "preset_visibility")
    return Kind::Utility;
  return std::nullopt;
}

// By its folders, for a file nothing else describes
Kind byFolder(const Parts& parts) {
  if(std::ranges::any_of(parts.folders, isMaterialFolder))
    return Kind::Material;
  const std::string_view category = parts.category();
  if(oneOf(category, kCharacterFolders))
    return Kind::Figure;
  if(oneOf(category, kHairFolders))
    return Kind::Hair;
  if(oneOf(category, kWardrobeFolders))
    return Kind::Wardrobe;
  if(oneOf(category, kPoseFolders))
    return Kind::Pose;
  if(oneOf(category, kShapeFolders))
    return Kind::Shape;
  if(oneOf(category, kPropFolders))
    return Kind::Prop;
  if(oneOf(category, kSetFolders))
    return Kind::Set;
  if(oneOf(category, kLightFolders))
    return Kind::Light;
  if(oneOf(category, kCameraFolders))
    return Kind::Camera;
  if(oneOf(category, kRenderFolders))
    return Kind::Render;
  if(oneOf(category, kUtilityFolders))
    return Kind::Utility;
  return Kind::Other;
}
}  // namespace

bool isMaterialFolder(std::string_view folder) {
  return oneOf(folder, kMaterialFolders)
         || std::ranges::any_of(kMaterialFolderEnds, [&](std::string_view end) { return folder.ends_with(end); });
}

std::string_view kindLabel(Kind kind) {
  return kLabels[size_t(kind)];
}

bool addsToScene(Kind kind) {
  return kind == Kind::Figure || kind == Kind::Prop || kind == Kind::Set || kind == Kind::Light;
}

Kind classify(const KindFacts& facts) {
  const std::string path  = lowered(facts.path);
  const Parts       parts = partsOf(path);
  if(std::ranges::any_of(kNoteWords,
                         [&](std::string_view word) { return parts.name.find(word) != std::string_view::npos; }))
    return Kind::Utility;
  if(const auto kind = byContentType(lowered(facts.contentType), parts, facts.categories))
    return *kind;
  if(const auto kind = byDeclaredType(lowered(facts.declaredType), parts))
    return *kind;
  return byFolder(parts);
}

}  // namespace fv::library
