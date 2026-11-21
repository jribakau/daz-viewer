#include "app/section.hpp"

#include <QFormLayout>
#include <QSettings>
#include <QSignalBlocker>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>

namespace fv::app {

namespace {
constexpr int kBodyIndent = 14;  // px the rows stand in from the title, under its arrow
constexpr int kBodyGap    = 8;   // px under an open section's last row
}  // namespace

Section::Section(const QString& title, const QString& id, bool open, QWidget* parent)
    : QWidget(parent)
    , m_id(id)
    , m_key(QStringLiteral("sections/") + id) {
  m_header = new QToolButton;
  m_header->setText(title);
  m_header->setCheckable(true);
  m_header->setAutoRaise(true);
  m_header->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
  m_header->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  QFont bold = m_header->font();
  bold.setBold(true);
  m_header->setFont(bold);

  m_body = new QWidget;
  m_form = new QFormLayout(m_body);
  m_form->setContentsMargins(kBodyIndent, 0, 0, kBodyGap);

  auto* column = new QVBoxLayout(this);
  column->setContentsMargins(0, 0, 0, 0);
  column->setSpacing(0);
  column->addWidget(m_header);
  column->addWidget(m_body);

  const bool wasOpen = QSettings().value(m_key, open).toBool();
  {
    const QSignalBlocker quiet(m_header);  // as it was left: nothing to save
    m_header->setChecked(wasOpen);
  }
  setOpen(wasOpen);
  connect(m_header, &QToolButton::toggled, this, [this](bool on) {
    setOpen(on);
    QSettings().setValue(m_key, on);
  });
}

QSize Section::minimumSizeHint() const {
  QSize size = QWidget::minimumSizeHint();
  size.setWidth(std::max(size.width(), m_body->minimumSizeHint().width()));  // folded too
  return size;
}

void Section::setStartsOpen(bool open) {
  const QString key = QStringLiteral("sections/") + (open ? m_id : QStringLiteral("+") + m_id);
  if(key == m_key)
    return;
  m_key           = key;
  const bool left = QSettings().value(m_key, open).toBool();
  {
    const QSignalBlocker quiet(m_header);  // as it was left: nothing to save
    m_header->setChecked(left);
  }
  setOpen(left);
}

void Section::setOpen(bool open) {
  m_header->setArrowType(open ? Qt::DownArrow : Qt::RightArrow);
  m_body->setVisible(open);
}

}  // namespace fv::app
