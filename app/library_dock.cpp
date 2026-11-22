#include "app/library_dock.hpp"

#include "app/library_cards.hpp"
#include "app/thumbnails.hpp"
#include "engine/core/parallel.hpp"

#include <nvutils/logger.hpp>

#include <QButtonGroup>
#include <QEvent>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QListWidget>
#include <QMainWindow>
#include <QMenu>
#include <QPushButton>
#include <QStackedWidget>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <format>
#include <utility>

namespace fv::app {

namespace {
// How long the search waits after a key before it looks, ms: typing a word looks once, not per letter
constexpr int kSearchDelayMs = 150;
// The kinds' list's width, px: "Render settings (12,345)" and its scroll bar
constexpr int kKindListWidth = 160;
// A product page's picture: a square this wide, px; and its name, this much larger than the text's
constexpr int   kProductPicture = 160;
constexpr qreal kTitleScale     = 1.25;
// The gap between cards, and about the dock's parts, px
constexpr int kCardGap = 4;
constexpr int kGap     = 6;
// The kinds' list's row for every kind
constexpr int kAllRow = 0;

QString textOf(const std::string& utf8) {
  return QString::fromStdString(utf8);
}

// Whether a file of `kind` is put on a figure (a shape preset on the Morphs tab's, a pose on the Pose tab's)
bool goesOnFigure(library::Kind kind) {
  return kind == library::Kind::Shape || kind == library::Kind::Pose || kind == library::Kind::Wardrobe
         || kind == library::Kind::Hair;
}
bool isWorn(library::Kind kind) {
  return kind == library::Kind::Wardrobe || kind == library::Kind::Hair;
}

QString kindText(library::Kind kind) {
  return QString::fromUtf8(library::kindLabel(kind));
}
}  // namespace

LibraryDock::LibraryDock(QMainWindow* window, AddToScene addToScene)
    : QDockWidget(tr("Library"), window)
    , m_addToScene(std::move(addToScene)) {
  setObjectName("library");  // where it is docked, and whether it shows, in the window's saved state
  setFeatures(QDockWidget::DockWidgetClosable | QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetFloatable);
  m_thumbnails = new Thumbnails(this);
  // indexing yields to the frames and the UI, as the session's loader does
  m_indexer.post([] { core::lowerThisThreadsPriority(); });

  // the search, what the cards are, and a rescan
  m_search = new QLineEdit;
  m_search->setPlaceholderText(tr("Search"));
  m_search->setClearButtonEnabled(true);
  m_byProduct = new QToolButton;
  m_byProduct->setText(tr("Products"));
  m_byProduct->setToolTip(tr("A card for each product: its page lists its files"));
  m_byProduct->setCheckable(true);
  m_byProduct->setChecked(true);
  auto* byFile = new QToolButton;
  byFile->setText(tr("Files"));
  byFile->setToolTip(tr("A card for each file"));
  byFile->setCheckable(true);
  auto* mode = new QButtonGroup(this);
  mode->addButton(m_byProduct);
  mode->addButton(byFile);
  m_rescan = new QToolButton;
  m_rescan->setText(tr("Rescan"));
  m_rescan->setToolTip(tr("Read the content library's folders again, for what was installed or changed since"));
  auto* top = new QHBoxLayout;
  top->addWidget(m_search, 1);
  top->addWidget(m_byProduct);
  top->addWidget(byFile);
  top->addWidget(m_rescan);

  // the kinds
  m_kindList = new QListWidget;
  m_kindList->setFixedWidth(kKindListWidth);
  m_kindList->addItem(tr("All"));
  for(size_t k = 0; k < library::kKindCount; ++k)
    m_kindList->addItem(kindText(library::Kind(k)));
  m_kindList->setCurrentRow(kAllRow);

  // the grid, and a product's page: its picture, its name and what it is, and its files
  m_gridModel  = new CardModel(*m_thumbnails, this);
  m_grid       = makeGrid(m_gridModel);
  m_filesModel = new CardModel(*m_thumbnails, this);
  m_files      = makeGrid(m_filesModel);
  auto* back   = new QToolButton;
  back->setText(tr("< Back"));
  back->setToolTip(tr("Back to the products (Esc)"));
  m_productImage = new QLabel;
  m_productImage->setFixedSize(kProductPicture, kProductPicture);
  m_productImage->setAlignment(Qt::AlignCenter);
  m_productTitle = new QLabel;
  m_productTitle->setWordWrap(true);
  m_productTitle->setTextFormat(Qt::PlainText);
  QFont title = m_productTitle->font();
  title.setBold(true);
  title.setPointSizeF(title.pointSizeF() * kTitleScale);
  m_productTitle->setFont(title);
  m_productInfo = new QLabel;
  m_productInfo->setWordWrap(true);
  m_productInfo->setTextFormat(Qt::PlainText);
  m_productInfo->setTextInteractionFlags(Qt::TextSelectableByMouse);
  auto* about = new QVBoxLayout;
  about->addWidget(back, 0, Qt::AlignLeft);
  about->addWidget(m_productTitle);
  about->addWidget(m_productInfo);
  about->addStretch();
  auto* header = new QHBoxLayout;
  header->addWidget(m_productImage);
  header->addLayout(about, 1);
  m_productPage = new QWidget;
  auto* page    = new QVBoxLayout(m_productPage);
  page->setContentsMargins(0, 0, 0, 0);
  page->addLayout(header);
  page->addWidget(m_files, 1);
  m_pages = new QStackedWidget;
  m_pages->addWidget(m_grid);
  m_pages->addWidget(m_productPage);
  auto* middle = new QHBoxLayout;
  middle->addWidget(m_kindList);
  middle->addWidget(m_pages, 1);

  // what it is doing or what is selected, and the selected file added to the scene
  m_status = new QLabel(tr("The content library is indexed once the Library shows"));
  m_status->setTextFormat(Qt::PlainText);
  m_status->setMinimumWidth(0);
  m_status->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  m_add = new QPushButton(tr("Add to scene"));
  m_add->setEnabled(false);
  auto* bottom = new QHBoxLayout;
  bottom->addWidget(m_status, 1);
  bottom->addWidget(m_add);

  auto* content = new QWidget;
  auto* layout  = new QVBoxLayout(content);
  layout->setContentsMargins(kGap, kGap, kGap, kGap);
  layout->setSpacing(kGap);
  layout->addLayout(top);
  layout->addLayout(middle, 1);
  layout->addLayout(bottom);
  setWidget(content);

  auto* searchDelay = new QTimer(this);
  searchDelay->setSingleShot(true);
  searchDelay->setInterval(kSearchDelayMs);
  connect(m_search, &QLineEdit::textChanged, searchDelay, qOverload<>(&QTimer::start));
  connect(searchDelay, &QTimer::timeout, this, [this] { refresh(); });
  connect(m_byProduct, &QToolButton::toggled, this, [this] { refresh(); });
  connect(m_rescan, &QToolButton::clicked, this, [this] { startIndex(); });
  connect(m_kindList, &QListWidget::currentRowChanged, this, [this](int row) {
    m_kinds = row <= kAllRow ? library::kAllKinds : library::kindBit(library::Kind(row - kAllRow - 1));
    refresh();
  });
  connect(back, &QToolButton::clicked, this, [this] { closeProduct(); });
  connect(m_add, &QPushButton::clicked, this, [this] { addSelected(); });
  connect(m_thumbnails, &Thumbnails::ready, this, [this] {
    m_grid->viewport()->update();
    m_files->viewport()->update();
    showProductPicture();
  });
  // indexed the first time it shows: a run that never opens the Library never reads the library
  connect(this, &QDockWidget::visibilityChanged, this, [this](bool visible) {
    if(visible && !m_started)
      startIndex();
  });
}

LibraryDock::~LibraryDock() {
  m_stop.request_stop();
  m_indexer.stop();
}

QListView* LibraryDock::makeGrid(CardModel* model) {
  auto* grid = new QListView;
  grid->setViewMode(QListView::ListMode);  // laid out in rows, as uniform cards are fastest
  grid->setFlow(QListView::LeftToRight);
  grid->setWrapping(true);
  grid->setResizeMode(QListView::Adjust);
  grid->setMovement(QListView::Static);
  grid->setUniformItemSizes(true);
  grid->setSpacing(kCardGap);
  grid->setSelectionMode(QAbstractItemView::SingleSelection);
  grid->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
  grid->setMouseTracking(true);
  grid->setItemDelegate(new CardDelegate(grid));
  grid->setModel(model);
  model->setPixelRatio(devicePixelRatioF());
  connect(grid, &QListView::activated, this, [this](const QModelIndex& card) { activate(card); });
  grid->setContextMenuPolicy(Qt::CustomContextMenu);
  connect(grid, &QListView::customContextMenuRequested, this, [this, grid](const QPoint& at) { cardMenu(grid, at); });
  connect(grid->selectionModel(), &QItemSelectionModel::currentChanged, this, [this] { showSelection(); });
  return grid;
}

void LibraryDock::setLibrary(std::vector<std::filesystem::path> roots, std::filesystem::path cacheFolder) {
  const bool changed = roots != m_roots || cacheFolder != m_cacheFolder;
  m_roots            = std::move(roots);
  m_cacheFolder      = std::move(cacheFolder);
  if(m_roots.empty())
    m_status->setText(tr("There is no DAZ content library: add its folders in File › Preferences"));
  if(m_indexing)
    m_reindex = m_reindex || changed;  // the index under way is of the folders before
  else if((isVisible() && !m_started) || (m_started && changed))
    startIndex();
}

void LibraryDock::startIndex() {
  if(m_indexing || m_roots.empty())
    return;
  m_started = m_indexing = true;
  m_rescan->setEnabled(false);
  m_status->setText(tr("Indexing the content library..."));
  m_indexer.post([this, roots = m_roots, cache = m_cacheFolder, stop = m_stop.get_token()] {
    auto index = std::make_shared<const library::Index>(library::buildIndex(roots, cache, stop));
    if(index->stats.cancelled)
      return;
    const library::Index::Stats& stats = index->stats;
    LOGI(
        "Library: %zu files in %zu products, indexed in %.0f ms: %zu folders listed in %.0f ms, %zu of %zu manifests and %zu of "
        "%zu files' heads read anew in %.0f ms\n",
        index->files.size(), index->products.size(), stats.totalMs, stats.folders, stats.listMs, stats.manifestsRead,
        stats.manifests, stats.headsRead, stats.heads, stats.readMs);
    QMetaObject::invokeMethod(this, [this, index] { takeIndex(index); }, Qt::QueuedConnection);
  });
}

void LibraryDock::requestIndex() {
  if(!m_started)
    startIndex();
}

void LibraryDock::takeIndex(std::shared_ptr<const library::Index> index) {
  m_indexing = false;
  m_rescan->setEnabled(true);
  if(std::exchange(m_reindex, false)) {
    startIndex();  // of the folders as they are now
    return;
  }
  // a product's page stays open on the same product, if the new index has it
  if(m_product != library::kNoProduct) {
    const library::Product& open  = m_index->products[m_product];
    const auto              found = std::ranges::find_if(index->products, [&](const library::Product& product) {
      return product.name == open.name && product.manifest == open.manifest && product.root == open.root;
    });
    m_product = found == index->products.end() ? library::kNoProduct : uint32_t(found - index->products.begin());
  }
  m_index = std::move(index);
  if(m_indexListener)
    m_indexListener(m_index);
  m_search->setPlaceholderText(tr("Search %L1 products, %L2 files").arg(m_index->products.size()).arg(m_index->files.size()));
  const library::Index::Stats& stats = m_index->stats;
  m_status->setToolTip(tr("Indexed in %1 s: %L2 folders, %L3 product manifests and %L4 files no manifest describes; %L5 and %L6 "
                          "of them read anew, the rest kept from the last run")
                           .arg(stats.totalMs / 1000.0, 0, 'f', 1)
                           .arg(stats.folders)
                           .arg(stats.manifests)
                           .arg(stats.heads)
                           .arg(stats.manifestsRead)
                           .arg(stats.headsRead));
  if(m_product == library::kNoProduct)
    closeProduct();
  else
    openProduct(m_product);
}

void LibraryDock::refresh() {
  const bool        products = m_byProduct->isChecked();
  const std::string text     = m_search->text().toStdString();
  if(!m_index) {
    m_gridModel->show(nullptr, products, {});
    m_filesModel->show(nullptr, false, {});
    return;
  }
  const library::KindCounts counts = library::countKinds(*m_index, text, m_product);
  const bool                files  = !products || m_product != library::kNoProduct;
  m_kindList->item(kAllRow)->setText(tr("All (%L1)").arg(files ? counts.allFiles : counts.allProducts));
  for(size_t k = 0; k < library::kKindCount; ++k)
    m_kindList->item(int(k) + 1)
        ->setText(tr("%1 (%L2)").arg(kindText(library::Kind(k))).arg(files ? counts.files[k] : counts.products[k]));

  const library::Query query{.kinds = m_kinds, .text = text};
  if(m_product != library::kNoProduct) {
    std::vector<uint32_t> rows = library::findFiles(*m_index, query, m_product);
    m_status->setText(tr("%L1 of its %L2 files").arg(rows.size()).arg(m_index->products[m_product].files.size()));
    m_filesModel->show(m_index, false, std::move(rows));
  } else {
    // the same cards as before (back from a product's page) keep their place in the grid
    if(std::string shows = std::format("{}|{}|{}|{}", static_cast<const void*>(m_index.get()), m_kinds, products, text);
       shows != m_gridShows) {
      m_gridShows = std::move(shows);
      m_gridModel->show(m_index, products, products ? library::findProducts(*m_index, query) : library::findFiles(*m_index, query));
    }
    const int rows = m_gridModel->rowCount();
    m_status->setText(products ? tr("%L1 products").arg(rows) : tr("%L1 files").arg(rows));
  }
  showSelection();
}

void LibraryDock::openProduct(uint32_t product) {
  m_product                     = product;
  const library::Product& shown = m_index->products[product];
  m_productTitle->setText(textOf(shown.name));
  QStringList info;
  if(!shown.artist.empty())
    info.append(tr("by %1").arg(textOf(shown.artist)));
  if(!shown.token.empty())
    info.append(tr("%1 %2").arg(textOf(shown.store), textOf(shown.token)).trimmed());
  QStringList kinds;
  for(size_t k = 0; k < library::kKindCount; ++k)
    if(shown.kinds & library::kindBit(library::Kind(k)))
      kinds.append(kindText(library::Kind(k)));
  info.append(tr("%n file(s): %1", nullptr, int(shown.files.size())).arg(kinds.join(", ")));
  info.append(shown.manifest.empty() ? tr("No product's install metadata lists these files: they share a folder") :
                                       tr("Installed by %1").arg(textOf(shown.manifest)));
  m_productInfo->setText(info.join('\n'));
  m_productImage->clear();
  m_pages->setCurrentWidget(m_productPage);
  refresh();
  showProductPicture();
  m_files->scrollToTop();
}

void LibraryDock::closeProduct() {
  m_product = library::kNoProduct;
  m_pages->setCurrentWidget(m_grid);
  refresh();
}

void LibraryDock::showProductPicture() {
  if(!m_index || m_product == library::kNoProduct || !m_productImage->pixmap().isNull())
    return;
  const library::Product& shown = m_index->products[m_product];
  if(shown.image.empty()) {
    m_productImage->setText(tr("No picture"));
    return;
  }
  const QPixmap picture = m_thumbnails->find(QString::fromStdWString(m_index->onDisk(shown.root, shown.image).wstring()),
                                             kProductPicture, devicePixelRatioF());
  if(!picture.isNull())
    m_productImage->setPixmap(picture);
}

void LibraryDock::activate(const QModelIndex& card) {
  const auto* model = static_cast<const CardModel*>(card.model());
  if(!m_index || !card.isValid())
    return;
  if(model->products()) {
    openProduct(model->at(card.row()));
    return;
  }
  addSelected();
}

uint32_t LibraryDock::selectedFile() const {
  const QListView*  view  = m_product == library::kNoProduct ? m_grid : m_files;
  const auto*       model = static_cast<const CardModel*>(view->model());
  const QModelIndex card  = view->currentIndex();
  if(!m_index || !card.isValid() || model->products() || !view->selectionModel()->isSelected(card))
    return library::kNoProduct;
  return model->at(card.row());
}

void LibraryDock::showMaterials(const QString& text) {
  show();
  raise();
  m_kindList->setCurrentRow(kAllRow + 1 + int(library::Kind::Material));  // each kind's row after All's
  m_search->setText(text);
}

void LibraryDock::showSelection() {
  const uint32_t selected = selectedFile();
  if(selected == library::kNoProduct) {
    m_add->setEnabled(false);
    m_add->setText(tr("Add to scene"));
    m_add->setToolTip(tr("Select a figure, a prop, a set or a light preset to add it to the scene"));
    return;
  }
  const library::File& file = m_index->files[selected];
  if(putsOn(file.kind)) {
    m_add->setEnabled(true);
    m_add->setText(tr("Put on"));
    m_add->setToolTip(tr("Put %1 on the figure selected, where the Material tab asks (or double-click it)").arg(textOf(file.name)));
    return;
  }
  const bool adds  = library::addsToScene(file.kind);
  const bool shape = goesOnFigure(file.kind);  // put on the selected figure
  const bool off   = isWorn(file.kind) && m_worn && m_worn(file.path);
  m_add->setEnabled(adds || shape);
  m_add->setText(off ? tr("Take off figure") : shape ? tr("Put on figure") : tr("Add to scene"));
  m_add->setToolTip(adds ? tr("Add %1 to the scene, at its middle (or double-click it)").arg(textOf(file.name)) :
                    off ? tr("Take %1 off the figure the Wardrobe tab dresses (or double-click it)").arg(textOf(file.name)) :
                    shape ? tr("Put %1 on the figure the %2 tab edits (or double-click it)")
                                .arg(textOf(file.name), file.kind == library::Kind::Pose ? tr("Pose") :
                                                        isWorn(file.kind)                ? tr("Wardrobe") :
                                                                                           tr("Morphs")) :
                            tr("%1 goes on a figure: the Library can't put it on one yet").arg(textOf(file.name)));
}

bool LibraryDock::event(QEvent* event) {
  if(event->type() == QEvent::DevicePixelRatioChange) {
    m_gridModel->setPixelRatio(devicePixelRatioF());
    m_filesModel->setPixelRatio(devicePixelRatioF());
    m_grid->viewport()->update();
    m_files->viewport()->update();
  }
  return QDockWidget::event(event);
}

void LibraryDock::keyPressEvent(QKeyEvent* event) {
  if(event->key() == Qt::Key_Escape && m_product != library::kNoProduct) {
    closeProduct();
    return;
  }
  QDockWidget::keyPressEvent(event);
}

void LibraryDock::cardMenu(QListView* view, const QPoint& at) {
  const QModelIndex card  = view->indexAt(at);
  const auto*       model = static_cast<const CardModel*>(view->model());
  if(!m_index || !card.isValid())
    return;
  view->setCurrentIndex(card);
  QMenu menu;
  if(model->products()) {
    const uint32_t product = model->at(card.row());
    menu.addAction(tr("Open"), this, [this, product] { openProduct(product); });
  } else {
    const library::File& file  = m_index->files[model->at(card.row())];
    const bool           shape = goesOnFigure(file.kind);
    const bool           off   = isWorn(file.kind) && m_worn && m_worn(file.path);
    QAction*             adder = menu.addAction(putsOn(file.kind) ? tr("Put on") :
                                                off               ? tr("Take off figure") :
                                                shape             ? tr("Put on figure") :
                                                                    tr("Add to scene"),
                                                this, [this] { addSelected(); });
    adder->setEnabled(library::addsToScene(file.kind) || shape || putsOn(file.kind));
    if(isWorn(file.kind))  // a prop of its own, as Shift adds it
      menu.addAction(tr("Add to scene as a prop"), this, [this, path = file.path, kind = file.kind, name = file.name] {
        m_addToScene(path, kind, true);
        m_status->setText(tr("Adding %1 to the scene...").arg(textOf(name)));
      });
    if(m_product == library::kNoProduct && file.product != library::kNoProduct)
      menu.addAction(tr("Open its product"), this, [this, product = file.product] { openProduct(product); });
  }
  menu.exec(view->viewport()->mapToGlobal(at));
}

void LibraryDock::showNote(const QString& text) {
  m_status->setText(text);
}

void LibraryDock::addSelected() {
  const uint32_t selected = selectedFile();
  if(selected == library::kNoProduct)
    return;
  const library::File& file = m_index->files[selected];
  if(putsOn(file.kind)) {
    m_status->setText(m_putOn(file));
    return;
  }
  // Shift: what a figure wears goes into the scene as a prop of its own (a hat on a table)
  const bool alone = isWorn(file.kind) && (QGuiApplication::keyboardModifiers() & Qt::ShiftModifier);
  const bool shape = goesOnFigure(file.kind) && !alone;
  if(!library::addsToScene(file.kind) && !shape && !alone) {
    m_status->setText(
        tr("%1 is %2: it goes on a figure, which the Library can't do yet").arg(textOf(file.name), kindText(file.kind).toLower()));
    return;
  }
  const bool off = !alone && isWorn(file.kind) && m_worn && m_worn(file.path);
  m_addToScene(file.path, file.kind, alone);
  m_status->setText(off   ? tr("Taking %1 off the figure...").arg(textOf(file.name)) :
                    shape ? tr("Putting %1 on the figure...").arg(textOf(file.name)) :
                            tr("Adding %1 to the scene...").arg(textOf(file.name)));
  showSelection();
}

}  // namespace fv::app
