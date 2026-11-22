#pragma once

#include <QString>

#include <optional>
#include <span>
#include <vector>

namespace fv::app {

/// The frame `time` (seconds) falls on at `fps`, the nearest
int frameAt(float time, float fps);
/// `time` on the nearest frame at `fps`
float onFrame(float time, float fps);
/// The times of frames `first` to `last` at `fps`, each a frame's (both ends in, `first` held to 0)
std::vector<float> frameTimes(int first, int last, float fps);
/// The last frame a sequence of a timeline `end` seconds long has at `fps`: a looping one's end is its
/// start again, so its last frame is the one before (the old app's clipTimes)
int lastFrame(float end, float fps, bool loop);
/// How the Animation tab says a time: "1.23 s · frame 37"
QString timeText(float time, float fps);

/// Where `time` lies across a strip `width` pixels wide for a timeline `end` seconds long, and back
int   xOfTime(float time, float end, int width);
float timeOfX(int x, float end, int width);
/// The time of the key among `times` nearest `time` within `within` seconds; none for none that near
std::optional<float> keyNear(std::span<const float> times, float time, float within);
/// The key before `time` among `times` (in order), or after it; none at either end
std::optional<float> keyBefore(std::span<const float> times, float time);
std::optional<float> keyAfter(std::span<const float> times, float time);

/// A frame's file of a sequence of `count` frames (from 0) in `folder`: `<base>_0001.<extension>`, its
/// number at least four digits, as the old app's frameFile
QString frameFile(const QString& folder, const QString& base, int index, int count, const QString& extension);

}  // namespace fv::app
