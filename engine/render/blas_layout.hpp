#pragma once

#include "engine/scene/scene.hpp"

#include <glm/glm.hpp>

#include <cstdint>
#include <vector>

namespace fv::render {

/// How a scene's parts go into bottom-level acceleration structures, and its placements into the
/// top-level one. Vulkan-free, so a test can check it.
///
/// Parts placed once at the same transform share one BLAS, each as one of its geometries: one TLAS
/// instance for all of them. A ray then searches one tree, where with a BLAS a part it searched every
/// part whose box it crossed, and the parts of a set or a figure overlap through each other. A part
/// placed more than once keeps a BLAS of its own, which each placement instances.
///
/// The part table is laid out BLAS by BLAS: a hit's entry in it is its instance's custom index plus
/// the hit's geometry index.
///
/// A settling strand set's parts (RenderScene::settling) have a BLAS of their own, which is built
/// again once they have settled, and which the strands' collisions don't see (shaders/strand_settle.h's
/// masks).
struct BlasLayout {
  struct Blas {
    std::vector<uint32_t> parts;               ///< scene parts, one geometry each, in this order
    uint32_t              firstEntry = 0;      ///< where its parts start in `entries`
    bool                  settles    = false;  ///< its parts are a settling strand set's
  };
  struct Instance {
    uint32_t  blas    = 0;
    glm::mat4 toWorld = glm::mat4(1.0f);
  };

  std::vector<Blas>     blases;
  std::vector<Instance> instances;
  std::vector<uint32_t> entries;  ///< the part table's order: every BLAS's parts, one after the other
};

BlasLayout layOutBlases(const scene::RenderScene& scene);

}  // namespace fv::render
