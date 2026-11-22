#include "app/physics_panel.hpp"

#include "app/section.hpp"
#include "engine/session/session.hpp"

#include <QFormLayout>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

#include <format>

namespace fv::app {

namespace {
using scene::SkinRain;

// the sliders' ranges, the old app's (PhysicsPanel's Rain)
const Range kAmount{.min = SkinRain::kLeastAmount, .max = SkinRain::kMostAmount, .step = 0.05};
const Range kRainedFor{.min = SkinRain::kLeastTimeS, .max = SkinRain::kMostTimeS, .step = 1.0, .decimals = 0, .unit = QStringLiteral("s")};
const Range kDriedFor{.min = 0.0, .max = SkinRain::kMostDriedS, .step = 5.0, .decimals = 0, .unit = QStringLiteral("s")};
}  // namespace

QString rainSaid(int beads, int runs, int dripped, int landed, bool busy) {
  if(busy)
    return QObject::tr("Falling…");
  if(landed <= 0)
    return {};
  QString said = QObject::tr("%1 beads, %2 runs").arg(beads).arg(runs);
  if(dripped > 0)
    said += QObject::tr(", %1 dripped off").arg(dripped);
  return said;
}

PhysicsPanel::PhysicsPanel(session::Session& session, std::function<uint32_t()> figure, QWidget* parent)
    : QWidget(parent)
    , m_session(session)
    , m_figure(std::move(figure)) {
  auto* column = new QVBoxLayout(this);
  column->setContentsMargins(0, 0, 0, 0);
  m_none = new QLabel(tr("Select a DAZ figure: it rains on its skin here."));
  m_none->setWordWrap(true);
  m_none->setForegroundRole(QPalette::PlaceholderText);
  column->addWidget(m_none);

  auto* section = new Section(tr("Rain"), QStringLiteral("physics.rain"));
  section->setToolTip(tr(
      "Rain on the skin: the drops merge into beads, and the ones too heavy for their slope run down the way gravity pulls in this "
      "pose, leaving a wet track; what hangs under a chin or a fingertip drips off. It rains again on each pose once the pose stops; "
      "while a clip plays, the drops ride the skin"));
  column->addWidget(section);
  QFormLayout* form = section->form();
  // the figure's rain as the document has it, and a change of it: one undo step a gesture of the controls'
  const auto now = [this]() -> SkinRain {
    const doc::Prop* prop = m_session.document().scene->find(m_figure());
    return prop && prop->rain ? *prop->rain : SkinRain{};
  };
  const auto edit = [this, now](const std::function<void(SkinRain&)>& change) {
    SkinRain rain = now();
    change(rain);
    m_session.setSkinRain(m_figure(), rain, std::format("rain #{}", m_controls.gesture()),
                          m_controls.held() ? doc::History::Merge::Gesture : doc::History::Merge::Window);
    refresh();
  };
  const auto has = [this] {
    const doc::Prop* prop = m_session.document().scene->find(m_figure());
    return prop && prop->kind == doc::Prop::Kind::Daz;
  };
  const auto on = [now, has] { return has() && now().on; };
  m_controls.toggle(
      form, tr("Rain"), tr("Rain on the figure's skin"), [now] { return now().on; },
      [edit](bool rains) { edit([rains](SkinRain& r) { r.on = rains; }); }, has);
  m_controls.slider(
      form, tr("Amount"), tr("How hard it rains: a drizzle leaves small beads, a downpour big ones that merge and run"), kAmount,
      [now] { return double(now().amount); }, [edit](double v) { edit([v](SkinRain& r) { r.amount = float(v); }); }, on);
  m_controls.slider(
      form, tr("Rained for"), tr("How long it rained: the longer, the more beads merge and run"), kRainedFor,
      [now] { return double(now().timeS); }, [edit](double v) { edit([v](SkinRain& r) { r.timeS = float(v); }); }, on);
  m_controls.slider(
      form, tr("Dried for"), tr("How long since it stopped: the tracks go first, then the small beads, then the damp"), kDriedFor,
      [now] { return double(now().driedS); }, [edit](double v) { edit([v](SkinRain& r) { r.driedS = float(v); }); }, on);
  m_controls.action(
      form, tr("Drops"), tr("New drops: the same rain, landing elsewhere"), [] { return tr("New drops"); },
      [this, edit] {
        m_controls.newGesture();  // a step of its own
        edit([](SkinRain& r) { ++r.seed; });
      },
      on);
  auto* said = new QLabel;
  said->setForegroundRole(QPalette::PlaceholderText);
  form->addRow(QString(), said);
  m_controls.onRefresh([this, said, on, section, has] {
    const session::Session::SkinRainStats stats = m_session.skinRainStats(m_figure());
    said->setText(on() ? rainSaid(stats.beads, stats.runs, stats.dripped, stats.landed, stats.busy) : QString());
    section->setVisible(has());
    m_none->setVisible(!has());
  });
  column->addStretch();
  refresh();
}

void PhysicsPanel::refresh() {
  m_controls.refresh();
}

}  // namespace fv::app
