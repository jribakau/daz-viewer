#include "engine/scene/fabric.hpp"

#include "engine/core/parallel.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numbers>

namespace fv::scene {

namespace {
constexpr float kPi  = std::numbers::pi_v<float>;
constexpr float kTau = 2.0f * kPi;

// Thread counts and relief of everyday cloth: a tile is the threads its pattern draws, so its size is
// those threads at the cloth's count; the relief the yarns' rise over the tile (the old renderer's
// figure/materials/fabric.cpp); labels and titles the old app's fabrics.ts
constexpr std::array kFabrics = {
    // 3/1 twill, 64 ends at about 30 per cm (48 picks at 23), yarns rising about 0.2 mm
    FabricInfo{"denim", "Denim", "A diagonal twill: jeans, denim jackets", 0.021f, 0.0095f, 2.0f},
    // heavy plain weave, 32 threads at about 14 per cm, coarse yarn rising about 0.3 mm
    FabricInfo{"canvas", "Canvas", "A coarse, even plain weave: bags, sneakers, workwear", 0.023f, 0.013f, 2.2f},
    // plain weave, 48 threads at about 20 per cm with slubs, rising about 0.15 mm
    FabricInfo{"linen", "Linen", "A plain weave with uneven threads: shirts, summer trousers", 0.024f, 0.0063f, 2.0f},
    // single jersey, 32 wales 0.9 mm apart (40 courses), loops rising about 0.3 mm
    FabricInfo{"knit", "Knit", "Rows of loops: jumpers, jersey, socks", 0.029f, 0.010f, 2.2f},
    // 8-shaft satin, 96 ends at about 80 per cm, barely raised; smoother than the surface alone
    FabricInfo{"satin", "Satin", "Long, smooth floats: linings, gowns, lingerie", 0.012f, 0.0017f, 1.4f},
    // 16 wales of 11 per inch (2.3 mm), ribs about 0.6 mm high
    FabricInfo{"corduroy", "Corduroy", "Raised ribs: trousers, jackets", 0.037f, 0.016f, 2.0f},
    // pebbled grain, about 14 cells of 1.4 mm, about 0.08 mm deep
    FabricInfo{"leather", "Leather", "A fine pebbled grain: jackets, boots, bags", 0.020f, 0.004f, 1.8f},
};

// ---- periodic building blocks (fabrics.rs')

// a half: the middle of 0..1, and of a noise's range
constexpr float kHalf = 0.5f;
// each octave of value noise half as strong as the one before
constexpr float kOctaveFalloff = 0.5f;
// a yarn's thickness: how far its own is off the others' (a share of the slubs'), its slubs' noise cells
// per slub, the noise's band that swells into one, the mean swell taken back, and its thinnest and
// thickest, times its own
constexpr float    kOwnThickness = 0.3f;
constexpr uint32_t kSlubCells    = 3;
constexpr float    kSlubFrom = 0.6f, kSlubTo = 0.95f;
constexpr float    kSlubMean = 0.15f;
constexpr float    kThinnest = 0.6f, kThickest = 1.6f;
// Worley noise's feature points: each within its cell, this far from its edges at least
constexpr float kFeatureMargin = 0.1f;
constexpr float kFeatureSpan   = 0.8f;  // what the two margins leave

uint32_t wrap(int64_t i, uint32_t n) {
  const int64_t m = int64_t(n);
  return uint32_t(((i % m) + m) % m);
}

float smoothstep(float a, float b, float x) {
  const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
  return t * t * (3.0f - 2.0f * t);
}

// A yarn's cross-section at `d` radii from its axis: 1 on it, 0 at its edge and past it
float profileAt(float d, float round) {
  return d >= 1.0f ? 0.0f : std::pow(std::sqrt(1.0f - d * d), round);
}

// A yarn's cross-section at `f` across its cell (0..1, the yarn centred), `width` of the cell wide
float profile(float f, float width, float round) {
  return profileAt(std::abs(f - kHalf) * 2.0f / std::min(width, 1.0f), round);  // radii: twice its half-width
}

// The lattice hash (fabrics.rs's): its inputs' odd multipliers, then a 32-bit finaliser's shifts and
// multipliers (Chris Wellons' lowbias32)
constexpr uint32_t kHashA = 0x8da6b343u, kHashB = 0xd8163841u, kHashSeed = 0xcb1ab31fu;
constexpr uint32_t kMixShift1 = 16, kMixShift2 = 15, kMixShift3 = 16;
constexpr uint32_t kMix1 = 0x7feb352du, kMix2 = 0x846ca68bu;
// what a seed is offset by for each stream of noise drawn from one fabric's seed, so they don't repeat
// each other: a noise octave's, a yarn's slubs, the weft's, the loose fibre's, a knit stitch's thickness,
// corduroy's pile, leather's wobble (two), its cells' heights, its finer grain and its pores; Worley
// noise's second coordinate
constexpr uint32_t kOctaveStream = 0x9e3779b9u, kSlubStream = 0x2545f491u, kWeftStream = 0x5bd1e995u,
                   kFibreStream = 0x27d4eb2fu, kStitchStream = 0x68e31da4u, kPileStream = 0x1b873593u,
                   kWobbleUStream = 0x9e3779b9u, kWobbleVStream = 0x7f4a7c15u, kCellStream = 0x3c6ef372u,
                   kFinerStream = 0xa54ff53au, kPoreStream = 0x510e527fu, kWorleyYStream = 0x2c1b3c6du;

uint32_t hash(uint32_t a, uint32_t b, uint32_t seed) {
  uint32_t h = a * kHashA ^ b * kHashB ^ seed * kHashSeed;
  h ^= h >> kMixShift1;
  h *= kMix1;
  h ^= h >> kMixShift2;
  h *= kMix2;
  h ^= h >> kMixShift3;
  return h;
}

// A value in [0, 1) for lattice point (a, b)
float rand(uint32_t a, uint32_t b, uint32_t seed) {
  constexpr int   kShift = 8;
  constexpr float kRange = float(1u << 24);
  return float(hash(a, b, seed) >> kShift) / kRange;
}

// ±1 per cell, eased from one cell's centre to the next; `t` in cells, centres on integers
template <class At>
float eased(float t, At at) {
  const float t0 = std::floor(t);
  const float s  = smoothstep(0.0f, 1.0f, t - t0);
  const float a  = at(int64_t(t0));
  return a + (at(int64_t(t0) + 1) - a) * s;
}

// Value noise with `p` lattice cells along the tile, periodic on it
float noise1(float t, uint32_t p, uint32_t seed) {
  const float x  = t * float(p);
  const float x0 = std::floor(x);
  const float s  = smoothstep(0.0f, 1.0f, x - x0);
  const float a = rand(wrap(int64_t(x0), p), 0, seed), b = rand(wrap(int64_t(x0) + 1, p), 0, seed);
  return a + (b - a) * s;
}

// Value noise with `px` by `py` lattice cells over the tile, periodic on it
float noise2(float u, float v, uint32_t px, uint32_t py, uint32_t seed) {
  const float    x = u * float(px), y = v * float(py);
  const float    x0 = std::floor(x), y0 = std::floor(y);
  const float    sx = smoothstep(0.0f, 1.0f, x - x0), sy = smoothstep(0.0f, 1.0f, y - y0);
  const uint32_t i0 = wrap(int64_t(x0), px), i1 = wrap(int64_t(x0) + 1, px);
  const uint32_t j0 = wrap(int64_t(y0), py), j1 = wrap(int64_t(y0) + 1, py);
  const float    top    = rand(i0, j0, seed) + (rand(i1, j0, seed) - rand(i0, j0, seed)) * sx;
  const float    bottom = rand(i0, j1, seed) + (rand(i1, j1, seed) - rand(i0, j1, seed)) * sx;
  return top + (bottom - top) * sy;
}

// `octaves` of value noise from `p` cells up, each twice as fine and half as strong; in [0, 1]
float fbm(float u, float v, uint32_t p, uint32_t octaves, uint32_t seed) {
  float sum = 0.0f, amp = 1.0f, total = 0.0f;
  for(uint32_t o = 0; o < octaves; ++o) {
    const uint32_t cells = p << o;
    sum += amp * noise2(u, v, cells, cells, seed + o * kOctaveStream);
    total += amp;
    amp *= kOctaveFalloff;
  }
  return sum / total;
}

// A yarn's thickness at `along` (0..1 down its length): its own, a little off the others', and swelling
// at `slubs` scattered thick spots
float thickness(uint32_t seed, uint32_t yarn, float along, float slub, uint32_t slubs) {
  const float own = rand(yarn, 0, seed) - kHalf;
  const float n   = noise1(along, slubs * kSlubCells, seed + yarn * kSlubStream);
  return std::clamp(1.0f + slub * (kOwnThickness * own + smoothstep(kSlubFrom, kSlubTo, n) - kSlubMean), kThinnest, kThickest);
}

// Distance from (x, y) to the segment a-b, and how far along it (0 at a, 1 at b) the nearest point is
std::pair<float, float> segment(float x, float y, std::array<float, 2> a, std::array<float, 2> b) {
  const float ex = b[0] - a[0], ey = b[1] - a[1];
  const float s  = std::clamp(((x - a[0]) * ex + (y - a[1]) * ey) / (ex * ex + ey * ey), 0.0f, 1.0f);
  const float dx = x - a[0] - ex * s, dy = y - a[1] - ey * s;
  return {std::sqrt(dx * dx + dy * dy), s};
}

// Worley noise on an `n` by `n` grid wrapping on the tile: the distances (in cells) to the nearest and
// second-nearest feature point, and the nearest one's cell
struct Worley {
  float    f1 = std::numeric_limits<float>::max(), f2 = std::numeric_limits<float>::max();
  uint32_t cellX = 0, cellY = 0;
};
Worley worley(float u, float v, uint32_t n, uint32_t seed) {
  const float   x = u * float(n), y = v * float(n);
  const int64_t cx = int64_t(std::floor(x)), cy = int64_t(std::floor(y));
  Worley        out;
  for(int64_t dy = -1; dy <= 1; ++dy)
    for(int64_t dx = -1; dx <= 1; ++dx) {
      const int64_t  gx = cx + dx, gy = cy + dy;
      const uint32_t ix = wrap(gx, n), iy = wrap(gy, n);
      const float    px = float(gx) + kFeatureMargin + kFeatureSpan * rand(ix, iy, seed);
      const float    py = float(gy) + kFeatureMargin + kFeatureSpan * rand(ix, iy, seed ^ kWorleyYStream);
      const float    d  = std::sqrt((x - px) * (x - px) + (y - py) * (y - py));
      if(d < out.f1) {
        out.f2    = out.f1;
        out.f1    = d;
        out.cellX = ix;
        out.cellY = iy;
      } else if(d < out.f2)
        out.f2 = d;
    }
  return out;
}

// ---- the fabrics

// Which thread is on top where warp `i` crosses weft `j`: over one, under one; warp over three, under
// one, a step right each weft (diagonals rising to the right); 8-shaft warp satin, under one weft in
// eight, its points scattered by its counter (5: no two neighbours sink together). The repeats are
// facts of the weaves.
enum class Interlace : uint8_t { Plain, Twill31, Satin8 };
constexpr uint32_t kPlainRepeat = 2, kTwillRepeat = 4, kSatinRepeat = 8, kSatinCounter = 5;
bool               warpOver(Interlace interlace, uint32_t i, uint32_t j) {
  switch(interlace) {
    case Interlace::Plain:
      return (i + j) % kPlainRepeat == 0;
    case Interlace::Twill31:
      return (i + j) % kTwillRepeat != 0;
    case Interlace::Satin8:
      return (i + kSatinCounter * j) % kSatinRepeat != 0;
  }
  return true;
}

struct Weave {
  uint32_t  warps = 0, wefts = 0;
  Interlace interlace = Interlace::Plain;
  float     warpWidth = 1.0f, weftWidth = 1.0f;  // yarn width as a share of its pitch
  float     slub  = 0.0f;                        // how thick its slubs get
  uint32_t  slubs = 0;                           // how many lie along a yarn per tile
  float     round = 1.0f;                        // the yarn's cross-section: 1 round, lower flatter
  float     fuzz  = 0.0f;                        // loose fibre noise over everything
  float     shine = 0.0f;                        // how much smoother a float's crown is (satin's shine)
};

enum class Pattern : uint8_t { Woven, Knit, Corduroy, Leather };

struct Fabric {
  Pattern  pattern = Pattern::Woven;
  Weave    weave;
  uint32_t a = 0, b = 0;  // a knit's wales and courses, corduroy's wales, leather's cells
  uint32_t seed         = 0;
  float    previewSlope = 1.0f;  // the preview's slope per unit of height per preview pixel
};

// Each fabric's pattern (fabrics.rs's): its threads or cells a tile (FabricInfo's counts), its yarns'
// widths as a share of their pitch, slubs, roundness, fuzz and shine; its seed; and how steep its
// preview's relief is drawn, a slope per unit of height per preview pixel (each picked to read well)
constexpr Fabric kDenim{.weave        = {.warps     = 64,
                                         .wefts     = 48,
                                         .interlace = Interlace::Twill31,
                                         .warpWidth = 0.92f,
                                         .weftWidth = 0.8f,
                                         .slub      = 0.35f,
                                         .slubs     = 5,
                                         .round     = 0.8f,
                                         .fuzz      = 0.05f},
                        .seed         = 11,
                        .previewSlope = 8.0f};
constexpr Fabric kCanvas{.weave        = {.warps     = 32,
                                          .wefts     = 32,
                                          .interlace = Interlace::Plain,
                                          .warpWidth = 0.96f,
                                          .weftWidth = 0.96f,
                                          .slub      = 0.08f,
                                          .slubs     = 3,
                                          .round     = 0.6f,
                                          .fuzz      = 0.04f},
                         .seed         = 23,
                         .previewSlope = 6.0f};
constexpr Fabric kLinen{.weave        = {.warps     = 48,
                                         .wefts     = 48,
                                         .interlace = Interlace::Plain,
                                         .warpWidth = 0.78f,
                                         .weftWidth = 0.74f,
                                         .slub      = 0.6f,
                                         .slubs     = 4,
                                         .round     = 0.85f,
                                         .fuzz      = 0.07f},
                        .seed         = 37,
                        .previewSlope = 7.0f};
constexpr Fabric kSatin{.weave        = {.warps     = 96,
                                         .wefts     = 64,
                                         .interlace = Interlace::Satin8,
                                         .warpWidth = 1.0f,
                                         .weftWidth = 0.9f,
                                         .slub      = 0.03f,
                                         .slubs     = 2,
                                         .round     = 0.5f,
                                         .fuzz      = 0.01f,
                                         .shine     = 0.6f},
                        .seed         = 41,
                        .previewSlope = 4.0f};
constexpr Fabric kKnit{.pattern = Pattern::Knit, .a = 32, .b = 40, .seed = 53, .previewSlope = 7.0f};
constexpr Fabric kCorduroy{.pattern = Pattern::Corduroy, .a = 16, .seed = 67, .previewSlope = 5.0f};
constexpr Fabric kLeather{.pattern = Pattern::Leather, .a = 14, .seed = 79, .previewSlope = 6.0f};

std::optional<Fabric> fabricOf(std::string_view key) {
  constexpr std::pair<std::string_view, const Fabric*> kByKey[] = {
      {"denim", &kDenim}, {"canvas", &kCanvas},     {"linen", &kLinen},     {"satin", &kSatin},
      {"knit", &kKnit},   {"corduroy", &kCorduroy}, {"leather", &kLeather},
  };
  for(const auto& [name, fabric] : kByKey)
    if(name == key)
      return *fabric;
  return std::nullopt;
}

struct Sample {
  float height = 0.0f;  // any scale, normalised later
  float rough  = 0.0f;  // its mean moved to 0.5 later
};

// A woven yarn's height where it neither floats nor dips, and what floating over (or dipping under) the
// other adds (takes); its twist's stripes: their depth (of its profile), how many to a crossing and how
// far they slant across it; the loose fibre's noise cells and octaves; and the roughness: the gaps', what
// a yarn's crown takes off it, and what the fibre adds
constexpr float    kYarnRest = 0.6f, kYarnLift = 0.4f;
constexpr float    kTwistDepth = 0.07f, kTwistStripes = 3.0f, kTwistSlant = 0.6f;
constexpr uint32_t kFibreCells = 64, kFibreOctaves = 3;
constexpr float    kGapRough = 0.75f, kCrownSmooth = 0.25f, kFibreRough = 0.3f;

// Two yarn systems crossing: the warp running down (along v), the weft across, each a rounded profile
// raised where it floats over the other and lowered where it dips under; the higher is the surface
Sample woven(const Weave& w, uint32_t seed, float u, float v) {
  const float    x = u * float(w.warps), y = v * float(w.wefts);
  const uint32_t i = wrap(int64_t(std::floor(x)), w.warps), j = wrap(int64_t(std::floor(y)), w.wefts);
  const float    fx = x - std::floor(x), fy = y - std::floor(y);
  const float    warpE =
      eased(y - kHalf, [&](int64_t jj) { return warpOver(w.interlace, i, wrap(jj, w.wefts)) ? 1.0f : -1.0f; });
  const float weftE =
      eased(x - kHalf, [&](int64_t ii) { return warpOver(w.interlace, wrap(ii, w.warps), j) ? -1.0f : 1.0f; });
  const float warpT = thickness(seed, i, v, w.slub, w.slubs);
  const float weftT = thickness(seed ^ kWeftStream, j, u, w.slub, w.slubs);
  const float warpP = profile(fx, w.warpWidth * warpT, w.round);
  const float weftP = profile(fy, w.weftWidth * weftT, w.round);
  // the yarn's twist: fine stripes slanting across it
  const auto twist = [](float p, float along, float across) {
    return p * kTwistDepth * std::sin(kTau * (along * kTwistStripes + across * kTwistSlant));
  };
  const float hw    = warpP * warpT * (kYarnRest + kYarnLift * warpE) + twist(warpP, y, fx);
  const float hf    = weftP * weftT * (kYarnRest + kYarnLift * weftE) + twist(weftP, x, fy);
  const float fibre = fbm(u, v, kFibreCells, kFibreOctaves, seed ^ kFibreStream);
  // a yarn's crown is smoother than the gaps and the fuzz; a float's more so by its shine
  const float topP = hw >= hf ? warpP : weftP, topE = hw >= hf ? warpE : weftE;
  return {.height = std::max(hw, hf) + w.fuzz * (fibre - kHalf),
          .rough = kGapRough - kCrownSmooth * topP - w.shine * topP * std::max(topE, 0.0f) + kFibreRough * (fibre - kHalf)};
}

// A knit stitch: its legs' radius (a share of a wale), how far a stitch strays across and how much
// thicker one is than another; a leg's foot and top across the wale (from its middle, outwards) and down
// it (a share of the course: the foot above it, the top tucked under the next), and its roundness; its
// height at its ends and what its middle adds, its taper to the top; its twist's depth, stripes along it
// and their slant across; and the fuzz and its roughness (the gaps', and what a leg's cover takes off)
constexpr float kStitchRadius = 0.19f, kStitchStray = 0.06f, kStitchThickLeast = 0.9f, kStitchThickSpread = 0.2f;
constexpr float kLegFootOut = 0.4f, kLegTopOut = 0.05f, kLegFootDown = -0.3f, kLegTopDown = 0.95f, kLegRound = 0.8f;
constexpr float kLegRest = 0.6f, kLegLift = 0.4f, kLegTaperRest = 0.7f, kLegTaper = 0.3f;
constexpr float kKnitTwistDepth = 0.06f, kKnitTwistStripes = 4.0f, kKnitTwistSlant = 0.5f;
constexpr float kKnitFuzz = 0.04f, kKnitCoverSmooth = 0.2f;

// Jersey's face: columns (wales) of V-shaped stitches, each V two slanted yarn legs meeting at the bottom,
// the tops of its legs tucked under the stitch above
Sample knit(uint32_t wales, uint32_t courses, uint32_t seed, float u, float v) {
  const float   x = u * float(wales), y = v * float(courses);
  const int64_t i = int64_t(std::floor(x)), j = int64_t(std::floor(y));
  const float   fx = x - std::floor(x), fy = y - std::floor(y);
  // a stitch's height over its width, so distances are measured in true proportion
  const float aspect = float(wales) / float(courses);
  const float radius = kStitchRadius;
  float       best = 0.0f, cover = 0.0f;
  for(int64_t dj = -1; dj <= 1; ++dj)
    for(int64_t di = -1; di <= 1; ++di) {
      const uint32_t si = wrap(i + di, wales), sj = wrap(j + dj, courses);
      const float    jitter = (rand(si, sj, seed) - kHalf) * kStitchStray;
      const float    thick  = kStitchThickLeast + kStitchThickSpread * rand(si, sj, seed ^ kStitchStream);
      const float    lx = fx - float(di) - jitter, ly = (fy - float(dj)) * aspect;
      for(const float side : {-1.0f, 1.0f}) {
        const auto [d, s] = segment(lx, ly, {kHalf + side * kLegFootOut, kLegFootDown * aspect},
                                    {kHalf + side * kLegTopOut, kLegTopDown * aspect});
        const float p     = profileAt(d / (radius * thick), kLegRound);
        if(p <= 0.0f)
          continue;
        // fullest at the middle of the leg, lower where it goes under the loop above
        const float along = kLegRest + kLegLift * std::sin(kPi * std::clamp(s, 0.0f, 1.0f)) * (kLegTaperRest + kLegTaper * s);
        const float twist = kKnitTwistDepth * std::sin(kTau * (s * kKnitTwistStripes + d / radius * kKnitTwistSlant));
        const float h     = p * (along + twist) * thick;
        if(h > best) {
          best  = h;
          cover = p;
        }
      }
    }
  const float fibre = fbm(u, v, kFibreCells, kFibreOctaves, seed ^ kFibreStream);
  return {.height = best + kKnitFuzz * (fibre - kHalf),
          .rough  = kGapRough - kKnitCoverSmooth * cover + kFibreRough * (fibre - kHalf)};
}

// A corduroy wale: its width (a share of its pitch) and roundness, its height and how much one stands off
// another; its pile's noise cells across and down the tile (fine across, combed down) and depth; its
// fibre's cells, octaves and fuzz; and its roughness: the crown's, the grooves', the pile's
constexpr float    kWaleWidth = 0.86f, kWaleRound = 0.7f, kWaleTall = 0.92f, kWaleSpread = 0.08f;
constexpr uint32_t kPileAcross = 384, kPileDown = 24;
constexpr float    kPileDepth      = 0.05f;
constexpr uint32_t kCordFibreCells = 128, kCordFibreOctaves = 2;
constexpr float    kCordFuzz = 0.02f, kWaleRough = 0.55f, kGrooveRough = 0.3f, kPileRough = 0.15f;

// Parallel rounded wales running down the tile with narrow grooves between, their pile combed along them
Sample corduroy(uint32_t wales, uint32_t seed, float u, float v) {
  const float    x     = u * float(wales);
  const uint32_t i     = wrap(int64_t(std::floor(x)), wales);
  const float    fx    = x - std::floor(x);
  const float    p     = profile(fx, kWaleWidth, kWaleRound);
  const float    tall  = kWaleTall + kWaleSpread * rand(i, 0, seed);
  const float    pile  = noise2(u, v, kPileAcross, kPileDown, seed ^ kPileStream);
  const float    fibre = fbm(u, v, kCordFibreCells, kCordFibreOctaves, seed ^ kFibreStream);
  return {.height = p * tall + kPileDepth * p * (pile - kHalf) + kCordFuzz * (fibre - kHalf),
          .rough  = kWaleRough + kGrooveRough * (1.0f - p) + kPileRough * (pile - kHalf)};
}

// Leather's grain: its wobble's noise cells, octaves and reach (of the tile), so the cells aren't a grid;
// a crease's width (in cells) and how a cell domes from its middle; a cell's height at its edge and what
// its dome adds, and how much one stands off another; its finer grain's cells (times the cells), crease
// and the share of the wobble it takes; its pores' noise cells and the band of it that is one; its fibre's
// cells and octaves; the height's share of each (the cells', the finer grain's, the pores', the fibre's)
// and the roughness's (the cells', the creases', the pores', the domes', the fibre's)
constexpr uint32_t kWobbleCells = 4, kWobbleOctaves = 3;
constexpr float    kWobble = 0.08f, kCreaseWidth = 0.22f, kDomeFall = 0.7f;
constexpr float    kCellEdge = 0.75f, kCellDome = 0.25f, kCellLeast = 0.85f, kCellSpread = 0.15f;
constexpr uint32_t kFinerTimes  = 3;
constexpr float    kFinerCrease = 0.15f, kFinerWobble = 0.5f;
constexpr uint32_t kPoreCells = 160;
constexpr float    kPoreFrom = 0.74f, kPoreTo = 0.9f;
constexpr uint32_t kGrainFibreCells = 32, kGrainFibreOctaves = 3;
constexpr float    kBigShare = 0.75f, kFineShare = 0.25f, kPoreDepth = 0.15f, kGrainFuzz = 0.06f;
constexpr float kGrainRough = 0.5f, kCreaseRough = 0.3f, kPoreRough = 0.2f, kDomeSmooth = 0.1f, kGrainFibreRough = 0.1f;

// Cellular grain: domed cells parted by creases (periodic Worley, F2 - F1), a finer grain over them,
// scattered pores
Sample leather(uint32_t cells, uint32_t seed, float u, float v) {
  // a periodic wobble, so the cells aren't a jittered grid
  const float  wu     = (fbm(u, v, kWobbleCells, kWobbleOctaves, seed ^ kWobbleUStream) - kHalf) * kWobble;
  const float  wv     = (fbm(u, v, kWobbleCells, kWobbleOctaves, seed ^ kWobbleVStream) - kHalf) * kWobble;
  const Worley grain  = worley(u + wu, v + wv, cells, seed);
  const float  crease = smoothstep(0.0f, kCreaseWidth, grain.f2 - grain.f1);
  const float  dome   = std::clamp(1.0f - grain.f1 * kDomeFall, 0.0f, 1.0f);
  const float  big    = crease * (kCellEdge + kCellDome * dome)
                        * (kCellLeast + kCellSpread * rand(grain.cellX, grain.cellY, seed ^ kCellStream));
  const Worley finer  = worley(u + wv * kFinerWobble, v + wu * kFinerWobble, cells * kFinerTimes, seed ^ kFinerStream);
  const float  fine   = smoothstep(0.0f, kFinerCrease, finer.f2 - finer.f1);
  const float  pores  = smoothstep(kPoreFrom, kPoreTo, noise2(u, v, kPoreCells, kPoreCells, seed ^ kPoreStream));
  const float  fibre  = fbm(u, v, kGrainFibreCells, kGrainFibreOctaves, seed ^ kFibreStream);
  return {.height = kBigShare * big + kFineShare * fine - kPoreDepth * pores + kGrainFuzz * (fibre - kHalf),
          .rough  = kGrainRough + kCreaseRough * (1.0f - crease) + kPoreRough * pores - kDomeSmooth * dome
                    + kGrainFibreRough * (fibre - kHalf)};
}

Sample sampleOf(const Fabric& f, float u, float v) {
  switch(f.pattern) {
    case Pattern::Woven:
      return woven(f.weave, f.seed, u, v);
    case Pattern::Knit:
      return knit(f.a, f.b, f.seed, u, v);
    case Pattern::Corduroy:
      return corduroy(f.a, f.seed, u, v);
    case Pattern::Leather:
      return leather(f.a, f.seed, u, v);
  }
  return {};
}

uint8_t byteOf(float x) {
  constexpr float kMost = 255.0f;
  return uint8_t(std::lround(std::clamp(x, 0.0f, 1.0f) * kMost));
}

// sRGB's encoding (IEC 61966-2-1): the linear segment's end and slope, the curve's scale, offset and exponent
constexpr float kSrgbLinearEnd = 0.0031308f, kSrgbSlope = 12.92f, kSrgbScale = 1.055f, kSrgbOffset = 0.055f, kSrgbExponent = 2.4f;
uint8_t srgbByte(float linear) {
  const float l = std::clamp(linear, 0.0f, 1.0f);
  return byteOf(l <= kSrgbLinearEnd ? l * kSrgbSlope : kSrgbScale * std::pow(l, 1.0f / kSrgbExponent) - kSrgbOffset);
}

// The preview's light, from the upper left and a little in front (x right, y down, z out of the image);
// its gloss: how much a low roughness shines (its power), how tight the highlight is and how bright; and
// its grey: the ambient, the light's share, and how much a raised spot is lit more than a low one
constexpr std::array<float, 3> kPreviewLight    = {-1.0f, -1.0f, 1.3f};
constexpr float                kGlossRoughPower = 2.0f, kGlossTightness = 30.0f, kGlossShare = 0.25f;
constexpr float                kAmbient = 0.035f, kLit = 0.4f, kLowLit = 0.8f, kHeightLit = 0.2f;
// a central difference's half, and the mean of four samples
constexpr float kCentral = 0.5f, kQuarter = 0.25f;

// The relief lit from the upper left: the tile halved, its normals from the height (wrapping, as the tile
// repeats), neutral grey with a little gloss where the roughness map is low (fabrics.rs's preview)
std::vector<uint8_t> previewOf(const std::vector<float>& height, const std::vector<float>& rough, float slope) {
  constexpr uint32_t n = kFabricSize, p = kFabricPreviewSize;
  const auto         half = [&](const std::vector<float>& m, size_t x, size_t y) {
    return (m[2 * y * n + 2 * x] + m[2 * y * n + 2 * x + 1] + m[(2 * y + 1) * n + 2 * x] + m[(2 * y + 1) * n + 2 * x + 1]) * kQuarter;
  };
  std::vector<float> h(size_t(p) * p), r(size_t(p) * p);
  for(size_t i = 0; i < h.size(); ++i) {
    h[i] = half(height, i % p, i / p);
    r[i] = half(rough, i % p, i / p);
  }
  const auto normalised = [](std::array<float, 3> a) {
    const float l = std::sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
    return std::array<float, 3>{a[0] / l, a[1] / l, a[2] / l};
  };
  const auto dot = [](std::array<float, 3> a, std::array<float, 3> b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; };
  const auto           light   = normalised(kPreviewLight);
  const auto           halfway = normalised({light[0], light[1], light[2] + 1.0f});
  std::vector<uint8_t> out(h.size());
  for(size_t i = 0; i < h.size(); ++i) {
    const int64_t x = int64_t(i % p), y = int64_t(i / p);
    const auto    at = [&](int64_t dx, int64_t dy) { return h[size_t(wrap(y + dy, p)) * p + wrap(x + dx, p)]; };
    // x right, y down the image, z out of it
    const float dx  = (at(1, 0) - at(-1, 0)) * kCentral * slope;
    const float dy  = (at(0, 1) - at(0, -1)) * kCentral * slope;
    const auto  nrm = normalised({-dx, -dy, 1.0f});
    const float ndl = std::max(dot(nrm, light), 0.0f);
    const float gloss =
        std::pow(1.0f - r[i], kGlossRoughPower) * std::pow(std::max(dot(nrm, halfway), 0.0f), kGlossTightness) * kGlossShare;
    out[i] = srgbByte(kAmbient + kLit * ndl * (kLowLit + kHeightLit * h[i]) + gloss);
  }
  return out;
}
}  // namespace

std::span<const FabricInfo> fabricInfos() {
  return kFabrics;
}

const FabricInfo* findFabric(std::string_view key) {
  const auto found = std::ranges::find(kFabrics, key, &FabricInfo::key);
  return found == kFabrics.end() ? nullptr : &*found;
}

std::optional<FabricTile> makeFabric(std::string_view key) {
  const auto fabric = fabricOf(key);
  if(!fabric)
    return std::nullopt;
  constexpr size_t n = kFabricSize;
  // 2 x 2 samples a pixel, so thin yarn edges don't alias
  constexpr std::array<std::array<float, 2>, 4> kSamples = {{{0.25f, 0.25f}, {0.75f, 0.25f}, {0.25f, 0.75f}, {0.75f, 0.75f}}};
  // a height of no range is spread over this, so a flat tile doesn't divide by nothing
  constexpr float    kLeastSpan = 1e-6f;
  std::vector<float> height(n * n), rough(n * n);
  core::parallelFor(n, core::backgroundThreads(), [&](size_t y) {
    for(size_t x = 0; x < n; ++x) {
      float h = 0.0f, r = 0.0f;
      for(const auto& [sx, sy] : kSamples) {
        const Sample s = sampleOf(*fabric, (float(x) + sx) / float(n), (float(y) + sy) / float(n));
        h += s.height * kQuarter;
        r += s.rough * kQuarter;
      }
      height[y * n + x] = h;
      rough[y * n + x]  = r;
    }
  });
  // the height's full range, which the renderer's relief is a share of the tile for
  const auto [lo, hi] = std::ranges::minmax(height);
  const float span    = std::max(hi - lo, kLeastSpan);
  for(float& h : height)
    h = (h - lo) / span;
  // the multiplier's mean at 0.5, its contrast as the pattern made it
  double sum = 0.0;
  for(const float r : rough)
    sum += r;
  const float mean = float(sum / double(rough.size()));
  for(float& r : rough)
    r = std::clamp(r - mean + kHalf, 0.0f, 1.0f);
  FabricTile tile;
  tile.height.resize(n * n);
  tile.rough.resize(n * n);
  for(size_t i = 0; i < n * n; ++i) {
    tile.height[i] = byteOf(height[i]);
    tile.rough[i]  = byteOf(rough[i]);
  }
  tile.preview = previewOf(height, rough, fabric->previewSlope);
  return tile;
}

}  // namespace fv::scene
