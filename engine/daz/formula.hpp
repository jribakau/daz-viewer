#pragma once

#include "engine/daz/dson.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace fv::daz {

/// A channel formulas read and drive, by its node's id and its property ("hip" and
/// "rotation/x", a morph's id and "value"), hashed: what DSON's urls name
/// ("hip:/data/…/Genesis9.dsf#hip?rotation/x")
using ChannelKey = uint64_t;
ChannelKey channelKey(std::string_view node, std::string_view property);
/// The channel a formula's url names: its fragment's id (decoded) and the property after '?'; none
/// when it names no property
std::optional<ChannelKey> channelOfUrl(std::string_view url);

/// A DSON formula (DAZ's ERC): a stack machine whose result is added to the channel it drives, or,
/// in stage "mult", multiplies it
struct Formula {
  /// A spline's knot: x, y, then the tension, continuity and bias of a TCB one
  using Knot = std::array<float, 5>;
  struct Step {
    enum class Kind : uint8_t { Channel, Number, Knot, Add, Subtract, Multiply, Divide, SplineTcb, SplineLinear };
    Kind       kind    = Kind::Number;
    ChannelKey channel = 0;
    float      number  = 0.0f;
    Knot       knot{};
  };
  ChannelKey        output = 0;
  std::vector<Step> steps;
  bool              multiplies = false;
};

/// A formula entry ({"output": url, "operations": [...], "stage": "mult"}); none when it uses an op
/// not read
std::optional<Formula> readFormula(Element entry);
/// The property a formula entry drives ("center_point/x"), as its output url names it
std::string_view outputProperty(Element entry);

/// Kochanek-Bartels interpolation of `knots` (ordered by x) at x, held at the ends; linear between
/// the knots when `linear`
float spline(float x, std::span<const Formula::Knot> knots, bool linear);

/// A figure's formulas by the channel each drives, its channels' limits and their own values, made once
/// and shared by every evaluation of them (ChannelValues): a figure's Morphs folder brings thousands
struct ChannelGraph {
  std::unordered_map<ChannelKey, std::vector<const Formula*>> into;    ///< the formulas that drive each channel
  std::unordered_map<ChannelKey, std::pair<float, float>>     limits;  ///< what a channel's value is clamped to
  std::unordered_map<ChannelKey, float> own;  ///< a channel's own value where it isn't 0: its file's, a character's

  /// A formula that drives its channel; it must outlive the graph
  void add(const Formula& formula) { into[formula.output].push_back(&formula); }
};

/// The channels of a figure as formulas leave them: each channel's own value, plus what the formulas
/// of stage sum drive into it, times what those of stage mult do, within its limits. Each is worked
/// out once, when first asked for, reading the channels its formulas read; a loop of formulas reads
/// a channel in it as its own value.
class ChannelValues {
public:
  ChannelValues() = default;
  /// Values over `graph`'s formulas, limits and own values, which these add to and set over; it must
  /// outlive them
  explicit ChannelValues(const ChannelGraph* graph)
      : m_graph(graph) {}

  /// A channel's own value; one not given is 0
  void  setOwn(ChannelKey channel, float value) { m_own[channel] = value; }
  float own(ChannelKey channel) const;
  /// The limits a channel is clamped to
  void setLimits(ChannelKey channel, float min, float max) { m_limits[channel] = {min, max}; }
  /// A formula that drives its channel; it must outlive these values
  void add(const Formula& formula) { m_into[formula.output].push_back(&formula); }
  /// Whether any formula drives the channel
  bool driven(ChannelKey channel) const {
    return m_into.contains(channel) || (m_graph && m_graph->into.contains(channel));
  }
  /// The channel's value, its formulas taken in
  float value(ChannelKey channel);

private:
  float evaluate(const Formula& formula);
  /// The formulas that drive `channel`: the graph's, then these values' own (none: null)
  std::array<const std::vector<const Formula*>*, 2> into(ChannelKey channel) const;

  const ChannelGraph*                                         m_graph = nullptr;
  std::unordered_map<ChannelKey, float>                       m_own;
  std::unordered_map<ChannelKey, std::pair<float, float>>     m_limits;
  std::unordered_map<ChannelKey, std::vector<const Formula*>> m_into;
  std::unordered_map<ChannelKey, float>                       m_done;
  std::unordered_set<ChannelKey>                              m_working;
};

}  // namespace fv::daz
