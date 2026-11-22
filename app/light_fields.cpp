#include "app/light_fields.hpp"

#include "engine/scene/color.hpp"
#include "engine/scene/light_mix.hpp"
#include "engine/scene/math.hpp"
#include "engine/session/session.hpp"

#include <QFormLayout>
#include <QObject>

#include <cmath>

namespace fv::app {

namespace {
using Type = scene::Light::Type;

// the sliders' ranges, the old app's (PropInspector): a point's or a spot's strength in candela, a
// directional light's in lux, a sphere's radius to a metre; most of each slider for the low end
const Range kCandela{.min = 0.0, .max = 500.0, .step = 1.0, .decimals = 0, .unit = QStringLiteral("cd"), .power = 2.0};
const Range kLux{.min = 0.0, .max = 20.0, .step = 0.1, .decimals = 1, .unit = QStringLiteral("lux")};
const Range kRadius{.min = 0.0, .max = 1.0, .step = 0.005, .decimals = 3, .unit = QStringLiteral("m"), .power = 2.0};
// a directional light's disk across, degrees, as the sun's Size: the real sun's half a degree to a
// softbox's 30
const Range kDiskAcross{.min = 0.0, .max = 30.0, .step = 0.01, .unit = QStringLiteral("°"), .power = 2.0};
// a spot's cone, degrees from its axis: a pencil beam to nearly a hemisphere
const Range kCone{.min = 1.0, .max = 89.0, .step = 1.0, .decimals = 0, .unit = QStringLiteral("°")};
const Range kHardCentre{.min = 0.0, .max = 89.0, .step = 1.0, .decimals = 0, .unit = QStringLiteral("°")};
// the old app's radius of a new light, which a type change gives a sphere coming from a disk
constexpr float kDefaultRadius = 0.05f;
}  // namespace

int temperatureOf(const glm::vec3& color) {
  const uint32_t srgb = scene::srgbFromLinear(color);
  for(size_t i = 0; i < kLightTemperatures.size(); ++i)
    if(scene::kelvinSrgb(kLightTemperatures[i].kelvin) == srgb)
      return int(i);
  return -1;
}

void addTemperatureChoice(Controls&                      controls,
                          QFormLayout*                   form,
                          std::function<glm::vec3()>     get,
                          std::function<void(glm::vec3)> set,
                          std::function<bool()>          enabled) {
  QStringList temperatures;
  for(const LightTemperature& t : kLightTemperatures)
    temperatures << QObject::tr("%1 %2 K").arg(QObject::tr(t.name)).arg(double(t.kelvin));
  controls.choice(
      form, QObject::tr("Temperature"), QObject::tr("The colour of a light of that temperature, a candle's to a blue sky's"),
      temperatures, [get] { return temperatureOf(get()); },
      [set](int i) { set(scene::linearFromSrgb(scene::kelvinSrgb(kLightTemperatures[size_t(i)].kelvin))); }, std::move(enabled));
}

doc::PropLight withType(doc::PropLight light, scene::Light::Type type) {
  scene::Light& l = light.light;
  if(l.type == type)
    return light;
  if(type == Type::Directional)
    l.size = scene::Light::directionalSize(kDefaultRadius);
  else if(l.type == Type::Directional)
    l.size = kDefaultRadius;
  l.type = type;
  return light;
}

void addLightFields(Controls& controls, QFormLayout* form, session::Session& session, std::function<uint32_t()> which) {
  // the light named, else none
  const auto lit = [&session, which]() -> const doc::PropLight* {
    const doc::Prop* prop = session.document().scene->find(which());
    return prop && prop->light ? &*prop->light : nullptr;
  };
  const auto now = [lit] { return lit() ? *lit() : doc::PropLight{}; };
  const auto any = [lit] { return lit() != nullptr; };
  // a setter of a part of the light, an undo step
  const auto change = [&session, which, lit](auto edit) {
    return [&session, which, lit, edit](auto value) {
      const doc::PropLight* light = lit();
      if(!light)
        return;
      doc::PropLight changed = *light;
      edit(changed, value);
      session.setLight(which(), changed);
    };
  };
  // shows the last row added only while `shown()`, refreshed with the rest
  const auto onlyWhile = [&controls, form](std::function<bool()> shown) {
    const int row = form->rowCount() - 1;
    controls.onRefresh([form, row, shown] { form->setRowVisible(row, shown()); });
  };
  const auto is    = [now](Type type) { return [now, type] { return now().light.type == type; }; };
  const auto isNot = [now](Type type) { return [now, type] { return now().light.type != type; }; };

  controls.choice(
      form, QObject::tr("Type"),
      QObject::tr("A point lights all round; a spot within its cone, down its -Z; a directional light from far away, as a sun"),
      {QObject::tr("Point"), QObject::tr("Spot"), QObject::tr("Directional")}, [now] { return int(now().light.type); },
      [&session, which, lit](int type) {
        if(const doc::PropLight* light = lit())
          session.setLight(which(), withType(*light, Type(type)));
      },
      any);
  controls.color(
      form, QObject::tr("Colour"), QObject::tr("The light's colour"), [now] { return now().light.color; },
      change([](doc::PropLight& l, glm::vec3 c) { l.light.color = c; }), any);
  addTemperatureChoice(
      controls, form, [now] { return now().light.color; },
      change([](doc::PropLight& l, glm::vec3 c) { l.light.color = c; }), any);
  controls.slider(
      form, QObject::tr("Strength"), QObject::tr("Candela: what it gives a surface facing it a metre away"), kCandela,
      [now] { return double(now().light.intensity); },
      change([](doc::PropLight& l, double v) { l.light.intensity = float(v); }), any);
  onlyWhile(isNot(Type::Directional));
  controls.slider(
      form, QObject::tr("Strength"), QObject::tr("Lux: what it gives a surface facing it, anywhere"), kLux,
      [now] { return double(now().light.intensity); },
      change([](doc::PropLight& l, double v) { l.light.intensity = float(v); }), any);
  onlyWhile(is(Type::Directional));
  controls.slider(
      form, QObject::tr("Size"),
      QObject::tr("How large the light is, a sphere's radius: so how soft its shadows are. 0 is sharp."), kRadius,
      [now] { return double(now().light.size); }, change([](doc::PropLight& l, double v) { l.light.size = float(v); }), any);
  onlyWhile(isNot(Type::Directional));
  controls.slider(
      form, QObject::tr("Size"),
      QObject::tr("How wide the light is in the sky, seen from the scene: so how soft its shadows are. The sun is 0.53°."),
      kDiskAcross, [now] { return double(2.0f * now().light.size / scene::kDegree); },
      change([](doc::PropLight& l, double across) { l.light.size = float(across) * 0.5f * scene::kDegree; }), any);
  onlyWhile(is(Type::Directional));
  controls.slider(
      form, QObject::tr("Cone"), QObject::tr("How far from its axis the spot lights, degrees"), kCone,
      [now] { return double(now().light.outerCone / scene::kDegree); }, change([](doc::PropLight& l, double deg) {
        l.light.outerCone = float(deg) * scene::kDegree;
        l.light.innerCone = std::min(l.light.innerCone, l.light.outerCone);
      }),
      any);
  onlyWhile(is(Type::Spot));
  controls.slider(
      form, QObject::tr("Hard centre"),
      QObject::tr("Inside this angle the spot is at full strength, falling off to its cone's edge"), kHardCentre,
      [now] { return double(now().light.innerCone / scene::kDegree); }, change([](doc::PropLight& l, double deg) {
        l.light.innerCone = std::min(float(deg) * scene::kDegree, l.light.outerCone);
      }),
      any);
  onlyWhile(is(Type::Spot));
  controls.choice(
      form, QObject::tr("Mix group"),
      QObject::tr("Its group in the light mix (Light tab › Light mix), which makes each group brighter or dimmer as a whole: "
                  "the key, the fill and the rim in groups of their own balance against each other"),
      {QObject::tr("Lamps"), QObject::tr("Lamps 2"), QObject::tr("Lamps 3")}, [now] { return int(now().group); },
      change([](doc::PropLight& l, int group) { l.group = uint8_t(group); }), any);
}

}  // namespace fv::app
