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

private:
  struct Channel {
    std::optional<glm::vec3>   value;
    std::optional<std::string> image;  // a library path; empty when it was cleared
  };
  void takeChannel(Element channel, std::string_view key, const DsonFile& file);

  std::map<std::string, Channel, std::less<>> m_channels;
  std::string                                 m_shader;
};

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
