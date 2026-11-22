#pragma once

#include "app/controls.hpp"
#include "app/wardrobe_list.hpp"
#include "engine/core/worker.hpp"
#include "engine/library/index.hpp"
#include "engine/session/session.hpp"

#include <QImage>
#include <QWidget>

#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

class QLabel;
class QVBoxLayout;

namespace fv::app {

class Thumbnails;

/// The Wardrobe tab (the old app's WardrobePanel): what the figure the Morphs and Pose tabs edit wears,
/// under Hair, Clothing, Props and Body (wornShelves), each row shown or hidden and taken off; and the row
/// picked: its colour from the Library's presets of its product (as worn, or another) and a tint, its own
/// dials (a garment's fit, a hair's style), its parts, and its surfaces' maps, tiling (square tiles or
/// not) and fabric weave, one surface or all of the row's. Clothing and hair go on from the Library.
/// Every change goes through the session: an undo step, a drag one.
class WardrobePanel final : public QWidget {
public:
  /// Shows the Library, where clothing and hair go on from
  using OpenLibrary = std::function<void()>;
  /// Shows the Material tab on a surface of figure `prop` (its model's material `material`)
  using ShowMaterial = std::function<void(uint32_t prop, uint32_t material)>;

  /// @param libraries the content folders, which a map picked outside them is copied into the first of
  WardrobePanel(session::Session&                  session,
                std::vector<std::filesystem::path> libraries,
                OpenLibrary                        openLibrary,
                ShowMaterial                       showMaterial,
                QWidget*                           parent = nullptr);
  ~WardrobePanel() override;

  /// Shows the document again: the figure the Morphs tab's rule picks, what it wears, the row picked
  void refresh();
  /// The Library's index (for the colours a row's product offers, and what kind of file a piece came
  /// from), once it is made or made again
  void setIndex(std::shared_ptr<const library::Index> index);
  /// The figure it shows (doc::Prop::id); 0 for none
  uint32_t figure() const { return m_prop; }

private:
  /// What it shows of the figure now
  struct Now {
    const doc::Prop*       prop = nullptr;
    std::vector<WornPiece> pieces;  ///< each item it wears, as daz::EditableFigure::items()
    std::vector<WornShelf> shelves;
    const WornEntry*       entry = nullptr;  ///< the row picked; none
    std::vector<uint32_t>  surfaces;         ///< its surfaces (materials of the model), its pieces' in order
    std::vector<uint32_t>  targets;          ///< those an edit goes to: the one picked, or all of them
  };
  Now now() const;
  /// The Library's file at library path `path`; none when it hasn't one, or isn't read
  const library::File* fileOf(const std::string& path) const;
  std::string          layoutKey(const Now& now) const;
  void                 rebuild(const Now& now);

  // the parts of the row picked, each a section
  void buildList(const Now& now);
  void buildColour(const Now& now);
  void buildFit(const Now& now);
  void buildParts(const Now& now);
  void buildSurface(const Now& now);
  void buildMaps(const Now& now);
  void buildTiling(const Now& now);
  void buildFabric(const Now& now);

  /// Sets `values` on the surfaces an edit goes to: an undo step named `what` of them
  void set(std::vector<session::Session::MaterialValue> values, const QString& what);
  /// Picks an image for `key`'s map and swaps it in on the surfaces an edit goes to: copied into the
  /// library first where it isn't in it, off the UI thread
  void swapMap(std::string key);
  /// The pictures of the built-in fabrics, made off the UI thread the first time the tab asks
  void makeFabricPictures();

  session::Session&                         m_session;
  std::vector<std::filesystem::path>        m_libraries;
  OpenLibrary                               m_openLibrary;
  ShowMaterial                              m_showMaterial;
  std::shared_ptr<const library::Index>     m_index;
  std::unordered_map<std::string, uint32_t> m_fileOf;             // each of its files, by its library path told apart
  uint32_t                                  m_prop       = 0;     // the figure shown
  uint32_t                                  m_lastFigure = 0;     // the one last selected, which the tab stays on
  std::string                               m_chosen;             // the row picked, by its first piece's key
  std::optional<uint32_t>                   m_surface;            // its surface picked
  bool                                      m_all       = false;  // an edit goes to every surface of the row
  bool                                      m_square    = true;   // the tiles across and down move together
  uint32_t                                  m_picksSeen = 0;      // the session's picks taken in (a click picks a row)
  std::string                               m_layout;             // what the rows were built for
  bool                               m_rebuildPending = false;    // built again once the event that changed it is done
  Controls                           m_controls;                  // the values' rows, shown again on refresh
  std::vector<std::function<void()>> m_refresh;                   // each picture's, shown again once made
  std::map<std::string, QImage>      m_fabricPictures;            // by key, once made
  bool                               m_fabricsAsked = false;
  uint32_t                           m_copying      = 0;  // maps being copied into the library

  QLabel*      m_who      = nullptr;  // whose wardrobe it is, or why none
  QVBoxLayout* m_body     = nullptr;  // the sections, built again with the layout
  QLabel*      m_message  = nullptr;  // what went wrong with a map
  Thumbnails*  m_pictures = nullptr;  // the colour presets' and the maps' pictures, decoded off the UI thread
  core::Worker m_worker;              // last: its jobs hand back to this (a map's copy, the fabrics' pictures)
};

}  // namespace fv::app
