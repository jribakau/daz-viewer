#pragma once

#include <QString>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace fv::app {

/// What a notice is (the old app's Notice kinds): something done, something to know, or a failure
enum class NoticeKind : uint8_t {
  Info,
  Warning,
  Error,
};

/// The notices up, as the old app kept them (app.svelte.ts's notify): the newest last, at most
/// kMostNotices (the oldest go first), an info or a warning gone once its time is up unless the pointer
/// holds it, an error staying until it is dismissed, so it can be read and copied. Plain data, its clock
/// given, so it is tested without one.
class NoticeList {
public:
  using Clock = std::chrono::steady_clock;

  /// How many are up at once: more and the oldest goes (the old app's MAX_NOTICES)
  static constexpr size_t kMostNotices = 5;
  /// How long an info or a warning stays by default (the old app's notify): long enough to read a line
  static constexpr std::chrono::milliseconds kDefaultLife{5000};

  struct Notice {
    uint64_t                         id   = 0;
    NoticeKind                       kind = NoticeKind::Info;
    QString                          text;
    std::chrono::milliseconds        life{0};  ///< how long it stays once let go; 0 until it is dismissed
    std::optional<Clock::time_point> goesAt;   ///< when it goes; none while held, or for one that stays
  };

  /// Puts up `text` (an error's "Error: " taken off: what went wrong is the message) as `kind`, the
  /// newest, gone `life` after `now` (an error stays whatever it is given)
  /// @return its id
  uint64_t add(QString text, NoticeKind kind, std::chrono::milliseconds life, Clock::time_point now);
  /// Takes notice `id` down
  void dismiss(uint64_t id);
  /// The pointer is over notice `id`: it stays while it is read
  void hold(uint64_t id);
  /// The pointer left notice `id`: it goes its life after `now`
  void release(uint64_t id, Clock::time_point now);
  /// Takes down those whose time is up at `now`
  /// @return whether any went
  bool expire(Clock::time_point now);
  /// When the next one goes; none while none will
  std::optional<Clock::time_point> nextExpiry() const;
  const std::vector<Notice>&       notices() const { return m_notices; }

private:
  std::vector<Notice> m_notices;
  uint64_t            m_nextId = 1;
};

/// The most of one subject's errors a folded notice lists (foldErrors): a card's few lines, the rest counted
inline constexpr size_t kMostFoldedLines = 3;

/// A batch of errors told at once, as notices (foldErrors)
struct FoldedErrors {
  std::vector<QString> notices;  ///< one a subject, in the order they came
  std::vector<QString> unshown;  ///< those a folded notice only counts, whole: for the log
};
/// What a batch of errors told at once puts up: those that begin with the same subject (what comes before
/// their first ": ", an open's problems' file) folded into one notice that counts them and lists the first
/// kMostFoldedLines without it, the rest counted (the old app told an open's problems as one notice of how
/// many there were); the others as they came
FoldedErrors foldErrors(const std::vector<QString>& errors);

}  // namespace fv::app
