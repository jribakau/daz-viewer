#include "engine/daz/body_sliders.hpp"

#include "engine/daz/editable.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <unordered_map>

namespace fv::daz {

namespace {
// A slider's range: -1 to +1, 0 the character as she loaded
constexpr float kSliderMin = -1.0f, kSliderMax = 1.0f;
// A bone's axis needs a length, centimetres; a move smaller than this is rounding
constexpr float kShortestBone = 1e-3f;
constexpr float kSmallestMove = 1e-5f;
// How far round a body a one-sided girth (a belly, the glutes) reaches: all of it by this cosine with
// its side, none at the flank (60 degrees round: 0.5)
constexpr float kFullFacing = 0.5f;

// A girth: a slider that pushes the skin of some bones away from their axes
struct Girth {
  std::string_view              channel, label, region;  ///< region: DAZ's, which a list sorts by
  std::vector<std::string_view> slots;                   ///< boneSlot()'s
  float                         cap = 0.2f;  ///< how much of a vertex's distance from the axis it moves at +1
  float                inward       = 1.0f;  ///< the share kept of a move across the body's midline (thighs meet there)
  std::array<float, 3> axes{1.0f, 1.0f, 1.0f};  ///< the share kept along each axis: hips widen more than they deepen
  int                  facing = 0;  ///< only the skin facing this way along z: 1 the front, -1 the back, 0 all round
  std::string_view     axisSlot;    ///< a slot whose bone's axis they all push from (the chest grows from the spine)
};

// A recipe: a slider that moves dials the figure has, each by its share at +1; it needs the first
struct Recipe {
  std::string_view                                channel, label, region;
  std::vector<std::pair<std::string_view, float>> dials;
};

// The old app's (figure/morph/shape_sliders.cpp): their channels and caps are part of the file format
const std::vector<Girth>& girths() {
  static const std::vector<Girth> all{
      {.channel = "fv_shape_chest", .label = "Chest", .region = "Chest", .slots = {"spine3", "spine4", "pectoral"}, .cap = 0.16f, .axisSlot = "spine3"},
      {.channel = "fv_shape_waist", .label = "Waist", .region = "Waist", .slots = {"spine1", "spine2"}, .cap = 0.22f},
      {.channel = "fv_shape_belly", .label = "Belly", .region = "Waist", .slots = {"spine1", "spine2"}, .cap = 0.3f, .facing = 1},
      {.channel = "fv_shape_hips", .label = "Hips", .region = "Hip", .slots = {"pelvis"}, .cap = 0.22f, .axes = {1.0f, 1.0f, 0.35f}},
      {.channel = "fv_shape_glutes", .label = "Glutes", .region = "Hip", .slots = {"pelvis"}, .cap = 0.28f, .axes = {0.35f, 1.0f, 1.0f}, .facing = -1},
      {.channel = "fv_shape_neck", .label = "Neck", .region = "Neck", .slots = {"neck1", "neck2"}, .cap = 0.2f},
      {.channel = "fv_shape_upperarms", .label = "Upper arms", .region = "Arms", .slots = {"upperarm"}, .cap = 0.25f},
      {.channel = "fv_shape_forearms", .label = "Forearms", .region = "Arms", .slots = {"forearm"}, .cap = 0.25f},
      {.channel = "fv_shape_thighs", .label = "Thighs", .region = "Legs", .slots = {"thigh"}, .cap = 0.22f, .inward = 0.25f},
      {.channel = "fv_shape_calves", .label = "Calves", .region = "Legs", .slots = {"shin"}, .cap = 0.24f, .inward = 0.5f},
  };
  return all;
}

// Proportion Height alone scales the whole figure, head and hands too. A taller person is mostly
// longer in the legs: a little of the scale, with the head held back from taking it, and the rest
// from what is long.
const std::vector<Recipe>& recipes() {
  static const std::vector<Recipe> all{
      {"fv_shape_height",
       "Height",
       "Actor",
       {{"body_bs_ProportionHeight", 0.2f},
        {"body_bs_ProportionLegsLength", 0.5f},
        {"body_bs_ProportionTorsoLength", 0.8f},
        {"head_bs_ProportionNeckLength", 0.3f},
        {"body_bs_ProportionArmsLength", 0.35f},
        {"head_ctrl_ProportionHeadSize_scl", -0.1f}}},
      {"fv_shape_head", "Head", "Head", {{"head_ctrl_ProportionHeadSize_scl", 0.4f}}},
      {"fv_shape_neck_length", "Neck length", "Neck", {{"head_bs_ProportionNeckLength", 1.0f}}},
      {"fv_shape_shoulders", "Shoulders", "Chest", {{"body_bs_ProportionShoulderWidth", 1.0f}}},
      {"fv_shape_torso_length", "Torso length", "Waist", {{"body_bs_ProportionTorsoLength", 1.5f}}},
      {"fv_shape_arms_length", "Arms length", "Arms", {{"body_bs_ProportionArmsLength", 0.5f}}},
      {"fv_shape_hands", "Hands", "Hands", {{"body_ctrl_ProportionHandSize", 0.5f}}},
      {"fv_shape_legs_length", "Legs length", "Legs", {{"body_bs_ProportionLegsLength", 0.5f}}},
      {"fv_shape_feet", "Feet", "Feet", {{"body_ctrl_ProportionFootSize", 0.5f}}},
  };
  return all;
}

// Genesis 2, 3, 8, 8.1 and 9's names for a part, as one: Genesis 8's Bend and Twist limbs, a lower and
// upper abdomen, chest and neck; Genesis 9's collar called a shoulder, its numbered twist helpers
const std::unordered_map<std::string_view, std::string_view>& aliases() {
  static const std::unordered_map<std::string_view, std::string_view> table{
      {"thighbend", "thigh"},         {"thightwist", "thigh"},        {"thightwist1", "thigh"},
      {"thightwist2", "thigh"},       {"abdomen", "spine1"},          {"abdomenlower", "spine1"},
      {"abdomen2", "spine2"},         {"abdomenupper", "spine2"},     {"chest", "spine3"},
      {"chestlower", "spine3"},       {"chestupper", "spine4"},       {"neck", "neck1"},
      {"necklower", "neck1"},         {"neckupper", "neck2"},         {"shoulder", "collar"},
      {"shldr", "upperarm"},          {"shldrbend", "upperarm"},      {"shldrtwist", "upperarm"},
      {"upperarmtwist1", "upperarm"}, {"upperarmtwist2", "upperarm"}, {"forearmbend", "forearm"},
      {"forearmtwist", "forearm"},    {"forearmtwist1", "forearm"},   {"forearmtwist2", "forearm"},
  };
  return table;
}

// How much a vertex takes of a one-sided move from how far it faces that way (the cosine with z):
// none at the flank, all by kFullFacing, with no edge between
float facingShare(float facing) {
  const float t = std::clamp(facing / kFullFacing, 0.0f, 1.0f);
  return t * t * (3.0f - 2.0f * t);
}

MorphDial sliderDial(std::string_view channel, std::string_view label, std::string_view region) {
  return MorphDial{.id           = std::string(channel),
                   .name         = std::string(channel),
                   .label        = std::string(label),
                   .region       = std::string(region),
                   .presentation = std::string(kBodySlider),
                   .min          = kSliderMin,
                   .max          = kSliderMax};
}

// A girth's deltas at +1: each vertex moves by the sum over the girth's bones of its weight times the
// cap times its offset from that bone's axis, as the girth shapes it. A bone with no length has no axis.
std::vector<std::pair<uint32_t, glm::vec3>> girthDeltas(const Skeleton&            rig,
                                                        std::span<const glm::vec3> rest,
                                                        const std::vector<std::vector<std::pair<uint32_t, float>>>& skin,
                                                        const Girth& girth) {
  struct Axis {
    bool      on = false;
    glm::vec3 center{0.0f}, dir{0.0f};
  };
  const Bone* shared = nullptr;
  if(!girth.axisSlot.empty())
    for(const Bone& bone : rig.bones)
      if(boneSlot(bone.name) == girth.axisSlot || boneSlot(bone.id) == girth.axisSlot) {
        shared = &bone;
        break;
      }
  std::vector<Axis> axes(rig.bones.size());
  for(size_t b = 0; b < rig.bones.size(); ++b) {
    if(!std::ranges::contains(girth.slots, std::string_view(boneSlot(rig.bones[b].id))))
      continue;
    const Bone&     from   = shared ? *shared : rig.bones[b];
    const glm::vec3 d      = from.end - from.center;
    const float     length = glm::length(d);
    if(length >= kShortestBone)
      axes[b] = {.on = true, .center = from.center, .dir = d / length};
  }
  std::vector<std::pair<uint32_t, glm::vec3>> out;
  for(size_t v = 0; v < std::min(rest.size(), skin.size()); ++v) {
    glm::vec3 move(0.0f);
    for(const auto& [b, weight] : skin[v]) {
      if(b >= axes.size() || !axes[b].on)
        continue;
      const Axis& axis   = axes[b];
      glm::vec3   offset = rest[v] - axis.center;
      offset -= glm::dot(offset, axis.dir) * axis.dir;
      float k = weight * girth.cap;
      if(girth.facing != 0) {
        const float radius = glm::length(offset);
        k *= facingShare(radius > 0.0f ? offset.z * float(girth.facing) / radius : 0.0f);
      }
      // off to one side of the midline: pushing back across the axis goes toward the other limb
      const float sideways = offset.x * axis.center.x < 0.0f ? girth.inward : 1.0f;
      move += k * glm::vec3(sideways * girth.axes[0] * offset.x, girth.axes[1] * offset.y, girth.axes[2] * offset.z);
    }
    if(glm::any(glm::greaterThanEqual(glm::abs(move), glm::vec3(kSmallestMove))))
      out.emplace_back(uint32_t(v), move);
  }
  return out;
}

// The formula that drives `dial` by `share` of `channel`'s value
Formula shareOf(std::string_view channel, std::string_view dial, float share) {
  using Kind = Formula::Step::Kind;
  return Formula{.output = channelKey(dial, "value"),
                 .steps  = {{.kind = Kind::Channel, .channel = channelKey(channel, "value")},
                            {.kind = Kind::Number, .number = share},
                            {.kind = Kind::Multiply}}};
}
}  // namespace

std::string boneSlot(std::string_view name) {
  std::string_view rest = name;
  // its side: "l_thigh", "lThighBend", "left_..." (a lower case side, then a capital or an underscore)
  const auto sided = [&](std::string_view side) {
    if(name.size() <= side.size() || name.substr(0, side.size()) != side
       || !(std::isupper(static_cast<unsigned char>(name[side.size()])) || name[side.size()] == '_'))
      return false;
    rest = name.substr(side.size() + (name[side.size()] == '_' ? 1 : 0));
    return true;
  };
  if(!sided("l") && !sided("r") && !sided("left"))
    sided("right");
  std::string token;
  for(const char c : rest)
    if(c != '_' && c != '-' && !std::isspace(static_cast<unsigned char>(c)))
      token += char(std::tolower(static_cast<unsigned char>(c)));
  if(const auto alias = aliases().find(token); alias != aliases().end())
    return std::string(alias->second);
  return token;
}

std::vector<BodySlider> bodySliders(const Skeleton&                                             rig,
                                    std::span<const glm::vec3>                                  rest,
                                    const std::vector<std::vector<std::pair<uint32_t, float>>>& skin,
                                    const MorphIndex*                                           index) {
  std::vector<BodySlider> out;
  if(!skin.empty())
    for(const Girth& girth : girths())
      if(auto deltas = girthDeltas(rig, rest, skin, girth); !deltas.empty()) {
        BodySlider slider{.dial = sliderDial(girth.channel, girth.label, girth.region), .deltas = std::move(deltas)};
        slider.dial.vertexCount = uint32_t(rest.size());
        out.push_back(std::move(slider));
      }
  if(index)
    for(const Recipe& recipe : recipes()) {
      if(recipe.dials.empty() || !index->byId.contains(std::string(recipe.dials.front().first)))
        continue;
      BodySlider slider{.dial = sliderDial(recipe.channel, recipe.label, recipe.region)};
      slider.dial.formulas = true;
      for(const auto& [dial, share] : recipe.dials)
        if(index->byId.contains(std::string(dial)))
          slider.formulas.push_back(shareOf(recipe.channel, dial, share));
      out.push_back(std::move(slider));
    }
  return out;
}

}  // namespace fv::daz
