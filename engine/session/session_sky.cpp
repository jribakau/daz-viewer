// The light round the scene and what stands round it as undo steps: a lighting edit makes a version of the
// scene that carries the surroundings asked for (doc::Scene::surroundings), a World tab edit one that carries
// the backdrop (doc::Scene::backdrop), as the old renderer journaled lighting.set and backdrop.set, and an
// undo or a redo lights and stands the stage as the version it goes to does.
#include "engine/scene/sun_path.hpp"
#include "engine/session/session.hpp"
#include "engine/session/session_world.hpp"
#include "engine/world/planet.hpp"

#include <chrono>
#include <map>

namespace fv::session {

namespace {
// The steps a lighting edit and a backdrop edit are, as the old app named them
constexpr char kLightingLabel[] = "Lighting";
constexpr char kBackdropLabel[] = "Backdrop";
}  // namespace

scene::Surroundings Session::surroundingsWanted() const {
  scene::Surroundings wanted = m_doc.stage.surroundings;
  wanted.environment         = m_environmentWanted;
  return wanted;
}

void Session::setSurroundings(const scene::Surroundings& surroundings, std::string kind, doc::History::Merge merge) {
  // under the physical sky its clock is read off the sun's height (the old app's setLighting)
  scene::Surroundings wanted = surroundings;
  if(wanted.environment.source == scene::Environment::Source::Sky)
    wanted.sky.hour = scene::followElevation(wanted.sun, wanted.sky);
  if(wanted == surroundingsWanted())
    return;  // nothing changed: no step
  lightVersions();
  takeSurroundings(wanted);
  m_display.setStage(m_doc.stage);
  recordLight(std::move(kind), merge);
}

void Session::recordLight(std::string kind, doc::History::Merge merge) {
  recordStage(kLightingLabel, std::move(kind), merge);
}

void Session::recordStage(const char* label, std::string kind, doc::History::Merge merge) {
  auto next = std::make_shared<doc::Scene>(*m_doc.scene);
  if(next->surroundings)
    next->surroundings = std::make_shared<const scene::Surroundings>(surroundingsWanted());
  if(next->backdrop)
    next->backdrop = std::make_shared<const scene::Backdrop>(m_doc.stage.backdrop);
  // a step like any edit's, but no prop changed: nothing is keyed, and only the light's readers are told
  // (the document listener refreshes every panel, which a drag's steps would make the UI thread's work)
  const uint64_t begun = m_history.mark();
  m_history.record(m_doc.scene, label, std::move(kind), doc::History::Clock::now(), merge);
  m_doc.scene    = std::move(next);
  m_versionSince = std::chrono::steady_clock::now();
  if(m_history.mark() != begun)
    thinHistory();  // a step more: what is far back is made lighter
  drawScene();      // the mix of the lamps and the glow is the scene's; the rest draws as it did (drawnAlike)
  if(m_lightListener)
    m_lightListener();
}

void Session::lightVersions() {
  if(m_doc.scene->surroundings)
    return;  // each version has had its own since the first lighting edit
  const auto lit = std::make_shared<const scene::Surroundings>(surroundingsWanted());
  std::map<const doc::Scene*, std::shared_ptr<const doc::Scene>> made;  // each version once
  const auto light = [&](const std::shared_ptr<const doc::Scene>& version) -> std::shared_ptr<const doc::Scene> {
    if(!version || version->surroundings)
      return version;
    const auto [at, added] = made.try_emplace(version.get());
    if(added) {
      auto copy          = std::make_shared<doc::Scene>(*version);
      copy->surroundings = lit;
      at->second         = std::move(copy);
    }
    return at->second;
  };
  m_history.patch(light);
  // the document's version, and the saved one as it is the same (what draws it draws the same: drawnAlike)
  m_doc.scene  = light(m_doc.scene);
  m_saved      = light(m_saved);
  m_savedShown = light(m_savedShown);
}

void Session::setBackdrop(const scene::Backdrop& backdrop, std::string kind, doc::History::Merge merge) {
  const scene::Backdrop held = backdrop.held();
  if(held == m_doc.stage.backdrop)
    return;  // nothing changed: no step
  backdropVersions();
  m_doc.stage.backdrop = held;
  m_display.setStage(m_doc.stage);
  planetWanted();
  plantsWanted();
  recordStage(kBackdropLabel, std::move(kind), merge);
}

void Session::backdropVersions() {
  if(m_doc.scene->backdrop)
    return;  // each version has had its own since the first backdrop edit
  const auto stood = std::make_shared<const scene::Backdrop>(m_doc.stage.backdrop);
  std::map<const doc::Scene*, std::shared_ptr<const doc::Scene>> made;  // each version once
  const auto stand = [&](const std::shared_ptr<const doc::Scene>& version) -> std::shared_ptr<const doc::Scene> {
    if(!version || version->backdrop)
      return version;
    const auto [at, added] = made.try_emplace(version.get());
    if(added) {
      auto copy      = std::make_shared<doc::Scene>(*version);
      copy->backdrop = stood;
      at->second     = std::move(copy);
    }
    return at->second;
  };
  m_history.patch(stand);
  m_doc.scene  = stand(m_doc.scene);
  m_saved      = stand(m_saved);
  m_savedShown = stand(m_savedShown);
}

void Session::backdropAsVersion() {
  const std::shared_ptr<const scene::Backdrop>& stood = m_doc.scene->backdrop;
  if(!stood)
    return;
  // a planet an author made keeps the file's own seed, radius, sea and hills (planetMade's), as it was shown
  scene::Backdrop wanted = *stood;
  if(m_planet && m_planet->file() && !wanted.planet.empty() && wanted.planet == m_doc.stage.backdrop.planet)
    wanted = world::withFile(wanted, *m_planet->file());
  if(wanted == m_doc.stage.backdrop)
    return;
  m_doc.stage.backdrop = wanted;
  m_display.setStage(m_doc.stage);
  planetWanted();
  plantsWanted();
  if(m_stageListener)
    m_stageListener();
}

void Session::lightAsVersion() {
  const std::shared_ptr<const scene::Surroundings>& lit = m_doc.scene->surroundings;
  if(!lit || *lit == surroundingsWanted())
    return;
  takeSurroundings(*lit);
  m_display.setStage(m_doc.stage);
  if(m_stageListener)
    m_stageListener();
  drawScene();
}

}  // namespace fv::session
