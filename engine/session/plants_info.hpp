#pragma once

#include "engine/plants/kit.hpp"

#include <cstdint>
#include <string>

namespace fv::session {

/// The backdrop's plants as the World tab says them (Session::plants)
struct PlantsInfo {
  enum class Stand : uint8_t {
    Off,       ///< nothing planted asked for
    Missing,   ///< the kit isn't there: land stands bare of plants, a planet bare
    Reading,   ///< its plants being read
    Planting,  ///< read, the first cut being made
    Ready,
  };
  Stand             stand = Stand::Off;
  plants::KitStatus kit;               ///< what the kit's folder holds
  uint64_t          plants     = 0;    ///< drawn
  uint64_t          instances  = 0;    ///< the placements drawing them
  double            readMs     = 0.0;  ///< the kit's plants' read, the last time
  double            plantMs    = 0.0;  ///< the last cut's
  uint64_t          meshBytes  = 0;    ///< the garden's meshes, as uploaded
  uint64_t          imageBytes = 0;    ///< and its images
  std::string       error;             ///< why the kit couldn't be read, or what of it
};

}  // namespace fv::session
