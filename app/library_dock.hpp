#pragma once

#include "engine/core/worker.hpp"
#include "engine/library/index.hpp"

#include <QDockWidget>

#include <filesystem>
#include <functional>
#include <memory>
#include <stop_token>
#include <string>
#include <vector>

class QLabel;
class QLineEdit;
class QListView;
class QListWidget;
class QMainWindow;
class QPushButton;
class QStackedWidget;
class QToolButton;

namespace fv::app {

class CardModel;
class Thumbnails;

/// The Library: the DAZ content library browsed by product or by file, filtered by kind and searched,
/// each a card with its picture, a product's page listing its files; a figure, a prop, a set or a light
/// added to the scene from it. A dock of its own, beside the viewport: it wants a grid's width, which
/// the sidebar's panels don't have, and it can float off as a window of its own. Its index
/// (library::buildIndex) is made on a thread of its own the first time it shows, and again on Rescan;
/// the cards' pictures are decoded off the UI thread as they scroll into view (Thumbnails).
class LibraryDock final : public QDockWidget {
public:
  /// What adds a library file to the scene: its library path, UTF-8, and what kind of file it is; `alone`:
  /// a wearable added as a prop of its own, not put on a figure (Shift held, the old Library's asProp)
  using AddToScene = std::function<void(const std::string& file, library::Kind kind, bool alone)>;

  LibraryDock(QMainWindow* window, AddToScene addToScene);
  ~LibraryDock() override;

  /// The content folders it browses, searched in order, and where their index is kept between runs;
  /// indexed once it shows, and again when they change after it was (Preferences)
  void setLibrary(std::vector<std::filesystem::path> roots, std::filesystem::path cacheFolder);
  /// Says what came of a file put on or added from here, in its status line, in place of "Putting…"
  void showNote(const QString& text);

  /// What puts a material preset on what is selected (the Material tab's): what it did, for the status
  using PutOn = std::function<QString(const library::File& file)>;
  void setPutOn(PutOn putOn) { m_putOn = std::move(putOn); }
  /// What says whether the figure clothing goes on wears the file at library path `file` already: then
  /// putting it on takes it off, as a second click did in the old app
  void setWornCheck(std::function<bool(const std::string& file)> worn) { m_worn = std::move(worn); }
  /// What to call with the index each time one is made (the Wardrobe tab's colours)
  void setIndexListener(std::function<void(std::shared_ptr<const library::Index>)> listener) {
    m_indexListener = std::move(listener);
  }
  /// Indexes the content library if it hasn't yet, whether it shows or not
  void requestIndex();
  /// Says again what the selected card's button does: what the figure wears changed (Put on, Take off)
  void refreshSelection() { showSelection(); }
  /// Shows the Library on its material presets, searched for `text`
  void showMaterials(const QString& text);

protected:
  /// Esc on a product's page goes back to the products
  void keyPressEvent(QKeyEvent* event) override;
  /// The display's scale changed (the window moved to a screen of another, or Windows' changed): the
  /// cards' pictures are decoded at it (the old app's displayScale.ts)
  bool event(QEvent* event) override;

private:
  /// Indexes the content folders on the indexer; the index is taken in on the UI thread
  void startIndex();
  void takeIndex(std::shared_ptr<const library::Index> index);
  /// The cards, the kinds' counts and the product page, for the kind, the search and the mode chosen
  void refresh();
  void openProduct(uint32_t product);
  void closeProduct();
  /// A card double-clicked (or Enter): a product's page opens, a file is added to the scene
  void activate(const QModelIndex& card);
  /// The selected file added to the scene, if it is one that is, or put on what is selected (a material)
  void addSelected();
  /// Whether a file of `kind` goes on what is selected rather than into the scene
  bool putsOn(library::Kind kind) const { return kind == library::Kind::Material && m_putOn != nullptr; }
  /// The file a selected card shows; library::kNoProduct when a product's card is selected, or none is
  uint32_t selectedFile() const;
  /// A card's menu: a file added to the scene, or its product's page opened
  void cardMenu(QListView* view, const QPoint& at);
  /// Says what the selection is, and whether Add to scene can take it
  void showSelection();
  /// The product page's picture, once it is decoded
  void       showProductPicture();
  QListView* makeGrid(CardModel* model);

  AddToScene                                                 m_addToScene;
  PutOn                                                      m_putOn;
  std::function<bool(const std::string&)>                    m_worn;
  std::function<void(std::shared_ptr<const library::Index>)> m_indexListener;
  std::vector<std::filesystem::path>                         m_roots;
  std::filesystem::path                                      m_cacheFolder;
  std::shared_ptr<const library::Index>                      m_index;
  library::KindSet                                           m_kinds = library::kAllKinds;
  uint32_t    m_product  = library::kNoProduct;  // the product whose page shows
  bool        m_started  = false;                // indexed, or on its way
  bool        m_indexing = false;
  bool        m_reindex  = false;  // the folders changed while it indexed: again once it lands
  std::string m_gridShows;         // what the grid was last filled with: unchanged, it keeps its place

  Thumbnails*      m_thumbnails   = nullptr;  // a child
  QLineEdit*       m_search       = nullptr;
  QToolButton*     m_byProduct    = nullptr;  // the grid's cards are products; else files
  QToolButton*     m_rescan       = nullptr;
  QListWidget*     m_kindList     = nullptr;
  QStackedWidget*  m_pages        = nullptr;  // the grid, or a product's page
  CardModel*       m_gridModel    = nullptr;
  QListView*       m_grid         = nullptr;
  QWidget*         m_productPage  = nullptr;
  QLabel*          m_productImage = nullptr;
  QLabel*          m_productTitle = nullptr;
  QLabel*          m_productInfo  = nullptr;
  CardModel*       m_filesModel   = nullptr;
  QListView*       m_files        = nullptr;
  QLabel*          m_status       = nullptr;
  QPushButton*     m_add          = nullptr;
  std::stop_source m_stop;     // stops an index under way when the dock goes
  core::Worker     m_indexer;  // last: its job reads the rest
};

}  // namespace fv::app
