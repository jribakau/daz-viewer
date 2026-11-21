#pragma once

#include "engine/daz/dson.hpp"
#include "engine/scene/scene.hpp"

#include <glm/glm.hpp>

#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace fv::daz {

/// A DSON material's channels as they stand: its definition's (a shader's defaults, PBRSkin.dsf's or a
/// figure's own material_library entry), then each place that sets them over it (the scene's
/// material, a preset), by channel. A channel is its value (`current_value` over `value`) and its
/// image, a path in the content library.
class Channels {
public:
  /// `material`'s channels, from a file at library path `file`, over these: its top-level ones
  /// ("diffuse", named by their `name`) and its `extra` blocks' (studio_material_channels, by id)
  void take(Element material, const DsonFile& file);

  /// A number channel; a colour's first component
  std::optional<double> number(std::string_view channel) const;
  /// A colour channel; a number's as grey
  std::optional<glm::vec3> color(std::string_view channel) const;
  /// A channel's image, a library path; none when it has none
  std::optional<std::string> image(std::string_view channel) const;
  /// The shader it is, as its definition's extra block names it ("studio/material/uber_iray")
  const std::string& shader() const { return m_shader; }
  /// How many channels it has
  size_t size() const { return m_channels.size(); }

  /// Sets a channel to a preset's `value`, a number, a yes or no or a colour (an option's text is
  /// left as it is). `id` is an extra block's channel id or a top-level field's ("diffuse"), which
  /// stands for the name the material's channels gave it ("Diffuse Color").
  /// @return whether it was set
  bool set(std::string_view id, Element value);
  /// Sets a channel's image, a library path, or takes it off (none); `id` as set()'s
  void setImage(std::string_view id, std::optional<std::string> path);

private:
  struct Channel {
    std::optional<glm::vec3>   value;
    std::optional<std::string> image;  // a library path; empty when it was cleared
  };
  void        takeChannel(Element channel, std::string_view key, const DsonFile& file);
  std::string keyOf(std::string_view id) const;

  std::map<std::string, Channel, std::less<>>     m_channels;
  std::map<std::string, std::string, std::less<>> m_names;  // the name a top-level field's id stands for
  std::string                                     m_shader;
};

/// The library path of the image a channel's `image` names ("#Eye%20Left_Diffuse"), an entry of
/// `file`'s image_library: its file, or for a layered image kLayeredImage and where the entry is
/// ("layered:<file>#<id>"); none when no layer of it shows
std::optional<std::string> libraryImage(std::string_view ref, const DsonFile& file);
/// A library path from an image's URL ("/Runtime/Textures/x.jpg"): decoded, its leading slash gone
std::string libraryPath(std::string_view url);

/// The images a lowered material reads, by the role they play, as library paths: the renderer's
/// material reads them once the loader has decoded them
struct MaterialImages {
  std::optional<std::string> baseColor;  ///< sRGB
  std::optional<std::string> opacity;    ///< grey: into the base colour's alpha
  std::optional<std::string> normal;     ///< linear, tangent space
};

/// A material as the renderer has one, from DAZ's channels (Iray Uber's and PBRSkin's, which share
/// their names), and the images it reads, the textures left for the loader to point at them. So far
/// its base colour and cut-out opacity, metallic weight, the roughness of its main reflection, its
/// normal map; a surface that refracts (a cornea, the eye's moisture, a tear) is drawn clear, as the
/// renderer has no refraction yet.
struct Lowered {
  scene::Material material;
  MaterialImages  images;
};
Lowered lower(const Channels& channels, std::string name);

}  // namespace fv::daz
