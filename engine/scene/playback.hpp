#pragma once

namespace fv::scene {

// How a timeline plays (session::Session::Playback) and how a scene file keeps it (io::ScenePlayback),
// and the limits either is held within: a file's value past one is held to it, as a value set is

/// The slowest and fastest a timeline plays, times real time: a hundredth (a slow study of a motion)
/// to a hundred (a long clip skimmed)
inline constexpr float kSlowestPlayback = 0.01f, kFastestPlayback = 100.0f;
/// The fewest and most frames a second a timeline steps by and a sequence renders: one, to a fast
/// display's 240
inline constexpr float kFewestFps = 1.0f, kMostFps = 240.0f;
/// The frames a second a timeline steps by before one is chosen: video's 30
inline constexpr float kDefaultFps = 30.0f;
/// The shortest and longest a timeline's length may be set, seconds: a frame at the fastest rate, an hour
inline constexpr float kShortestTimeline = 1.0f / kMostFps, kLongestTimeline = 3600.0f;
/// A timeline's length before one is set, seconds: a few seconds of motion to key, as a new scene has
inline constexpr float kDefaultTimeline = 5.0f;

}  // namespace fv::scene
