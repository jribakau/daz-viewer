#include "app/notice_list.hpp"

#include <algorithm>
#include <iterator>
#include <utility>

namespace fv::app {

namespace {
// The prefix an error's text may carry, which the message doesn't need (the old app's notify)
constexpr char kErrorPrefix[] = "Error: ";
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

}  // namespace fv::app
