#include "app/render_panel.hpp"

#include "app/section.hpp"

#include <QFormLayout>
#include <QHBoxLayout>
#include <QPushButton>
#include <QSettings>
#include <QVBoxLayout>

#include <algorithm>
#include <utility>

namespace fv::app {

namespace {
using render::RenderSettings;

constexpr char kGroup[] = "render";  // the saved settings' group
// Keep detail's slider: 0 to 1 in steps of a twentieth, as the old Render panel's
const Range kKeepDetailRange{.min = 0.0, .max = 1.0, .step = 0.05, .decimals = 2};
// The frame limit's box: 0 is none, the arrows a tenth of a hundred apart, up to the pacer's most
const Count kFrameLimitCount{.min     = 0,
                             .max     = int(core::FramePacer::kMaxLimit),
                             .step    = 10,
                             .unit    = QStringLiteral("fps"),
                             .minText = QObject::tr("Off")};
// HDR's paper white and peak, nits: 0 is Windows' and the display's own, then their ranges, the arrows ten
// and a hundred apart and stepping from 0 straight to the least and back
const Count kPaperWhiteCount{.min     = 0,
                             .max     = int(RenderSettings::kMaxPaperWhite),
                             .step    = 10,
                             .unit    = QStringLiteral("nits"),
                             .minText = QObject::tr("Windows'"),
                             .least   = int(RenderSettings::kMinPaperWhite)};
const Count kHdrPeakCount{.min     = 0,
                          .max     = int(RenderSettings::kMaxHdrPeak),
                          .step    = 100,
                          .unit    = QStringLiteral("nits"),
                          .minText = QObject::tr("Display's"),
                          .least   = int(RenderSettings::kMinHdrPeak)};
}  // namespace

RenderPanel::RenderPanel(std::function<void(const RenderSettings&)> onChange, QWidget* parent)
    : QWidget(parent)
    , m_onChange(std::move(onChange)) {
  auto* column = new QVBoxLayout(this);
  column->setContentsMargins(0, 0, 0, 0);
  auto group = [&](const QString& title, const char* id, bool open = true) {
    auto* section = new Section(title, QStringLiteral("render.") + QLatin1String(id), open);
    column->addWidget(section);
    return section->form();
  };
  const auto rrOn       = [this] { return m_settings.rayReconstruction; };
  const auto denoiserOn = [this] { return m_settings.stillDenoiser; };

  QFormLayout* moving = group(tr("While the view moves"), "moving");
  addSwitch(moving, "rayReconstruction", tr("Ray Reconstruction"),
            tr("NVIDIA's DLSS Ray Reconstruction draws the moving view from one sample a pixel at the size DLSS "
               "mode sets, denoised and upscaled. Off, the path tracer draws it alone: grainy until the view stops."),
            &RenderSettings::rayReconstruction);
  using Mode = RenderSettings::DlssMode;
  addChoice<Mode>(moving, "dlssMode", tr("DLSS mode"),
                  tr("How much of the view's resolution the moving view traces before Ray Reconstruction upscales "
                     "it. Less is faster and softer. The still is always traced at full size."),
                  {{Mode::Dlaa, "dlaa", tr("DLAA (100%)")},
                   {Mode::Quality, "quality", tr("Quality (67%)")},
                   {Mode::Balanced, "balanced", tr("Balanced (58%)")},
                   {Mode::Performance, "performance", tr("Performance (50%)")},
                   {Mode::UltraPerformance, "ultraPerformance", tr("Ultra Performance (33%)")}},
                  &RenderSettings::dlssMode, rrOn);
  using Preset = RenderSettings::DlssPreset;
  addChoice<Preset>(moving, "dlssPreset", tr("Network"),
                    tr("Ray Reconstruction's model for the moving view. F, NGX's own default (DLSS 4.5's RR2), is "
                       "the newest; E and D are the earlier transformer models, lighter on the GPU. The still's "
                       "denoiser keeps E, which held fine detail best on refined stills."),
                    {{Preset::Default, "default", tr("F (newest)")},
                     {Preset::E, "e", tr("E (transformer)")},
                     {Preset::D, "d", tr("D (transformer)")}},
                    &RenderSettings::dlssPreset, rrOn);
  addChoice<uint32_t>(
      moving, "movingBounces", tr("Bounces"),
      tr("Bounces while the view moves, up to the still's. Fewer is faster where light keeps "
         "bouncing, as in a bright room, which is a little darker until the still takes over; in "
         "Sponza's arcade, 4 instead of 32 saved about 5% of a sample."),
      {{0, "same", tr("Same as the still")}, {8, "8", tr("8")}, {6, "6", tr("6")}, {4, "4", tr("4")}, {3, "3", tr("3 (fastest)")}},
      &RenderSettings::movingBounces, rrOn);
  addSwitch(moving, "steadyFarLeaves", tr("Steady far leaves"),
            tr("Leaves, grass and other cut-outs smaller than a pixel: each ray reads a cell of their texels about "
               "a pixel across, so the frame-to-frame jitter doesn't flick them in and out. Their finest detail at a "
               "distance is coarser while moving; the still is untouched."),
            &RenderSettings::steadyFarLeaves, rrOn);

  QFormLayout* still = group(tr("Once it stops"), "still");
  addChoice<uint32_t>(still, "stillSamples", tr("Samples"),
                      tr("Samples each pixel of the still takes before it stops. A frame traces as many as fit the "
                         "display's refresh. Raised, a finished still goes on from where it was; lowered past what it "
                         "has, it ends there."),
                      {{32, "32", tr("32")},
                       {64, "64", tr("64")},
                       {128, "128", tr("128")},
                       {256, "256", tr("256")},
                       {500, "500", tr("500")},
                       {1000, "1000", tr("1000")},
                       {2000, "2000", tr("2000")},
                       {4000, "4000", tr("4000")}},
                      &RenderSettings::stillSamples);
  addChoice<uint32_t>(still, "maxBounces", tr("Bounces"),
                      tr("The most surfaces a path meets. From the third, Russian roulette ends most paths long before "
                         "the limit, so more costs time only where light keeps bouncing. The moving view takes at "
                         "most these. A change starts the still over."),
                      {{4, "4", tr("4")}, {8, "8", tr("8")}, {16, "16", tr("16")}, {32, "32", tr("32")}, {64, "64", tr("64")}},
                      &RenderSettings::maxBounces);
  addSwitch(still, "stillDenoiser", tr("Denoise"),
            tr("DLSS Ray Reconstruction over the still as it refines, sooner at first and then less often, and over "
               "its final image. Off, the still is shown as its samples have it."),
            &RenderSettings::stillDenoiser);
  addKeepDetail(still, "keepDetail",
                tr("Where the samples have settled, the still shows them as they are instead of the denoiser's image: "
                   "pores, hair and grass stay crisp, and noisy areas stay smooth. Higher keeps more pixels as sampled, "
                   "crisper but grainier in shadows; 0 is fully denoised. 0.4 kept the most true detail in the old "
                   "app's tests."),
                denoiserOn);
  using Clamp = RenderSettings::BounceClamp;
  addChoice<Clamp>(still, "bounceClamp", tr("Bounce clamp"),
                   tr("Cuts one bounce's light that is far brighter than white, so a rare very bright path doesn't "
                      "leave a speck the samples take long to average away. The cut loses a little real light where "
                      "such paths carry it: a caustic, the sun in a rough reflection. Tight is the moving view's "
                      "level; light straight from a light is never cut. A change starts the still over."),
                   {{Clamp::Tight, "tight", tr("Tight (a quarter)")},
                    {Clamp::Normal, "normal", tr("Normal")},
                    {Clamp::Loose, "loose", tr("Loose (4 times)")},
                    {Clamp::Off, "off", tr("Off")}},
                   &RenderSettings::bounceClamp);

  QFormLayout* scene = group(tr("Scene"), "scene");
  addSwitch(scene, "settleHair", tr("Settle dForce hair"),
            tr("Strand hair a scene file has dForce on for falls into place under gravity as the scene opens, "
               "keeping its waves and resting on the body and clothes, as DAZ Studio's dForce settle drapes it; "
               "then the still refines it. Off, it is drawn as it was styled. A change settles it again, or puts "
               "it back."),
            &RenderSettings::settleHair);
  addSwitch(scene, "liveHair", tr("Show hair settling (experimental)"),
            tr("Draws the hair as it falls into place: a share of its strands, each wider to stand for the rest, "
               "drawn and traced anew every frame, then the hair whole once it has settled. Off, it settles out of "
               "sight over a few frames, shown as styled meanwhile. Takes effect from the next settle; Render "
               "Image, a turntable and saved frames always settle it out of sight."),
            &RenderSettings::liveHair, [this] { return m_settings.settleHair; });

  QFormLayout* display = group(tr("Display"), "display");
  addSwitch(display, "vsync", tr("Vsync"),
            tr("Present at the display's refresh, the still tracing as many samples a frame as fit it. Off, frames "
               "come as fast as they are drawn, a sample or two each."),
            &RenderSettings::vsync);
  addFrameLimit(display, "frameLimit",
                tr("The most frames a second, for a cooler, quieter GPU while the view moves and once the still is "
                   "done; Off, or 10 to 1000. The still finishes as soon as without it: each frame traces as many "
                   "more samples as its longer time fits. With vsync, a limit above the display's refresh does "
                   "nothing."));
  // set ahead of a display in HDR as on one: they take effect once Windows shows it in HDR
  const auto hdrOn = [this] { return m_settings.hdrDisplay; };
  addSwitch(display, "hdrDisplay", tr("HDR"),
            tr("On a display Windows shows in HDR (Settings › Display › Use HDR), the picture's highlights brighter "
               "than white, up to the display's peak, as the tone map squeezed them under white; the rest as in SDR, at "
               "the paper white. Saved images are SDR either way. Takes effect only while the display is in HDR "
               "mode; the performance stats say when it does."),
            &RenderSettings::hdrDisplay);
  using Signal = RenderSettings::HdrSignal;
  addChoice<Signal>(display, "hdrSignal", tr("HDR signal"),
                    tr("How the display is sent the picture: scRGB, half floats Windows maps to the display (the old "
                       "app's), or HDR10, 10 bits in the PQ curve the display takes itself. Where the GPU offers only one, "
                       "that one."),
                    {{Signal::ScRgb, "scrgb", tr("scRGB")}, {Signal::Hdr10, "hdr10", tr("HDR10 (PQ)")}},
                    &RenderSettings::hdrSignal, hdrOn);
  addNits(display, "hdrPaperWhite", tr("Paper white"),
          tr("How bright the picture's white is shown, so its midtones match what is around it: Windows' SDR content "
             "brightness, or a level of its own (80 to 500 nits)."),
          kPaperWhiteCount, &RenderSettings::hdrPaperWhite, hdrOn);
  addNits(display, "hdrPeak", tr("Peak"),
          tr("The brightest the display shows, which the highlights rise toward: as the display reports it, or a level "
             "of its own (400 to 10,000 nits) where it reports it wrong."),
          kHdrPeakCount, &RenderSettings::hdrPeak, hdrOn);

  QFormLayout* measuring = group(tr("For measuring"), "measuring", false);
  addSwitch(measuring, "shadowRoulette", tr("Shadow-ray roulette"),
            tr("Trace a light sample's shadow ray only as often as it can matter: the same picture, faster, a little "
               "grainier a sample. Off traces every one. A change starts the still over."),
            &RenderSettings::shadowRoulette);
  addSwitch(measuring, "keepDrawing", tr("Keep drawing"),
            tr("Draw moving frames while the view stands, as though it moved, so the status bar's frame rate and "
               "trace time can be read standing. No still while it is on, and the GPU stays busy."),
            &RenderSettings::keepDrawing);

  auto* reset = new QPushButton(tr("Reset"));
  reset->setToolTip(tr("Every render setting as it starts"));
  connect(reset, &QPushButton::clicked, this, [this] { apply(RenderSettings{}); });
  auto* buttons = new QHBoxLayout;
  buttons->addStretch();
  buttons->addWidget(reset);
  column->addLayout(buttons);
  column->addStretch();

  // the World tab's Grass shadows: kept with the rest, its switch there (setGrassShadows)
  m_load.push_back([this](QSettings& saved) {
    m_settings.grassShadows = saved.value("grassShadows", m_settings.grassShadows).toBool();
  });
  m_save.push_back([this](QSettings& saved) { saved.setValue("grassShadows", m_settings.grassShadows); });

  QSettings saved;
  saved.beginGroup(kGroup);
  for(const auto& load : m_load)
    load(saved);
  m_settings = m_settings.sanitized();
  refresh();
}

void RenderPanel::setGrassShadows(bool on) {
  RenderSettings settings = m_settings;
  settings.grassShadows   = on;
  apply(settings);
}

void RenderPanel::useDefaults() {
  m_keep     = false;
  m_settings = {};
  refresh();
}

void RenderPanel::showLiveHairForRun() {
  m_keep              = false;
  m_settings.liveHair = true;
  refresh();
  if(m_onChange)
    m_onChange(m_settings);
}

void RenderPanel::addNits(QFormLayout*   form,
                          const char*    key,
                          const QString& label,
                          const QString& tip,
                          const Count&   count,
                          uint32_t RenderSettings::* field,
                          std::function<bool()>      enabled) {
  m_controls.number(
      form, label, tip, count, [this, field] { return int(m_settings.*field); },
      [this, field](int nits) {
        RenderSettings settings = m_settings;
        settings.*field         = uint32_t(std::max(nits, 0));
        apply(settings);  // within its range, or 0
      },
      std::move(enabled));
  m_load.push_back(
      [this, key, field](QSettings& saved) { m_settings.*field = saved.value(key, m_settings.*field).toUInt(); });
  m_save.push_back([this, key, field](QSettings& saved) { saved.setValue(key, m_settings.*field); });
}

void RenderPanel::apply(const RenderSettings& settings) {
  m_settings = settings.sanitized();
  if(m_keep) {
    QSettings saved;
    saved.beginGroup(kGroup);
    for(const auto& save : m_save)
      save(saved);
  }
  refresh();
  if(m_onChange)
    m_onChange(m_settings);
}

void RenderPanel::refresh() {
  m_controls.refresh();
}

template <class T>
void RenderPanel::addChoice(QFormLayout*           form,
                            const char*            key,
                            const QString&         label,
                            const QString&         tip,
                            std::vector<Choice<T>> choices,
                            T RenderSettings::*   field,
                            std::function<bool()> enabled) {
  QStringList labels;
  for(const Choice<T>& choice : choices)
    labels.append(choice.label);
  m_controls.choice(
      form, label, tip, labels,
      [this, choices, field] {
        for(size_t i = 0; i < choices.size(); ++i)
          if(choices[i].value == m_settings.*field)
            return int(i);
        return -1;
      },
      [this, choices, field](int index) {
        RenderSettings settings = m_settings;
        settings.*field         = choices.at(size_t(index)).value;
        apply(settings);
      },
      std::move(enabled));
  // saved by the choice's name, so that reordering or adding choices keeps what was chosen
  m_load.push_back([this, key, choices, field](QSettings& saved) {
    const QString name = saved.value(key).toString();
    for(const Choice<T>& choice : choices)
      if(name == QLatin1String(choice.key))
        m_settings.*field = choice.value;
  });
  m_save.push_back([this, key, choices, field](QSettings& saved) {
    for(const Choice<T>& choice : choices)
      if(choice.value == m_settings.*field)
        saved.setValue(key, QLatin1String(choice.key));
  });
}

void RenderPanel::addSwitch(QFormLayout*   form,
                            const char*    key,
                            const QString& label,
                            const QString& tip,
                            bool RenderSettings::* field,
                            std::function<bool()>  enabled) {
  m_controls.toggle(
      form, label, tip, [this, field] { return m_settings.*field; },
      [this, field](bool on) {
        RenderSettings settings = m_settings;
        settings.*field         = on;
        apply(settings);
      },
      std::move(enabled));
  m_load.push_back(
      [this, key, field](QSettings& saved) { m_settings.*field = saved.value(key, m_settings.*field).toBool(); });
  m_save.push_back([this, key, field](QSettings& saved) { saved.setValue(key, m_settings.*field); });
}

void RenderPanel::addFrameLimit(QFormLayout* form, const char* key, const QString& tip) {
  m_controls.number(
      form, tr("Frame limit"), tip, kFrameLimitCount, [this] { return int(m_settings.frameLimit); },
      [this](int fps) {
        RenderSettings settings = m_settings;
        settings.frameLimit     = uint32_t(fps);
        apply(settings);  // within the pacer's range, or off
      });
  // a number, or an earlier version's choice: "off", or the number's own name
  m_load.push_back([this, key](QSettings& saved) {
    bool           isNumber = false;
    const uint32_t fps      = saved.value(key).toString().toUInt(&isNumber);
    if(isNumber)
      m_settings.frameLimit = fps;
    else if(saved.value(key).toString() == QLatin1String("off"))
      m_settings.frameLimit = 0;
  });
  m_save.push_back([this, key](QSettings& saved) { saved.setValue(key, m_settings.frameLimit); });
}

void RenderPanel::addKeepDetail(QFormLayout* form, const char* key, const QString& tip, std::function<bool()> enabled) {
  m_controls.slider(
      form, tr("Keep detail"), tip, kKeepDetailRange, [this] { return double(m_settings.keepDetail); },
      [this](double value) {
        RenderSettings settings = m_settings;
        settings.keepDetail     = float(value);
        apply(settings);
      },
      std::move(enabled));
  m_load.push_back(
      [this, key](QSettings& saved) { m_settings.keepDetail = saved.value(key, m_settings.keepDetail).toFloat(); });
  m_save.push_back([this, key](QSettings& saved) { saved.setValue(key, m_settings.keepDetail); });
}

}  // namespace fv::app
