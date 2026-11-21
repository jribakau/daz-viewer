#include "engine/daz/material.hpp"

#include "engine/daz/layered.hpp"
#include "engine/daz/library.hpp"
#include "engine/daz/light.hpp"
#include "engine/scene/material_edits.hpp"
#include "engine/scene/strands.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <numbers>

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
constexpr std::string_view kEmission       = "Emission Color";
constexpr std::string_view kEmissionKelvin = "Emission Temperature";
constexpr std::string_view kLuminance      = "Luminance";
constexpr std::string_view kLuminanceUnits = "Luminance Units";
constexpr std::string_view kEfficacy       = "Luminous Efficacy";
constexpr std::string_view kTwoSidedLight  = "Two Sided Light";
// a hair's channels (OmniHair's, the hair bricks')
constexpr std::string_view kHairRoot      = "Hair Root Color";
constexpr std::string_view kHairTip       = "Hair Tip Color";
constexpr std::string_view kRootToTipBias = "Root To Tip Bias";
constexpr std::string_view kRootToTipGain = "Root to Tip Gain";
constexpr std::string_view kHairRoughness = "Roughness";
constexpr std::string_view kTipRoughness  = "Roughness Tip";
// OmniHair's (OmniHairBase.mdl, as the old renderer reads it)
constexpr std::string_view kMelanin         = "Melanin";
constexpr std::string_view kMelaninPreset   = "Melanin Presets";
constexpr std::string_view kMelaninRedness  = "Melanin Redness";
constexpr std::string_view kDyeWeight       = "Diffuse Strength";
constexpr std::string_view kAzimuthal       = "Azimuthal Roughness";
constexpr std::string_view kAnisotropicHair = "Anisotropic Roughness";
// its Melanin Presets, White to Black; the eighth, Custom, takes the Melanin slider
constexpr std::array<double, 7> kMelaninPresets = {0.0, 0.0025, 0.1, 0.175, 0.3, 0.65, 1.0};
// melanin's concentration is its amount squared times this; and a dye's colour is scaled by it on its
// way to absorption, so a channel past 1 / 2.4 absorbs nothing (melanin_gamma)
constexpr double kMelaninGamma = 2.4;
// eumelanin's and pheomelanin's absorption per unit, linear RGB (Bitterli's spectra, as the MDL has them)
constexpr glm::dvec3 kEumelanin(0.506, 0.841, 1.653);
constexpr glm::dvec3 kPheomelanin(0.343, 0.733, 1.924);
// OmniHair's defaults: half melanin, half red, a dye at 0.8, roughness 0.2
constexpr double kDefaultMelanin   = 0.5;
constexpr double kDefaultRedness   = 0.5;
constexpr double kDefaultDyeWeight = 0.8;
constexpr double kDefaultHairRough = 0.2;
// The darkest colour the fit turns into an absorption: black would absorb without end
constexpr float kDarkestHair = 1e-3f;

// Chiang, Bitterli, Tappan and Burley 2016's fit of a lock's colour to its fibres' absorption, at an
// azimuthal roughness `b`: colour = exp(-sqrt(absorption) fit(b))
float hairColorFit(float b) {
  b = std::clamp(b, 0.0f, 1.0f);
  return 5.969f - 0.215f * b + 2.532f * b * b - 10.73f * b * b * b + 5.574f * b * b * b * b + 0.245f * b * b * b * b * b;
}
float hairLockColor(float absorption, float b) {
  return std::exp(-std::sqrt(std::max(absorption, 0.0f)) * hairColorFit(b));
}
float hairAbsorption(float colour, float b) {
  const float l = std::log(std::clamp(colour, kDarkestHair, 1.0f)) / hairColorFit(b);
  return l * l;
}
// A Root To Tip Bias or Gain that leaves the blend as it is (scene::biasGain)
constexpr double kEvenBlend = 0.5;
// The least a hair's highlight is roughened to: a flat ribbon glints along its length where a round
// strand would scatter the light round it (until hair has a BSDF of its own)
constexpr float kLeastHairRoughness = 0.35f;

// An emission colour's channels adding up to less than this give off nothing (the old renderer's)
constexpr float kLeastEmission = 0.01f;
// Iray's emission temperature where a material leaves it out, kelvin
constexpr double kIrayEmissionKelvin = 6500.0;
// Luminance Units' values, in order: cd/m2, kcd/m2, cd/ft2, cd/cm2, lm, W; each a luminance's scale
// to cd/m2, or a flux's to lumens. A watt is lumens at the material's Luminous Efficacy (lm/W, DAZ's
// default 15: a lamp's, not the 683 of pure 555 nm light)
constexpr std::array<double, 6> kUnitScale     = {1.0, 1000.0, 10.7639, 10000.0, 1.0, 1.0};
constexpr int                   kFirstFluxUnit = 4;
constexpr int                   kWatts         = 5;
constexpr double                kDazEfficacy   = 15.0;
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

std::vector<std::pair<std::string, std::string>> Channels::images() const {
  std::vector<std::pair<std::string, std::string>> out;
  for(const auto& [name, channel] : m_channels)
    if(channel.image && !channel.image->empty())
      out.emplace_back(name, *channel.image);
  return out;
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

glm::vec3 HairBlend::dyed(const glm::vec3& dye) const {
  if(!melanin)
    return dye;
  // a white dye at full weight is none; any other is mixed with the melanin by its square root
  const Melanin& m      = *melanin;
  const bool     undyed = dye.x >= 1.0f && dye.y >= 1.0f && dye.z >= 1.0f && m.dyeWeight >= 1.0f;
  glm::vec3      out;
  for(glm::length_t i = 0; i < 3; ++i) {
    float absorption = m.absorption[i];
    if(!undyed) {
      const float ofDye = hairAbsorption(float(dye[i] * m.dyeWeight * kMelaninGamma), m.roughness);
      absorption        = ofDye + (m.absorption[i] - ofDye) * std::sqrt(m.amount);
    }
    out[i] = hairLockColor(absorption, m.roughness);
  }
  return out;
}

glm::vec3 HairBlend::at(float along) const {
  // the dye is blended root to tip before it is mixed with the melanin, as the brick blends it
  return dyed(root + (tip - root) * scene::biasGain(along, bias, gain));
}

namespace {
// The luminance `flux` leaves a Lambertian surface of `areaM2` with, off one side or both, in the
// scene's light: over pi times its area, each side's
float fluxStrength(const EmittedFlux& flux, double areaM2, bool frontOnly) {
  if(!(areaM2 > 0.0))
    return 0.0f;
  const double luminance = flux.lumens / (std::numbers::pi * areaM2 * (frontOnly ? 1.0 : 2.0));
  return float(luminance * kScenePerNit);
}
}  // namespace

glm::vec3 emissiveOf(const EmittedFlux& flux, double areaM2, bool frontOnly) {
  return flux.color * fluxStrength(flux, areaM2, frontOnly);
}

void spreadFlux(scene::Material& material, const EmittedFlux& flux, double areaM2) {
  scene::setEmission(material, flux.color, fluxStrength(flux, areaM2, material.emitsFrontOnly));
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

  // the light it gives off: Iray's luminance in the scene's light, or a flux the loader spreads over
  // its area; without a luminance, a plain glow of its colour (the old renderer's). A luminance of 0
  // is an emitter switched off, as in Iray (the old renderer glowed it plainly too).
  const std::optional<double> luminance = channels.number(kLuminance);
  if(const glm::vec3 emission = channels.color(kEmission).value_or(glm::vec3(0.0f));
     emission.x + emission.y + emission.z > kLeastEmission && (!luminance || *luminance > 0.0)) {
    const glm::vec3 color = emission * blackbody(float(channels.number(kEmissionKelvin).value_or(kIrayEmissionKelvin)));
    out.images.emissive   = channels.image(kEmission);
    m.emitsFrontOnly      = channels.number(kTwoSidedLight).value_or(1.0) == 0.0;  // DAZ leaves it out when on
    const int unit        = int(channels.number(kLuminanceUnits).value_or(0.0));
    if(!luminance)
      scene::setEmission(m, color, 1.0f);
    else if(const double amount = *luminance * (unit >= 0 && unit < int(kUnitScale.size()) ? kUnitScale[size_t(unit)] : 1.0);
            unit >= kFirstFluxUnit && unit < int(kUnitScale.size()))
      out.flux =
          EmittedFlux{.color = color,
                      .lumens = amount * (unit == kWatts ? std::max(channels.number(kEfficacy).value_or(kDazEfficacy), 0.0) : 1.0)};
    else
      scene::setEmission(m, color, float(amount * kScenePerNit));
  }

  // a hair's colours, root to tip (their mean on anything but its strands), and its highlight no
  // sharper than a flat ribbon bears
  const auto melanin = channels.number(kMelanin);
  if(const auto root = channels.color(kHairRoot); root || melanin) {
    HairBlend& hair = out.hair.emplace();
    hair.root       = root.value_or(glm::vec3(1.0f));
    hair.tip        = channels.color(kHairTip).value_or(hair.root);
    hair.bias       = float(channels.number(kRootToTipBias).value_or(kEvenBlend));
    hair.gain       = float(channels.number(kRootToTipGain).value_or(kEvenBlend));
    if(melanin) {
      // OmniHair: its melanin's absorption (Melanin^2 x 2.4, split by its redness), and the azimuthal
      // roughness the MDL reads its colours at (the longitudinal one's fit where it isn't separate)
      const double preset = channels.number(kMelaninPreset).value_or(double(kMelaninPresets.size()));
      const double amount = preset >= 0.0 && preset < double(kMelaninPresets.size()) ? kMelaninPresets[size_t(preset)] :
                                                                                       std::clamp(*melanin, 0.0, 1.0);
      const double red    = std::clamp(channels.number(kMelaninRedness).value_or(kDefaultRedness), 0.0, 1.0);
      const double total  = amount * amount * kMelaninGamma;
      const bool   anisotropic = channels.number(kAnisotropicHair).value_or(1.0) != 0.0;
      const double rough       = std::clamp(channels.number(kHairRoughness).value_or(kDefaultHairRough), 0.0, 1.0);
      // the MDL's longitudinal roughness's fit, which stands in when the azimuthal isn't separate
      const double longitudinal = std::pow(0.726 * rough + 0.812 * rough * rough + 3.7 * std::pow(rough, 20.0), 2.0);
      hair.melanin              = HairBlend::Melanin{
          .absorption = glm::vec3(total * (1.0 - red) * kEumelanin + total * red * kPheomelanin),
          .amount     = float(amount),
          .dyeWeight  = float(std::clamp(channels.number(kDyeWeight).value_or(kDefaultDyeWeight), 0.0, 1.0)),
          .roughness = float(anisotropic ? std::clamp(channels.number(kAzimuthal).value_or(kDefaultHairRough), 0.0, 1.0) : longitudinal)};
    }
    m.baseColor = glm::vec4(hair.dyed((hair.root + hair.tip) * 0.5f), m.baseColor.w);
    m.metallic  = 0.0f;
    if(const auto rough = channels.number(kHairRoughness)) {
      const double tip = channels.number(kTipRoughness).value_or(*rough);
      m.roughness      = float((*rough + tip) * 0.5);
    }
    m.roughness = std::max(m.roughness, kLeastHairRoughness);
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
