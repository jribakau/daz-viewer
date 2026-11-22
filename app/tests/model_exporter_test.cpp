#include "app/model_exporter.hpp"

#include "engine/doc/document.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

using fv::app::exportedProps;
using fv::app::ExportScope;
using fv::doc::Prop;

namespace {
// A room 2 m along X, a chair in it a metre further, a hidden lamp in the chair, and a hidden prop never
// read (it was hidden when the scene was opened)
fv::doc::Scene room() {
  const auto           model = std::make_shared<const fv::scene::Model>();
  fv::doc::Scene       scene;
  fv::scene::Transform at;
  at.translation = {2, 0, 0};
  scene.props.push_back({.id = 1, .kind = Prop::Kind::Model, .name = "room", .model = model, .placement = at});
  at.translation = {1, 0, 0};
  scene.props.push_back({.id = 2, .parent = 1, .kind = Prop::Kind::Model, .name = "chair", .model = model, .placement = at});
  scene.props.push_back({.id = 3, .parent = 2, .kind = Prop::Kind::Model, .name = "lamp", .model = model, .shown = false});
  scene.props.push_back({.id = 4, .kind = Prop::Kind::Daz, .name = "figure", .shown = false});
  scene.props.push_back({.id = 5, .kind = Prop::Kind::Group, .name = "group"});
  return scene;
}

const fv::io::ExportProp* named(const std::vector<fv::io::ExportProp>& props, const std::string& name) {
  const auto found = std::ranges::find(props, name, &fv::io::ExportProp::name);
  return found == props.end() ? nullptr : &*found;
}
}  // namespace

TEST(ModelExporter, TheSceneGoesWholeItsHiddenPropsHidden) {
  const auto props = exportedProps(room(), ExportScope::Scene, 0);
  ASSERT_EQ(props.size(), 4u);  // the group draws nothing
  EXPECT_FALSE(named(props, "room")->hidden);
  EXPECT_FALSE(named(props, "chair")->hidden);
  EXPECT_TRUE(named(props, "lamp")->hidden);
  // one never read goes with no model, for the export to say it was left out
  ASSERT_TRUE(named(props, "figure"));
  EXPECT_TRUE(named(props, "figure")->hidden);
  EXPECT_FALSE(named(props, "figure")->model);
  // each where the scene puts it
  EXPECT_EQ(glm::vec3(named(props, "chair")->toWorld[3]), glm::vec3(3, 0, 0));
}

TEST(ModelExporter, ASelectionStandsAtTheOriginWithWhatStandsInIt) {
  fv::doc::Scene scene = room();
  scene.props[1].shown = false;  // the chair hidden in the scene: exported, it is what was asked for
  const auto props     = exportedProps(scene, ExportScope::Selection, 2);
  ASSERT_EQ(props.size(), 2u);
  EXPECT_EQ(glm::vec3(named(props, "chair")->toWorld[3]), glm::vec3(0, 0, 0));
  EXPECT_FALSE(named(props, "chair")->hidden);
  EXPECT_TRUE(named(props, "lamp")->hidden);
  EXPECT_TRUE(exportedProps(scene, ExportScope::Selection, 99).empty());  // a prop the scene hasn't
}
