// Figure Viewer: the Qt app, with the engine in-process.

#include "app/image_saver.hpp"
#include "app/main_window.hpp"
#include "engine/render/device.hpp"

#include <nvutils/logger.hpp>

#include <QApplication>
#include <QCommandLineParser>
#include <QMessageBox>
#include <QTimer>

#include <atomic>

namespace {
// What the log saw at error level, from any thread: --smoke fails on it (validation errors among it)
std::atomic<int> s_loggedErrors{0};
// How long a --smoke run waits for --save-image's file past its end before it closes anyway: a picture
// is read back and written in well under a second, so only a viewport that failed first takes this
constexpr int kSaveImageWaitMs = 30000;
}  // namespace

int main(int argc, char* argv[]) {
  QApplication app(argc, argv);
  QApplication::setOrganizationName("Figure Viewer");
  QApplication::setApplicationName("Figure Viewer");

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
  parser.addOptions({validation, smoke, sceneFile, saveImage, timeEdit, pickAt, addDaz, library, dial, pose});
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
    for(const QString& file : parser.values(sceneFile))
      window.open(file);
    if(parser.isSet(timeEdit))
      window.timeEditOnceDrawn();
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
    } else if(parser.isSet(smoke))
      QTimer::singleShot(parser.value(smoke).toInt(), &window, &QWidget::close);
    code = QApplication::exec();
  }  // the window, and with it the viewport's render thread, goes before the device
  device.deinit();

  if(parser.isSet(smoke) && s_loggedErrors.load() > 0)
    return 1;
  return code;
}
