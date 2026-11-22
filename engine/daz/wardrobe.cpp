#include "engine/daz/wardrobe.hpp"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <format>
#include <numeric>

namespace fv::daz {

namespace {
// Where each of `count` places goes once those in `gone` are out: none for one of them
std::vector<std::optional<uint32_t>> movedOn(size_t count, const std::vector<uint8_t>& gone) {
  std::vector<std::optional<uint32_t>> to(count);
  uint32_t                             next = 0;
  for(size_t i = 0; i < count; ++i)
    if(i >= gone.size() || !gone[i])
      to[i] = next++;
  return to;
}

// Each of `places` where `to` moves it; those gone left out
std::vector<uint32_t> moved(const std::vector<uint32_t>& places, const std::vector<std::optional<uint32_t>>& to) {
  std::vector<uint32_t> out;
  for(const uint32_t place : places)
    if(place < to.size() && to[place])
      out.push_back(*to[place]);
  return out;
}

// What was before each of what is left (the inverse of `to`)
std::vector<std::optional<uint32_t>> wasOf(const std::vector<std::optional<uint32_t>>& to) {
  std::vector<std::optional<uint32_t>> was;
  for(uint32_t i = 0; i < to.size(); ++i)
    if(to[i])
      was.push_back(i);
  return was;
}

double msSince(std::chrono::steady_clock::time_point start) {
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}
}  // namespace

int pieceOfKey(std::string_view key) {
  const size_t dot   = key.find('.');
  int          piece = 0;
  if(dot != std::string_view::npos)
    std::from_chars(key.data() + dot + 1, key.data() + key.size(), piece);
  return std::max(piece, 0);
}

TakenOut takeOut(const EditableFigure& figure, const scene::Model& model, const MaterialSource& source, std::span<const uint32_t> items) {
  const EditableFigure::Parts& parts = figure.parts();
  // what goes, a mark a place
  std::vector<uint8_t> setGone(model.vertices.size(), 0), partGone(model.parts.size(), 0),
      materialGone(model.materials.size(), 0), lightGone(model.lights.size(), 0), itemGone(parts.items.size(), 0);
  for(const uint32_t i : items) {
    if(i >= parts.items.size())
      continue;
    itemGone[i]                      = 1;
    const EditableFigure::Item& item = parts.items[i];
    for(const uint32_t set : item.sets)
      if(set < setGone.size())
        setGone[set] = 1;
    for(const uint32_t part : item.parts)
      if(part < partGone.size())
        partGone[part] = 1;
    for(const uint32_t material : item.materials)
      if(material < materialGone.size())
        materialGone[material] = 1;
    for(const uint32_t light : item.lights)
      if(light < lightGone.size())
        lightGone[light] = 1;
  }
  const auto setTo = movedOn(setGone.size(), setGone), partTo = movedOn(partGone.size(), partGone),
             materialTo = movedOn(materialGone.size(), materialGone), lightTo = movedOn(lightGone.size(), lightGone),
             itemTo = movedOn(itemGone.size(), itemGone);

  TakenOut      out{.model = model};
  scene::Model& left = out.model;
  // its vertex sets, each still shared; its parts on them and their materials where they are now
  for(size_t set = setGone.size(); set-- > 0;)
    if(setGone[set])
      left.vertices.erase(set);
  std::vector<scene::Part> keptParts;
  for(size_t p = 0; p < model.parts.size(); ++p)
    if(partTo[p]) {
      scene::Part part = model.parts[p];
      part.vertices    = setTo[part.vertices].value_or(0);
      part.material    = materialTo[part.material].value_or(0);
      keptParts.push_back(std::move(part));
    }
  left.parts = std::move(keptParts);
  std::vector<scene::NodePlacement> placements;
  for(const scene::NodePlacement& placement : model.placements)
    if(placement.part < partTo.size() && partTo[placement.part])
      placements.push_back({.part = *partTo[placement.part], .node = placement.node});
  left.placements = std::move(placements);
  left.lights.clear();
  for(size_t l = 0; l < model.lights.size(); ++l)
    if(lightTo[l])
      left.lights.push_back(model.lights[l]);
  left.materials.clear();
  left.surfaces.clear();
  for(size_t m = 0; m < model.materials.size(); ++m)
    if(materialTo[m]) {
      left.materials.push_back(model.materials[m]);
      if(m < model.surfaces.size())
        left.surfaces.push_back(model.surfaces[m]);
      if(m < source.base().size())
        out.base.push_back(source.base()[m]);
      out.areas.push_back(source.area(m));
    }
  out.materialWas = wasOf(materialTo);

  // the figure's parts with what is left, each where it is now
  out.parts = parts;
  out.parts.worn.clear();
  std::vector<std::optional<uint32_t>> wornTo;
  for(const EditableFigure::WornMesh& worn : parts.worn) {
    if(worn.set < setTo.size() && !setTo[worn.set]) {
      wornTo.push_back(std::nullopt);
      continue;
    }
    wornTo.push_back(uint32_t(out.parts.worn.size()));
    EditableFigure::WornMesh& kept = out.parts.worn.emplace_back(worn);
    kept.set                       = setTo[worn.set].value_or(0);
    kept.owner = worn.owner < itemTo.size() && itemTo[worn.owner] ? *itemTo[worn.owner] : std::numeric_limits<uint32_t>::max();
  }
  out.wornWas = wasOf(wornTo);
  for(EditableFigure::OwnMesh& own : out.parts.meshes)
    own.set = setTo[own.set].value_or(0);
  out.parts.items.clear();
  for(size_t i = 0; i < parts.items.size(); ++i) {
    if(itemGone[i])
      continue;
    EditableFigure::Item item = parts.items[i];
    item.sets                 = moved(item.sets, setTo);
    item.parts                = moved(item.parts, partTo);
    item.materials            = moved(item.materials, materialTo);
    item.lights               = moved(item.lights, lightTo);
    out.parts.items.push_back(std::move(item));
  }
  return out;
}

std::shared_ptr<Shape> reshelved(const Shape& shape, std::span<const std::optional<uint32_t>> wornWas) {
  auto out = std::make_shared<Shape>(shape);
  out->own.clear();
  for(const std::optional<uint32_t>& was : wornWas) {
    if(!was || *was >= shape.own.size())
      break;  // put on since: past those it had, so a reshape fits it whatever moved
    out->own.push_back(shape.own[*was]);
  }
  return out;
}

std::vector<uint32_t> sameGarment(const EditableFigure& figure, std::span<const std::string> sources) {
  std::vector<uint32_t> out;
  for(uint32_t i = 0; i < figure.items().size(); ++i)
    if(std::ranges::any_of(figure.items()[i].sources,
                           [&](const std::string& s) { return std::ranges::contains(sources, s); }))
      out.push_back(i);
  return out;
}

std::expected<Redressed, std::string> takeOffItems(const Wearer& wearer, std::span<const std::string> keys, AssetStore& store) {
  const auto            started = std::chrono::steady_clock::now();
  std::vector<uint32_t> items;
  for(const std::string& key : keys)
    if(const auto item = wearer.figure->itemOf(key))
      items.push_back(*item);
  if(items.empty())
    return std::unexpected(std::string("it wears none of them"));
  TakenOut  left = takeOut(*wearer.figure, *wearer.model, *wearer.materials, items);
  Redressed out{.figure      = std::make_shared<const EditableFigure>(store, *wearer.figure, std::move(left.parts)),
                .model       = std::move(left.model),
                .materials   = wearer.materials->with(std::move(left.base), std::move(left.areas)),
                .materialWas = std::move(left.materialWas)};
  for(const uint32_t item : items)
    out.takenOff.push_back(wearer.figure->items()[item].key);
  // what is left is as it stood: its own dials, which leave with it, aren't the shape's
  if(wearer.shape) {
    std::shared_ptr<Shape> shape = reshelved(*wearer.shape, std::vector<std::optional<uint32_t>>(left.wornWas));
    for(const std::string& key : out.takenOff)
      std::erase_if(shape->values.dials, [&](const auto& dial) { return dial.first.ends_with(std::format("@{}", key)); });
    out.shape = std::move(shape);
  }
  out.ms = msSince(started);
  return out;
}

}  // namespace fv::daz
