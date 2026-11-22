// The backdrop's plants through the session (session/session_plants.cpp): the kit read off the UI thread,
// a meadow planted and drawn with its own ground in the floor's place, planted again for another density and
// gone with a backdrop of none; a planet planted by its biomes; a folder with no kit planting nothing.

#include "engine/session/session.hpp"

#include "engine/plants/tests/kit_fixture.hpp"
#include "engine/scene/world_draw.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>

using fv::scene::Backdrop;
using fv::scene::Stage;
using fv::session::Display;
using fv::session::PlantsInfo;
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

struct FakeDisplay : Display {
  std::vector<std::shared_ptr<const fv::scene::RenderScene>> scenes;
  void                                                       setStage(const Stage&) override {}
  void                                                       setFraming(const fv::scene::Framing&) override {}
  void setScene(std::shared_ptr<const fv::scene::RenderScene> scene, const fv::scene::Bounds&, std::function<void(Built)> done) override {
    scenes.push_back(std::move(scene));
    done(Built{});
  }
  void setEnvironmentImage(std::shared_ptr<const fv::scene::EnvironmentImage>, std::function<void(std::string)> done) override {
    done({});
  }
  /// Whether the scene last sent has land of its own round it
  bool onLand() const { return !scenes.empty() && scenes.back()->world && scenes.back()->world->land; }
  /// How many of its placements no prop placed
  size_t worldPlacements() const {
    size_t n = 0;
    if(!scenes.empty())
      for(const auto& p : scenes.back()->placements)
        n += p.prop == 0;
    return n;
  }
};

/// Every role a meadow, a forest and a planet plant, two variants each, and a meadow's ground
void writeFullKit(const std::filesystem::path& dir) {
  fv::plants::test::writeKit(dir,
                             {{"grass", 2},
                              {"flower", 1},
                              {"fern", 1},
                              {"sapling", 2},
                              {"tree", 2},
                              {"shrub", 1},
                              {"rock", 2},
                              {"stump", 1},
                              {"log", 1},
                              {"broadleaf", 1},
                              {"pine", 1},
                              {"drytree", 1},
                              {"drybush", 1},
                              {"boulder", 1}},
                             fv::plants::kKitRecipe);
}

}  // namespace

TEST(SessionPlants, AMeadowIsPlantedOffTheUiThreadWithItsOwnGround) {
  fv::plants::test::TempDir kit("fv-session-meadow");
  writeFullKit(kit.path);
  UiQueue     ui;
  FakeDisplay display;
  Session     session(display, ui.poster());
  session.show();
  int told = 0;
  session.setPlantsListener([&] { ++told; });
  session.setKitFolder(kit.path);
  Backdrop meadow;
  meadow.kind = Backdrop::Kind::Meadow;
  session.setBackdrop(meadow);
  ASSERT_TRUE(ui.runUntil([&] { return display.onLand() && session.plants().stand == PlantsInfo::Stand::Ready; }));
  const PlantsInfo info = session.plants();
  EXPECT_TRUE(info.kit.ready);
  EXPECT_GT(info.plants, 1000u) << "grass round the figures, the layers out to the horizon";
  EXPECT_GT(info.instances, 0u);
  EXPECT_GT(info.meshBytes, 0u);
  EXPECT_GT(told, 0);
  // drawn: the garden's parts at their places, and the land's ground
  EXPECT_EQ(display.worldPlacements(), info.instances + 1);
  const fv::scene::RenderScene& scene = *display.scenes.back();
  EXPECT_TRUE(scene.firstProblem().empty()) << scene.firstProblem();
  EXPECT_FALSE(scene.world->radius > 0.0) << "land has no sea";
  // thicker, more of them
  Backdrop thick = meadow;
  thick.density  = 2.0;
  session.setBackdrop(thick);
  ASSERT_TRUE(ui.runUntil([&] { return session.plants().plants > info.plants * 3 / 2; }));
  // none: no land, no plants
  session.setBackdrop(Backdrop{});
  ASSERT_TRUE(ui.runUntil([&] { return !display.scenes.empty() && !display.scenes.back()->world; }, 10s));
  EXPECT_EQ(display.worldPlacements(), 0u);
  EXPECT_EQ(session.plants().stand, PlantsInfo::Stand::Off);
}

TEST(SessionPlants, AFolderWithNoKitPlantsNothingAndSaysSo) {
  fv::plants::test::TempDir empty("fv-session-nokit");
  UiQueue                   ui;
  FakeDisplay               display;
  Session                   session(display, ui.poster());
  session.show();
  session.setKitFolder(empty.path);
  Backdrop forest;
  forest.kind = Backdrop::Kind::Forest;
  session.setBackdrop(forest);
  ASSERT_TRUE(ui.runUntil([&] { return session.plants().stand == PlantsInfo::Stand::Missing; }, 10s));
  EXPECT_TRUE(session.plants().error.empty()) << "a folder not filled yet is no fault";
  EXPECT_FALSE(session.plants().kit.ready);
  EXPECT_FALSE(display.onLand());
}

TEST(SessionPlants, APlanetIsPlantedByItsBiomes) {
  fv::plants::test::TempDir kit("fv-session-planet");
  writeFullKit(kit.path);
  UiQueue     ui;
  FakeDisplay display;
  Session     session(display, ui.poster());
  session.show();
  session.setKitFolder(kit.path);
  Backdrop planet;
  planet.kind     = Backdrop::Kind::Planet;
  planet.radiusKm = Backdrop::kRadiusKm.from;
  planet.seed     = 5;
  session.setBackdrop(planet);
  // its quads made with what stands on them, its grass round the figures and the eye
  ASSERT_TRUE(ui.runUntil(
      [&] {
        return session.planet().stand == Session::PlanetInfo::Stand::Ready && session.plants().stand == PlantsInfo::Stand::Ready;
      },
      120s));
  ASSERT_TRUE(ui.runUntil([&] { return session.plants().plants > 0; }, 60s));
  const fv::scene::RenderScene& scene = *display.scenes.back();
  EXPECT_TRUE(scene.firstProblem().empty()) << scene.firstProblem();
  ASSERT_TRUE(scene.world);
  EXPECT_FALSE(scene.world->land);
  // drawn on the planet's ground: its quads and their plants, no prop's
  EXPECT_GT(display.worldPlacements(), session.planet().quads);
  // and gone with it
  session.setBackdrop(Backdrop{});
  ASSERT_TRUE(ui.runUntil([&] { return !display.scenes.empty() && !display.scenes.back()->world; }, 10s));
  EXPECT_EQ(display.worldPlacements(), 0u);
}
