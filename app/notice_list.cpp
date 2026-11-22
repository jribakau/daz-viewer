#include "app/notice_list.hpp"

#include <QCoreApplication>

#include <algorithm>
#include <iterator>
#include <utility>

namespace fv::app {

namespace {
// The prefix an error's text may carry, which the message doesn't need (the old app's notify)
constexpr char kErrorPrefix[] = "Error: ";
// What ends an error's subject: "Leyla 9.fvscene: its model lost isn't found" is about Leyla 9.fvscene
constexpr char kSubjectEnd[] = ": ";
}  // namespace

uint64_t NoticeList::add(QString text, NoticeKind kind, std::chrono::milliseconds life, Clock::time_point now) {
  if(text.startsWith(QLatin1String(kErrorPrefix)))
    text.remove(0, int(std::size(kErrorPrefix)) - 1);
  while(m_notices.size() >= kMostNotices)
    m_notices.erase(m_notices.begin());
  Notice notice{.id   = m_nextId++,
                .kind = kind,
                .text = std::move(text),
                .life = kind == NoticeKind::Error ? std::chrono::milliseconds(0) : life};
  if(notice.life.count() > 0)
    notice.goesAt = now + notice.life;
  m_notices.push_back(std::move(notice));
  return m_notices.back().id;
}

void NoticeList::dismiss(uint64_t id) {
  std::erase_if(m_notices, [id](const Notice& notice) { return notice.id == id; });
}

void NoticeList::hold(uint64_t id) {
  for(Notice& notice : m_notices)
    if(notice.id == id)
      notice.goesAt.reset();
}

void NoticeList::release(uint64_t id, Clock::time_point now) {
  for(Notice& notice : m_notices)
    if(notice.id == id && notice.life.count() > 0)
      notice.goesAt = now + notice.life;
}

bool NoticeList::expire(Clock::time_point now) {
  return std::erase_if(m_notices, [now](const Notice& notice) { return notice.goesAt && *notice.goesAt <= now; }) > 0;
}

std::optional<NoticeList::Clock::time_point> NoticeList::nextExpiry() const {
  std::optional<Clock::time_point> next;
  for(const Notice& notice : m_notices)
    if(notice.goesAt && (!next || *notice.goesAt < *next))
      next = notice.goesAt;
  return next;
}

FoldedErrors foldErrors(const std::vector<QString>& errors) {
  // each subject's errors, the subjects in the order they first came; an error of none stands alone
  struct Subject {
    QString              name;
    std::vector<QString> errors;
  };
  std::vector<Subject> subjects;
  for(const QString& error : errors) {
    const qsizetype at   = error.indexOf(QLatin1String(kSubjectEnd));
    const QString   name = at > 0 ? error.left(at) : QString();
    const auto same = std::ranges::find_if(subjects, [&](const Subject& s) { return !name.isEmpty() && s.name == name; });
    if(same == subjects.end())
      subjects.push_back({.name = name, .errors = {error}});
    else
      same->errors.push_back(error);
  }
  FoldedErrors folded;
  for(const Subject& subject : subjects) {
    if(subject.errors.size() == 1) {
      folded.notices.push_back(subject.errors.front());
      continue;
    }
    const int count = int(subject.errors.size());
    QString text = QCoreApplication::translate("fv::app::NoticeList", "%1: %n problems", nullptr, count).arg(subject.name);
    const qsizetype skip = subject.name.size() + qsizetype(std::size(kSubjectEnd)) - 1;
    for(size_t i = 0; i < subject.errors.size(); ++i) {
      if(i < kMostFoldedLines)
        text += QStringLiteral("\n• ") + subject.errors[i].mid(skip);
      else
        folded.unshown.push_back(subject.errors[i]);
    }
    if(subject.errors.size() > kMostFoldedLines)
      text += QLatin1Char('\n')
              + QCoreApplication::translate("fv::app::NoticeList", "and %n more, in the log", nullptr,
                                            int(subject.errors.size() - kMostFoldedLines));
    folded.notices.push_back(std::move(text));
  }
  return folded;
}

}  // namespace fv::app
