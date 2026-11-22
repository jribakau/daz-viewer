#pragma once

#include "engine/world/map_view.hpp"
#include "engine/world/planet.hpp"

#include <QDialog>
#include <QImage>
#include <QTimer>

#include <functional>
#include <optional>

class QLabel;
class QPushButton;

namespace fv::session {
class Session;
}

namespace fv::app {

/// The planet from above, north up (the old app's PlanetMap.svelte): the planet's map image of the window
/// shown (Session::drawPlanetMap: its ground in its own colours, shaded, the sea by its depth, its lakes
/// and rivers), and over it a grid of latitude and longitude, what its planet file puts on the land
/// (features, regions, by the ground they reach), the places it names, and where the figures stand. Drag
/// to move round, the wheel to come nearer; a click copies the latitude and longitude there as a planet
/// file writes them. Each window is drawn again a moment after it stops changing; until then the last
/// image is stretched to it.
class PlanetMapDialog final : public QDialog {
public:
  /// `tell` says what a click copied, in a notice
  PlanetMapDialog(session::Session& session, std::function<void(const QString&)> tell, QWidget* parent = nullptr);

  /// The planet stood again (another one, or made anew): the whole of it, drawn again
  void planetChanged();

private:
  class Canvas;

  session::Session& m_session;
  Canvas*           m_canvas  = nullptr;
  QLabel*           m_title   = nullptr;
  QLabel*           m_readout = nullptr;
  QLabel*           m_scale   = nullptr;
};

}  // namespace fv::app
