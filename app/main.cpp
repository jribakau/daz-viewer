// Figure Viewer: the Qt app, with the engine in-process.

#include "app/animation_panel.hpp"
#include "app/crash_log.hpp"
#include "app/display_menu.hpp"
#include "app/drag_steps.hpp"
#include "app/sky_compare.hpp"
#include "app/weather_smoke.hpp"
#include "app/viewport_widget.hpp"
#include "app/frame_sequence.hpp"
#include "app/image_render.hpp"
#include "app/image_saver.hpp"
#include "app/main_window.hpp"
#include "app/world_panel.hpp"
#include "app/model_exporter.hpp"
#include "app/preferences.hpp"
#include "app/render_panel.hpp"
#include "app/turntable.hpp"
#include "app/viewport_overlays.hpp"
#include "engine/render/device.hpp"

#include <nvutils/logger.hpp>

#include <QApplication>
#include <QCommandLineParser>
#include <QMessageBox>
#include <QTimer>

#include <atomic>
#include <memory>

namespace {
// What the log saw at error level, from any thread: --smoke fails on it (validation errors among it)
std::atomic<int> s_loggedErrors{0};
// How long a --smoke run waits for --save-image's file past its end before it closes anyway: a picture
// is read back and written in well under a second, so only a viewport that failed first takes this
constexpr int kSaveImageWaitMs = 30000;
// --turntable's frames: a quarter turn each, few enough for a smoke run to refine each still
constexpr uint32_t kSmokeTurntableFrames = 4;
// How long a --smoke run waits for --turntable's frames past its end: each refined to its still first
constexpr int kTurntableWaitMs = 120000;
// --frames' frames: the timeline's first few, each refined to its still
constexpr uint32_t kSmokeFrames = 4;
// How long a --smoke run waits for --frames' frames past its end: each refined to its still first, a
// figure reshaped before it (the turntable's wait, which turns no figure, and as long)
constexpr int kFramesWaitMs = 120000;
// --render-image's size when --render-size doesn't give one: larger than a smoke run's window in both
// sides, so the picture is drawn at a size of its own, and small enough to refine in seconds
constexpr QSize kSmokeRenderSize{1280, 720};
// How long a --smoke run waits for --render-image's picture past its end: refined to its still first
constexpr int kRenderWaitMs = 120000;
}  // namespace

int main(int argc, char* argv[]) {
  // the settings' names first: the interface's size (File › Preferences) is read before the app is made,
  // as Qt takes its scale then
  QApplication::setOrganizationName("Figure Viewer");
  QApplication::setApplicationName("Figure Viewer");
  fv::app::applyInterfaceScale();
  QApplication app(argc, argv);

  QCommandLineParser parser;
  parser.addHelpOption();
  const QCommandLineOption validation("validation", "The Vulkan validation layer on (always on in a Debug build).");
  const QCommandLineOption smoke("smoke",
                                 "An unattended run: the window opens behind the others without taking the focus, "
                                 "errors go to the log rather than a dialog, and it closes after <ms> milliseconds, "
                                 "exiting with 1 if anything logged an error.",
                                 "ms");
  const QCommandLineOption sceneFile("scene",
                                     "Open a .gltf, .glb or .fvscene once the window is up. Give it again to open more, in "
                                     "order: a glTF opened after a .fvscene keeps its view.",
                                     "file");
  const QCommandLineOption saveImage("save-image",
                                     "With --smoke: at its end, save the picture to <file> (.png, .jpg or .exr) as File > "
                                     "Save Image does, and close once it is written. Give it again to save more.",
                                     "file");
  const QCommandLineOption timeEdit("time-edit",
                                    "Once the scene opened is drawn, move a prop up a centimetre and undo it, each drawn, "
                                    "then close: the log says how long each took (Debug › Time an edit).");
  const QCommandLineOption pickAt("pick",
                                  "Once the scene opened is drawn, select what is under <u,v> in the view (fractions of its "
                                  "width and height from its top left corner) as a click there does, and say in the log "
                                  "what it selected: the outline is then drawn for the rest of the run.",
                                  "u,v");
  const QCommandLineOption addDaz("add-daz",
                                  "Once the window is up, add the DAZ content library's file at library path <file> (a "
                                  "figure, a prop, a set, a light preset) to the scene, as the Library's Add to scene does. "
                                  "Give it again to add more.",
                                  "file");
  const QCommandLineOption materialPreset("material-preset",
                                          "Once the scene opened is drawn, put the DAZ material preset at library path "
                                          "<file> on its first DAZ figure as the Library does (where it lands), then set a "
                                          "value of its first surface and undo it, each said in the log.",
                                          "file");
  const QCommandLineOption wear("wear",
                                "Once the scene opened is drawn, show the Wardrobe tab and put the DAZ content library's "
                                "file at library path <file> (clothing, shoes, a hair) on its first DAZ figure as the "
                                "Library does, then hide it, undo that, take it off and undo that, each said in the log.",
                                "file");
  const QCommandLineOption library("library",
                                   "Show the Library, in an unattended run too (which hides it): it indexes the content "
                                   "library and draws its cards.");
  const QCommandLineOption dial("dial",
                                "Once the scene opened is drawn, select its first DAZ figure and set its dial <name=value> "
                                "(a dial's name, id or file name) as the Morphs tab does; the log says how long its reshape "
                                "and its drawing took.",
                                "name=value");
  const QCommandLineOption pose("pose",
                                "Once the scene opened is drawn, show the Pose tab, pick a bone of its first DAZ figure as "
                                "the tab does (its gizmo drawn) and set a channel of it, <bone/kind/axis=value> (kind rotation, "
                                "translation or scale; axis x, y, z or general); the log says how long its reshape and its "
                                "drawing took.",
                                "bone/kind/axis=value");
  const QCommandLineOption exportGlb("export-glb",
                                     "Once the scene opened is drawn, export it whole to <file> as File > Export glTF does, "
                                     "say in the log what came of it; with --smoke, close once its time is up and the "
                                     "file is written.",
                                     "file");
  const QCommandLineOption stats("stats",
                                 "Show the performance stats for the run (View > Performance stats, with the function "
                                 "times), and say in the log what they came to as the window closes.");
  const QCommandLineOption grid("grid", "Draw the ground grid for the run (View > Grid), not kept in the settings.");
  const QCommandLineOption liveHair("live-hair",
                                    "Draw dForce hair as it settles for the run (the Render tab's Show hair settling), not kept "
                                    "in the settings; the log says what its frames took once it has settled.");
  const QCommandLineOption readout("readout",
                                   "Once the scene opened is drawn, read the pixel under <u,v> (fractions of the view from its "
                                   "top left corner) as View > Pixel readout does, and say in the log what its card says.",
                                   "u,v");
  const QCommandLineOption turntable("turntable",
                                     QString("Once the scene opened is drawn, save a turntable of %1 frames into <folder> as PNGs, as File > Save Turntable "
                                             "does, and say in the log what came of it; with --smoke, close once its time is up and the frames are saved.")
                                         .arg(kSmokeTurntableFrames),
                                     "folder");
  const QCommandLineOption dragSteps("drag-steps",
                                     "Once the scene opened is drawn, drag a dial of its first DAZ figure, a bone of it, the "
                                     "bone again once the polish after that is due, its first material's roughness, move it, "
                                     "then hide it and show it again, each <n> steps that "
                                     "wait for the one before to be drawn, as the tabs drag them; the log says how soon each was "
                                     "drawn after it was set.",
                                     "n");
  const QCommandLineOption display("display",
                                   "Draw the run in View > Display's <mode> (shaded, clay, wireframe, normals, exposure, "
                                   "material, object, density, facing, time or samples), not kept in the settings; the log "
                                   "says once it is drawn, and what its legend says as the window closes.",
                                   "mode");
  const QCommandLineOption cameras("cameras",
                                   "Once the scene opened is drawn, add a camera from the view and a spot light, look through "
                                   "the camera and orbit it (moving it), lift the lamps by the light mix, lock the camera and "
                                   "orbit again (holding it), go back to the free view and undo it all, each said in the log; "
                                   "the markers are drawn meanwhile.");
  const QCommandLineOption worldRun("world",
                                    "Once the scene opened stands on a planet (World > Backdrop > Planet; samples/00.fvscene's), "
                                    "list Go to's places, go to the furthest and back, draw its map, add a body and take it "
                                    "off and calm its sea, each said in the log with how the planet was made and drawn.");
  const QCommandLineOption plantsRun("plants",
                                     "Once the scene opened's backdrop is planted (a meadow, a forest, a planet's biomes: World > "
                                     "Plants, with the kit downloaded), say in the log how many plants stand and how long they "
                                     "took to read and plant, then plant it again thicker and as it was, each timed.");
  const QCommandLineOption play("play",
                                "Play what moves in the scene opened (a model's clip, a DAZ animation, keys) for the run, "
                                "and say in the log, as the window closes, how many of its frames were drawn a second.");
  const QCommandLineOption animation("animation",
                                     "Once the scene opened is drawn, put the DAZ animation at library path <file> on its "
                                     "first DAZ figure, playing, as the Animation tab's Import does (one made for another "
                                     "Genesis is fitted to it).",
                                     "file");
  const QCommandLineOption frames("frames",
                                  QString("Once the scene opened is drawn and something in it moves, save the timeline's first "
                                          "%1 frames into <folder> as PNGs, as File > Save Animation Frames does, and say in "
                                          "the log what came of it; with --smoke, close once its time is up and the frames "
                                          "are saved.")
                                      .arg(kSmokeFrames),
                                  "folder");
  const QCommandLineOption renderImage("render-image",
                                       "Once the scene opened is drawn, render the picture at a size of its own (--render-size) "
                                       "to <file> (.png, .jpg or .exr) as File > Render Image does, and say in the log what "
                                       "came of it; with --smoke, close once its time is up and the file is written.",
                                       "file");
  const QCommandLineOption renderSize("render-size",
                                      QString("--render-image's size, <width>x<height> (%1x%2 when not given).")
                                          .arg(kSmokeRenderSize.width())
                                          .arg(kSmokeRenderSize.height()),
                                      "WxH");

  const QCommandLineOption skyCompare("sky-compare",
                                      "Once the scene opened is drawn, time its still refining under its own light (a physical "
                                      "sky's), then under the Studio environment put on in its place, and undo that; the log says "
                                      "how long each took and what a sample of each cost the GPU.");
  const QCommandLineOption walk("walk",
                                "Once the scene opened is drawn, walk its first DAZ figure by the keys as View > Walk the "
                                "figure does (ahead, then a light run curving right, then standing at ease), stop and undo "
                                "it; the log says how far it went and how many frames were drawn a second.");
  const QCommandLineOption weather("weather",
                                   "Once the scene opened is drawn and its first still refined, put haze, rain, a wet floor and "
                                   "rain on its first DAZ figure's skin on (each an undo step), say in the log what a sample costs "
                                   "the GPU with them and what the rain left on the skin, then undo them.");
  parser.addOptions({validation, smoke,      sceneFile,      saveImage, timeEdit,  pickAt,    addDaz, library,
                     dial,       pose,       materialPreset, wear,      exportGlb, stats,     grid,   readout,
                     turntable,  dragSteps,  display,        cameras,   play,      animation, frames, renderImage,
                     renderSize, skyCompare, weather,        liveHair,  worldRun,  plantsRun, walk});

  parser.process(app);

  [[maybe_unused]] const auto errorCount =
      nvutils::Logger::getInstance().addLogObserver([](nvutils::Logger::LogLevel level, const std::string&) {
        if(level == nvutils::Logger::LogLevel::eERROR)
          s_loggedErrors.fetch_add(1, std::memory_order_relaxed);
      });

#ifdef NDEBUG
  const bool validate = parser.isSet(validation);
#else
  const bool validate = true;
#endif
  const bool unattended = parser.isSet(smoke);
  // an unattended run's log file is written line by line, and a crash says in it where it was: a run that
  // crashes keeps what it said up to there
  if(unattended) {
    nvutils::Logger::getInstance().setFileFlush(true);
    fv::app::logCrashes();
  }
  // what stops the app before it can run: a dialog, or the log on an unattended run, with no one to
  // close the dialog
  auto stopWith = [&](const QString& error, QWidget* parent) {
    if(unattended)
      LOGE("%s\n", error.toStdString().c_str());
    else
      QMessageBox::critical(parent, QApplication::applicationName(), error);
    return 1;
  };

  fv::render::Device device;
  if(const std::string error = device.init({.validation = validate}); !error.empty())
    return stopWith(QString::fromStdString(error), nullptr);

  int code = 0;
  {
    fv::app::MainWindow window(device);
    if(unattended)
      window.showUnattended();
    else
      window.show();
    if(const QString error = window.startViewport(); !error.isEmpty())
      return stopWith(error, &window);
    if(parser.isSet(liveHair))
      window.renderPanel().showLiveHairForRun();  // before the scene opens: its hair's first settle is drawn so
    if(parser.isSet(play))
      window.animationPanel().playForRun();  // before the scene opens: it plays as it does
    for(const QString& file : parser.values(sceneFile))
      window.open(file);
    if(parser.isSet(timeEdit))
      window.timeEditOnceDrawn();
    if(parser.isSet(dragSteps))
      new fv::app::DragSteps(window.session(), parser.value(dragSteps).toInt(), &window);
    if(parser.isSet(skyCompare))
      if(auto* view = window.findChild<fv::app::ViewportWidget*>())
        new fv::app::SkyCompare(window.session(), view->viewport(), &window);
    if(parser.isSet(weather))
      if(auto* view = window.findChild<fv::app::ViewportWidget*>())
        new fv::app::WeatherSmoke(window.session(), view->viewport(), &window);
    if(parser.isSet(pickAt)) {
      const QStringList at = parser.value(pickAt).split(',');
      bool              u = false, v = false;
      if(at.size() == 2)
        window.pickWhenDrawn({at[0].toFloat(&u), at[1].toFloat(&v)});
      if(!u || !v)
        return stopWith(QString("--pick takes u,v: two fractions of the view, as 0.5,0.5 for its centre"), &window);
    }
    if(parser.isSet(library))
      window.showLibrary();
    if(parser.isSet(dial)) {
      const QString text   = parser.value(dial);
      const auto    equals = text.lastIndexOf('=');
      bool          number = false;
      const float   value  = equals > 0 ? text.mid(equals + 1).toFloat(&number) : 0.0f;
      if(!number)
        return stopWith(QString("--dial takes name=value: a dial's name and a number, as \"Proportion Height=0.5\""), &window);
      window.setDialWhenDrawn(text.left(equals).toStdString(), value);
    }
    if(parser.isSet(pose)) {
      const QString     text   = parser.value(pose);
      const auto        equals = text.lastIndexOf('=');
      const QStringList parts  = equals > 0 ? text.left(equals).split('/') : QStringList();
      bool              number = false;
      const float       value  = equals > 0 ? text.mid(equals + 1).toFloat(&number) : 0.0f;
      if(!number || parts.size() != 3)
        return stopWith(QString("--pose takes bone/kind/axis=value: a bone, its channel and a number, as \"l_upperarm/rotation/z=-60\""),
                        &window);
      window.setPoseWhenDrawn(parts[0].toStdString(), parts[1].toStdString(), parts[2].toStdString(), value);
    }
    if(parser.isSet(stats))
      window.overlays().showStatsForRun();
    if(parser.isSet(grid))
      window.overlays().showGridForRun();
    if(parser.isSet(display)) {
      const std::optional<fv::render::DisplayMode> mode = fv::render::displayModeOf(parser.value(display).toStdString());
      if(!mode)
        return stopWith(QString("--display takes a mode: shaded, clay, wireframe, normals, exposure, material, object, "
                                "density, facing, time or samples"),
                        &window);
      window.displayMenu().showForRun(*mode);
    }
    if(parser.isSet(readout)) {
      const QStringList at = parser.value(readout).split(',');
      bool              u = false, v = false;
      if(at.size() == 2)
        window.overlays().readOnceDrawn({at[0].toFloat(&u), at[1].toFloat(&v)});
      if(!u || !v)
        return stopWith(QString("--readout takes u,v: two fractions of the view, as 0.5,0.5 for its centre"), &window);
    }
    if(parser.isSet(exportGlb))
      window.exportWhenDrawn(parser.value(exportGlb));
    if(parser.isSet(turntable))
      window.turntable().startWhenDrawn(parser.value(turntable), kSmokeTurntableFrames);
    if(parser.isSet(materialPreset))
      window.putMaterialPresetWhenDrawn(parser.value(materialPreset));
    if(parser.isSet(wear))
      window.wearWhenDrawn(parser.value(wear));
    if(parser.isSet(cameras))
      window.camerasWhenDrawn();
    if(parser.isSet(walk))
      window.walkWhenDrawn();
    if(parser.isSet(worldRun))
      window.worldPanel().exerciseWhenReady();
    if(parser.isSet(plantsRun))
      window.worldPanel().exercisePlantsWhenReady();
    if(parser.isSet(animation))
      window.animationPanel().putAnimationWhenDrawn(parser.value(animation));
    if(parser.isSet(frames))
      window.frameSequence().startWhenDrawn(parser.value(frames), kSmokeFrames);
    if(parser.isSet(renderImage)) {
      QSize size = kSmokeRenderSize;
      if(parser.isSet(renderSize)) {
        const QStringList sides = parser.value(renderSize).split('x');
        bool              w = false, h = false;
        if(sides.size() == 2)
          size = QSize(sides[0].toInt(&w), sides[1].toInt(&h));
        if(!w || !h || size.width() <= 0 || size.height() <= 0)
          return stopWith(QString("--render-size takes <width>x<height>, as 1920x1080"), &window);
      }
      window.imageRender().renderWhenDrawn(parser.value(renderImage), size);
    }
    for(const QString& file : parser.values(addDaz))
      window.addDazAsset(file);
    if(parser.isSet(smoke) && parser.isSet(saveImage)) {
      fv::app::ImageSaver& saver = window.imageSaver();
      const QStringList    files = parser.values(saveImage);
      QObject::connect(&saver, &fv::app::ImageSaver::finished, &window, [&window, left = files.size()]() mutable {
        if(--left == 0)
          window.close();
      });
      QTimer::singleShot(parser.value(smoke).toInt(), &saver, [&saver, files] {
        for(const QString& file : files)
          saver.save(file);
      });
      QTimer::singleShot(parser.value(smoke).toInt() + kSaveImageWaitMs, &window, [&window] {
        LOGE("Save Image: the picture wasn't saved in time\n");
        window.close();
      });
    } else if(parser.isSet(smoke)
              && (parser.isSet(exportGlb) || parser.isSet(turntable) || parser.isSet(frames) || parser.isSet(renderImage))) {
      // it closes once its time is up and what it exports is written, whichever comes last; a scene that
      // never draws, past its wait
      const auto waiting = std::make_shared<int>(1);
      const auto done    = [&window, waiting] {
        if(--*waiting == 0)
          window.close();
      };
      const int ms = parser.value(smoke).toInt();
      if(parser.isSet(exportGlb)) {
        ++*waiting;
        QObject::connect(&window.modelExporter(), &fv::app::ModelExporter::finished, &window, done);
        QTimer::singleShot(ms + kSaveImageWaitMs, &window, [&window] {
          LOGE("Export glTF: the scene wasn't exported in time\n");
          window.close();
        });
      }
      if(parser.isSet(turntable)) {
        ++*waiting;
        QObject::connect(&window.turntable(), &fv::app::Turntable::finished, &window, done);
        QTimer::singleShot(ms + kTurntableWaitMs, &window, [&window] {
          LOGE("Turntable: its frames weren't saved in time\n");
          window.close();
        });
      }
      if(parser.isSet(frames)) {
        ++*waiting;
        QObject::connect(&window.frameSequence(), &fv::app::FrameSequence::finished, &window, done);
        QTimer::singleShot(ms + kFramesWaitMs, &window, [&window] {
          LOGE("Animation frames: they weren't saved in time\n");
          window.close();
        });
      }
      if(parser.isSet(renderImage)) {
        ++*waiting;
        QObject::connect(&window.imageRender(), &fv::app::ImageRender::finished, &window, done);
        QTimer::singleShot(ms + kRenderWaitMs, &window, [&window] {
          LOGE("Render image: the picture wasn't saved in time\n");
          window.close();
        });
      }
      QTimer::singleShot(ms, &window, done);
    } else if(parser.isSet(smoke))
      QTimer::singleShot(parser.value(smoke).toInt(), &window, &QWidget::close);
    code = QApplication::exec();
  }  // the window, and with it the viewport's render thread, goes before the device
  device.deinit();

  if(parser.isSet(smoke) && s_loggedErrors.load() > 0)
    return 1;
  return code;
}
