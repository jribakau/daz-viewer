// Russian roulette on a ray by what it can add (the old renderer's contribution_roulette.h.slang): a
// term the pixel already holds `rest` of light beside is traced with probability term / (share *
// rest), at most 1, and weighed by one over it. The estimate stays unbiased, and the noise it adds is
// bounded by the share: its variance is at most share * term * rest. A term that is all the pixel has
// (rest 0) is always traced. Read by the path tracer and by C++ (render/tests).
#ifndef FV_CONTRIBUTION_ROULETTE_H
#define FV_CONTRIBUTION_ROULETTE_H

#ifdef __cplusplus
namespace fv::render::shaderio {
#endif

/// The chance to trace a ray that adds up to `term` (a luminance) to a pixel holding `rest` besides,
/// for a roulette of `share`; 0 for a term that adds nothing (or isn't a number)
inline float contributionTraceChance(float term, float rest, float share) {
  if(!(term > 0.0F))
    return 0.0F;
  if(!(rest > 0.0F) || !(share > 0.0F))
    return 1.0F;
  const float chance = term / (share * rest);
  return chance < 1.0F ? chance : 1.0F;
}

#ifdef __cplusplus
}  // namespace fv::render::shaderio
#endif
#endif
