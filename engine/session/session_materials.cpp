// The session's Material tab: a prop's material edits and a DAZ figure's presets chosen, each a new
// version of the document; a figure's materials made again on the restyler, without reading it again
#include "engine/session/session.hpp"
#include "engine/session/session_materials.hpp"

#include "engine/core/cancel.hpp"
#include "engine/daz/restyle.hpp"
#include "engine/daz/surfaces.hpp"

#include <nvutils/logger.hpp>

#include <algorithm>
#include <filesystem>
#include <format>
#include <map>
#include <new>

namespace fv::session {

namespace {
namespace edit = scene::edit;
using Slot     = Session::PresetSlot;

// The colours a skin chosen takes off its skin, as a tone kept would make every skin the same; and those
// a makeup chosen takes off (the old app's clearColours)
constexpr std::string_view kSkinColours[]   = {edit::kColor,           edit::kTone,
                                               edit::kToneStrength,    edit::kRecolor,
                                               edit::kRecolorStrength, edit::kMakeupColor,
                                               edit::kMakeupWeight};
constexpr std::string_view kMakeupColours[] = {edit::kMakeupColor, edit::kMakeupWeight};
// What a whole shader keeps of a surface's edits: how its maps are placed, and the fabric over them
constexpr std::string_view kMapPlacement[] = {edit::kUvScaleU,    edit::kUvScaleV,      edit::kUvOffsetU,
                                              edit::kUvOffsetV,   edit::kUvRotation,    edit::kFabric,
                                              edit::kFabricScale, edit::kFabricStrength};
// past this share of a figure's skin or eyes a preset is them, as the old app took it (presetChangedEyes)
constexpr float kMostOf = 0.5f;
// how many of what a restyle couldn't make the user is told, the rest counted: a message, not the log
constexpr size_t kNotesTold = 3;

// The edits' swapped maps alone: what a restyle makes the materials of
std::vector<scene::MaterialEdits> mapsOf(const std::vector<scene::MaterialEdits>& edits) {
  std::vector<scene::MaterialEdits> out;
  for(const scene::MaterialEdits& e : edits)
    out.push_back(e.only(scene::remadeEditKeys()));
  return out;
}

void takeOff(scene::MaterialEdits& edits, std::span<const std::string_view> keys) {
  for(const std::string_view key : keys)
    edits.set(key, std::nullopt);
}

// A preset's name, for a step and a note: its file's, without its folders or extension
std::string nameOf(const std::string& file) {
  const std::filesystem::path path(std::u8string(file.begin(), file.end()));
  const std::u8string         stem = path.stem().u8string();
  return std::string(stem.begin(), stem.end());
}

// The materials of `facts` a choice of eyes, or of skin, reaches
std::vector<uint32_t> eyeMaterials(const doc::Prop& prop) {
  std::vector<uint32_t>                      out;
  const std::span<const scene::SurfaceFacts> facts = doc::surfacesOf(prop);
  for(size_t m = 0; m < facts.size() && m < prop.model->materials.size(); ++m)
    if(facts[m].body && daz::isEyeSurface(facts[m], prop.model->materials[m].name))
      out.push_back(uint32_t(m));
  return out;
}
std::vector<uint32_t> skinMaterials(const doc::Prop& prop) {
  std::vector<uint32_t>                      out;
  const std::span<const scene::SurfaceFacts> facts = doc::surfacesOf(prop);
  for(size_t m = 0; m < facts.size() && m < prop.model->materials.size(); ++m)
    if(facts[m].body && !daz::isEyeSurface(facts[m], prop.model->materials[m].name))
      out.push_back(uint32_t(m));
  return out;
}

// What a choice of `file` for a part does to the presets (the old app's choiceReplaced): it isn't one of
// them any more, and those laid over the part chosen before (`under`, which reach it) go under the new
// choice, so they go with what they were laid over
void underChoice(scene::MaterialChoices& choices, const std::string& file, std::span<const std::string> under) {
  std::erase(choices.presets, file);
  std::erase(choices.presetsOver, file);
  for(const std::string& preset : under)
    if(std::ranges::contains(choices.presetsOver, preset)) {
      std::erase(choices.presetsOver, preset);
      choices.presets.push_back(preset);
    }
}

// Of the presets laid over the choices, those that land on the figure's eyes (or its skin)
std::vector<std::string> overPart(daz::AssetStore& store, const daz::MaterialSource& source, const scene::MaterialChoices& choices, bool eyes) {
  std::vector<std::string> out;
  for(const std::string& preset : choices.presetsOver)
    if(const auto reach = daz::presetReach(store, source, preset); reach && (eyes ? reach->eyes : reach->skin) > 0.0f)
      out.push_back(preset);
  return out;
}

// What a restyle couldn't make, as the user is told it: a few of its notes, the rest counted
std::string toldNotes(const std::string& label, std::span<const std::string> notes) {
  std::string out = label + ": ";
  for(size_t n = 0; n < notes.size() && n < kNotesTold; ++n)
    out += (n ? "; " : "") + notes[n];
  if(notes.size() > kNotesTold)
    out += std::format("; and {} more (the log has them)", notes.size() - kNotesTold);
  return out;
}
}  // namespace

namespace detail {

std::shared_ptr<const doc::PropMaterials> fileMaterials(const scene::Model&       model,
                                                        const io::SceneProp&      prop,
                                                        std::vector<std::string>& notes) {
  const bool                        daz = prop.kind == io::SceneProp::Kind::Daz;
  std::vector<scene::MaterialEdits> edits;
  // what the file edits that this model can't take: kept as it is and saved again, so a save doesn't
  // take it out of the file (a hidden or missing worn item's, a model exported again with other names)
  std::vector<std::pair<std::string, scene::MaterialEdits>> kept;
  if(!prop.materials.empty()) {
    const std::vector<std::string> keys = scene::materialKeys(model.materials);
    edits.resize(keys.size());
    for(const auto& [key, edited] : prop.materials) {
      const auto at = std::ranges::find(keys, key);
      if(at == keys.end()) {
        notes.push_back(std::format("its material {} isn't there to edit: its edits are kept as they are", key));
        kept.emplace_back(key, edited);
        continue;
      }
      scene::MaterialEdits& into = edits[size_t(at - keys.begin())];
      scene::MaterialEdits  refused;
      for(const auto& [name, value] : edited.values())
        if(const scene::EditKey* def = scene::findEditKey(name); def && def->figureOnly && !daz) {
          notes.push_back(std::format("its material {}'s {} is a DAZ surface's: kept, not drawn", key, name));
          refused.set(name, value);
        } else
          into.set(name, value);
      if(!refused.empty())
        kept.emplace_back(key, std::move(refused));
    }
  }
  return doc::madeMaterials(model, daz ? prop.choices : scene::MaterialChoices{}, nullptr, std::move(edits), std::move(kept));
}

void saveMaterials(const doc::Prop& prop, io::SceneProp& out) {
  if(prop.kind != doc::Prop::Kind::Daz && prop.kind != doc::Prop::Kind::Model)
    return;
  if(!prop.model) {
    out.keepMaterials = true;
    return;
  }
  if(!prop.materials)
    return;
  out.choices                         = prop.materials->choices;
  const std::vector<std::string> keys = scene::materialKeys(prop.model->materials);
  auto                           kept = prop.materials->kept;
  for(size_t m = 0; m < keys.size(); ++m) {
    scene::MaterialEdits edits = m < prop.materials->edits.size() ? prop.materials->edits[m] : scene::MaterialEdits{};
    // what the file had of it that this model can't take, with it
    if(const auto with = std::ranges::find(kept, keys[m], [](const auto& k) { return k.first; }); with != kept.end()) {
      for(const auto& [name, value] : with->second.values())
        if(!edits.has(name))
          edits.set(name, value);
      kept.erase(with);
    }
    if(!edits.empty())
      out.materials.emplace_back(keys[m], std::move(edits));
  }
  for(auto& [key, edits] : kept)
    out.materials.emplace_back(key, std::move(edits));
}

}  // namespace detail

void Session::keepMaterialSource(uint32_t                                          id,
                                 const std::shared_ptr<const scene::Model>&        model,
                                 const std::shared_ptr<const daz::EditableFigure>& figure,
                                 std::shared_ptr<daz::MaterialSource>              source) {
  // what no version reads any more: neither the model it was read as nor, a figure's, what reshapes it
  for(auto& [prop, sources] : m_materialSources)
    std::erase_if(sources, [](const Source& kept) { return kept.model.expired() && kept.figure.expired(); });
  std::erase_if(m_materialSources, [](const auto& kept) { return kept.second.empty(); });
  m_materialSources[id].push_back({.model = model, .figure = figure, .source = std::move(source)});
}

void Session::pruneMaterialSources() {
  // a new document: no version left can bring back a prop of the one before (its ids aren't used again)
  std::erase_if(m_materialSources, [this](const auto& kept) { return !m_doc.scene->find(kept.first); });
}

std::shared_ptr<daz::MaterialSource> Session::materialSource(const doc::Prop& prop) const {
  const auto found = m_materialSources.find(prop.id);
  if(found == m_materialSources.end() || !prop.model)
    return nullptr;
  // the model it was read as, or one its figure reshaped since: the same materials on other geometry
  for(const Source& kept : found->second)
    if(kept.model.lock() == prop.model || (prop.figure && kept.figure.lock() == prop.figure))
      return kept.source;
  return nullptr;
}

bool Session::restyling(uint32_t id) const {
  return std::ranges::any_of(m_restyles, [id](const Restyle& restyle) { return restyle.prop == id; });
}

std::string Session::setMaterialValues(uint32_t id, std::vector<uint32_t> materials, std::vector<MaterialValue> values, std::string label) {
  std::vector<std::vector<MaterialValue>> each(materials.size(), values);
  return setMaterialValuesEach(id, std::move(materials), std::move(each), std::move(label));
}

std::string Session::setMaterialValuesEach(uint32_t                                id,
                                           std::vector<uint32_t>                   materials,
                                           std::vector<std::vector<MaterialValue>> values,
                                           std::string                             label) {
  const doc::Prop* prop = m_doc.scene->find(id);
  if(!prop || !prop->model)
    return "it has no materials to change";
  // the materials it has, each with its values
  std::vector<std::pair<uint32_t, std::vector<MaterialValue>>> sets;
  for(size_t i = 0; i < materials.size() && i < values.size(); ++i)
    if(materials[i] < prop->model->materials.size() && !values[i].empty())
      sets.emplace_back(materials[i], std::move(values[i]));
  if(sets.empty())
    return {};
  // each value checked before any is set: all of them go on, or none
  for(const auto& [m, list] : sets)
    for(const auto& [key, value] : list) {
      const scene::EditKey* def = scene::findEditKey(key);
      if(def && def->figureOnly && prop->kind != doc::Prop::Kind::Daz)
        return std::format("{} is a DAZ surface's: a glTF's material doesn't take it", key);
      if(std::string error = scene::MaterialEdits().set(key, value); !error.empty())
        return error;
    }
  // the step's kind, which a drag's next values merge by: the keys, then the materials
  std::string kind = std::format("material {}:", id);
  for(const auto& [key, value] : sets.front().second)
    kind += std::format(" {}", key);
  for(const auto& [m, list] : sets)
    kind += std::format(" {}", m);
  changeMaterials(
      id,
      [sets](scene::MaterialChoices&, std::vector<scene::MaterialEdits>& edits) {
        for(const auto& [m, list] : sets)
          for(const auto& [key, value] : list)
            edits[m].set(key, value);
      },
      std::move(label), std::move(kind));
  return {};
}

void Session::resetMaterials(uint32_t id, std::vector<uint32_t> materials) {
  const doc::Prop* prop = m_doc.scene->find(id);
  if(!prop)
    return;
  changeMaterials(
      id,
      [materials](scene::MaterialChoices&, std::vector<scene::MaterialEdits>& edits) {
        for(size_t m = 0; m < edits.size(); ++m)
          if(materials.empty() || std::ranges::contains(materials, uint32_t(m)))
            edits[m] = {};
      },
      materials.size() == 1 && prop->model && materials[0] < prop->model->materials.size() ?
          std::format("Reset {}", prop->model->materials[materials[0]].name) :
          std::format("Reset the materials of {}", prop->name));
}

void Session::applyMaterialPreset(uint32_t id, std::string file, PresetSlot slot, std::vector<uint32_t> materials) {
  const doc::Prop* prop = m_doc.scene->find(id);
  if(!prop || !prop->model)
    return;
  if(prop->kind != doc::Prop::Kind::Daz || !materialSource(*prop)) {
    m_errors.push_back(std::format("{} is a DAZ material preset: {} isn't a DAZ figure read from the content library",
                                   nameOf(file), prop->name));
    return;
  }
  const std::string              name = file.empty() ? std::string() : nameOf(file);
  const std::string              who  = prop->name;
  const std::vector<std::string> keys = scene::materialKeys(prop->model->materials);
  const std::vector<uint32_t>    eyes = eyeMaterials(*prop), skin = skinMaterials(*prop);
  if((slot == Slot::Eyes && eyes.empty())
     || ((slot == Slot::Skin || slot == Slot::Makeup || slot == Slot::Tattoo) && skin.empty())) {
    m_errors.push_back(std::format("{} has no {} to change", who, slot == Slot::Eyes ? "eyes" : "skin"));
    return;
  }

  // what each part's choice does to the choices and the edits: `under` the presets laid over the part
  // chosen before, which go under the new choice (underChoice)
  const auto eyesChange = [eyes](const std::string& rel, std::vector<std::string> under) -> MaterialChange {
    return [rel, eyes, under = std::move(under)](scene::MaterialChoices& choices, std::vector<scene::MaterialEdits>& edits) {
      choices.eyes = rel;
      underChoice(choices, rel, under);
      for(const uint32_t m : eyes)
        edits[m] = {};  // an iris colour kept would make every pair look the same
    };
  };
  const auto skinChange = [skin](const std::string& rel, std::vector<std::string> under) -> MaterialChange {
    return [rel, skin, under = std::move(under)](scene::MaterialChoices& choices, std::vector<scene::MaterialEdits>& edits) {
      choices.skin = rel;
      choices.makeup.reset();  // back to the skin's own
      underChoice(choices, rel, under);
      for(const uint32_t m : skin)
        takeOff(edits[m], kSkinColours);
    };
  };
  const auto makeupChange = [skin](const std::string& rel) -> MaterialChange {
    return [rel, skin](scene::MaterialChoices& choices, std::vector<scene::MaterialEdits>& edits) {
      choices.makeup = rel;
      std::erase(choices.presets, rel);
      for(const uint32_t m : skin)
        takeOff(edits[m], kMakeupColours);
    };
  };
  const auto tattooChange = [](const std::string& rel) -> MaterialChange {
    return [rel](scene::MaterialChoices& choices, std::vector<scene::MaterialEdits>&) {
      std::erase_if(choices.tattoos, [&](const scene::MaterialChoices::Tattoo& t) { return t.rel == rel; });
      choices.tattoos.push_back({.rel = rel});
      std::erase(choices.presets, rel);
    };
  };
  // a shader on the surfaces given: a whole one in place of what they had, their edits off but for how
  // their maps are placed; an option over the whole one they have
  const auto shaderChange = [file, materials, keys](bool whole) -> MaterialChange {
    return [file, materials, keys, whole](scene::MaterialChoices& choices, std::vector<scene::MaterialEdits>& edits) {
      for(const uint32_t m : materials) {
        if(m >= keys.size())
          continue;
        auto at = std::ranges::find(choices.shaders, keys[m], [](const auto& s) { return s.first; });
        if(file.empty()) {
          if(at != choices.shaders.end())
            choices.shaders.erase(at);
          edits[m] = edits[m].only(kMapPlacement);
          continue;
        }
        if(at == choices.shaders.end())
          at = choices.shaders.insert(choices.shaders.end(), {keys[m], {}});
        if(whole || (at->second.rel.empty() && at->second.options.empty())) {
          at->second = {.rel = file};
          edits[m]   = edits[m].only(kMapPlacement);
        } else if(!std::ranges::contains(at->second.options, file))
          at->second.options.push_back(file);
      }
    };
  };
  // where a preset that isn't for a part goes: on her eyes alone, her eyes; of most of her own skin and
  // of nothing she wears, her skin (and her eyes, of most of them); else one of her presets
  const auto autoChange = [file, name, eyesChange, skinChange](daz::AssetStore& store, const daz::MaterialSource& source,
                                                               const daz::PresetReach& reach, const scene::MaterialChoices& now,
                                                               std::string& label) -> MaterialChange {
    if(reach.onlyEyes) {  // eyes swap cleanly, as the Material tab's chooser swaps them
      label = std::format("Eyes {}", name);
      return eyesChange(file, overPart(store, source, now, true));
    }
    if(reach.onlyBody && reach.skin > kMostOf) {
      MaterialChange skinned = skinChange(file, overPart(store, source, now, false));
      if(!(reach.eyes > kMostOf)) {
        label = std::format("Skin {}", name);
        return skinned;
      }
      label               = std::format("Skin and eyes {}", name);
      MaterialChange eyed = eyesChange(file, overPart(store, source, now, true));
      return [skinned, eyed](scene::MaterialChoices& choices, std::vector<scene::MaterialEdits>& edits) {
        skinned(choices, edits);
        eyed(choices, edits);
      };
    }
    return [file, reach](scene::MaterialChoices& choices, std::vector<scene::MaterialEdits>&) {
      std::erase(choices.presets, file);
      std::erase(choices.presetsOver, file);
      // of most of the skin or the eyes, it is them now (the Material tab names it from what set them);
      // of less (a lip colour), it lies over what was chosen, which stays chosen
      if(reach.skin > kMostOf)
        choices.skin.reset();
      if(reach.eyes > kMostOf)
        choices.eyes.reset();
      if((reach.skin > 0.0f && choices.skin) || (reach.eyes > 0.0f && choices.eyes))
        choices.presetsOver.push_back(file);
      else
        choices.presets.push_back(file);
    };
  };
  // the preset read on the restyler and where it lands checked first: of a part, on that part
  const auto readReach = [file, name, who](daz::AssetStore& store, const daz::MaterialSource& source, std::string& error) {
    auto reach = daz::presetReach(store, source, file);
    if(!reach)
      error = reach.error();
    else if(!reach->lands)
      error = std::format("{}: none of its surfaces are {}'s", name, who);
    return reach && reach->lands ? std::optional(*reach) : std::nullopt;
  };
  const auto notOn = [name, who](std::string_view part) {
    return std::format("None of {}'s surfaces are {}'s {}", name, who, part);
  };

  Restyle restyle{.prop = id, .asked = m_history.mark()};
  switch(slot) {
    case Slot::Eyes:
      restyle.label   = file.empty() ? std::format("{}'s own eyes", who) : std::format("Eyes {}", name);
      restyle.resolve = [file, eyesChange, readReach, notOn](daz::AssetStore& store, const daz::MaterialSource& source,
                                                             const scene::MaterialChoices& now, std::string& error,
                                                             std::string&) -> MaterialChange {
        if(!file.empty()) {
          const auto reach = readReach(store, source, error);
          if(!reach)
            return {};
          if(!(reach->eyes > 0.0f)) {
            error = notOn("eyes");
            return {};
          }
        }
        return eyesChange(file, overPart(store, source, now, true));
      };
      break;
    case Slot::Skin:
      restyle.label   = file.empty() ? std::format("{}'s own skin", who) : std::format("Skin {}", name);
      restyle.resolve = [file, skinChange, readReach, notOn](daz::AssetStore& store, const daz::MaterialSource& source,
                                                             const scene::MaterialChoices& now, std::string& error,
                                                             std::string&) -> MaterialChange {
        if(!file.empty()) {
          const auto reach = readReach(store, source, error);
          if(!reach)
            return {};
          if(!(reach->skin > 0.0f)) {
            error = notOn("skin");
            return {};
          }
        }
        return skinChange(file, overPart(store, source, now, false));
      };
      break;
    case Slot::Makeup:
    case Slot::Tattoo:
      if(slot == Slot::Tattoo && file.empty())
        return;
      restyle.label = slot == Slot::Tattoo ? std::format("Tattoo {}", name) :
                      file.empty()         ? std::format("{}'s own makeup", who) :
                                             std::format("Makeup {}", name);
      if(file.empty()) {
        restyle.change = makeupChange(file);
        break;
      }
      restyle.resolve = [file, slot, makeupChange, tattooChange, readReach,
                         notOn](daz::AssetStore& store, const daz::MaterialSource& source,
                                const scene::MaterialChoices&, std::string& error, std::string&) -> MaterialChange {
        const auto reach = readReach(store, source, error);
        if(!reach)
          return {};
        if(!(reach->skin > 0.0f)) {
          error = notOn("skin");
          return {};
        }
        return slot == Slot::Tattoo ? tattooChange(file) : makeupChange(file);
      };
      break;
    case Slot::Layered:
      restyle.label = std::format("Preset {}", name);
      restyle.resolve = [file, name, tattooChange, autoChange,
                         readReach](daz::AssetStore& store, const daz::MaterialSource& source,
                                    const scene::MaterialChoices& now, std::string& error, std::string& label) -> MaterialChange {
        const auto reach = readReach(store, source, error);
        if(!reach)
          return {};
        // a layered image on the skin is a tattoo: its own on the list, to hide or take off
        if(reach->skin > 0.0f) {
          label = std::format("Tattoo {}", name);
          return tattooChange(file);
        }
        return autoChange(store, source, *reach, now, label);
      };
      break;
    case Slot::Shader:
      if(materials.empty()) {
        m_errors.push_back(std::format("Pick a surface of {} for {} to go on", who, name));
        return;
      }
      restyle.label = file.empty() ? std::string("Shader as it came") : std::format("Shader {}", name);
      if(file.empty())
        restyle.change = shaderChange(true);
      else
        restyle.resolve = [file, name, shaderChange](daz::AssetStore& store, const daz::MaterialSource& source,
                                                     const scene::MaterialChoices&, std::string& error, std::string&) -> MaterialChange {
          const auto reach = daz::presetReach(store, source, file);
          if(!reach) {
            error = reach.error();
            return {};
          }
          // what this renderer can't show is refused, as the old app refused it
          switch(reach->shader) {
            case daz::ShaderPreset::None:
              error = std::format("{} isn't a shader preset: it names the surfaces it goes on", name);
              return {};
            case daz::ShaderPreset::NoValues:
              error = std::format("{} only switches the shader: it sets no values to show", name);
              return {};
            case daz::ShaderPreset::OtherShader:
              error = std::format("{} is a shader of its own, and this renderer draws Iray Uber, PBRSkin and hair surfaces", name);
              return {};
            case daz::ShaderPreset::Whole:
            case daz::ShaderPreset::Option:
              break;
          }
          return shaderChange(reach->shader == daz::ShaderPreset::Whole);
        };
      break;
    case Slot::Auto:
      restyle.label   = std::format("Preset {}", name);
      restyle.resolve = [autoChange, readReach](daz::AssetStore& store, const daz::MaterialSource& source,
                                                const scene::MaterialChoices& now, std::string& error,
                                                std::string& label) -> MaterialChange {
        const auto reach = readReach(store, source, error);
        return reach ? autoChange(store, source, *reach, now, label) : MaterialChange{};
      };
      break;
  }
  m_restyles.push_back(std::move(restyle));
  startRestyle();
  documentChanged();
}

void Session::setTattoo(uint32_t id, const std::string& file, bool on, bool remove) {
  changeMaterials(
      id,
      [file, on, remove](scene::MaterialChoices& choices, std::vector<scene::MaterialEdits>&) {
        if(remove)
          std::erase_if(choices.tattoos,
                        [&](const scene::MaterialChoices::Tattoo& t) { return t.rel == file || file.empty(); });
        else
          for(scene::MaterialChoices::Tattoo& tattoo : choices.tattoos)
            if(tattoo.rel == file)
              tattoo.on = on;
      },
      remove ? (file.empty() ? std::string("Remove the tattoos") : std::format("Remove tattoo {}", nameOf(file))) :
               std::format("{} tattoo {}", on ? "Show" : "Hide", nameOf(file)));
}

void Session::removeMaterialPreset(uint32_t id, const std::string& file) {
  changeMaterials(
      id,
      [file](scene::MaterialChoices& choices, std::vector<scene::MaterialEdits>&) {
        std::erase(choices.presets, file);
        std::erase(choices.presetsOver, file);
      },
      std::format("Remove preset {}", nameOf(file)));
}

void Session::changeMaterials(uint32_t id, MaterialChange change, std::string label, std::string kind) {
  const doc::Prop* prop = m_doc.scene->find(id);
  if(!prop || !prop->model)
    return;
  scene::MaterialChoices choices = prop->materials ? prop->materials->choices : scene::MaterialChoices{};
  std::vector<scene::MaterialEdits> edits = prop->materials ? prop->materials->edits : std::vector<scene::MaterialEdits>{};
  edits.resize(prop->model->materials.size());
  scene::MaterialChoices            nextChoices = choices;
  std::vector<scene::MaterialEdits> nextEdits   = edits;
  change(nextChoices, nextEdits);
  if(nextChoices == choices && nextEdits == edits)
    return;
  // new presets, or maps swapped: a DAZ figure's materials are made again
  if(prop->kind == doc::Prop::Kind::Daz && (nextChoices != choices || mapsOf(nextEdits) != mapsOf(edits))) {
    // a drag's value waiting behind another restyle goes in place of the one of its kind before it,
    // which no one will see (each sets its values whole)
    const bool waiting = m_restyles.size() > (m_restyleUnderWay ? 1u : 0u);
    if(!kind.empty() && waiting && m_restyles.back().prop == id && m_restyles.back().kind == kind) {
      m_restyles.back().change = std::move(change);
      m_restyles.back().label  = std::move(label);
      return;
    }
    m_restyles.push_back(
        {.prop = id, .change = std::move(change), .label = std::move(label), .asked = m_history.mark(), .kind = std::move(kind)});
    startRestyle();
    documentChanged();
    return;
  }
  takeMaterials(id, std::move(nextChoices), prop->materials ? prop->materials->made : nullptr, std::move(nextEdits),
                std::move(label), std::move(kind));
}

void Session::takeMaterials(uint32_t                                  id,
                            scene::MaterialChoices                    choices,
                            std::shared_ptr<const scene::MaterialSet> made,
                            std::vector<scene::MaterialEdits>         edits,
                            std::string                               label,
                            std::string                               kind) {
  const doc::Prop* prop = m_doc.scene->find(id);
  if(!prop || !prop->model)
    return;
  doc::Prop changed = *prop;
  changed.materials = doc::madeMaterials(*prop->model, std::move(choices), std::move(made), std::move(edits),
                                         prop->materials ? prop->materials->kept : decltype(doc::PropMaterials::kept){});
  edit(doc::withProp(*m_doc.scene, changed), std::move(label), std::move(kind));
}

void Session::startRestyle() {
  while(!m_restyleUnderWay && !m_restyles.empty()) {
    Restyle          next   = m_restyles.front();  // a copy: its label may be told better
    const doc::Prop* prop   = m_doc.scene->find(next.prop);
    auto             source = prop && prop->model ? materialSource(*prop) : nullptr;
    if(!source || !m_daz) {
      if(prop)
        m_errors.push_back(std::format("{}'s materials can't be made again: it wasn't read from the content library", prop->name));
      m_restyles.pop_front();
      continue;
    }
    m_restyleUnderWay              = true;
    scene::MaterialChoices choices = prop->materials ? prop->materials->choices : scene::MaterialChoices{};
    std::vector<scene::MaterialEdits> edits = prop->materials ? prop->materials->edits : std::vector<scene::MaterialEdits>{};
    edits.resize(prop->model->materials.size());
    // stopped only once its document is left for another (takeOpened), not as an open starts: one
    // that fails, or only sets the stage, leaves the document and its restyle as they were
    m_restyler.post([this, next, source, daz = m_daz, model = prop->model, figure = prop->figure,
                     choices = std::move(choices), edits = std::move(edits), stop = m_restyleStop.get_token()]() mutable {
      std::string    error;
      std::string    label  = next.label;
      MaterialChange change = next.change;
      daz::Restyled  made;
      try {
        if(!change && next.resolve)
          change = next.resolve(*daz, *source, choices, error, label);
        if(change) {
          change(choices, edits);
          made = daz::restyle(*daz, *source, choices, edits, stop);
          LOGI("Session: %s: materials made again in %.0f ms, %zu images decoded\n", label.c_str(), made.ms, made.decoded);
          for(const std::string& note : made.notes)
            LOGW("Session: %s: %s\n", label.c_str(), note.c_str());
        }
      } catch(const core::Cancelled&) {
        change = {};  // its document was left
        made.unheard.clear();
      } catch(const std::bad_alloc&) {
        error = std::format("{}: there isn't the memory for it", label);
      } catch(const std::exception& e) {
        error = std::format("{}: {}", label, e.what());
      }
      if(!error.empty())
        change = {};  // nothing made: the materials stay as they are
      next.label = std::move(label);
      auto set   = std::make_shared<const scene::MaterialSet>(std::move(made.materials));
      m_toUi([this, next, model, figure, change, choices = std::move(choices), maps = mapsOf(edits), set, error,
              notes = std::move(made.unheard)]() mutable {
        m_restyleUnderWay = false;
        m_restyles.pop_front();
        if(!error.empty()) {
          LOGW("Session: %s\n", error.c_str());
          m_errors.push_back(std::move(error));
        }
        // the model it was made for, or another its figure reshaped meanwhile (a dial or a bone set as it
        // was made): a reshape changes the geometry alone, so the materials are the prop's all the same
        const auto madeFor = [&](const doc::Prop& on) {
          return on.model && (on.model == model || (figure && on.figure == figure));
        };
        // made from the presets and maps `on` has, its materials with the change; none otherwise
        const auto landedOn = [&](const doc::Prop& on) -> std::shared_ptr<const doc::PropMaterials> {
          scene::MaterialChoices onChoices = on.materials ? on.materials->choices : scene::MaterialChoices{};
          std::vector<scene::MaterialEdits> onEdits = on.materials ? on.materials->edits : std::vector<scene::MaterialEdits>{};
          onEdits.resize(on.model->materials.size());
          change(onChoices, onEdits);
          if(!(onChoices == choices) || mapsOf(onEdits) != maps)
            return nullptr;
          return doc::madeMaterials(*on.model, std::move(onChoices), set, std::move(onEdits),
                                    on.materials ? on.materials->kept : decltype(doc::PropMaterials::kept){});
        };
        const doc::Prop* prop = m_doc.scene->find(next.prop);
        if(change && prop && madeFor(*prop)) {
          // made from the presets and maps the prop has now, it is the prop's; else (an undo since) made
          // again from them
          if(std::shared_ptr<const doc::PropMaterials> materials = landedOn(*prop)) {
            // what it couldn't make that wasn't so before it (a map that can't be decoded, a preset for
            // none of the surfaces) is the user's to know, not the log's alone
            if(!notes.empty())
              m_errors.push_back(toldNotes(next.label, notes));
            doc::Prop changed = *prop;
            changed.materials = std::move(materials);
            // a drag's: one step with the drag's others before it
            if(!next.kind.empty())
              edit(doc::withProp(*m_doc.scene, changed), next.label, next.kind);
            else
              // a drag begun since it was asked for stays one step, this one beneath it: made on the
              // version before it too
              editLanded(doc::withProp(*m_doc.scene, changed), next.label, next.asked,
                         [&](const std::shared_ptr<const doc::Scene>& version) -> std::shared_ptr<const doc::Scene> {
                           const doc::Prop* was = version->find(next.prop);
                           std::shared_ptr<const doc::PropMaterials> made = was && madeFor(*was) ? landedOn(*was) : nullptr;
                           if(!made)
                             return nullptr;
                           doc::Prop with = *was;
                           with.materials = std::move(made);
                           return doc::withProp(*version, with);
                         });
          } else
            m_restyles.push_front({.prop = next.prop, .change = change, .label = next.label, .asked = next.asked, .kind = next.kind});
        } else if(change && prop && prop->model && figure && prop->figure && prop->figure != figure) {
          // made for a figure the prop no longer is (something was put on or taken off meanwhile, on the
          // same worker): made again for the one it is where its materials are still where they were (a
          // change names them by their place), else the user is told it wasn't made
          const std::vector<std::string> was = scene::materialKeys(model->materials);
          const std::vector<std::string> now = scene::materialKeys(prop->model->materials);
          if(now.size() >= was.size() && std::equal(was.begin(), was.end(), now.begin()))
            m_restyles.push_front({.prop = next.prop, .change = change, .label = next.label, .asked = next.asked, .kind = next.kind});
          else
            m_errors.push_back(std::format("{}: not made: what {} wears changed meanwhile; do it again", next.label, prop->name));
        }
        startRestyle();
        documentChanged();
      });
    });
  }
}

}  // namespace fv::session
