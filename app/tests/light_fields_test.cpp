// A light prop's editor: its temperature from its colour, a change of type, and its rows as the light's
// type has them, each change an undo step of the session's
#include "app/light_fields.hpp"

#include "engine/scene/color.hpp"
#include "engine/scene/light_mix.hpp"
#include "engine/session/session.hpp"

#include <gtest/gtest.h>

#include <QApplication>
#include <QComboBox>
#include <QFormLayout>
#include <QWidget>

using fv::app::kLightTemperatures;
using fv::scene::Light;

namespace {

QApplication& application() {
  if(auto* made = qobject_cast<QApplication*>(QCoreApplication::instance()))
    return *made;
  static int          argc   = 1;
  static char         name[] = "fv_app_tests";
  static char*        argv[] = {name, nullptr};
  static QApplication app(argc, argv);
  return app;
}

// A display that draws nothing: the session's edits are what is looked at
struct NoDisplay : fv::session::Display {
  void setStage(const fv::scene::Stage&) override {}
  void setFraming(const fv::scene::Framing&) override {}
  void setScene(std::shared_ptr<const fv::scene::RenderScene>, const fv::scene::Bounds&, std::function<void(Built)>) override {}
  void setEnvironmentImage(std::shared_ptr<const fv::scene::EnvironmentImage>, std::function<void(std::string)>) override {}
};

}  // namespace

TEST(LightFields, ATemperaturesColourIsKnownByItsTemperature) {
  for(size_t i = 0; i < kLightTemperatures.size(); ++i)
    EXPECT_EQ(fv::app::temperatureOf(fv::scene::linearFromSrgb(fv::scene::kelvinSrgb(kLightTemperatures[i].kelvin))), int(i));
  EXPECT_EQ(fv::app::temperatureOf(glm::vec3(0.0f, 1.0f, 0.0f)), -1);
}

TEST(LightFields, ATypeChangeKeepsASpheresSizeAndGivesADiskTheOldAppsRadius) {
  fv::doc::PropLight point{.light = {.type = Light::Type::Point, .size = 0.2f}};
  const auto         spot = fv::app::withType(point, Light::Type::Spot);
  EXPECT_FLOAT_EQ(spot.light.size, 0.2f);
  const auto sun = fv::app::withType(spot, Light::Type::Directional);
  EXPECT_FLOAT_EQ(sun.light.size, Light::directionalSize(0.05f));
  EXPECT_FLOAT_EQ(fv::app::withType(sun, Light::Type::Point).light.size, 0.05f);
}

TEST(LightFields, ItsRowsAreTheLightsTypesAndEachChangeIsAnUndoStep) {
  application();
  NoDisplay                          display;
  std::vector<std::function<void()>> posted;
  fv::session::Session session(display, [&](std::function<void()> job) { posted.push_back(std::move(job)); });
  const uint32_t       lamp = session.addLight(Light::Type::Point);
  QWidget              panel;
  auto*                form = new QFormLayout(&panel);
  fv::app::Controls    controls;
  fv::app::addLightFields(controls, form, session, [&] { return session.selected(); });
  controls.refresh();
  // a point's strength in candela and its sphere shown; a spot's cones and a directional light's lux not
  const auto shownRows = [&] {
    int shown = 0;
    for(int row = 0; row < form->rowCount(); ++row)
      shown += form->isRowVisible(row) ? 1 : 0;
    return shown;
  };
  EXPECT_EQ(shownRows(), 6);  // type, colour, temperature, strength, size, mix group

  // the type: a spot shows its cones
  auto* type = qobject_cast<QComboBox*>(form->itemAt(0, QFormLayout::FieldRole)->widget());
  ASSERT_TRUE(type);
  type->activated(int(Light::Type::Spot));
  EXPECT_EQ(session.document().scene->find(lamp)->light->light.type, Light::Type::Spot);
  EXPECT_EQ(session.history().undoLabel(), "Change Point light");
  controls.refresh();
  EXPECT_EQ(shownRows(), 8);

  // the temperature sets the colour
  auto* temperature = qobject_cast<QComboBox*>(form->itemAt(2, QFormLayout::FieldRole)->widget());
  ASSERT_TRUE(temperature);
  temperature->activated(0);
  EXPECT_EQ(fv::scene::srgbFromLinear(session.document().scene->find(lamp)->light->light.color),
            fv::scene::kelvinSrgb(kLightTemperatures[0].kelvin));
  controls.refresh();
  EXPECT_EQ(temperature->currentIndex(), 0);

  // nothing named: the rows can't change anything
  session.setSelected(0);
  controls.refresh();
  EXPECT_FALSE(type->isEnabled());
}
