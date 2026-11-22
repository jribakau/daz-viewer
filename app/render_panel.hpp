#pragma once

#include "app/controls.hpp"
#include "engine/render/render_settings.hpp"

#include <QWidget>

#include <functional>
#include <vector>

class QFormLayout;
class QSettings;

namespace fv::app {

/// The sidebar's Render tab: how the renderer draws (render::RenderSettings), in sections for the
/// moving view, the still, the display, and what is there for measuring. A change applies at once
/// (`onChange`) and is kept for the next run (QSettings, "render/").
class RenderPanel final : public QWidget {
public:
  /// @param onChange gets the settings whole after each change
  explicit RenderPanel(std::function<void(const render::RenderSettings&)> onChange, QWidget* parent = nullptr);

  /// The settings as the panel has them: the saved ones, or the defaults
  const render::RenderSettings& settings() const { return m_settings; }
  /// The defaults from now on, kept nowhere: an unattended run's numbers don't hang on what was last chosen
  void useDefaults();
  /// Hair is drawn as it settles (RenderSettings::liveHair) from now on, kept nowhere, nor is what the
  /// panel is set to after it: a run's (--live-hair), so an experiment is never saved unasked
  void showLiveHairForRun();
  /// A planet's grass casting shadows, as the World tab's switch sets it (RenderSettings::grassShadows): kept
  /// with the rest
  void setGrassShadows(bool on);

private:
  /// One of a setting's choices: its value, its name in the saved settings, and its label
  template <class T>
  struct Choice {
    T           value;
    const char* key;
    QString     label;
  };

  /// Takes `settings`, keeps them (unless unattended) and hands them on
  void apply(const render::RenderSettings& settings);
  /// Shows m_settings in every control, and which apply
  void refresh();

  // A control for `field`, saved as `key`, in `form`; `enabled` says when it applies (always: none)
  template <class T>
  void addChoice(QFormLayout*           form,
                 const char*            key,
                 const QString&         label,
                 const QString&         tip,
                 std::vector<Choice<T>> choices,
                 T render::RenderSettings::* field,
                 std::function<bool()>       enabled = {});
  void addSwitch(QFormLayout*   form,
                 const char*    key,
                 const QString& label,
                 const QString& tip,
                 bool render::RenderSettings::* field,
                 std::function<bool()>          enabled = {});
  void addKeepDetail(QFormLayout* form, const char* key, const QString& tip, std::function<bool()> enabled);
  void addFrameLimit(QFormLayout* form, const char* key, const QString& tip);
  /// A box of nits for `field`, saved as `key`, 0 shown as `count`'s minText
  void addNits(QFormLayout*   form,
               const char*    key,
               const QString& label,
               const QString& tip,
               const Count&   count,
               uint32_t render::RenderSettings::* field,
               std::function<bool()>              enabled);

  render::RenderSettings                             m_settings;
  std::function<void(const render::RenderSettings&)> m_onChange;
  Controls                                           m_controls;
  std::vector<std::function<void(QSettings&)>>       m_load;         // each setting's, into m_settings
  std::vector<std::function<void(QSettings&)>>       m_save;         // each setting's, from m_settings
  bool                                               m_keep = true;  // saved as they change
};

}  // namespace fv::app
