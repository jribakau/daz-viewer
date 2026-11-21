#include "engine/daz/follow.hpp"

#include <gtest/gtest.h>

#include <random>

using fv::daz::bindToSurface;
using fv::daz::Limb;
using fv::daz::limbOfName;
using fv::daz::SurfaceIndex;
using fv::daz::SurfacePoint;

namespace {
std::shared_ptr<const fv::daz::DsonFile> parsed(const std::string& text) {
  auto file = fv::daz::DsonFile::parse({reinterpret_cast<const std::byte*>(text.data()), text.size()}, "data/item.dsf");
  EXPECT_TRUE(file) << file.error();
  return *file;
}

// Where a bound point is
glm::vec3 placeOf(const SurfacePoint& point, std::span<const glm::vec3> positions) {
  return point.weights.x * positions[point.corners.x] + point.weights.y * positions[point.corners.y]
         + point.weights.z * positions[point.corners.z];
}
}  // namespace

TEST(DazFollow, ABonesLimbIsItsNamesElseItsParents) {
  EXPECT_EQ(limbOfName("l_thigh"), Limb::LeftThigh);     // Genesis 9's
  EXPECT_EQ(limbOfName("lThighBend"), Limb::LeftThigh);  // Genesis 8's
  EXPECT_EQ(limbOfName("rShldrBend"), Limb::RightArm);
  EXPECT_EQ(limbOfName("r_forearm"), Limb::RightArm);
  EXPECT_EQ(limbOfName("l_hand"), Limb::LeftHand);
  EXPECT_EQ(limbOfName("head"), Limb::Head);
  EXPECT_EQ(limbOfName("lCollar"), Limb::None);
  EXPECT_EQ(limbOfName("lowerjaw"), Limb::None);
  EXPECT_EQ(limbOfName("l_eye"), Limb::None);

  fv::daz::Skeleton skeleton;
  for(const auto& [id, parent] :
      {std::pair<std::string, int>{"hip", -1}, {"l_thigh", 0}, {"l_shin", 1}, {"l_foot", 2}, {"l_toes", 3}, {"head", 0}, {"l_eye", 5}})
    skeleton.bones.push_back({.id = id, .parent = parent < 0 ? std::nullopt : std::optional(uint32_t(parent))});
  EXPECT_EQ(fv::daz::limbsOf(skeleton), (std::vector<Limb>{Limb::None, Limb::LeftThigh, Limb::LeftShin, Limb::LeftFoot,
                                                           Limb::LeftFoot, Limb::Head, Limb::Head}));
}

TEST(DazFollow, TheClosestPointIsTheOneTryingEveryTriangleFinds) {
  // a bumpy sheet of triangles, and points about it, some well off it
  std::mt19937                          random(7);
  std::uniform_real_distribution<float> unit(0.0f, 1.0f);
  constexpr int                         kSide = 12;
  std::vector<glm::vec3>                positions;
  for(int j = 0; j <= kSide; ++j)
    for(int i = 0; i <= kSide; ++i)
      positions.emplace_back(float(i), unit(random) * 2.0f, float(j));
  std::vector<glm::uvec3> triangles;
  for(int j = 0; j < kSide; ++j)
    for(int i = 0; i < kSide; ++i) {
      const uint32_t a = uint32_t(j * (kSide + 1) + i), b = a + 1, c = a + kSide + 1, d = c + 1;
      triangles.emplace_back(a, b, d);
      triangles.emplace_back(a, d, c);
    }
  const SurfaceIndex     surface(positions, triangles);
  std::vector<glm::vec3> points;
  for(int k = 0; k < 300; ++k)
    points.emplace_back(unit(random) * 20.0f - 4.0f, unit(random) * 16.0f - 8.0f, unit(random) * 20.0f - 4.0f);
  const std::vector<SurfacePoint> bound = bindToSurface(surface, points, {});
  for(size_t k = 0; k < points.size(); ++k) {
    float nearest = std::numeric_limits<float>::infinity();
    for(const glm::uvec3& t : triangles) {
      // the closest point of a triangle, found by sampling it
      for(int u = 0; u <= 10; ++u)
        for(int v = 0; u + v <= 10; ++v) {
          const glm::vec3 on = positions[t.x] + (positions[t.y] - positions[t.x]) * (float(u) / 10.0f)
                               + (positions[t.z] - positions[t.x]) * (float(v) / 10.0f);
          nearest            = std::min(nearest, glm::distance(points[k], on));
        }
    }
    const float found = glm::distance(points[k], placeOf(bound[k], positions));
    EXPECT_NEAR(glm::dot(bound[k].weights, glm::vec3(1.0f)), 1.0f, 1e-5f);
    EXPECT_LE(found, nearest + 1e-4f) << k;
    EXPECT_GT(found, nearest - 0.15f) << k;  // sampled, the true closest is a little nearer
  }
}

TEST(DazFollow, AVertexBindsToItsOwnLimb) {
  // two legs a centimetre apart, the left at x 0 to 1 and the right at x 2 to 3; a legging's vertex
  // between them, nearer the right, but weighted to the left shin
  const std::vector<glm::vec3>  positions = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {2, 0, 0}, {3, 0, 0}, {2, 1, 0}};
  const std::vector<glm::uvec3> triangles = {{0, 1, 2}, {3, 4, 5}};
  const std::vector<Limb>       limbs     = {Limb::LeftShin,  Limb::LeftShin,  Limb::LeftShin,
                                             Limb::RightShin, Limb::RightShin, Limb::RightShin};
  const SurfaceIndex            surface(positions, triangles, limbs);
  const std::vector<glm::vec3>  points = {{1.8f, 0.1f, 0.1f}, {1.8f, 0.1f, 0.1f}, {1.8f, 0.1f, 0.1f}};
  const auto bound = bindToSurface(surface, points, std::vector<Limb>{Limb::LeftShin, Limb::None, Limb::LeftFoot});
  EXPECT_EQ(bound[0].corners, glm::uvec3(0, 1, 2));
  EXPECT_EQ(bound[1].corners, glm::uvec3(3, 4, 5));  // of no limb: the closest
  EXPECT_EQ(bound[2].corners, glm::uvec3(3, 4, 5));  // of a limb the body hasn't: the closest

  // a body's move through its binding
  const std::vector<glm::vec3> deltas = {{0, 0, 0}, {0, 0, 2}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}};
  EXPECT_NEAR(fv::daz::moveOf(bound[0], deltas).z, 2.0f, 1e-5f);  // at the left leg's corner 1
}

TEST(DazFollow, ARigidGroupMovesAsOneBlock) {
  const auto file     = parsed(R"({"geometry_library": [{"id": "eye", "rigidity": {
      "weights": {"count": 3, "values": [[0, 1], [1, 1], [2, 0.5]]},
      "groups": [{"id": "l_eye", "reference_vertices": {"count": 2, "values": [0, 1]}, "mask_vertices": {"count": 3, "values": [0, 1, 2]}}]}},
    {"id": "plain"}]})");
  const auto rigidity = fv::daz::readRigidity(*file->entry("eye"), 4);
  ASSERT_TRUE(rigidity);
  ASSERT_EQ(rigidity->groups.size(), 1u);
  EXPECT_FALSE(fv::daz::readRigidity(*file->entry("plain"), 4));
  // the surface would squash it: its references move 1 and 3 along x; the rest, 0 and 10
  std::vector<glm::vec3> moves = {{1, 0, 0}, {3, 0, 0}, {0, 0, 0}, {10, 0, 0}};
  fv::daz::holdRigid(*rigidity, moves);
  EXPECT_EQ(moves[0], glm::vec3(2, 0, 0));
  EXPECT_EQ(moves[1], glm::vec3(2, 0, 0));
  EXPECT_EQ(moves[2], glm::vec3(1, 0, 0));   // half held
  EXPECT_EQ(moves[3], glm::vec3(10, 0, 0));  // in no group
}
