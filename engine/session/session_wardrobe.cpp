// The session's wardrobe: what a DAZ figure wears put on from the library and taken off without reading
// the figure again (on the restyler, each landing as an undo step), shown or hidden, and in a colour of
// its own; what a scene file says it wears, and what a save writes of it
#include "engine/session/session.hpp"
#include "engine/session/session_wardrobe.hpp"

#include "engine/core/cancel.hpp"
#include "engine/daz/figure.hpp"
#include "engine/daz/restyle.hpp"
#include "engine/daz/wardrobe.hpp"

#include <nvutils/logger.hpp>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <format>
#include <new>

namespace fv::session {

/// A wear or a take-off asked for, made on the restyler one at a time
struct Session::Dressing {
  enum class Kind : uint8_t { PutOn, TakeOff };
  Kind                     kind = Kind::PutOn;
  uint32_t                 prop = 0;
  std::vector<std::string> files;   ///< what is put on, library paths
  std::vector<std::string> keys;    ///< what is taken off
  std::string              colour;  ///< what is put on goes on in this colour (a material preset); none: as it comes
  std::vector<std::string> iray;    ///< presets a 3Delight-era item may take as it goes on (chooseIrayPreset)
  bool                     picked = false;  ///< `colour` was picked from `iray` as it went on
  std::string              label;           ///< the step's name
  uint64_t                 asked = 0;  ///< the history's mark as it was asked for: a drag begun since stays one step
};

namespace {
// A library path as paths are told apart: forward slashes, no leading one, lower case
std::string pathKey(std::string_view path) {
  std::string key(path);
  std::ranges::replace(key, '\\', '/');
  key.erase(0, key.find_first_not_of('/'));
  std::ranges::transform(key, key.begin(), [](char c) { return char(std::tolower(static_cast<unsigned char>(c))); });
  return key;
}

// A file's name, for a step and a notice: without its folders or extension
std::string nameOf(const std::string& file) {
  const std::filesystem::path path(std::u8string(file.begin(), file.end()));
  const std::u8string         stem = path.stem().u8string();
  return std::string(stem.begin(), stem.end());
}

// A path as a scene file names a library file: UTF-8, its folders split by '/'
std::string libraryPathOf(const std::filesystem::path& path) {
  const std::u8string text = path.generic_u8string();
  return std::string(text.begin(), text.end());
}

// What `keys` name, for a step: an item's label, a file's for its pieces together, else how many
std::string itemsNamed(const daz::EditableFigure& figure, std::span<const std::string> keys) {
  std::vector<const daz::EditableFigure::Item*> items;
  for(const std::string& key : keys)
    if(const auto item = figure.itemOf(key))
      items.push_back(&figure.items()[*item]);
  if(items.empty())
    return "nothing";
  if(items.size() == 1)
    return items.front()->label;
  const bool oneFile =
      std::ranges::all_of(items, [&](const auto* item) { return pathKey(item->asset) == pathKey(items.front()->asset); });
  return oneFile && !items.front()->asset.empty() ? nameOf(items.front()->asset) : std::format("{} items", items.size());
}

// The colour chosen for item `key`: none as it was worn, "" its own, else a preset's library path
std::optional<std::string> colorOf(const doc::Prop& prop, const std::string& key) {
  if(!prop.materials)
    return std::nullopt;
  const auto& colors = prop.materials->choices.colors;
  const auto  found  = std::ranges::find(colors, key, &std::pair<std::string, std::string>::first);
  return found == colors.end() ? std::nullopt : std::optional(found->second);
}

const std::vector<std::pair<std::string, std::string>>& colorsOf(const doc::Prop& prop) {
  static const std::vector<std::pair<std::string, std::string>> none;
  return prop.materials ? prop.materials->choices.colors : none;
}

// What is put on (`put`, its keys) in `colour` (a material preset; none: as it comes), into `choices`
void wornIn(scene::MaterialChoices& choices, std::span<const std::string> put, const std::string& colour) {
  if(colour.empty())
    return;
  for(const std::string& key : put)
    if(!std::ranges::contains(choices.colors, key, &std::pair<std::string, std::string>::first))
      choices.colors.emplace_back(key, colour);
}

// The maps `edits` swap, which a figure's materials are made again for
std::vector<scene::MaterialEdits> mapsOf(const std::vector<scene::MaterialEdits>& edits) {
  std::vector<scene::MaterialEdits> out;
  for(const scene::MaterialEdits& e : edits)
    out.push_back(e.only(scene::remadeEditKeys()));
  return out;
}
bool swapsMaps(const std::vector<scene::MaterialEdits>& edits) {
  return std::ranges::any_of(edits,
                             [](const scene::MaterialEdits& e) { return !e.only(scene::remadeEditKeys()).empty(); });
}
}  // namespace

namespace {
// Of each of `prop`'s hidden items, what `of` lists of it (its vertex sets, its lights), in order, once
std::vector<uint32_t> ofHidden(const doc::Prop& prop, std::vector<uint32_t> daz::EditableFigure::Item::* of) {
  std::vector<uint32_t> out;
  if(!prop.figure)
    return out;
  for(const std::string& key : prop.hiddenItems)
    if(const auto item = prop.figure->itemOf(key)) {
      const std::vector<uint32_t>& its = prop.figure->items()[*item].*of;
      out.insert(out.end(), its.begin(), its.end());
    }
  std::ranges::sort(out);
  const auto [unique, tail] = std::ranges::unique(out);
  out.erase(unique, tail);
  return out;
}
}  // namespace

std::vector<uint32_t> hiddenSets(const doc::Prop& prop) {
  return ofHidden(prop, &daz::EditableFigure::Item::sets);
}

std::vector<uint32_t> hiddenLights(const doc::Prop& prop) {
  return ofHidden(prop, &daz::EditableFigure::Item::lights);
}

namespace detail {

void takeWorn(const io::SceneProp& read, const daz::LoadedAsset& loaded, doc::Prop& prop) {
  std::vector<uint8_t> matched(loaded.figure ? loaded.figure->items().size() : 0, 0);
  for(const io::SceneProp::Worn& worn : read.worn) {
    // its item: of its key, else of its file and label (a file from before keys), else its file's next
    std::optional<uint32_t> found;
    if(loaded.figure) {
      const auto& items = loaded.figure->items();
      if(!worn.key.empty())
        found = loaded.figure->itemOf(worn.key);
      for(uint32_t i = 0; i < items.size() && !found && worn.key.empty(); ++i)
        if(!matched[i] && pathKey(items[i].asset) == pathKey(worn.asset) && (worn.label.empty() || items[i].label == worn.label))
          found = i;
    }
    if(!found) {
      prop.unworn.push_back({.identity = io::wornIdentity(worn), .key = worn.key, .id = worn.id});
      continue;
    }
    matched[*found] = 1;
    if(!worn.visible)
      prop.hiddenItems.push_back(loaded.figure->items()[*found].key);
  }
}

void saveWorn(const doc::Prop& prop, const doc::Prop* saved, io::SceneProp& out) {
  if(!prop.figure)
    return;  // not read (hidden when its file was opened): its record's stays
  for(const daz::EditableFigure::Item& item : prop.figure->items()) {
    if(item.asset.empty())
      continue;  // the figure's own file's: it comes with it
    out.worn.push_back({.asset   = item.asset,
                        .label   = item.label,
                        .key     = item.key,
                        .id      = item.id,
                        .visible = !std::ranges::contains(prop.hiddenItems, item.key),
                        .color   = colorOf(prop, item.key)});
  }
  out.keptWorn.clear();
  for(const doc::Unworn& unworn : prop.unworn)
    out.keptWorn.push_back(unworn.identity);
  out.writesWorn = !saved || saved->figure != prop.figure || saved->hiddenItems != prop.hiddenItems
                   || colorsOf(*saved) != colorsOf(prop);
}

void moveMaterials(scene::MaterialChoices&                  choices,
                   std::vector<scene::MaterialEdits>&       edits,
                   std::span<const std::optional<uint32_t>> materialWas,
                   std::span<const std::string>             before,
                   std::span<const std::string>             after,
                   std::span<const std::string>             takenOff) {
  std::vector<scene::MaterialEdits> moved(materialWas.size());
  for(size_t m = 0; m < materialWas.size(); ++m)
    if(materialWas[m] && *materialWas[m] < edits.size())
      moved[m] = edits[*materialWas[m]];
  edits = std::move(moved);
  // a shader by its material's key now (a "#n" after another of its name moves when one goes); one on a
  // material taken off goes with it
  std::vector<std::pair<std::string, scene::MaterialChoices::Shader>> shaders;
  for(auto& [key, shader] : choices.shaders) {
    const auto was = std::ranges::find(before, key);
    if(was == before.end()) {
      shaders.emplace_back(key, std::move(shader));  // of none it had: kept as it was
      continue;
    }
    for(size_t m = 0; m < materialWas.size() && m < after.size(); ++m)
      if(materialWas[m] == uint32_t(was - before.begin())) {
        shaders.emplace_back(after[m], std::move(shader));
        break;
      }
  }
  choices.shaders = std::move(shaders);
  std::erase_if(choices.colors, [&](const auto& color) { return std::ranges::contains(takenOff, color.first); });
}

std::optional<uint32_t> samePart(const doc::Prop& drawn, const doc::Prop& now, uint32_t part) {
  if(drawn.figure == now.figure || !drawn.figure || !now.figure || !drawn.model || !now.model)
    return part;
  // an item's: the same place among the parts of the item of its key
  for(const daz::EditableFigure::Item& item : drawn.figure->items())
    if(const auto at = std::ranges::find(item.parts, part); at != item.parts.end()) {
      const std::optional<uint32_t> there = now.figure->itemOf(item.key);
      const size_t                  place = size_t(at - item.parts.begin());
      if(!there || place >= now.figure->items()[*there].parts.size())
        return std::nullopt;  // taken off
      return now.figure->items()[*there].parts[place];
    }
  // the body's: the same place among the parts of no item
  const auto bodyParts = [](const daz::EditableFigure& figure, size_t parts) {
    std::vector<uint8_t> worn(parts, 0);
    for(const daz::EditableFigure::Item& item : figure.items())
      for(const uint32_t p : item.parts)
        if(p < parts)
          worn[p] = 1;
    std::vector<uint32_t> out;
    for(uint32_t p = 0; p < parts; ++p)
      if(!worn[p])
        out.push_back(p);
    return out;
  };
  const std::vector<uint32_t> before = bodyParts(*drawn.figure, drawn.model->parts.size());
  const std::vector<uint32_t> after  = bodyParts(*now.figure, now.model->parts.size());
  const auto                  at     = std::ranges::find(before, part);
  const size_t                place  = size_t(at - before.begin());
  return at != before.end() && place < after.size() ? std::optional(after[place]) : std::nullopt;
}

std::vector<std::string> itemsShown(const daz::EditableFigure&                    figure,
                                    std::vector<std::string>                      hidden,
                                    std::span<const std::pair<std::string, bool>> shown,
                                    size_t*                                       matched) {
  for(const auto& [node, show] : shown) {
    const auto item = std::ranges::find_if(figure.items(), [&](const daz::EditableFigure::Item& worn) {
      return worn.node == node || worn.label == node;
    });
    if(item == figure.items().end())
      continue;
    std::erase(hidden, item->key);
    if(!show)
      hidden.push_back(item->key);
    if(matched)
      ++*matched;
  }
  return hidden;
}

}  // namespace detail

void Session::putOn(uint32_t id, const std::string& file, std::string colour, std::vector<std::string> iray) {
  const std::string name = nameOf(file);
  const doc::Prop*  prop = m_doc.scene->find(id);
  if(!prop || !prop->figure) {
    m_errors.push_back(std::format("{} goes on a DAZ figure: there is none to put it on; select one first", name));
    return;
  }
  // worn already: a colour goes on it; else a second click takes it off, as it did in the old app
  if(std::vector<std::string> worn = itemsFrom(id, file); !worn.empty() && !colour.empty()) {
    setItemColor(id, std::move(worn), std::move(colour));
    return;
  } else if(!worn.empty()) {
    m_notices.push_back({.about = Notice::About::Wardrobe, .text = std::format("Taking {} off {}", name, prop->name)});
    takeOffItems(id, std::move(worn));
    return;
  }
  const std::string label = colour.empty() ? std::format("Put {} on {}", name, prop->name) :
                                             std::format("Put {} on {} in {}", name, prop->name, nameOf(colour));
  m_dressings.push_back(std::make_shared<Dressing>(Dressing{.kind   = Dressing::Kind::PutOn,
                                                            .prop   = id,
                                                            .files  = {file},
                                                            .colour = std::move(colour),
                                                            .iray   = std::move(iray),
                                                            .label  = label,
                                                            .asked  = m_history.mark()}));
  ++m_importsUnderWay;
  m_info.loadingName = name;
  updateLoading();
  startDressing();
  documentChanged();
}

void Session::takeOffItems(uint32_t id, std::vector<std::string> keys) {
  const doc::Prop* prop = m_doc.scene->find(id);
  if(!prop || !prop->figure)
    return;
  std::erase_if(keys, [&](const std::string& key) { return !prop->figure->itemOf(key); });
  if(keys.empty())
    return;
  m_dressings.push_back(std::make_shared<Dressing>(Dressing{.kind = Dressing::Kind::TakeOff,
                                                            .prop = id,
                                                            .keys = keys,
                                                            .label = std::format("Take off {}", itemsNamed(*prop->figure, keys)),
                                                            .asked = m_history.mark()}));
  ++m_importsUnderWay;
  updateLoading();
  startDressing();
  documentChanged();
}

void Session::setItemsShown(uint32_t id, const std::vector<std::string>& keys, bool shown) {
  const doc::Prop* prop = m_doc.scene->find(id);
  if(!prop || !prop->figure)
    return;
  doc::Prop changed = *prop;
  for(const std::string& key : keys) {
    if(!prop->figure->itemOf(key))
      continue;
    if(shown)
      std::erase(changed.hiddenItems, key);
    else if(!std::ranges::contains(changed.hiddenItems, key))
      changed.hiddenItems.push_back(key);
  }
  if(changed.hiddenItems == prop->hiddenItems)
    return;
  edit(doc::withProp(*m_doc.scene, changed), std::format("{} {}", shown ? "Show" : "Hide", itemsNamed(*prop->figure, keys)));
}

void Session::setItemColor(uint32_t id, std::vector<std::string> keys, std::string file) {
  const doc::Prop* prop = m_doc.scene->find(id);
  if(!prop || !prop->figure)
    return;
  std::erase_if(keys, [&](const std::string& key) { return !prop->figure->itemOf(key); });
  if(keys.empty())
    return;
  const std::string label =
      std::format("Colour {}: {}", itemsNamed(*prop->figure, keys), file.empty() ? "as worn" : nameOf(file));
  changeMaterials(
      id,
      [keys, file](scene::MaterialChoices& choices, std::vector<scene::MaterialEdits>&) {
        for(const std::string& key : keys) {
          const auto at = std::ranges::find(choices.colors, key, &std::pair<std::string, std::string>::first);
          if(at != choices.colors.end())
            at->second = file;
          else
            choices.colors.emplace_back(key, file);
        }
      },
      label);
}

std::vector<std::string> Session::itemsFrom(uint32_t id, const std::string& file) const {
  std::vector<std::string> keys;
  const doc::Prop*         prop = m_doc.scene->find(id);
  if(prop && prop->figure)
    for(const daz::EditableFigure::Item& item : prop->figure->items())
      if(!item.asset.empty() && pathKey(item.asset) == pathKey(file))
        keys.push_back(item.key);
  return keys;
}

bool Session::colourPicked(uint32_t id, const std::string& key, const std::string& colour) const {
  const auto found = m_pickedColours.find({id, key});
  return found != m_pickedColours.end() && found->second == colour;
}

bool Session::dressing(uint32_t id) const {
  return std::ranges::any_of(m_dressings, [id](const auto& dressing) { return dressing->prop == id; });
}

std::function<std::vector<uint8_t>(std::span<const std::string>)> Session::presetsOnItems(uint32_t id,
                                                                                          std::vector<std::string> keys) const {
  const doc::Prop* prop   = m_doc.scene->find(id);
  auto             source = prop && prop->model ? materialSource(*prop) : nullptr;
  if(!source || !m_daz)
    return {};
  // what it reads is held by the function, so the figure may go meanwhile
  return [store = m_daz, source = std::move(source), keys = std::move(keys)](std::span<const std::string> files) {
    return daz::presetsOnItems(*store, *source, keys, files);
  };
}

void Session::startDressing() {
  while(!m_dressingUnderWay && !m_dressings.empty()) {
    const std::shared_ptr<Dressing> next   = m_dressings.front();
    const doc::Prop*                prop   = m_doc.scene->find(next->prop);
    auto                            source = prop && prop->model ? materialSource(*prop) : nullptr;
    if(!prop || !prop->figure || !prop->shaping || !source || !m_daz) {
      if(prop)
        m_errors.push_back(std::format("{}: what it wears can't be changed: it wasn't read from the content library", prop->name));
      m_dressings.pop_front();
      --m_importsUnderWay;
      updateLoading();
      continue;
    }
    m_dressingUnderWay = true;
    daz::Wearer wearer{.figure    = prop->figure,
                       .model     = prop->model,
                       .shape     = prop->shape,
                       .materials = source,
                       .values    = *prop->shaping,
                       .asset     = libraryPathOf(prop->source)};
    // what its scene file has it wear that it couldn't put on keeps its key and number
    for(const doc::Unworn& unworn : prop->unworn) {
      if(!unworn.key.empty())
        wearer.takenKeys.push_back(unworn.key);
      wearer.lastId = std::max(wearer.lastId, unworn.id);
    }
    scene::MaterialChoices choices = prop->materials ? prop->materials->choices : scene::MaterialChoices{};
    std::vector<scene::MaterialEdits> edits = prop->materials ? prop->materials->edits : std::vector<scene::MaterialEdits>{};
    edits.resize(prop->model->materials.size());
    // materials a restyle made (presets chosen, or taken off since the file was read with them): the
    // model's own were read with the file's choices, so they are made again with these
    const bool restyled = prop->materials && prop->materials->made;
    // stopped only once its document is left for another, as a restyle is
    m_restyler.post([this, next, wearer = std::move(wearer), choices = std::move(choices), edits = std::move(edits),
                     restyled, daz = m_daz, stop = m_restyleStop.get_token()]() mutable {
      std::shared_ptr<daz::Redressed>           made;
      std::shared_ptr<const scene::Model>       model;
      std::shared_ptr<const scene::MaterialSet> set;
      std::string                               error;
      try {
        auto redressed = next->kind == Dressing::Kind::PutOn ? daz::wearItems(*daz, wearer, next->files, {.stop = stop}) :
                                                               daz::takeOffItems(wearer, next->keys, *daz);
        if(!redressed)
          error = std::move(redressed.error());
        else {
          detail::moveMaterials(choices, edits, redressed->materialWas, scene::materialKeys(wearer.model->materials),
                                scene::materialKeys(redressed->model.materials), redressed->takenOff);
          // a 3Delight-era item in its installed Iray material, where one keeps its look (the old app's)
          if(next->kind == Dressing::Kind::PutOn && next->colour.empty() && !next->iray.empty())
            if(auto picked = daz::chooseIrayPreset(*daz, *redressed->materials, redressed->put, next->iray)) {
              next->colour = std::move(*picked);
              next->picked = true;
            }
          wornIn(choices, redressed->put, next->colour);
          // its presets chosen, maps swapped, or its materials made so before: made again, those put on
          // with them
          if(!choices.empty() || swapsMaps(edits) || restyled) {
            daz::Restyled styled = daz::restyle(*daz, *redressed->materials, choices, edits, stop);
            set                  = std::make_shared<const scene::MaterialSet>(std::move(styled.materials));
            redressed->notes.insert(redressed->notes.end(), styled.unheard.begin(), styled.unheard.end());
          }
          model                              = std::make_shared<const scene::Model>(std::move(redressed->model));
          made                               = std::make_shared<daz::Redressed>(std::move(*redressed));
          const daz::Redressed::Steps& steps = made->steps;
          if(next->kind == Dressing::Kind::PutOn)
            LOGI(
                "Session: %s in %.0f ms: read in %.0f ms, subdivided, its hair drawn and its images decoded in %.0f ms, merged "
                "in %.0f ms, fitted in %.0f ms\n",
                next->label.c_str(), made->ms, steps.read, steps.drawn, steps.merged, steps.fitted);
          else
            LOGI("Session: %s in %.0f ms\n", next->label.c_str(), made->ms);
          for(const std::string& note : made->notes)
            LOGW("Session: %s: %s\n", next->label.c_str(), note.c_str());
        }
      } catch(const core::Cancelled&) {
        made.reset();  // its document was left
      } catch(const std::bad_alloc&) {
        error = "there isn't the memory for it";
      } catch(const std::exception& e) {
        error = e.what();
      }
      m_toUi([this, next, figure = wearer.figure, made, model, set, choices = std::move(choices), edits = std::move(edits), error] {
        m_dressingUnderWay = false;
        m_dressings.pop_front();
        --m_importsUnderWay;
        if(!error.empty()) {
          LOGW("Session: %s: %s\n", next->label.c_str(), error.c_str());
          m_errors.push_back(std::format("{}: {}", next->label, error));
        }
        // made for the figure the prop has, it is its; made for one it had before (another wear landed,
        // an undo), made again for the one it has
        const doc::Prop* prop = m_doc.scene->find(next->prop);
        if(made && prop && prop->figure && prop->figure != figure)
          m_dressings.push_front(next), ++m_importsUnderWay;
        else if(made && prop && prop->model) {
          // a version's prop with it on: its materials moved as they were made, its own dials, colours
          // and hiding of what it took off gone
          const auto with = [&](const doc::Prop& was) -> std::optional<doc::Prop> {
            if(was.figure != figure || !was.model)
              return std::nullopt;
            scene::MaterialChoices wasChoices = was.materials ? was.materials->choices : scene::MaterialChoices{};
            std::vector<scene::MaterialEdits> wasEdits =
                was.materials ? was.materials->edits : std::vector<scene::MaterialEdits>{};
            wasEdits.resize(was.model->materials.size());
            detail::moveMaterials(wasChoices, wasEdits, made->materialWas, scene::materialKeys(was.model->materials),
                                  scene::materialKeys(model->materials), made->takenOff);
            wornIn(wasChoices, made->put, next->colour);
            if(!(wasChoices == choices) || (set ? mapsOf(wasEdits) != mapsOf(edits) : swapsMaps(wasEdits)))
              return std::nullopt;  // its presets or maps changed since: its materials aren't these
            doc::Prop on = was;
            on.figure    = made->figure;
            on.model     = model;
            if(made->pose)
              on.pose = *made->pose;
            on.shape = made->shape;
            on.materials = doc::madeMaterials(*model, std::move(wasChoices), set, std::move(wasEdits),
                                              was.materials ? was.materials->kept : decltype(doc::PropMaterials::kept){});
            for(const std::string& key : made->takenOff)
              std::erase(on.hiddenItems, key);
            // its own dials go with it, and the pose of the bones only it was skinned to (a skirt's); a
            // heel's feet are set as it goes on, and put back as it comes off
            if(on.shaping) {
              auto values = std::make_shared<daz::ShapeValues>(*on.shaping);
              daz::putFeet(*values, made->feet);
              for(const std::string& key : made->takenOff)
                std::erase_if(values->dials,
                              [&](const auto& dial) { return dial.first.ends_with(std::format("@{}", key)); });
              std::erase_if(values->pose, [&](const daz::PoseValue& value) {
                return std::ranges::contains(made->bonesGone, value.bone);
              });
              if(!(*values == *on.shaping))
                on.shaping = std::move(values);
            }
            return on;
          };
          if(const std::optional<doc::Prop> on = with(*prop)) {
            keepMaterialSource(next->prop, model, made->figure, made->materials);
            if(next->picked)
              for(const std::string& key : made->put)
                m_pickedColours[{next->prop, key}] = next->colour;
            const std::string said = made->takenOff.empty() || next->kind == Dressing::Kind::TakeOff ?
                                         next->label :
                                         std::format("{}, in place of {}", next->label,
                                                     made->takenOff.size() == 1 ? "what it wore of it" : "the same garment");
            m_notices.push_back(
                {.about = Notice::About::Wardrobe,
                 .text = next->picked ? std::format("{}, in its Iray material {}", said, nameOf(next->colour)) : said});
            editLanded(doc::withProp(*m_doc.scene, *on), next->label, next->asked,
                       [&](const std::shared_ptr<const doc::Scene>& version) -> std::shared_ptr<const doc::Scene> {
                         const doc::Prop* was = version->find(next->prop);
                         const auto       put = was ? with(*was) : std::nullopt;
                         return put ? doc::withProp(*version, *put) : nullptr;
                       });
          } else
            m_dressings.push_front(next), ++m_importsUnderWay;  // its materials changed meanwhile: made again
        }
        updateLoading();
        startDressing();
        documentChanged();
      });
    });
  }
}

}  // namespace fv::session
