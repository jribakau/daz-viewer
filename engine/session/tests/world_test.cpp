// The backdrop through the session (session/session_world.cpp): a planet made off the UI thread and its
// ground drawn with the document's scene, made again only for what makes its land, gone with a backdrop
// of none; a planet file's numbers taken into the backdrop; the backdrop saved and read back; Go to's
// places and the view it moves to; the planet's map.

#include "engine/session/session.hpp"

#include "engine/scene/camera.hpp"
#include "engine/scene/world_draw.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <mutex>
#include <string>

using fv::scene::Backdrop;
using fv::scene::Stage;
using fv::session::Display;
using fv::session::Session;

namespace {

using namespace std::chrono_literals;

// What the workers and the display hand back for the UI thread, run when the test says
class UiQueue {
public:
  Session::ToUi poster() {
    return [this](std::function<void()> job) {
      std::lock_guard lock(m_mutex);
      m_jobs.push_back(std::move(job));
      m_posted.notify_all();
    };
  }
  /// Runs jobs as they come until `done` holds, up to `timeout`; false when it never did
  bool runUntil(const std::function<bool()>& done, std::chrono::milliseconds timeout = 60s) {
    const auto until = std::chrono::steady_clock::now() + timeout;
    while(!done()) {
      std::function<void()> job;
      {
        std::unique_lock lock(m_mutex);
        if(!m_posted.wait_until(lock, until, [this] { return !m_jobs.empty(); }))
          return done();
        job = std::move(m_jobs.front());
        m_jobs.pop_front();
      }
      job();
    }
    return true;
  }

private:
  std::mutex                        m_mutex;
  std::condition_variable           m_posted;
  std::deque<std::function<void()>> m_jobs;
};

// The viewport as the session sees it: the stages and scenes it was sent, each scene built at once
struct FakeDisplay : Display {
  std::vector<Stage>                                         stages;
  std::vector<std::shared_ptr<const fv::scene::RenderScene>> scenes;
  void setStage(const Stage& stage) override { stages.push_back(stage); }
  void setFraming(const fv::scene::Framing&) override {}
  void setScene(std::shared_ptr<const fv::scene::RenderScene> scene, const fv::scene::Bounds&, std::function<void(Built)> done) override {
    scenes.push_back(std::move(scene));
    done(Built{});
  }
  void setEnvironmentImage(std::shared_ptr<const fv::scene::EnvironmentImage>, std::function<void(std::string)> done) override {
    done({});
  }
  /// Whether the scene last sent stands on a planet
  bool onPlanet() const { return !scenes.empty() && scenes.back()->world != nullptr; }
};

std::filesystem::path folderOf(const std::string& name) {
  const std::filesystem::path path = std::filesystem::path(testing::TempDir()) / "fv_session_world" / name;
  std::filesystem::create_directories(path);
  return path;
}

// A small planet: quick to make
Backdrop smallPlanet() {
  Backdrop b;
  b.kind     = Backdrop::Kind::Planet;
  b.radiusKm = Backdrop::kRadiusKm.from;
  b.seed     = 5;
  return b;
}

}  // namespace

TEST(SessionWorld, APlanetIsMadeOffTheUiThreadAndDrawnUnderTheScene) {
  UiQueue     ui;
  FakeDisplay display;
  Session     session(display, ui.poster());
  session.show();
  int told = 0;
  session.setPlanetListener([&] { ++told; });
  session.setBackdrop(smallPlanet());
  // the stage has it at once; the planet is being made
  EXPECT_TRUE(display.stages.back().backdrop.isPlanet());
  EXPECT_EQ(session.planet().stand, Session::PlanetInfo::Stand::Making);
  ASSERT_TRUE(ui.runUntil([&] { return display.onPlanet(); }));
  const Session::PlanetInfo info = session.planet();
  EXPECT_EQ(info.stand, Session::PlanetInfo::Stand::Ready);
  EXPECT_GT(info.quads, 0u);
  EXPECT_GT(info.triangles, 0u);
  EXPECT_GT(info.meshBytes, 0u);
  EXPECT_DOUBLE_EQ(info.radiusKm, 2.0);
  EXPECT_DOUBLE_EQ(info.levelM, fv::world::kClearing) << "nothing stands in the scene";
  EXPECT_GT(info.made, 0u);
  EXPECT_GT(told, 0);
  // its ground and water are the scene's parts, drawn with two materials of its own
  const auto& scene = *display.scenes.back();
  ASSERT_TRUE(scene.world);
  EXPECT_FALSE(scene.parts.empty());
  EXPECT_EQ(scene.materials[scene.world->groundMaterial].name, "Planet ground");
  EXPECT_EQ(scene.materials[scene.world->waterMaterial].name, "Planet water");
  EXPECT_TRUE(scene.firstProblem().empty()) << scene.firstProblem();
  EXPECT_NEAR(scene.world->radius, 2000.0, 1e-9);
  EXPECT_LT(scene.world->centre.y, -1900.0) << "under the figures";
  // nothing in the document: nothing to save
  EXPECT_FALSE(session.modified());

  // the waves and the bodies are the stage's to draw: no planet made again, no scene
  const size_t scenes = display.scenes.size();
  Backdrop     calmer = session.document().stage.backdrop;
  calmer.waves        = 0.1;
  calmer.bodies.clear();
  session.setBackdrop(calmer);
  EXPECT_EQ(display.stages.back().backdrop.waves, 0.1);
  EXPECT_EQ(session.planet().stand, Session::PlanetInfo::Stand::Ready);
  EXPECT_EQ(session.planet().made, info.made) << "the same planet";
  EXPECT_EQ(display.scenes.size(), scenes);

  // another seed: another planet, the one drawn standing until it is whole, and making until then
  Backdrop other = calmer;
  other.seed     = 6;
  session.setBackdrop(other);
  EXPECT_EQ(session.planet().stand, Session::PlanetInfo::Stand::Making);
  EXPECT_EQ(session.planet().made, 0u) << "none made of it yet";
  ASSERT_TRUE(ui.runUntil(
      [&] { return session.planet().stand == Session::PlanetInfo::Stand::Ready && display.scenes.size() > scenes; }));
  EXPECT_TRUE(display.onPlanet());
  EXPECT_GT(session.planet().made, info.made) << "another planet";

  // none: drawn again without it
  Backdrop none = other;
  none.kind     = Backdrop::Kind::None;
  session.setBackdrop(none);
  EXPECT_EQ(session.planet().stand, Session::PlanetInfo::Stand::Off);
  ASSERT_TRUE(ui.runUntil([&] { return !display.onPlanet(); }));
}

TEST(SessionWorld, APlanetFilesNumbersComeIntoTheBackdrop) {
  const std::filesystem::path planets = folderOf("planets");
  std::ofstream(planets / "tiny.json", std::ios::binary) << R"({"name": "Tiny", "seed": 9, "radius": 3, "sea": 0.4, "relief": 0.5, "site": [10, 20],
            "features": [{"kind": "peak", "name": "the hill", "at": [12, 22], "width": 0.4, "height": 200}],
            "places": [{"kind": "place", "name": "Nook", "at": [10.5, 20.5], "place": "hut"}]})";
  UiQueue     ui;
  FakeDisplay display;
  Session     session(display, ui.poster());
  session.show();
  session.setPlanetsFolder(planets);
  Backdrop b = smallPlanet();
  b.planet   = "tiny";
  session.setBackdrop(b);
  ASSERT_TRUE(ui.runUntil([&] { return display.onPlanet(); }));
  const Backdrop& now = session.document().stage.backdrop;
  EXPECT_EQ(now.seed, 9);
  EXPECT_EQ(now.radiusKm, 3.0);
  EXPECT_EQ(now.sea, 0.4);
  EXPECT_EQ(now.relief, 0.5);
  EXPECT_EQ(session.planet().name, "Tiny");

  // Go to: where the figures stand first, then what the file names
  std::vector<fv::world::Spot> spots;
  session.listPlanetSpots([&](std::vector<fv::world::Spot> listed) { spots = std::move(listed); });
  ASSERT_TRUE(ui.runUntil([&] { return !spots.empty(); }));
  EXPECT_EQ(spots[0].kind, "home");
  EXPECT_TRUE(std::ranges::any_of(spots, [](const fv::world::Spot& s) { return s.name == "Nook"; }));
  EXPECT_TRUE(
      std::ranges::any_of(spots, [](const fv::world::Spot& s) { return s.name == "the hill" && s.kind == "peak"; }));
  // there: the view moves to it, the figures from a few metres off for home
  session.setViewSize(800.0f, 600.0f);
  session.goToSpot(spots[0]);
  EXPECT_NEAR(display.stages.back().view.eye.z, float(fv::world::kHomeEye.z), 1e-3f);
  const auto nook = std::ranges::find_if(spots, [](const fv::world::Spot& s) { return s.name == "Nook"; });
  session.goToSpot(*nook);
  EXPECT_GT(glm::length(display.stages.back().view.eye), 30.0f) << "over the place, some 40 m off, not the figures";
  // over the hill, two degrees east and north of the figures: the view leans so that its horizon is the
  // planet's there, its up the planet's vertical about the line of sight
  const auto hill = std::ranges::find_if(spots, [](const fv::world::Spot& s) { return s.name == "the hill"; });
  session.goToSpot(*hill);
  const fv::scene::CameraView& view    = display.stages.back().view;
  const glm::vec3              forward = glm::normalize(view.target - view.eye);
  fv::world::World             planet;  // what the planet's up there is of: its centre and radius (the floor at 0)
  planet.frame.centre      = display.scenes.back()->world->centre;
  planet.spec.radius       = display.scenes.back()->world->radius;
  const glm::vec3 vertical = glm::vec3(fv::world::viewUp(planet, glm::dvec3(view.eye)));
  const glm::vec3 level    = glm::normalize(vertical - forward * glm::dot(vertical, forward));
  EXPECT_GT(std::abs(view.rollDeg), 0.3f) << "the planet's vertical leans there";
  EXPECT_GT(glm::dot(glm::vec3(fv::scene::cameraToWorld(view)[1]), level), std::cos(0.1f * 3.14159265f / 180.0f));

  // its map, off the UI thread
  fv::world::PlanetMap map;
  session.drawPlanetMap({.width = 64, .height = 32}, [&](fv::world::PlanetMap drawn) { map = std::move(drawn); });
  ASSERT_TRUE(ui.runUntil([&] { return !map.rgb.empty() || !map.error.empty(); }));
  EXPECT_TRUE(map.error.empty()) << map.error;
  EXPECT_EQ(map.rgb.size(), size_t(64) * 32 * 3);
  EXPECT_EQ(map.radiusKm, 3.0);
  ASSERT_EQ(map.marks.features.size(), 1u);
  ASSERT_EQ(map.marks.places.size(), 1u);
  EXPECT_NEAR(map.site.x, 10.0, 1e-6) << "the file's site, dry land";
  EXPECT_TRUE(session.takeNotices().empty()) << "nothing to say of it";

  // the file edited since: read again as the backdrop is next set (here the waves), and the planet made again
  std::ofstream(planets / "tiny.json", std::ios::binary) << R"({"name": "Tiny", "seed": 9, "radius": 3, "sea": 0.4, "relief": 0.5, "site": [10, 20],
            "features": [{"kind": "peak", "name": "the hill", "at": [12, 22], "width": 0.4, "height": 200},
                         {"kind": "peak", "name": "the other hill", "at": [8, 18], "width": 0.4, "height": 150}],
            "places": [{"kind": "place", "name": "Nook", "at": [10.5, 20.5], "place": "hut"}]})";
  const uint64_t was    = session.planet().made;
  Backdrop       calmer = session.document().stage.backdrop;
  calmer.waves          = 0.3;
  session.setBackdrop(calmer);
  ASSERT_TRUE(ui.runUntil(
      [&] { return session.planet().made != was && session.planet().stand == Session::PlanetInfo::Stand::Ready; }));
  fv::world::PlanetMap edited;
  session.drawPlanetMap({.width = 64, .height = 32}, [&](fv::world::PlanetMap drawn) { edited = std::move(drawn); });
  ASSERT_TRUE(ui.runUntil([&] { return !edited.rgb.empty() || !edited.error.empty(); }));
  EXPECT_EQ(edited.marks.features.size(), 2u);
  // and set again with the file as it is: nothing made again
  const uint64_t remade = session.planet().made;
  calmer.waves          = 0.4;
  session.setBackdrop(calmer);
  ui.runUntil([] { return false; }, 300ms);
  EXPECT_EQ(session.planet().made, remade);
}

TEST(SessionWorld, APlanetFilesSiteThatIsntDryLandIsSaid) {
  const std::filesystem::path planets = folderOf("wet");
  // a deep sea over the site the file asks for
  std::ofstream(planets / "wet.json", std::ios::binary) << R"({"name": "Wet", "seed": 4, "radius": 3, "sea": 0.5, "site": [10, 20],
            "features": [{"kind": "sea", "at": [10, 20], "width": 2, "amount": 4}]})";
  UiQueue     ui;
  FakeDisplay display;
  Session     session(display, ui.poster());
  session.show();
  session.setPlanetsFolder(planets);
  Backdrop b = smallPlanet();
  b.planet   = "wet";
  session.setBackdrop(b);
  ASSERT_TRUE(ui.runUntil([&] { return display.onPlanet(); }));
  const std::vector<Session::Notice> notices = session.takeNotices();
  ASSERT_EQ(notices.size(), 1u);
  EXPECT_EQ(notices[0].about, Session::Notice::About::World);
  EXPECT_NE(notices[0].text.find("not on dry land"), std::string::npos) << notices[0].text;
  EXPECT_GT(glm::length(session.planet().site - glm::dvec2(10.0, 20.0)), 0.1) << "the seed's own site";
}

TEST(SessionWorld, TheBackdropIsSavedAndReadBack) {
  const std::filesystem::path folder = folderOf("save");
  // a scene of one triangle, so there is something to save
  const float positions[] = {0, 0, 0, 1, 0, 0, 0, 2, 0};
  std::ofstream(folder / "triangle.bin", std::ios::binary).write(reinterpret_cast<const char*>(positions), sizeof(positions));
  std::ofstream(folder / "triangle.gltf", std::ios::binary) << R"({"asset": {"version": "2.0"}, "scene": 0, "scenes": [{"nodes": [0]}],
  "nodes": [{"mesh": 0}], "meshes": [{"primitives": [{"attributes": {"POSITION": 0}}]}],
  "buffers": [{"uri": "triangle.bin", "byteLength": 36}], "bufferViews": [{"buffer": 0, "byteLength": 36}],
  "accessors": [{"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [0, 0, 0], "max": [1, 2, 0]}]})";
  UiQueue     ui;
  FakeDisplay display;
  Session     session(display, ui.poster());
  session.show();
  session.open(folder / "triangle.gltf");
  ASSERT_TRUE(ui.runUntil([&] { return !display.scenes.empty() && !display.scenes.back()->parts.empty(); }));
  Backdrop b = smallPlanet();
  b.wind     = 25.0;
  b.bodies.push_back({.azimuthDeg = 100.0, .kind = fv::scene::BackdropBody::Kind::Gas});
  session.setBackdrop(b);
  EXPECT_TRUE(session.modified()) << "a stage edit, saved";
  ASSERT_TRUE(ui.runUntil([&] { return display.onPlanet(); }));
  // the triangle stands on it: its bounds' lowest point is the planet's floor
  EXPECT_GT(display.scenes.back()->parts.size(), 1u);
  EXPECT_EQ(display.scenes.back()->world->floor, 0.0);
  const std::filesystem::path path = folder / "planet.fvscene";
  ASSERT_EQ(session.save(path), "");
  EXPECT_FALSE(session.modified());

  UiQueue     ui2;
  FakeDisplay display2;
  Session     again(display2, ui2.poster());
  again.show();
  again.open(path);
  ASSERT_TRUE(ui2.runUntil([&] { return display2.onPlanet(); }));
  EXPECT_EQ(again.document().stage.backdrop, b);
}

TEST(SessionWorld, TheFloorStaysAsAPropMovesAndTheLandIsLevelAsFarAsItReachesOnceItStandsStill) {
  const std::filesystem::path folder      = folderOf("reach");
  const float                 positions[] = {0, 0, 0, 1, 0, 0, 0, 2, 0};
  std::ofstream(folder / "triangle.bin", std::ios::binary).write(reinterpret_cast<const char*>(positions), sizeof(positions));
  std::ofstream(folder / "triangle.gltf", std::ios::binary) << R"({"asset": {"version": "2.0"}, "scene": 0, "scenes": [{"nodes": [0]}],
  "nodes": [{"mesh": 0}], "meshes": [{"primitives": [{"attributes": {"POSITION": 0}}]}],
  "buffers": [{"uri": "triangle.bin", "byteLength": 36}], "bufferViews": [{"buffer": 0, "byteLength": 36}],
  "accessors": [{"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [0, 0, 0], "max": [1, 2, 0]}]})";
  UiQueue     ui;
  FakeDisplay display;
  Session     session(display, ui.poster());
  session.show();
  session.open(folder / "triangle.gltf");
  ASSERT_TRUE(ui.runUntil([&] { return !display.scenes.empty() && !display.scenes.back()->parts.empty(); }));
  session.setBackdrop(smallPlanet());
  ASSERT_TRUE(ui.runUntil([&] { return display.onPlanet(); }));
  // a metre out: level ten metres round once measured, a moment after it stood still
  ASSERT_TRUE(ui.runUntil([&] { return session.planet().levelM == 10.0; }));
  const uint64_t made = session.planet().made;
  // moved 30 m out and 2 m down: the planet stays where it stood (the floor is taken as props come and go),
  // and once it stands still the land is level that far, the same planet's quads made again
  const uint32_t       id = session.document().scene->props.at(0).id;
  fv::scene::Transform moved;
  moved.translation = glm::vec3(30.0f, -2.0f, 0.0f);
  const size_t sent = display.scenes.size();
  session.setPlacement(id, moved);
  ASSERT_TRUE(ui.runUntil([&] { return display.scenes.size() > sent; }));
  ASSERT_TRUE(display.onPlanet());
  EXPECT_EQ(display.scenes.back()->world->floor, 0.0) << "the planet doesn't move with the prop";
  ASSERT_TRUE(ui.runUntil([&] { return session.planet().levelM == 40.0; }));
  EXPECT_EQ(session.planet().made, made);
  EXPECT_EQ(display.scenes.back()->world->floor, 0.0);

  // another planet asked for: while it is made, the one that stands is drawn with its own sea under it
  Backdrop larger = session.document().stage.backdrop;
  larger.radiusKm = 3.0;
  session.setBackdrop(larger);
  ASSERT_EQ(session.planet().stand, Session::PlanetInfo::Stand::Making);
  moved.translation   = glm::vec3(31.0f, -2.0f, 0.0f);
  const size_t before = display.scenes.size();
  session.setPlacement(id, moved);
  ASSERT_TRUE(ui.runUntil([&] { return display.scenes.size() > before; }));
  ASSERT_TRUE(display.onPlanet()) << "not dropped while the next is made";
  if(session.planet().stand == Session::PlanetInfo::Stand::Making)
    EXPECT_NEAR(display.scenes.back()->world->radius, 2000.0, 1e-9) << "the last planet's cut, with its own sea";
  ASSERT_TRUE(ui.runUntil([&] {
    return session.planet().stand == Session::PlanetInfo::Stand::Ready && display.scenes.back()->world->radius > 2500.0;
  }));
}
