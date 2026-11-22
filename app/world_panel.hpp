#pragma once

#include "app/controls.hpp"
#include "engine/scene/backdrop.hpp"
#include "engine/world/planet.hpp"

#include <QTimer>
#include <QWidget>

#include <functional>
#include <optional>
#include <vector>

class QComboBox;
class QFormLayout;
class QLabel;
class QPushButton;

namespace fv::session {
class Session;
}

namespace fv::app {

class PlanetMapDialog;
class Section;

/// The sidebar's World tab (the old app's WorldPanel.svelte): what stands round the scene, out to the
/// horizon (the document's scene::Backdrop, through the session): nothing, land planted with the plants
/// (a meadow, a forest: kept and saved, the plants' to draw), or a small planet under the scene, grown from
/// a seed or read from a planet file, with its radius, sea, waves and hills, Go to and its map; the bodies
/// in its sky; and the wind over its water, or the air and the wind over the land. What its plants and
/// places are is the plants' and the places' to say.
class WorldPanel final : public QWidget {
public:
  /// `tell` says something in a notice (what the map copied)
  WorldPanel(session::Session& session, std::function<void(const QString&)> tell, QWidget* parent = nullptr);

  /// Shows the document's backdrop again (a file opened set it)
  void refresh();
  /// The planet's state changed (made, drawn, gone): its state, Go to's places and the map follow
  void planetChanged();

  /// --world's run: once the planet stands, lists Go to's places, goes to the nearest of them and back,
  /// draws its map, adds a body and takes it off and calms its sea (nothing made again), each said in the
  /// log
  void exerciseWhenReady();

private:
  /// The backdrop with `edit` made, drawn at once
  void change(const std::function<void(scene::Backdrop&)>& edit);
  /// The same for what makes the planet again (its radius, sea, hills): drawn once the slider rests a
  /// moment, so a drag doesn't make a planet a step
  void changeLand(const std::function<void(scene::Backdrop&)>& edit);
  /// The backdrop as the controls show it: what was asked for and isn't made yet, else the document's
  const scene::Backdrop& shown() const;
  /// The bodies' rows made again for as many as there are
  void rebuildBodies();
  /// Lists Go to's places again where the planet is another
  void askSpots();
  void openMap();

  session::Session&                   m_session;
  std::function<void(const QString&)> m_tell;
  Controls                            m_controls;
  Controls                            m_bodyControls;
  std::vector<world::PlanetName>      m_planets;  // the planet files there are, by name
  std::optional<scene::Backdrop>      m_pending;  // asked for by a slider that makes the planet, not sent yet
  QTimer                              m_settle;   // sends it once the slider rests
  Section*                            m_planet      = nullptr;
  Section*                            m_land        = nullptr;
  Section*                            m_bodies      = nullptr;
  Section*                            m_wind        = nullptr;
  Section*                            m_air         = nullptr;
  QLabel*                             m_hint        = nullptr;
  QLabel*                             m_state       = nullptr;
  QLabel*                             m_fileHint    = nullptr;
  QComboBox*                          m_spots       = nullptr;
  QPushButton*                        m_go          = nullptr;
  QPushButton*                        m_map         = nullptr;
  QWidget*                            m_bodyRows    = nullptr;
  QFormLayout*                        m_bodyForm    = nullptr;
  QPushButton*                        m_addBody     = nullptr;
  QLabel*                             m_fullSky     = nullptr;
  size_t                              m_builtBodies = ~size_t(0);
  std::vector<world::Spot>            m_spotList;
  std::optional<uint64_t>             m_spotsFor;  // the planet Go to's places were listed for (PlanetInfo::made)
  bool                                m_spotsReady = false;
  uint64_t                            m_madeShown  = 0;  // the planet the places and the map are of
  PlanetMapDialog*                    m_mapDialog  = nullptr;
};

}  // namespace fv::app
