#pragma once

#include <QString>

#include <optional>
#include <span>
#include <vector>

namespace fv::app {

/// The frame rates offered, a step's and a sequence's: the old app's 12, 24 and 30, and video's 25 and 60
inline constexpr int kFrameRates[] = {12, 24, 25, 30, 60};

/// The frame `time` (seconds) falls on at `fps`, the nearest
int frameAt(float time, float fps);
/// `time` on the nearest frame at `fps`
float onFrame(float time, float fps);
/// How near a key a time is to be on it at `fps`, seconds: half a frame, so the frame it falls on
float onKeyWithin(float fps);
/// How many frames a sequence of a timeline `end` seconds long has at `fps` (the old app's clipTimes): its
/// length divided evenly into a whole number of them, one at least, its end left out (a loop's last frame
/// is its first)
int sequenceFrames(float end, float fps);
/// The times of a sequence's frames `first` to `last` (held to its `frames`) of a timeline `end` seconds
/// long: frame k at k / `frames` of it
std::vector<float> sequenceTimes(int first, int last, float end, int frames);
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
