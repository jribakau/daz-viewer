#include "engine/daz/formula.hpp"

#include "engine/daz/library.hpp"

#include <algorithm>
#include <span>

namespace fv::daz {

namespace {
// FNV-1a, 64 bits: a channel's key from its node and property
constexpr uint64_t kFnvOffset = 14695981039346656037ull;
constexpr uint64_t kFnvPrime  = 1099511628211ull;
constexpr char     kProperty  = '?';

void hash(uint64_t& h, std::string_view text) {
  for(const char c : text)
    h = (h ^ uint8_t(c)) * kFnvPrime;
}

// a knot's fields: x and y, and the tension, continuity and bias that shape a TCB spline about it
constexpr size_t kX = 0, kY = 1, kTension = 2, kContinuity = 3, kBias = 4;

// A stack item: a number, or a knot a push put there
struct Item {
  float                number = 0.0f;
  const Formula::Knot* knot   = nullptr;
};
}  // namespace

ChannelKey channelKey(std::string_view node, std::string_view property) {
  uint64_t h = kFnvOffset;
  hash(h, node);
  hash(h, std::string_view(&kProperty, 1));
  hash(h, property);
  return h;
}

std::optional<ChannelKey> channelOfUrl(std::string_view url) {
  const size_t query = url.find(kProperty);
  if(query == std::string_view::npos)
    return std::nullopt;
  const size_t           hashAt = url.rfind('#', query);
  const std::string_view node   = hashAt != std::string_view::npos ? url.substr(hashAt + 1, query - hashAt - 1) :
                                                                     url.substr(0, std::min(url.find(':'), query));
  return channelKey(decodeUri(node), url.substr(query + 1));
}

std::string_view outputProperty(Element entry) {
  const std::string_view output = textOf(entry, "output");
  const size_t           query  = output.find(kProperty);
  return query == std::string_view::npos ? std::string_view() : output.substr(query + 1);
}

std::optional<Formula> readFormula(Element entry) {
  Formula    out;
  const auto output = channelOfUrl(textOf(entry, "output"));
  if(!output)
    return std::nullopt;
  out.output     = *output;
  out.multiplies = textOf(entry, "stage") == "mult";
  simdjson::dom::array operations;
  if(const auto held = member(entry, "operations"); !held || held->get_array().get(operations) != simdjson::SUCCESS)
    return std::nullopt;
  using Kind = Formula::Step::Kind;
  for(const Element operation : operations) {
    const std::string_view op = textOf(operation, "op");
    if(op == "push") {
      double               number = 0.0;
      simdjson::dom::array knot;
      if(const auto value = member(operation, "val")) {
        if(value->get_double().get(number) == simdjson::SUCCESS)
          out.steps.push_back({.kind = Kind::Number, .number = float(number)});
        else if(value->get_array().get(knot) == simdjson::SUCCESS) {
          Formula::Step step{.kind = Kind::Knot};
          size_t        i = 0;
          for(const Element field : knot)
            if(i < step.knot.size() && field.get_double().get(number) == simdjson::SUCCESS)
              step.knot[i++] = float(number);
          out.steps.push_back(step);
        } else
          return std::nullopt;
      } else if(const auto channel = channelOfUrl(textOf(operation, "url")))
        out.steps.push_back({.kind = Kind::Channel, .channel = *channel});
      else
        return std::nullopt;
    } else if(op == "add")
      out.steps.push_back({.kind = Kind::Add});
    else if(op == "sub")
      out.steps.push_back({.kind = Kind::Subtract});
    else if(op == "mult")
      out.steps.push_back({.kind = Kind::Multiply});
    else if(op == "div")
      out.steps.push_back({.kind = Kind::Divide});
    else if(op == "spline_tcb")
      out.steps.push_back({.kind = Kind::SplineTcb});
    else if(op == "spline_linear")
      out.steps.push_back({.kind = Kind::SplineLinear});
    else
      return std::nullopt;
  }
  return out;
}

float spline(float x, std::span<const Formula::Knot> given, bool linear) {
  if(given.empty())
    return 0.0f;
  // DSON writes its knots in order; a list that isn't is sorted first
  std::vector<Formula::Knot>     sorted;
  std::span<const Formula::Knot> knots = given;
  const auto                     byX   = [](const Formula::Knot& a, const Formula::Knot& b) { return a[kX] < b[kX]; };
  if(!std::ranges::is_sorted(given, byX)) {
    sorted.assign(given.begin(), given.end());
    std::ranges::stable_sort(sorted, byX);
    knots = sorted;
  }
  if(x <= knots.front()[kX])
    return knots.front()[kY];
  if(x >= knots.back()[kX])
    return knots.back()[kY];
  size_t i = 0;
  while(i + 2 < knots.size() && x > knots[i + 1][kX])
    ++i;
  const Formula::Knot &p1 = knots[i], &p2 = knots[i + 1];
  const float          span = p2[kX] - p1[kX];
  const float          u    = (x - p1[kX]) / (span != 0.0f ? span : 1.0f);
  if(linear)
    return p1[kY] + (p2[kY] - p1[kY]) * u;
  const Formula::Knot& p0 = i > 0 ? knots[i - 1] : p1;
  const Formula::Knot& p3 = i + 2 < knots.size() ? knots[i + 2] : p2;
  // a knot's tangent leaving it (out) or arriving at it
  const auto tangent = [](const Formula::Knot& prev, const Formula::Knot& at, const Formula::Knot& next, bool out) {
    const float t = at[kTension], c = at[kContinuity], b = at[kBias];
    const float a = out ? (1 - t) * (1 + b) * (1 - c) / 2 : (1 - t) * (1 + b) * (1 + c) / 2;
    const float e = out ? (1 - t) * (1 - b) * (1 + c) / 2 : (1 - t) * (1 - b) * (1 - c) / 2;
    return a * (at[kY] - prev[kY]) + e * (next[kY] - at[kY]);
  };
  const float m1 = tangent(p0, p1, p2, true), m2 = tangent(p1, p2, p3, false);
  const float u2 = u * u, u3 = u2 * u;
  return (2 * u3 - 3 * u2 + 1) * p1[kY] + (u3 - 2 * u2 + u) * m1 + (-2 * u3 + 3 * u2) * p2[kY] + (u3 - u2) * m2;
}

float ChannelValues::own(ChannelKey channel) const {
  if(const auto found = m_own.find(channel); found != m_own.end())
    return found->second;
  if(m_graph)
    if(const auto found = m_graph->own.find(channel); found != m_graph->own.end())
      return found->second;
  return 0.0f;
}

std::array<const std::vector<const Formula*>*, 2> ChannelValues::into(ChannelKey channel) const {
  std::array<const std::vector<const Formula*>*, 2> out{};
  if(m_graph)
    if(const auto found = m_graph->into.find(channel); found != m_graph->into.end())
      out[0] = &found->second;
  if(const auto found = m_into.find(channel); found != m_into.end())
    out[1] = &found->second;
  return out;
}

float ChannelValues::value(ChannelKey channel) {
  if(const auto done = m_done.find(channel); done != m_done.end())
    return done->second;
  float      value    = own(channel);
  const auto formulas = into(channel);
  if(formulas[0] || formulas[1]) {
    if(!m_working.insert(channel).second)
      return value;  // a loop: what is in it reads as its own value
    for(const bool multiplying : {false, true})
      for(const std::vector<const Formula*>* list : formulas)
        if(list)
          for(const Formula* formula : *list)
            if(formula->multiplies == multiplying)
              value = multiplying ? value * evaluate(*formula) : value + evaluate(*formula);
    m_working.erase(channel);
  }
  const auto limits = m_limits.find(channel);
  if(limits != m_limits.end())
    value = std::clamp(value, limits->second.first, limits->second.second);
  else if(m_graph)
    if(const auto held = m_graph->limits.find(channel); held != m_graph->limits.end())
      value = std::clamp(value, held->second.first, held->second.second);
  m_done[channel] = value;
  return value;
}

float ChannelValues::evaluate(const Formula& formula) {
  std::vector<Item> stack;
  using Kind = Formula::Step::Kind;
  for(const Formula::Step& step : formula.steps) {
    switch(step.kind) {
      case Kind::Number:
        stack.push_back({.number = step.number});
        continue;
      case Kind::Channel:
        stack.push_back({.number = value(step.channel)});
        continue;
      case Kind::Knot:
        stack.push_back({.knot = &step.knot});
        continue;
      case Kind::SplineTcb:
      case Kind::SplineLinear: {
        // [x, knot, ..., knot, count]
        if(stack.empty())
          return 0.0f;
        const auto count = size_t(std::max(stack.back().number, 0.0f));
        stack.pop_back();
        if(stack.size() < count + 1)
          return 0.0f;
        const size_t               first = stack.size() - count;
        std::vector<Formula::Knot> knots;
        for(size_t k = first; k < stack.size(); ++k)
          if(stack[k].knot)
            knots.push_back(*stack[k].knot);
        const float x = stack[first - 1].number;
        stack.resize(first - 1);
        stack.push_back({.number = spline(x, knots, step.kind == Kind::SplineLinear)});
        continue;
      }
      default:
        break;
    }
    if(stack.size() < 2)
      return 0.0f;
    const float b = stack.back().number;
    stack.pop_back();
    float& a = stack.back().number;
    switch(step.kind) {
      case Kind::Add:
        a += b;
        break;
      case Kind::Subtract:
        a -= b;
        break;
      case Kind::Multiply:
        a *= b;
        break;
      case Kind::Divide:
        a = b != 0.0f ? a / b : 0.0f;
        break;
      default:
        break;
    }
  }
  return stack.empty() ? 0.0f : stack.back().number;
}

}  // namespace fv::daz
