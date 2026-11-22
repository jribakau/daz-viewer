#pragma once

#include "app/material_values.hpp"
#include "engine/core/worker.hpp"
#include "engine/session/session.hpp"

#include <QPixmap>
#include <QWidget>

#include <array>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class QComboBox;
class QFormLayout;
class QLabel;
class QPushButton;

namespace fv::app {

class Section;
class Thumbnails;

/// The Material tab (the old app's MaterialPanel, with its Eyes, Skin, Shader and value sections): the
/// selected prop's surfaces, one picked by a click in the view or from the list, its values edited alone
/// or with every surface of its kind (each with the old app's range and unit, a way back to the surface's
/// own, the looks and the named metals), its maps as small pictures, a DAZ surface's swapped for another
/// image; and a DAZ figure's eyes, skin, makeup, tattoos, presets and a surface's shader, chosen from the
/// Library's material presets. Every change goes through the session: an undo step, a drag one.
class MaterialPanel final : public QWidget {
public:
  /// Shows the Library on its material presets, searched for `text`
  using OpenLibrary = std::function<void(const QString& text)>;

  /// @param libraries the content folders, which a map picked outside them is copied into the first of
  MaterialPanel(session::Session& session, OpenLibrary openLibrary, std::vector<std::filesystem::path> libraries, QWidget* parent = nullptr);

  /// Shows the document and its selection again: the selected prop's surfaces, the one a click met picked
  void refresh();
  /// The content folders from now on (Preferences): where a map picked outside them is copied to
  void setLibraries(std::vector<std::filesystem::path> libraries) { m_libraries = std::move(libraries); }
  /// Puts the Library's material preset at library path `file` (its kind told by `type`, its manifest's
  /// or its own) on the selected figure: in the part of it a Change button asked for, else the part its
  /// name says (presetPartOf: a tattoo, makeup, eyes, a shader on the surface picked), else where it lands
  /// (a layered image a tattoo where it reaches the skin)
  /// @return what happened, for the Library's status
  QString putOn(const std::string& file, const std::string& type);
  /// Picks the selected prop's material `material` to show, as a click on it would (the Wardrobe tab's);
  /// with a `group` of it (a worn item's surfaces, `groupName`'s), an edit goes to all of them, as the
  /// Wardrobe's row-wide edits do, until another surface is picked
  void pick(uint32_t material, std::vector<uint32_t> group = {}, std::string groupName = {});

private:
  /// What a value row's control reads and sets
  struct Shown {
    const doc::Prop*         prop = nullptr;
    std::vector<SurfaceView> targets;  ///< the surfaces an edit goes to, the one picked first
    std::vector<uint32_t>    indices;  ///< their materials
  };
  /// The selected prop and the surfaces an edit goes to, as the document has them now
  Shown shown() const;
  /// The materials of the picked one's group: its kind's (a figure's skin), or those placed with it
  std::vector<uint32_t> groupOf(const doc::Prop& prop, uint32_t material) const;
  /// What the tab's rows are built for: when it changes they are built again
  std::string layoutKey(const Shown& shown) const;
  void        rebuild(const Shown& shown);
  void        refreshValues();
  void        fillSurfaceList(const doc::Prop* prop);
  /// Sets `values` on the surfaces an edit goes to: an undo step named `what` of them
  void set(std::vector<ValueChange> values, const QString& what);

  // the rows of each part, built again with the layout
  void buildChoices(const Shown& shown);
  void buildValues(const Shown& shown, ValueSection section, QFormLayout* form);
  void buildLooks(const Shown& shown, QFormLayout* form);
  void buildMaps(const Shown& shown, QFormLayout* form);
  void addValueRow(QFormLayout* form, const ValueDef& def, const SurfaceView& first);
  /// A row of a choice from the Library (eyes, skin, makeup, a shader): what is on, Change… and its own
  void addChoiceRow(QFormLayout*                 form,
                    const QString&               label,
                    const QString&               now,
                    session::Session::PresetSlot slot,
                    const QString&               search,
                    const QString&               ownLabel,
                    bool                         ownOn);
  /// Asks the Library for a preset for `slot`
  void ask(session::Session::PresetSlot slot, const QString& search);
  /// A small picture of `image`, made once
  QPixmap thumbnailOf(const std::shared_ptr<const scene::Image>& image);
  /// A small picture of the map file at library path `path`, decoded off the UI thread; null until it is
  QPixmap thumbnailOf(const std::string& path);
  /// Picks an image for `key`'s map and swaps it in: copied into the library first where it isn't in it,
  /// off the UI thread
  void swapMap(std::string_view key);
  /// The preset that set most of the surfaces `part` of `prop` (SurfaceFacts::preset), when more than half
  /// of them; empty for none
  static std::string presetOfPart(const doc::Prop& prop, const std::vector<uint32_t>& part);

  session::Session&                  m_session;
  OpenLibrary                        m_openLibrary;
  std::vector<std::filesystem::path> m_libraries;
  uint32_t                           m_prop = 0;           // the prop shown
  std::optional<uint32_t>            m_material;           // its surface picked
  uint32_t                           m_picksSeen = 0;      // the session's picks taken in (a click picks a surface)
  bool                               m_group     = false;  // edits go to the picked surface's group
  std::vector<uint32_t>              m_given;      // a group the Wardrobe tab handed over (a worn item's surfaces)
  std::string                        m_givenName;  // what it is of (the item's name)
  std::optional<session::Session::PresetSlot> m_asking;         // what the Library's next preset is for
  std::string                                 m_layout;         // what the rows were built for
  bool                               m_rebuildPending = false;  // built again once the event that changed it is done
  std::array<int, 5>                 m_fixedRows{};             // each section's rows that always show (looks, maps)
  std::string                        m_listed;                  // what the surface list was filled with
  std::vector<std::function<void()>> m_refresh;                 // each row's, showing its value again
  std::map<const scene::Image*, std::pair<std::weak_ptr<const scene::Image>, QPixmap>> m_thumbnails;
  Thumbnails* m_mapPictures = nullptr;  // map files' pictures, decoded off the UI thread
  uint32_t    m_copying     = 0;        // maps being copied into the library (swapMap)

  QLabel*                 m_empty    = nullptr;
  QComboBox*              m_surfaces = nullptr;
  QLabel*                 m_hint     = nullptr;
  QWidget*                m_scope    = nullptr;
  QPushButton*            m_one      = nullptr;
  QPushButton*            m_all      = nullptr;
  QPushButton*            m_resetAll = nullptr;
  QLabel*                 m_busy     = nullptr;
  QLabel*                 m_message  = nullptr;
  Section*                m_choices  = nullptr;  // eyes, skin, makeup, tattoos, presets, shader
  std::array<Section*, 5> m_sections{};          // ValueSection's
  QWidget*                m_choicesBody = nullptr;
  std::array<QWidget*, 5> m_bodies{};
  core::Worker            m_copier;  // last: its job hands back to this (swapMap's copy into the library)
};

}  // namespace fv::app
