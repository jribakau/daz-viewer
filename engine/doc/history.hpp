#pragma once

#include "engine/doc/document.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace fv::doc {

/// The versions of a document's scene an undo goes back to and a redo forward to, each step named
/// for its edit ("Move Leyla 9"). It holds versions, not edits: an undo is the version before, whole,
/// and the models they share aren't copied. The stage isn't in it (Document).
class History {
public:
  using Clock = std::chrono::steady_clock;

  /// How long after an edit another of the same kind is taken into its step: a number box's arrows
  /// held down, or its wheel turned, are one step, where a value typed a while later is another
  static constexpr std::chrono::milliseconds kMergeWindow{1000};
  /// The most steps it keeps back: the oldest go past it (versions share their models, so a step is
  /// little more than its props' placements and poses; a figure's reshaped models are let go past a
  /// few steps, Session's kShapedSteps)
  static constexpr size_t kMostSteps = 100;

  /// How an edit of the same kind as the last joins its step
  enum class Merge : uint8_t {
    Window,   ///< within kMergeWindow of it: a number box's arrows held down
    Gesture,  ///< whenever it comes: a slider's drag, however long it pauses (its kind names the gesture)
  };

  /// A step: the version it goes to, and the edit's name
  struct Step {
    std::shared_ptr<const Scene> version;  ///< the version it goes to
    std::string                  label;    ///< the edit's name
  };

  /// A version with an edit that landed made in it too (recordLanded); none when it can't be made there
  using Rebase = std::function<std::shared_ptr<const Scene>(const std::shared_ptr<const Scene>&)>;

  /// An edit named `label` made a new version from `before`: undo goes back to it, and what could be
  /// redone is dropped. An edit of the same non-empty `kind` as the last, with no undo or redo between
  /// (and within kMergeWindow of it, for Merge::Window), is taken into the last step, which still goes
  /// back to the version before the first.
  void record(std::shared_ptr<const Scene> before,
              std::string                  label,
              std::string                  kind  = {},
              Clock::time_point            at    = Clock::now(),
              Merge                        merge = Merge::Window);
  /// A mark of the steps begun so far: recordLanded's `asked`
  uint64_t mark() const { return m_begun; }
  /// An edit named `label`, asked for at mark() `asked` and landing of itself later (a restyle made on a
  /// worker, a preset read), made a new version from `before`. Recorded as record() records one of no
  /// kind; but when the last step was begun since it was asked for and an edit of its kind may still
  /// join it (a drag under way), it goes in beneath that step, whose version before becomes `rebase` of
  /// it: the drag stays one step, the next edit of its kind still joins it, and its undo keeps this
  /// edit. `rebase` giving none records it as record() does.
  void recordLanded(std::shared_ptr<const Scene> before, std::string label, uint64_t asked, const Rebase& rebase);
  /// Goes back a step from `current`, which a redo comes back to
  /// @return the version before, or none when there is nothing to undo
  [[nodiscard]] std::shared_ptr<const Scene> undo(std::shared_ptr<const Scene> current);
  /// Goes forward a step from `current`, which an undo comes back to
  /// @return the version after, or none when there is nothing to redo
  [[nodiscard]] std::shared_ptr<const Scene> redo(std::shared_ptr<const Scene> current);
  /// Forgets every step (a document opened in its place)
  void clear();
  /// Puts `patch`'s version in place of each one it keeps (a model read since, put into every version
  /// that has its prop)
  void patch(const std::function<std::shared_ptr<const Scene>(const std::shared_ptr<const Scene>&)>& patch);
  /// patch() for the versions more than `steps` undos or redos away from the current one only: what
  /// is far back is made lighter (a figure's reshaped model let go)
  void patchBeyond(size_t steps, const std::function<std::shared_ptr<const Scene>(const std::shared_ptr<const Scene>&)>& patch);

  bool canUndo() const { return !m_undo.empty(); }
  bool canRedo() const { return !m_redo.empty(); }
  /// The name of the edit undo would take back; empty when there is none
  const std::string& undoLabel() const;
  /// The name of the edit redo would make again; empty when there is none
  const std::string& redoLabel() const;

private:
  std::vector<Step> m_undo;      // the newest last
  std::vector<Step> m_redo;      // the next last
  std::string       m_lastKind;  // the kind of the edit last recorded; empty after an undo or a redo
  Clock::time_point m_lastAt;
  uint64_t          m_begun     = 0;  // the steps begun so far (mark)
  uint64_t          m_lastBegun = 0;  // m_begun as the step m_lastKind's edits join was begun
};

}  // namespace fv::doc
