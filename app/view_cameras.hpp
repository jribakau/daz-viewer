#pragma once

#include <QString>

#include <functional>

class QMenu;

namespace fv::session {
class Session;
}

namespace fv::app {

/// Adds the cameras to the View menu `view` (the old app's): Look through (the free view or a camera
/// prop), Next camera (0: the cameras in turn, then the free view), Back to the free view (Numpad 5),
/// Camera from view, Locked (the camera looked through), and Camera and light markers (kept in the
/// settings). `say` tells the user what one couldn't do, in a sentence.
void addCameraActions(QMenu* view, session::Session& session, std::function<void(const QString&)> say);

/// Whether the cameras and lights show as markers, as the settings keep it (on until it is turned off)
bool markersShown();

}  // namespace fv::app
