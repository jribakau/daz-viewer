// The World tab's plants (world_panel.hpp): the old WorldPanel.svelte's Plants sections and the kit's
// download (backdropKit.svelte.ts).

#include "app/folders.hpp"
#include "app/section.hpp"
#include "app/world_panel.hpp"
#include "engine/session/session.hpp"

#include <nvutils/logger.hpp>

#include <QCoreApplication>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QPushButton>
#include <QStandardPaths>
#include <QTimer>
#include <QVBoxLayout>

namespace fv::app {

namespace {

using scene::Backdrop;
using Kind  = Backdrop::Kind;
using Stand = session::PlantsInfo::Stand;

/// Where the old app kept the kit: the repository's assets/backdrop above the app, else the user's own
/// assets folder (the old app's app_local_data_dir/assets)
constexpr char kKitFolder[]    = "assets/backdrop";
constexpr char kAssetsFolder[] = "assets";
constexpr char kKitName[]      = "backdrop";
/// Mature woods' grown firs: fir_tree_01's 14 m variant and its maps, fetched the first time they are asked for
constexpr int kMatureMb = 160;
/// About how much the kit is, to download once
constexpr int kKitMb = 540;
/// --plants' run: how often it looks whether its step is done, ms; how many times thicker it plants the second
/// time; how long it waits for each cut before it says so, ms
constexpr int    kExercisePollMs    = 100;
constexpr double kExerciseThicker   = 1.5;
constexpr int    kExerciseLongestMs = 120000;

const Range kSize{.min = Backdrop::kSize.from, .max = Backdrop::kSize.to, .step = 5.0, .decimals = 0, .unit = " m"};
const Range kDensity{.min = Backdrop::kDensity.from, .max = Backdrop::kDensity.to, .step = 0.05, .decimals = 2, .unit = QString::fromUtf8("×")};

QLabel* hint() {
  auto* label = new QLabel;
  label->setWordWrap(true);
  label->setForegroundRole(QPalette::PlaceholderText);
  return label;
}

/// The kit's folder: the repository's, or the user's own assets'
std::filesystem::path kitFolder() {
  const std::filesystem::path app = QCoreApplication::applicationDirPath().toStdWString();
  if(std::filesystem::path found = findFolderAbove(app, kKitFolder); !found.empty())
    return found;
  if(std::filesystem::path assets = findFolderAbove(app, kAssetsFolder); !assets.empty())
    return assets / kKitName;
  const QString local = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
  return local.isEmpty() ? std::filesystem::path() : std::filesystem::path(local.toStdWString()) / kAssetsFolder / kKitName;
}

}  // namespace

void WorldPanel::addPlants(QVBoxLayout* column) {
  m_session.setKitFolder(kitFolder());
  m_session.setPlantsListener([this] { plantsChanged(); });
  m_plants = new Section(tr("Plants"), QStringLiteral("world.plants"));
  column->addWidget(m_plants);
  QFormLayout* form   = m_plants->form();
  const auto   land   = [this] { return shown().kind == Kind::Meadow || shown().kind == Kind::Forest; };
  const auto   planet = [this] { return shown().isPlanet(); };
  const auto   ready  = [this] {
    const session::PlantsInfo info = m_session.plants();
    return info.kit.ready && !m_download.state().running;
  };

  // the kit: there, being fetched, or to fetch
  m_kitHint = hint();
  form->addRow(m_kitHint);
  auto* buttons = new QWidget;
  auto* row     = new QHBoxLayout(buttons);
  row->setContentsMargins(0, 0, 0, 0);
  m_fetch = new QPushButton;
  m_fetch->setToolTip(
      tr("Fetch the grass, flowers, ferns, bushes, trees, rocks and ground from polyhaven.com into the "
         "app's assets folder"));
  connect(m_fetch, &QPushButton::clicked, this, [this] { fetchKit(false); });
  m_cancel = new QPushButton(tr("Cancel"));
  m_cancel->setToolTip(tr("Stops the download: what it fetched is kept, and the next one fetches only the rest"));
  connect(m_cancel, &QPushButton::clicked, this, [this] { m_download.cancel(); });
  row->addWidget(m_fetch);
  row->addWidget(m_cancel);
  row->addStretch();
  form->addRow(buttons);

  // how it is planted, once the plants are there
  m_controls.slider(
      form, tr("Size"),
      tr("How far across the thick grass and the flowers or ferns are, round the figures and round wherever the camera "
         "stands; beyond it, thinner grass carries on. Trees, bushes and rocks stand where they are. Thick grass further "
         "out costs a little of each frame"),
      kSize, [this] { return shown().size; }, [this](double v) { changeLand([v](Backdrop& b) { b.size = v; }); }, ready);
  m_controls.slider(
      form, tr("Density"), tr("How thickly it is planted: 1 as designed"), kDensity, [this] { return shown().density; },
      [this](double v) { changeLand([v](Backdrop& b) { b.density = v; }); }, ready);
  m_controls.toggle(
      form, tr("Mature woods"),
      tr("Old firs of 14 to 21 m among the young ones of the near woods. Each is millions of triangles: frames in the woods "
         "take longer, and the first time they are downloaded from Poly Haven (%1 MB)")
          .arg(kMatureMb),
      [this] { return shown().mature; },
      [this](bool on) {
        if(on && !m_session.plants().kit.mature) {
          m_matureAsked = true;  // set once its firs are there
          fetchKit(true);
          return;
        }
        change([on](Backdrop& b) { b.mature = on; });
      },
      [ready, land] { return ready() && land(); });
  m_controls.toggle(
      form, tr("Grass shadows"),
      tr("The grass's blades shade each other in the sun, darker low in a meadow. Off: they cast no shadows, and a meadow "
         "draws faster; the trees' shadows still fall on the grass, and light bouncing between the blades still shades it "
         "some"),
      [this] { return m_grassShadows && m_grassShadows(); },
      [this](bool on) {
        if(m_setGrassShadows)
          m_setGrassShadows(on);
      },
      [ready, planet] { return ready() && planet(); });
  m_plantsHint = hint();
  form->addRow(m_plantsHint);

  m_controls.onRefresh([this, land, planet] {
    const bool shownHere = land() || planet();
    m_plants->setVisible(shownHere);
    if(!shownHere)
      return;
    const session::PlantsInfo info  = m_session.plants();
    const KitDownload::State& fetch = m_download.state();
    QString                   kitText;
    if(fetch.running)
      kitText = tr("Downloading %1: %2")
                    .arg(fetch.mature ? tr("the grown firs") : tr("the plants"))
                    .arg(QString::fromStdString(plants::progressText(fetch.progress)));
    else if(!info.kit.ready) {
      if(info.kit.stale)
        kitText = planet() ? tr("The planet is bare: the plants need bringing up to date for this version of the app. What is "
                                "already downloaded is kept: only what is new is fetched.") :
                             tr("The plants need bringing up to date for this version of the app. What is already downloaded "
                                "is kept: only what is new is fetched.");
      else
        kitText = planet() ?
                      tr("The planet is bare. Its plants are not part of the app: they are Poly Haven's (free, CC0), about "
                         "%1 MB to download once. With them its climate plants it: fir and pine woods where it is wet, "
                         "grass and leafy trees, a dry steppe of bushes, lone pines and thorn trees, quiver trees, "
                         "succulents and boulders in the desert, stones and low bushes in the cold.")
                          .arg(kKitMb) :
                      tr("The plants are not part of the app: they are Poly Haven's (free, CC0), about %1 MB to download "
                         "once.")
                          .arg(kKitMb);
    }
    if(!fetch.running && !fetch.error.empty())
      kitText += (kitText.isEmpty() ? QString() : QStringLiteral(" "))
                 + tr("The download stopped: %1. What it fetched is kept.").arg(QString::fromStdString(fetch.error));
    if(!info.error.empty() && info.kit.ready)
      kitText += (kitText.isEmpty() ? QString() : QStringLiteral(" "))
                 + tr("The plants could not all be read: %1").arg(QString::fromStdString(info.error));
    m_kitHint->setText(kitText);
    m_kitHint->setVisible(!kitText.isEmpty());
    m_fetch->setText(info.kit.stale ? tr("Update the plants") : tr("Download the plants"));
    m_fetch->setVisible(!fetch.running && !info.kit.ready);
    m_cancel->setVisible(fetch.running);
    QString plantsText;
    if(info.kit.ready && !fetch.running) {
      const QString count = QLocale(QLocale::English).toString(qulonglong(info.plants));
      switch(info.stand) {
        case Stand::Reading:
        case Stand::Planting:
          plantsText = tr("Planting…");
          break;
        case Stand::Ready:
          plantsText = planet() ? tr("%1 plants round the camera, by the climate there, planted in %2 ms. From far off a wood "
                                     "is the colour of its ground. Nothing sways in the wind yet.")
                                      .arg(count)
                                      .arg(info.plantMs, 0, 'f', 0) :
                                  tr("%1 plants, planted in %2 ms. The floor gives way to the %3's own ground.")
                                      .arg(count)
                                      .arg(info.plantMs, 0, 'f', 0)
                                      .arg(shown().kind == Kind::Forest ? tr("forest") : tr("meadow"));
          break;
        default:
          break;
      }
    }
    m_plantsHint->setText(plantsText);
    m_plantsHint->setVisible(!plantsText.isEmpty());
  });
}

void WorldPanel::fetchKit(bool mature) {
  m_download.start(m_session.kitFolder(), mature, [this](bool whole) {
    // read again as it is now, whole or not (a stopped fetch leaves the kit it had)
    m_session.kitChanged();
    if(whole && std::exchange(m_matureAsked, false))
      change([](Backdrop& b) { b.mature = true; });
    m_matureAsked = false;
    m_controls.refresh();
  });
  m_controls.refresh();
}

void WorldPanel::plantsChanged() {
  m_controls.refresh();
}

void WorldPanel::setGrassShadows(std::function<bool()> get, std::function<void(bool)> set) {
  m_grassShadows    = std::move(get);
  m_setGrassShadows = std::move(set);
  m_controls.refresh();
}

void WorldPanel::exercisePlantsWhenReady() {
  auto*      timer   = new QTimer(this);
  auto       step    = std::make_shared<int>(0);
  auto       asked   = std::make_shared<std::chrono::steady_clock::time_point>(std::chrono::steady_clock::now());
  auto       before  = std::make_shared<uint64_t>(0);
  auto       density = std::make_shared<double>(0.0);
  const auto msSince = [](std::chrono::steady_clock::time_point at) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - at).count();
  };
  connect(timer, &QTimer::timeout, this, [this, timer, step, asked, before, density, msSince] {
    const session::PlantsInfo info = m_session.plants();
    const auto                done = [&] {
      timer->stop();
      timer->deleteLater();
    };
    if(msSince(*asked) > kExerciseLongestMs) {
      LOGW("Plants: nothing planted within %d s (%s)\n", kExerciseLongestMs / 1000,
           info.kit.ready ? "the kit is there" : "no kit: World > Plants > Download the plants");
      done();
      return;
    }
    if(info.stand == Stand::Missing) {
      LOGW("Plants: no kit in %s: the backdrop stands bare\n", m_session.kitFolder().string().c_str());
      done();
      return;
    }
    if(info.stand != Stand::Ready || info.plants == 0)
      return;
    switch(*step) {
      case 0:
        LOGI(
            "Plants: %llu plants in %llu instances, planted in %.0f ms (%.0f ms after the run began); the kit's plants read in %.0f "
            "ms, %.0f MB of meshes and %.0f MB of images\n",
            (unsigned long long)info.plants, (unsigned long long)info.instances, info.plantMs, msSince(*asked),
            info.readMs, double(info.meshBytes) / 1e6, double(info.imageBytes) / 1e6);
        *before  = info.plants;
        *density = shown().density;
        *asked   = std::chrono::steady_clock::now();
        change([](Backdrop& b) { b.density = std::min(b.density * kExerciseThicker, Backdrop::kDensity.to); });
        ++*step;
        break;
      case 1:
        if(info.plants == *before)
          return;
        LOGI("Plants: planted again %.2f times as thick: %llu plants, the cut in %.0f ms, drawn %.0f ms after it was asked\n",
             shown().density / *density, (unsigned long long)info.plants, info.plantMs, msSince(*asked));
        *asked = std::chrono::steady_clock::now();
        change([density](Backdrop& b) { b.density = *density; });
        ++*step;
        break;
      case 2:
        if(info.plants != *before)
          return;
        LOGI("Plants: as it was again: %llu plants, the cut in %.0f ms, %.0f ms after it was asked\n",
             (unsigned long long)info.plants, info.plantMs, msSince(*asked));
        [[fallthrough]];
      default:
        done();
    }
  });
  timer->start(kExercisePollMs);
}

}  // namespace fv::app
