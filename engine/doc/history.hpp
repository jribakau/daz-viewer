#pragma once

#include "engine/doc/document.hpp"

#include <chrono>
#include <cstddef>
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
  /// little more than its props' placements and poses)
  static constexpr size_t kMostSteps = 100;

  /// A step: the version it goes to, and the edit's name
  struct Step {
    std::shared_ptr<const Scene> version;
    std::string                  label;
  };

  /// An edit named `label` made a new version from `before`: undo goes back to it, and what could be
  /// redone is dropped. An edit of the same non-empty `kind` as the last, within kMergeWindow of it
  /// and with no undo or redo between, is taken into the last step, which still goes back to the
  /// version before the first.
  void record(std::shared_ptr<const Scene> before, std::string label, std::string kind = {}, Clock::time_point at = Clock::now());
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
};

}  // namespace fv::doc
