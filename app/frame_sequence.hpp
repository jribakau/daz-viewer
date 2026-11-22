#pragma once

#include "app/still_sequence.hpp"

#include <QString>

#include <cstdint>
#include <vector>

namespace fv::app {

/// File › Save Animation Frames (the old app's Export › Image › Render: Clip sequence, now the whole
/// timeline): a range of the timeline's frames, its length divided evenly at the rate chosen (the old
/// app's clipTimes: its end left out, a loop's last frame being its first), each shown (a figure
/// reshaped, the scene built), refined to its still and saved as a numbered file (StillSequence). Once it
/// ends the timeline goes back to where it stood, playing again if it played.
class FrameSequence final : public StillSequence {
  Q_OBJECT

public:
  /// Shows `session`'s timeline frame by frame and saves what `viewport` draws, telling `window`, which it
  /// is a child of
  FrameSequence(QMainWindow& window, session::Session& session, render::Viewport& viewport);

  /// Asks which frames, at what rate, as what, and into which folder, then saves them
  void dialog();
  /// Saves the frames at `times` (seconds) into `folder` as `format`, named `<base>_0001.<ext>` on
  void start(const QString& folder, const QString& base, std::vector<float> times, io::ImageFileFormat format);
  /// Once the scene opened is drawn and something in it moves, saves its first `frames` frames into
  /// `folder` as PNGs: an unattended run's (--frames)
  void startWhenDrawn(const QString& folder, uint32_t frames);

protected:
  void put(size_t index) override;
  bool drawn() const override;
  void putBack() override;
  void waiting() override;

private:
  std::vector<float> m_times;                 // its frames' times
  float              m_timeBefore    = 0.0f;  // where the timeline stood, set back at its end
  bool               m_playingBefore = false;
  bool               m_shownBefore   = false;
  QString            m_whenDrawnFolder;  // startWhenDrawn's, until the scene is drawn
  uint32_t           m_whenDrawnFrames = 0;
};

}  // namespace fv::app
