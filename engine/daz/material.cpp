#include "engine/daz/material.hpp"

#include "engine/daz/layered.hpp"
#include "engine/daz/library.hpp"

#include <algorithm>
#include <format>

namespace fv::daz {

namespace {
// what an extra block holding a material's channels is, and the prefix of one naming its shader
constexpr std::string_view kChannelBlock = "studio_material_channels";
constexpr std::string_view kShaderBlock  = "studio/material/";
// DAZ's channels, as Iray Uber and PBRSkin name them
constexpr std::string_view kDiffuse = "Diffuse Color";
// the top-level field Diffuse Color is, which a preset names when the surface's own channels didn't
constexpr std::string_view kDiffuseField   = "diffuse";
constexpr std::string_view kCutout         = "Cutout Opacity";
constexpr std::string_view kRefraction     = "Refraction Weight";
constexpr std::string_view kMetallic       = "Metallic Weight";
constexpr std::string_view kGlossyWeight   = "Glossy Layered Weight";
constexpr std::string_view kGlossyRough    = "Glossy Roughness";
constexpr std::string_view kDualLobeWeight = "Dual Lobe Specular Weight";
constexpr std::string_view kLobeRough      = "Specular Lobe 1 Roughness";
constexpr std::string_view kNormalMap      = "Normal Map";
// A refraction weight over this is a clear surface (a cornea, the eye's moisture, a tear), which the
// renderer draws as nothing until it refracts
constexpr double kClearFrom = 0.5;
// A material with neither a glossy layer nor a dual lobe (Iray Uber's default) reflects as a rough
// dielectric: its diffuse is what shows
constexpr float kUnglossedRoughness = 1.0f;

// A channel's value: a number, a yes or no (1 or 0), or a colour; none for anything else
std::optional<glm::vec3> valueOf(Element value) {
  double               number = 0.0;
  bool                 on     = false;
  simdjson::dom::array rgb;
  if(value.get_double().get(number) == simdjson::SUCCESS)
    return glm::vec3(float(number));
  if(value.get_bool().get(on) == simdjson::SUCCESS)
    return glm::vec3(on ? 1.0f : 0.0f);
  if(value.get_array().get(rgb) != simdjson::SUCCESS || rgb.size() < 3)
    return std::nullopt;
  glm::vec3 color(0.0f);
  for(size_t i = 0; i < 3; ++i)
    if(rgb.at(i).get_double().get(number) == simdjson::SUCCESS)
      color[glm::length_t(i)] = float(number);
  return color;
}
}  // namespace

std::string libraryPath(std::string_view url) {
  std::string path = decodeUri(url);
  path.erase(0, path.find_first_not_of('/'));
  return path;
}

std::optional<std::string> libraryImage(std::string_view ref, const DsonFile& file) {
  const std::string id    = decodeUri(ref.substr(ref.find('#') + 1));
  const auto        entry = file.entry(id, "image_library");
  if(!entry)
    return std::nullopt;
  const LayeredImage image = layeredImage(*entry);
  if(image.layers.empty())
    return std::nullopt;
  if(isPlainFile(image))
    return image.layers.front().path;
  return std::format("{}{}#{}", kLayeredImage, file.name(), id);
}

void Channels::takeChannel(Element holder, std::string_view key, const DsonFile& file) {
  const auto channel = member(holder, "channel");
  if(!channel)
    return;
  Channel& to = m_channels[std::string(key)];
  for(const std::string_view field : {"value", "current_value"})  // the current one last: it wins
    if(const auto value = member(*channel, field))
      if(const auto read = valueOf(*value))
        to.value = read;
  if(const std::string_view path = textOf(*channel, "image_file"); !path.empty())
    to.image = libraryPath(path);
  else if(const auto image = member(*channel, "image")) {
    std::string_view ref;
    if(image->is_null())
      to.image = std::string();  // cleared
    else if(image->get_string().get(ref) == simdjson::SUCCESS)
      if(auto found = libraryImage(ref, file))
        to.image = std::move(found);
  }
}

std::string Channels::keyOf(std::string_view id) const {
  if(const auto named = m_names.find(id); named != m_names.end())
    return named->second;
  return std::string(id == kDiffuseField ? kDiffuse : id);
}

bool Channels::set(std::string_view id, Element value) {
  const auto read = valueOf(value);
  if(read)
    m_channels[keyOf(id)].value = read;
  return read.has_value();
}

void Channels::setImage(std::string_view id, std::optional<std::string> path) {
  m_channels[keyOf(id)].image = path.value_or(std::string());
}

void Channels::take(Element material, const DsonFile& file) {
  // the top-level channels ("diffuse": {"channel": {"name": "Diffuse Color", ...}}), by their names
  simdjson::dom::object fields;
  if(material.get_object().get(fields) == simdjson::SUCCESS)
    for(const auto field : fields)
      if(const auto channel = member(field.value, "channel")) {
        const std::string_view name     = textOf(*channel, "name", field.key);
        m_names[std::string(field.key)] = std::string(name);
        takeChannel(field.value, name, file);
      }
  // the extra blocks': studio_material_channels, by id; and the shader's name
  simdjson::dom::array extras;
  if(const auto extra = member(material, "extra"); extra && extra->get_array().get(extras) == simdjson::SUCCESS)
    for(const Element block : extras) {
      const std::string_view type = textOf(block, "type");
      if(type.starts_with(kShaderBlock))
        m_shader = std::string(type);
      simdjson::dom::array channels;
      if(type != kChannelBlock || !member(block, "channels") || member(block, "channels")->get_array().get(channels) != simdjson::SUCCESS)
        continue;
      for(const Element holder : channels)
        if(const auto channel = member(holder, "channel"))
          takeChannel(holder, textOf(*channel, "id"), file);
    }
}

std::optional<double> Channels::number(std::string_view channel) const {
  const auto found = m_channels.find(channel);
  return found == m_channels.end() || !found->second.value ? std::nullopt : std::optional<double>(found->second.value->x);
}

std::optional<glm::vec3> Channels::color(std::string_view channel) const {
  const auto found = m_channels.find(channel);
  return found == m_channels.end() ? std::nullopt : found->second.value;
}

std::optional<std::string> Channels::image(std::string_view channel) const {
  const auto found = m_channels.find(channel);
  if(found == m_channels.end() || !found->second.image || found->second.image->empty())
    return std::nullopt;
  return found->second.image;
}

Lowered lower(const Channels& channels, std::string name) {
  Lowered          out;
  scene::Material& m   = out.material;
  m.name               = std::move(name);
  m.baseColor          = glm::vec4(channels.color(kDiffuse).value_or(glm::vec3(1.0f)), 1.0f);
  out.images.baseColor = channels.image(kDiffuse);
  m.metallic           = float(std::clamp(channels.number(kMetallic).value_or(0.0), 0.0, 1.0));

  // the main reflection: a dual lobe's first (PBRSkin), a glossy layer's (Iray Uber), or none
  if(channels.number(kDualLobeWeight).value_or(0.0) > 0.0)
    m.roughness = float(channels.number(kLobeRough).value_or(kUnglossedRoughness));
  else if(const double gloss = channels.number(kGlossyWeight).value_or(0.0); gloss > 0.0) {
    m.roughness = float(channels.number(kGlossyRough).value_or(kUnglossedRoughness));
    m.specular  = float(std::clamp(gloss, 0.0, 1.0));
  } else
    m.roughness = kUnglossedRoughness;

  if(const auto normal = channels.image(kNormalMap)) {
    out.images.normal = normal;
    m.normalScale     = float(channels.number(kNormalMap).value_or(1.0));
  }

  // what shows through: a cut-out (lashes, a hair card, brows), or a clear surface
  const double opacity = std::clamp(channels.number(kCutout).value_or(1.0), 0.0, 1.0);
  out.images.opacity   = channels.image(kCutout);
  if(channels.number(kRefraction).value_or(0.0) > kClearFrom) {
    m.alpha       = scene::Material::Alpha::Blend;
    m.film        = true;
    m.baseColor.w = 0.0f;
    out.images    = {};
  } else if(out.images.opacity || opacity < 1.0) {
    m.alpha       = scene::Material::Alpha::Blend;
    m.baseColor.w = float(opacity);
  }
  return out;
}

}  // namespace fv::daz
