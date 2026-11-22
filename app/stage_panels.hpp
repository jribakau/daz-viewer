#pragma once

#include "app/controls.hpp"
#include "app/light_presets.hpp"
#include "engine/scene/sky_light.hpp"

#include <QWidget>

#include <cstdint>
#include <optional>
#include <vector>

class QComboBox;
class QGridLayout;
class QLabel;
class QListWidget;
class QPushButton;

namespace fv::session {
class Session;
}

namespace fv::app {

/// The sidebar's Light tab (the old app's LightingPanel): what surrounds the scene (scene::Surroundings),
/// in sections for presets (LightPreset: the old app's, by group, and the user's own, saved and deleted
/// here and kept in the settings), the scene's lights (light props added, chosen and edited), the
/// environment, the sun, the background and the ground, and the light mix (each group of lights on or
/// off, brighter or dimmer, tinted). It edits the document's, through the session, and is drawn at once;
/// an HDR image once it is loaded.
class LightPanel final : public QWidget {
public:
  explicit LightPanel(session::Session& session, QWidget* parent = nullptr);
  /// Shows the document's surroundings and lights again: a file, an edit or an image loaded has set them
  void refresh();

private:
  /// Asks for an HDR image to light the scene with, and has the session load it
  void chooseImage();
  /// Puts `preset` on, remembered as the one put on last
  void putOn(const LightPreset& preset);
  /// Asks a name, and saves the light as it is as a preset of the user's under it
  void saveYours();
  /// Lists the user's presets anew
  void refreshYours();
  /// Shows which of the user's presets lights the scene
  void showYours();
  /// Lists the scene's lights anew, the one selected chosen
  void refreshLights();

  session::Session&             m_session;
  Controls                      m_controls;
  std::filesystem::path         m_sampleImages;  // the samples' HDRIs, where the presets' are; empty without
  std::vector<LightPreset>      m_presets;
  std::vector<SavedLightPreset> m_saved;    // the user's, as the settings keep them
  std::optional<LightPreset>    m_lastPut;  // the preset put on last
  QWidget*                      m_yours     = nullptr;
  QGridLayout*                  m_yoursGrid = nullptr;
  QLabel*                       m_changed   = nullptr;  // "changed since", with its button
  QPushButton*                  m_putBack   = nullptr;
  QListWidget*                  m_lights    = nullptr;
  std::vector<uint32_t>         m_listedLights;  // the lights' ids, as the list shows them
  QLabel*                       m_lightHint = nullptr;
};

/// The sidebar's Camera tab: the view's lens and its depth of field, and how the picture is developed (scene::Look): the
/// exposure and tone map, and the image's white balance and grade. It edits the document's, through
/// the session; the still isn't traced again, only developed.
class CameraPanel final : public QWidget {
public:
  /// `cloudReading` is what the renderer last measured of the physical sky's clouds (the Exposure section's
  /// hint under Follow the sky); none: a clear sky's
  explicit CameraPanel(session::Session& session, std::function<scene::CloudReading()> cloudReading = {}, QWidget* parent = nullptr);
  /// Shows the document's lens, look and cameras again: a file or an edit has set them
  void refresh();

private:
  session::Session& m_session;
  Controls          m_controls;
  QComboBox*        m_looks = nullptr;  // the free view and the cameras, the one looked through chosen
};

}  // namespace fv::app
