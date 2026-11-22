#include "engine/doc/history.hpp"

#include <utility>

namespace fv::doc {

namespace {
const std::string kNoLabel;
}  // namespace

void History::record(std::shared_ptr<const Scene> before, std::string label, std::string kind, Clock::time_point at, Merge merge) {
  const bool merges = !kind.empty() && kind == m_lastKind && !m_undo.empty()
                      && (merge == Merge::Gesture || at - m_lastAt <= kMergeWindow);
  m_lastKind        = std::move(kind);
  m_lastAt          = at;
  m_redo.clear();
  if(merges)
    return;  // the step already goes back to before the first of them
  m_undo.push_back({std::move(before), std::move(label)});
  m_lastBegun = ++m_begun;
  if(m_undo.size() > kMostSteps)
    m_undo.erase(m_undo.begin());
}

void History::recordLanded(std::shared_ptr<const Scene> before, std::string label, uint64_t asked, const Rebase& rebase) {
  // a step begun since it was asked for that an edit may still join (no undo or redo since): beneath it
  if(!m_lastKind.empty() && !m_undo.empty() && m_lastBegun > asked) {
    if(std::shared_ptr<const Scene> under = rebase(m_undo.back().version)) {
      Step landed{std::exchange(m_undo.back().version, std::move(under)), std::move(label)};
      m_undo.insert(m_undo.end() - 1, std::move(landed));
      if(m_undo.size() > kMostSteps)
        m_undo.erase(m_undo.begin());
      return;  // the last kind and time stay: the drag's next edit joins its step
    }
  }
  record(std::move(before), std::move(label));
}

std::shared_ptr<const Scene> History::undo(std::shared_ptr<const Scene> current) {
  m_lastKind.clear();
  if(m_undo.empty())
    return nullptr;
  Step step = std::move(m_undo.back());
  m_undo.pop_back();
  m_redo.push_back({std::move(current), step.label});
  return std::move(step.version);
}

std::shared_ptr<const Scene> History::redo(std::shared_ptr<const Scene> current) {
  m_lastKind.clear();
  if(m_redo.empty())
    return nullptr;
  Step step = std::move(m_redo.back());
  m_redo.pop_back();
  m_undo.push_back({std::move(current), step.label});
  return std::move(step.version);
}

void History::clear() {
  m_undo.clear();
  m_redo.clear();
  m_lastKind.clear();
}

void History::patch(const std::function<std::shared_ptr<const Scene>(const std::shared_ptr<const Scene>&)>& patch) {
  for(std::vector<Step>* steps : {&m_undo, &m_redo})
    for(Step& step : *steps)
      step.version = patch(step.version);
}

void History::patchBeyond(size_t steps,
                          const std::function<std::shared_ptr<const Scene>(const std::shared_ptr<const Scene>&)>& patch) {
  // the newest of each is the nearest the current version
  for(std::vector<Step>* side : {&m_undo, &m_redo})
    for(size_t i = 0; i + steps < side->size(); ++i)
      (*side)[i].version = patch((*side)[i].version);
}

const std::string& History::undoLabel() const {
  return m_undo.empty() ? kNoLabel : m_undo.back().label;
}

const std::string& History::redoLabel() const {
  return m_redo.empty() ? kNoLabel : m_redo.back().label;
}

}  // namespace fv::doc
