#include "app/timeline.hpp"

#include "engine/scene/clip.hpp"

#include <QDir>

#include <algorithm>
#include <cmath>

namespace fv::app {

namespace {
// A frame's number in its file's name: four digits at least, as the old app's frameFile
constexpr int kLeastFrameDigits = 4;
// How many frames from a key's a time is on it: half, the nearest frame's
constexpr float kOnKeyFrames = 0.5f;
}  // namespace

int frameAt(float time, float fps) {
  return int(std::lround(double(time) * double(fps)));
}

float onFrame(float time, float fps) {
  return float(frameAt(time, fps)) / fps;
}

float onKeyWithin(float fps) {
  return kOnKeyFrames / fps;
}

int sequenceFrames(float end, float fps) {
  return std::max(1, frameAt(std::max(end, 0.0f), std::max(fps, 1.0f)));
}

std::vector<float> sequenceTimes(int first, int last, float end, int frames) {
  std::vector<float> times;
  for(int frame = std::max(first, 0); frame <= last && frame < frames; ++frame)
    times.push_back(float(double(frame) * double(std::max(end, 0.0f)) / double(frames)));
  return times;
}

QString timeText(float time, float fps) {
  return QStringLiteral("%1 s · frame %2").arg(double(time), 0, 'f', 2).arg(frameAt(time, fps));
}

int xOfTime(float time, float end, int width) {
  if(!(end > 0.0f) || width <= 1)
    return 0;
  return int(std::lround(double(std::clamp(time / end, 0.0f, 1.0f)) * double(width - 1)));
}

float timeOfX(int x, float end, int width) {
  if(width <= 1)
    return 0.0f;
  return std::clamp(float(x) / float(width - 1), 0.0f, 1.0f) * end;
}

std::optional<float> keyNear(std::span<const float> times, float time, float within) {
  std::optional<float> nearest;
  for(const float key : times)
    if(std::abs(key - time) <= within && (!nearest || std::abs(key - time) < std::abs(*nearest - time)))
      nearest = key;
  return nearest;
}

std::optional<float> keyBefore(std::span<const float> times, float time) {
  std::optional<float> before;
  for(const float key : times)
    if(key < time - scene::kSameKeyTime)
      before = key;
  return before;
}

std::optional<float> keyAfter(std::span<const float> times, float time) {
  for(const float key : times)
    if(key > time + scene::kSameKeyTime)
      return key;
  return std::nullopt;
}

QString frameFile(const QString& folder, const QString& base, int index, int count, const QString& extension) {
  const int digits = std::max(kLeastFrameDigits, int(QString::number(count).size()));
  return QDir(folder).filePath(QStringLiteral("%1_%2.%3").arg(base).arg(index + 1, digits, 10, QLatin1Char('0')).arg(extension));
}

}  // namespace fv::app
