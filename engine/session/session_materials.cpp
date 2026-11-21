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
#include <new>

namespace fv::session {

namespace {
namespace edit = scene::edit;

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
constexpr std::string_view kMapKeys[] = {edit::kBaseMap, edit::kOpacityMap, edit::kNormalMap, edit::kBumpMap, edit::kRoughnessMap};
// past this share of a figure's skin or eyes a preset is them, as the old app took it (presetChangedEyes)
constexpr float kMostOf = 0.5f;

// The edits' swapped maps alone: what a restyle makes the materials of
std::vector<scene::MaterialEdits> mapsOf(const std::vector<scene::MaterialEdits>& edits) {
  std::vector<scene::MaterialEdits> out;
  for(const scene::MaterialEdits& e : edits)
    out.push_back(e.only(kMapKeys));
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
}  // namespace

namespace detail {

std::shared_ptr<const doc::PropMaterials> fileMaterials(const scene::Model&       model,
                                                        const io::SceneProp&      prop,
                                                        std::vector<std::string>& notes) {
  const bool                        daz = prop.kind == io::SceneProp::Kind::Daz;
  std::vector<scene::MaterialEdits> edits;
  if(!prop.materials.empty()) {
    const std::vector<std::string> keys = scene::materialKeys(model.materials);
    edits.resize(keys.size());
    for(const auto& [key, edited] : prop.materials) {
      const auto at = std::ranges::find(keys, key);
      if(at == keys.end()) {
        notes.push_back(std::format("its material {} isn't there to edit", key));
        continue;
      }
      scene::MaterialEdits& into = edits[size_t(at - keys.begin())];
      for(const auto& [name, value] : edited.values())
        if(const scene::EditKey* def = scene::findEditKey(name); def && def->figureOnly && !daz)
          notes.push_back(std::format("its material {}'s {} is a DAZ surface's: left off", key, name));
        else
          into.set(name, value);
    }
  }
  return doc::madeMaterials(model, daz ? prop.choices : scene::MaterialChoices{}, nullptr, std::move(edits));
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
  for(size_t m = 0; m < prop.materials->edits.size() && m < keys.size(); ++m)
    if(!prop.materials->edits[m].empty())
      out.materials.emplace_back(keys[m], prop.materials->edits[m]);
}

}  // namespace detail

void Session::keepMaterialSource(uint32_t id, const std::shared_ptr<const scene::Model>& model, std::shared_ptr<daz::MaterialSource> source) {
  std::erase_if(m_materialSources, [](const auto& kept) { return kept.second.model.expired(); });
  m_materialSources[id] = {.model = model, .source = std::move(source)};
}

std::shared_ptr<daz::MaterialSource> Session::materialSource(uint32_t id, const scene::Model* model) const {
  const auto found = m_materialSources.find(id);
  if(found == m_materialSources.end() || found->second.model.lock().get() != model)
    return nullptr;
  return found->second.source;
}

bool Session::restyling(uint32_t id) const {
  return std::ranges::any_of(m_restyles, [id](const Restyle& restyle) { return restyle.prop == id; });
}

std::string Session::setMaterialValues(uint32_t id, std::vector<uint32_t> materials, std::vector<MaterialValue> values, std::string label) {
  const doc::Prop* prop = m_doc.scene->find(id);
  if(!prop || !prop->model)
    return "it has no materials to change";
  std::erase_if(materials, [&](uint32_t m) { return m >= prop->model->materials.size(); });
  if(materials.empty() || values.empty())
    return {};
  // each value checked before any is set: all of them go on, or none
  std::string          kind = std::format("material {}:", id);
  scene::MaterialEdits checked;
  for(const auto& [key, value] : values) {
    const scene::EditKey* def = scene::findEditKey(key);
    if(def && def->figureOnly && prop->kind != doc::Prop::Kind::Daz)
      return std::format("{} is a DAZ surface's: a glTF's material doesn't take it", key);
    if(std::string error = checked.set(key, value); !error.empty())
      return error;
    kind += std::format(" {}", key);
  }
  for(const uint32_t m : materials)
    kind += std::format(" {}", m);
  changeMaterials(
      id,
      [materials, values](scene::MaterialChoices&, std::vector<scene::MaterialEdits>& edits) {
        for(const uint32_t m : materials)
          for(const auto& [key, value] : values)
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
  if(prop->kind != doc::Prop::Kind::Daz || !materialSource(id, prop->model.get())) {
    m_errors.push_back(std::format("{} is a DAZ material preset: {} isn't a DAZ figure read from the content library",
                                   nameOf(file), prop->name));
    return;
  }
  const std::string              name = file.empty() ? std::string() : nameOf(file);
  const std::string              who  = prop->name;
  const std::vector<std::string> keys = scene::materialKeys(prop->model->materials);
  const std::vector<uint32_t>    eyes = eyeMaterials(*prop), skin = skinMaterials(*prop);
  // what each slot does to the choices and to the colours edited
  const auto eyesChange = [file, eyes](scene::MaterialChoices& choices, std::vector<scene::MaterialEdits>& edits) {
    choices.eyes = file;
    for(const uint32_t m : eyes)
      edits[m] = {};
  };
  const auto skinChange = [file, skin](scene::MaterialChoices& choices, std::vector<scene::MaterialEdits>& edits) {
    choices.skin = file;
    choices.makeup.reset();  // back to the skin's own
    for(const uint32_t m : skin)
      takeOff(edits[m], kSkinColours);
  };
  const auto makeupChange = [file, skin](scene::MaterialChoices& choices, std::vector<scene::MaterialEdits>& edits) {
    choices.makeup = file;
    for(const uint32_t m : skin)
      takeOff(edits[m], kMakeupColours);
  };
  const auto tattooChange = [file](scene::MaterialChoices& choices, std::vector<scene::MaterialEdits>&) {
    std::erase_if(choices.tattoos, [&](const scene::MaterialChoices::Tattoo& t) { return t.rel == file; });
    choices.tattoos.push_back({.rel = file});
  };
  // a shader on the surfaces given: a whole one in place of what they had, their edits off but for how
  // their maps are placed; an option over the whole one they have
  const auto shaderChange = [file, materials, keys](bool whole) {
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

  Restyle restyle{.prop = id};
  switch(slot) {
    case PresetSlot::Eyes:
      restyle.label  = file.empty() ? std::format("{}'s own eyes", who) : std::format("Eyes {}", name);
      restyle.change = eyesChange;
      break;
    case PresetSlot::Skin:
      restyle.label  = file.empty() ? std::format("{}'s own skin", who) : std::format("Skin {}", name);
      restyle.change = skinChange;
      break;
    case PresetSlot::Makeup:
      restyle.label  = file.empty() ? std::format("{}'s own makeup", who) : std::format("Makeup {}", name);
      restyle.change = makeupChange;
      break;
    case PresetSlot::Tattoo:
      restyle.label  = std::format("Tattoo {}", name);
      restyle.change = tattooChange;
      break;
    case PresetSlot::Shader:
      if(materials.empty()) {
        m_errors.push_back(std::format("Pick a surface of {} for {} to go on", who, name));
        return;
      }
      restyle.label = file.empty() ? std::string("Shader as it came") : std::format("Shader {}", name);
      if(file.empty())
        restyle.change = shaderChange(true);
      else
        restyle.resolve = [this, file, name, shaderChange](const daz::MaterialSource& source, std::string& error,
                                                           std::string&) -> MaterialChange {
          const auto reach = daz::presetReach(*m_daz, source, file);
          if(!reach) {
            error = reach.error();
            return {};
          }
          return shaderChange(reach->whole);
        };
      break;
    case PresetSlot::Auto:
      restyle.label   = std::format("Preset {}", name);
      restyle.resolve = [this, file, name, who, eyesChange](const daz::MaterialSource& source, std::string& error,
                                                            std::string& label) -> MaterialChange {
        const auto reach = daz::presetReach(*m_daz, source, file);
        if(!reach) {
          error = reach.error();
          return {};
        }
        if(!reach->lands) {
          error = std::format("{}: none of its surfaces are {}'s", name, who);
          return {};
        }
        if(reach->onlyEyes) {  // eyes swap cleanly, as the Material tab's chooser swaps them
          label = std::format("Eyes {}", name);
          return eyesChange;
        }
        return [file, reach = *reach](scene::MaterialChoices& choices, std::vector<scene::MaterialEdits>&) {
          std::erase(choices.presets, file);
          std::erase(choices.presetsOver, file);
          // of most of the skin or the eyes, it is them now; of less (a lip colour), it lies over what
          // was chosen, which stays chosen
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
    m_restyles.push_back({.prop = id, .change = std::move(change), .label = std::move(label)});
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
  changed.materials = doc::madeMaterials(*prop->model, std::move(choices), std::move(made), std::move(edits));
  edit(doc::withProp(*m_doc.scene, changed), std::move(label), std::move(kind));
}

void Session::startRestyle() {
  while(!m_restyleUnderWay && !m_restyles.empty()) {
    Restyle          next   = m_restyles.front();  // a copy: its label may be told better
    const doc::Prop* prop   = m_doc.scene->find(next.prop);
    auto             source = prop && prop->model ? materialSource(next.prop, prop->model.get()) : nullptr;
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
    m_restyler.post([this, next, source, daz = m_daz, model = prop->model, choices = std::move(choices),
                     edits = std::move(edits), stop = m_loads.get_token()]() mutable {
      std::string    error;
      std::string    label  = next.label;
      MaterialChange change = next.change;
      daz::Restyled  made;
      try {
        if(!change && next.resolve)
          change = next.resolve(*source, error, label);
        if(change) {
          change(choices, edits);
          made = daz::restyle(*daz, *source, choices, edits, stop);
          LOGI("Session: %s: materials made again in %.0f ms, %zu images decoded\n", label.c_str(), made.ms, made.decoded);
          for(const std::string& note : made.notes)
            LOGW("Session: %s: %s\n", label.c_str(), note.c_str());
        }
      } catch(const core::Cancelled&) {
        change = {};  // its document was left
      } catch(const std::bad_alloc&) {
        error = std::format("{}: there isn't the memory for it", label);
      } catch(const std::exception& e) {
        error = std::format("{}: {}", label, e.what());
      }
      if(!error.empty())
        change = {};  // nothing made: the materials stay as they are
      next.label = std::move(label);
      auto set   = std::make_shared<const scene::MaterialSet>(std::move(made.materials));
      m_toUi([this, next, model, change, choices = std::move(choices), maps = mapsOf(edits), set, error]() mutable {
        m_restyleUnderWay = false;
        m_restyles.pop_front();
        if(!error.empty()) {
          LOGW("Session: %s\n", error.c_str());
          m_errors.push_back(std::move(error));
        }
        const doc::Prop* prop = m_doc.scene->find(next.prop);
        if(change && prop && prop->model == model) {
          // made from the presets and maps the prop has now, it is the prop's; else (an undo since) made
          // again from them
          scene::MaterialChoices nowChoices = prop->materials ? prop->materials->choices : scene::MaterialChoices{};
          std::vector<scene::MaterialEdits> nowEdits =
              prop->materials ? prop->materials->edits : std::vector<scene::MaterialEdits>{};
          nowEdits.resize(prop->model->materials.size());
          change(nowChoices, nowEdits);
          if(nowChoices == choices && mapsOf(nowEdits) == maps)
            takeMaterials(next.prop, std::move(nowChoices), std::move(set), std::move(nowEdits), next.label, {});
          else
            m_restyles.push_front({.prop = next.prop, .change = change, .label = next.label});
        }
        startRestyle();
        documentChanged();
      });
    });
  }
}

}  // namespace fv::session
