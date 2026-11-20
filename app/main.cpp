// Figure Viewer: the Qt app, with the engine in-process.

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
}  // namespace

int main(int argc, char* argv[]) {
  QApplication app(argc, argv);
  QApplication::setOrganizationName("Figure Viewer");
  QApplication::setApplicationName("Figure Viewer");

  QCommandLineParser parser;
  parser.addHelpOption();
  const QCommandLineOption validation("validation", "The Vulkan validation layer on (always on in a Debug build).");
  const QCommandLineOption smoke("smoke", "Close after <ms> milliseconds, and exit with 1 if anything logged an error.", "ms");
  const QCommandLineOption sceneFile("scene", "Open a .gltf or .glb once the window is up.", "file");
  parser.addOptions({validation, smoke, sceneFile});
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
  fv::render::Device device;
  if(const std::string error = device.init({.validation = validate}); !error.empty()) {
    QMessageBox::critical(nullptr, QApplication::applicationName(), QString::fromStdString(error));
    return 1;
  }

  int code = 0;
  {
    fv::app::MainWindow window(device);
    window.show();
    if(const QString error = window.startViewport(); !error.isEmpty()) {
      QMessageBox::critical(&window, QApplication::applicationName(), error);
      return 1;
    }
    if(parser.isSet(sceneFile))
      window.open(parser.value(sceneFile));
    if(parser.isSet(smoke))
      QTimer::singleShot(parser.value(smoke).toInt(), &window, &QWidget::close);
    code = QApplication::exec();
  }  // the window, and with it the viewport's render thread, goes before the device
  device.deinit();

  if(parser.isSet(smoke) && s_loggedErrors.load() > 0)
    return 1;
  return code;
}
