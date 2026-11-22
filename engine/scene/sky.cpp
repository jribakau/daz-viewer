#include "engine/scene/sky.hpp"

namespace fv::scene {

float Clouds::thicknessOf(Kind kind) {
  switch(kind) {
    case Kind::Stratocumulus:
      return kStratocumulusKm;
    case Kind::Stratus:
      return kStratusKm;
    case Kind::Cumulus:
      break;
  }
  return kCumulusKm;
}

}  // namespace fv::scene
