#pragma once

#include <QString>
#include <QWidget>

class QFormLayout;
class QToolButton;

namespace fv::app {

/// A titled part of a sidebar panel that folds away to its title (the old app's Section), open or
/// folded as it was last left (QSettings, "sections/<id>"). As wide folded as open, so a panel never
/// narrows under a section opened later.
class Section final : public QWidget {
public:
  /// @param id names it in the saved settings
  /// @param open whether it is open before it has ever been left either way
  Section(const QString& title, const QString& id, bool open = true, QWidget* parent = nullptr);

  /// Where its rows go
  QFormLayout* form() const { return m_form; }

  QSize minimumSizeHint() const override;

private:
  void setOpen(bool open);

  QString      m_key;  // in the saved settings
  QToolButton* m_header = nullptr;
  QWidget*     m_body   = nullptr;
  QFormLayout* m_form   = nullptr;
};

}  // namespace fv::app
