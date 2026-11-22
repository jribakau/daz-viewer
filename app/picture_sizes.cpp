#include "app/picture_sizes.hpp"

#include "engine/render/picture.hpp"

#include <QRegularExpression>

#include <algorithm>
#include <cmath>

namespace fv::app {

namespace {
// What a picture's file is called when it shows nothing with a name (the old app's exportBaseName's)
constexpr char kNoName[] = "render";
}  // namespace

QSize framedSize(QSize view, float frameAspect) {
  if(!(frameAspect > 0.0f) || view.width() <= 0 || view.height() <= 0)
    return view;
  // the largest rectangle of the frame's shape in the view, scaled back up to the view's larger side
  const double width  = std::min(double(view.width()), double(view.height()) * double(frameAspect));
  const double height = width / double(frameAspect);
  const double scale  = double(std::max(view.width(), view.height())) / std::max(width, height);
  return {int(std::lround(width * scale)), int(std::lround(height * scale))};
}

std::optional<size_t> presetOf(QSize size, bool viewSize) {
  for(size_t i = 0; i < std::size(kSizePresets); ++i) {
    const SizePreset& preset = kSizePresets[i];
    if(viewSize ? preset.view() : !preset.view() && int(preset.width) == size.width() && int(preset.height) == size.height())
      return i;
  }
  return std::nullopt;
}

QSize withWidth(QSize size, int width, bool locked) {
  if(width <= 0)
    return size;
  const int least  = int(render::kLeastPictureSide);
  width            = std::max(least, width);
  const int height = locked && size.width() > 0 ?
                         std::max(least, int(std::lround(double(width) * size.height() / size.width()))) :
                         size.height();
  return {width, height};
}

QSize withHeight(QSize size, int height, bool locked) {
  const QSize turned = withWidth(size.transposed(), height, locked);
  return height <= 0 ? size : turned.transposed();
}

QString pictureFileName(const QString& shows, QSize size, const QDateTime& when, const QString& extension) {
  QString name = shows;
  name.remove(QRegularExpression(QStringLiteral(R"(\.[^.]+$)")));  // its extension
  name.replace(QRegularExpression(QStringLiteral(R"([\\/:*?"<>|]+)")), QStringLiteral("_"));
  name = name.trimmed();
  if(name.isEmpty())
    name = QString::fromLatin1(kNoName);
  return QStringLiteral("%1-%2x%3-%4.%5").arg(name).arg(size.width()).arg(size.height()).arg(when.toString(QStringLiteral("yyyy-MM-dd-hh-mm-ss")), extension);
}

}  // namespace fv::app
