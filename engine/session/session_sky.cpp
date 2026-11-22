// The light round the scene as an undo step: a lighting edit makes a version of the scene that carries
// the surroundings asked for (doc::Scene::surroundings), as the old renderer journaled lighting.set, and
// an undo or a redo lights the stage as the version it goes to does.
#include "engine/scene/sun_path.hpp"
#include "engine/session/session.hpp"

#include <chrono>
#include <map>

namespace fv::session {

namespace {
// The step a lighting edit is, as the old app named it
constexpr char kLightingLabel[] = "Lighting";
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
  auto next          = std::make_shared<doc::Scene>(*m_doc.scene);
  next->surroundings = std::make_shared<const scene::Surroundings>(surroundingsWanted());
  // a step like any edit's, but no prop changed: nothing is keyed, and only the light's readers are told
  // (the document listener refreshes every panel, which a drag's steps would make the UI thread's work)
  const uint64_t begun = m_history.mark();
  m_history.record(m_doc.scene, kLightingLabel, std::move(kind), doc::History::Clock::now(), merge);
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
