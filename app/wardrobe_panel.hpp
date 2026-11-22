#pragma once

#include "app/controls.hpp"
#include "app/wardrobe_list.hpp"
#include "engine/core/worker.hpp"
#include "engine/library/index.hpp"
#include "engine/session/session.hpp"

#include <QImage>
#include <QSize>
#include <QWidget>

#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

class QLabel;
class QVBoxLayout;

namespace fv::app {

class Thumbnails;

/// The Wardrobe tab (the old app's WardrobePanel): what the figure the Morphs and Pose tabs edit wears,
/// under Hair, Clothing, Props and Body (wornShelves), each row shown or hidden and taken off; and the row
/// picked: its colour from the Library's presets of its product that land on it (as worn, or another),
/// a tint (a hair's colours offered), its own dials (a garment's fit, a hair's style), its parts, and,
/// but for a hair, its surfaces' maps, tiling (square tiles or not) and fabric weave, one surface or all
/// of the row's. Brows and lashes have their colour here too. Clothing and hair go on from the Library.
/// Every change goes through the session: an undo step, a drag one.
class WardrobePanel final : public QWidget {
public:
  /// Shows the Library, where clothing and hair go on from
  using OpenLibrary = std::function<void()>;
  /// Shows the Material tab on a surface of figure `prop` (its model's material `material`), with the
  /// surfaces an edit there goes to (`group`, `groupName`'s: a row's, when the Wardrobe's edits go to all
  /// of them), or it alone (none)
  using ShowMaterial = std::function<void(uint32_t prop, uint32_t material, std::vector<uint32_t> group, std::string groupName)>;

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
  /// The content folders as Preferences now has them: the maps' files are found in them again, and a
  /// map picked outside them is copied into the first of them
  void setLibraries(std::vector<std::filesystem::path> libraries);
  /// Puts the Library's material preset `file` on figure `figure` as the colour of a piece of its product
  /// (the old Library's colour swatches): on the pieces it wears that it lands on, told off the UI thread
  /// (else `otherwise()` puts it on as any material preset goes on); or, wearing none, the product's one
  /// piece put on in it
  /// @return what it does, for the Library's status; empty when it is no piece's colour (and
  ///   `otherwise` isn't called)
  QString putOnAsColour(const library::File& file, uint32_t figure, std::function<void()> otherwise);
  /// The material presets a wearable at library path `file` may take as it goes on, for a 3Delight-era
  /// one's installed Iray material (Session::putOn's `iray`): its product's, at most kIrayCandidates
  std::vector<std::string> irayCandidates(const std::string& file) const;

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
  /// A map's file, as its row tells it: where it is, its size on disk and in pixels
  struct MapFile {
    std::filesystem::path file;  ///< empty: in none of the content folders
    uint64_t              bytes = 0;
    QSize                 size;  ///< invalid: its header can't be read here (a format Qt doesn't read)
  };
  /// Which of a row's product's material presets land on it (Session::presetsOnItems), once told
  struct Landing {
    std::vector<ColourFile> files;
    std::vector<uint8_t>    lands;  ///< one a file; empty until told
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
  /// The map at library path `path` as its row tells it: found, measured and its header read off the UI
  /// thread the first time it is asked for, the rows shown again then; none until then
  const MapFile* mapFile(const std::string& path);
  /// Which of the presets `files` land on the row `keys` of the figure shown: told off the UI thread the
  /// first time they are asked for, the tab built again then; none until then
  const Landing* landing(const std::vector<std::string>& keys, std::vector<ColourFile> files);
  /// Whether the tiling across and down of the surface edited move together: the user's choice for it,
  /// else whether they are the same (the old app's isSquare)
  bool square(const Now& now) const;

  session::Session&                           m_session;
  std::vector<std::filesystem::path>          m_libraries;
  OpenLibrary                                 m_openLibrary;
  ShowMaterial                                m_showMaterial;
  std::shared_ptr<const library::Index>       m_index;
  std::unordered_map<std::string, uint32_t>   m_fileOf;          // each of its files, by its library path told apart
  uint32_t                                    m_prop       = 0;  // the figure shown
  uint32_t                                    m_lastFigure = 0;  // the one last selected, which the tab stays on
  std::string                                 m_chosen;          // the row picked, by its first piece's key
  std::optional<uint32_t>                     m_surface;         // its surface picked
  bool                                        m_all = false;     // an edit goes to every surface of the row
  std::optional<std::pair<std::string, bool>> m_square;          // Keep square as ticked, for the surface of its key
  uint32_t                                    m_picksSeen = 0;   // the session's picks taken in (a click picks a row)
  std::string                                 m_layout;          // what the rows were built for
  bool                               m_rebuildPending = false;   // built again once the event that changed it is done
  Controls                           m_controls;                 // the values' rows, shown again on refresh
  std::vector<std::function<void()>> m_refresh;                  // each picture's, shown again once made
  std::map<std::string, QImage>      m_fabricPictures;           // by key, once made
  bool                               m_fabricsAsked = false;
  uint32_t                           m_copying      = 0;  // maps being copied into the library
  std::map<std::string, MapFile>     m_mapFiles;          // by library path, once found
  std::set<std::string>              m_mapsAsked;         // those being found
  uint32_t m_librariesSet = 0;               // setLibraries' calls: a map found in folders since left is found again
  std::map<std::string, Landing> m_landing;  // by figure and row, once asked

  QLabel*      m_who      = nullptr;  // whose wardrobe it is, or why none
  QVBoxLayout* m_body     = nullptr;  // the sections, built again with the layout
  QLabel*      m_message  = nullptr;  // what went wrong with a map
  Thumbnails*  m_pictures = nullptr;  // the colour presets' and the maps' pictures, decoded off the UI thread
  core::Worker m_worker;              // last: its jobs hand back to this (a map's copy, the fabrics' pictures)
};

}  // namespace fv::app
