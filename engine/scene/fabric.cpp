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
  return profileAt(std::abs(f - 0.5f) * 2.0f / std::min(width, 1.0f), round);
}

uint32_t hash(uint32_t a, uint32_t b, uint32_t seed) {
  uint32_t h = a * 0x8da6b343u ^ b * 0xd8163841u ^ seed * 0xcb1ab31fu;
  h ^= h >> 16;
  h *= 0x7feb352du;
  h ^= h >> 15;
  h *= 0x846ca68bu;
  h ^= h >> 16;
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
    sum += amp * noise2(u, v, cells, cells, seed + o * 0x9e3779b9u);
    total += amp;
    amp *= 0.5f;
  }
  return sum / total;
}

// A yarn's thickness at `along` (0..1 down its length): its own, a little off the others', and swelling
// at `slubs` scattered thick spots
float thickness(uint32_t seed, uint32_t yarn, float along, float slub, uint32_t slubs) {
  const float own = rand(yarn, 0, seed) - 0.5f;
  const float n   = noise1(along, slubs * 3, seed + yarn * 0x2545f491u);
  return std::clamp(1.0f + slub * (0.3f * own + smoothstep(0.6f, 0.95f, n) - 0.15f), 0.6f, 1.6f);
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
      const float    px = float(gx) + 0.1f + 0.8f * rand(ix, iy, seed);
      const float    py = float(gy) + 0.1f + 0.8f * rand(ix, iy, seed ^ 0x2c1b3c6du);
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
// eight, its points scattered
enum class Interlace : uint8_t { Plain, Twill31, Satin8 };
bool warpOver(Interlace interlace, uint32_t i, uint32_t j) {
  switch(interlace) {
    case Interlace::Plain:
      return (i + j) % 2 == 0;
    case Interlace::Twill31:
      return (i + j) % 4 != 0;
    case Interlace::Satin8:
      return (i + 5 * j) % 8 != 0;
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

std::optional<Fabric> fabricOf(std::string_view key) {
  const auto woven = [](Weave weave, uint32_t seed, float slope) {
    return Fabric{.pattern = Pattern::Woven, .weave = weave, .seed = seed, .previewSlope = slope};
  };
  if(key == "denim")
    return woven({64, 48, Interlace::Twill31, 0.92f, 0.8f, 0.35f, 5, 0.8f, 0.05f, 0.0f}, 11, 8.0f);
  if(key == "canvas")
    return woven({32, 32, Interlace::Plain, 0.96f, 0.96f, 0.08f, 3, 0.6f, 0.04f, 0.0f}, 23, 6.0f);
  if(key == "linen")
    return woven({48, 48, Interlace::Plain, 0.78f, 0.74f, 0.6f, 4, 0.85f, 0.07f, 0.0f}, 37, 7.0f);
  if(key == "satin")
    return woven({96, 64, Interlace::Satin8, 1.0f, 0.9f, 0.03f, 2, 0.5f, 0.01f, 0.6f}, 41, 4.0f);
  if(key == "knit")
    return Fabric{.pattern = Pattern::Knit, .a = 32, .b = 40, .seed = 53, .previewSlope = 7.0f};
  if(key == "corduroy")
    return Fabric{.pattern = Pattern::Corduroy, .a = 16, .seed = 67, .previewSlope = 5.0f};
  if(key == "leather")
    return Fabric{.pattern = Pattern::Leather, .a = 14, .seed = 79, .previewSlope = 6.0f};
  return std::nullopt;
}

struct Sample {
  float height = 0.0f;  // any scale, normalised later
  float rough  = 0.0f;  // its mean moved to 0.5 later
};

// Two yarn systems crossing: the warp running down (along v), the weft across, each a rounded profile
// raised where it floats over the other and lowered where it dips under; the higher is the surface
Sample woven(const Weave& w, uint32_t seed, float u, float v) {
  const float    x = u * float(w.warps), y = v * float(w.wefts);
  const uint32_t i = wrap(int64_t(std::floor(x)), w.warps), j = wrap(int64_t(std::floor(y)), w.wefts);
  const float    fx = x - std::floor(x), fy = y - std::floor(y);
  const float    warpE =
      eased(y - 0.5f, [&](int64_t jj) { return warpOver(w.interlace, i, wrap(jj, w.wefts)) ? 1.0f : -1.0f; });
  const float weftE =
      eased(x - 0.5f, [&](int64_t ii) { return warpOver(w.interlace, wrap(ii, w.warps), j) ? -1.0f : 1.0f; });
  const float warpT = thickness(seed, i, v, w.slub, w.slubs);
  const float weftT = thickness(seed ^ 0x5bd1e995u, j, u, w.slub, w.slubs);
  const float warpP = profile(fx, w.warpWidth * warpT, w.round);
  const float weftP = profile(fy, w.weftWidth * weftT, w.round);
  // the yarn's twist: fine stripes slanting across it, three to a crossing
  const auto twist = [](float p, float along, float across) {
    return p * 0.07f * std::sin(kTau * (along * 3.0f + across * 0.6f));
  };
  const float hw    = warpP * warpT * (0.6f + 0.4f * warpE) + twist(warpP, y, fx);
  const float hf    = weftP * weftT * (0.6f + 0.4f * weftE) + twist(weftP, x, fy);
  const float fibre = fbm(u, v, 64, 3, seed ^ 0x27d4eb2fu);
  // a yarn's crown is smoother than the gaps and the fuzz; a float's more so by its shine
  const float topP = hw >= hf ? warpP : weftP, topE = hw >= hf ? warpE : weftE;
  return {.height = std::max(hw, hf) + w.fuzz * (fibre - 0.5f),
          .rough  = 0.75f - 0.25f * topP - w.shine * topP * std::max(topE, 0.0f) + 0.3f * (fibre - 0.5f)};
}

// Jersey's face: columns (wales) of V-shaped stitches, each V two slanted yarn legs meeting at the bottom,
// the tops of its legs tucked under the stitch above
Sample knit(uint32_t wales, uint32_t courses, uint32_t seed, float u, float v) {
  const float   x = u * float(wales), y = v * float(courses);
  const int64_t i = int64_t(std::floor(x)), j = int64_t(std::floor(y));
  const float   fx = x - std::floor(x), fy = y - std::floor(y);
  // a stitch's height over its width, so distances are measured in true proportion
  const float aspect = float(wales) / float(courses);
  const float radius = 0.19f;
  float       best = 0.0f, cover = 0.0f;
  for(int64_t dj = -1; dj <= 1; ++dj)
    for(int64_t di = -1; di <= 1; ++di) {
      const uint32_t si = wrap(i + di, wales), sj = wrap(j + dj, courses);
      const float    jitter = (rand(si, sj, seed) - 0.5f) * 0.06f;
      const float    thick  = 0.9f + 0.2f * rand(si, sj, seed ^ 0x68e31da4u);
      const float    lx = fx - float(di) - jitter, ly = (fy - float(dj)) * aspect;
      for(const float side : {-1.0f, 1.0f}) {
        const auto [d, s] = segment(lx, ly, {0.5f + side * 0.4f, -0.3f * aspect}, {0.5f + side * 0.05f, 0.95f * aspect});
        const float p = profileAt(d / (radius * thick), 0.8f);
        if(p <= 0.0f)
          continue;
        // fullest at the middle of the leg, lower where it goes under the loop above
        const float along = 0.6f + 0.4f * std::sin(kPi * std::clamp(s, 0.0f, 1.0f)) * (0.7f + 0.3f * s);
        const float twist = 0.06f * std::sin(kTau * (s * 4.0f + d / radius * 0.5f));
        const float h     = p * (along + twist) * thick;
        if(h > best) {
          best  = h;
          cover = p;
        }
      }
    }
  const float fibre = fbm(u, v, 64, 3, seed ^ 0x27d4eb2fu);
  return {.height = best + 0.04f * (fibre - 0.5f), .rough = 0.75f - 0.2f * cover + 0.3f * (fibre - 0.5f)};
}

// Parallel rounded wales running down the tile with narrow grooves between, their pile combed along them
Sample corduroy(uint32_t wales, uint32_t seed, float u, float v) {
  const float    x     = u * float(wales);
  const uint32_t i     = wrap(int64_t(std::floor(x)), wales);
  const float    fx    = x - std::floor(x);
  const float    p     = profile(fx, 0.86f, 0.7f);
  const float    tall  = 0.92f + 0.08f * rand(i, 0, seed);
  const float    pile  = noise2(u, v, 384, 24, seed ^ 0x1b873593u);
  const float    fibre = fbm(u, v, 128, 2, seed ^ 0x27d4eb2fu);
  return {.height = p * tall + 0.05f * p * (pile - 0.5f) + 0.02f * (fibre - 0.5f),
          .rough  = 0.55f + 0.3f * (1.0f - p) + 0.15f * (pile - 0.5f)};
}

// Cellular grain: domed cells parted by creases (periodic Worley, F2 - F1), a finer grain over them,
// scattered pores
Sample leather(uint32_t cells, uint32_t seed, float u, float v) {
  // a periodic wobble, so the cells aren't a jittered grid
  const float  wu     = (fbm(u, v, 4, 3, seed ^ 0x9e3779b9u) - 0.5f) * 0.08f;
  const float  wv     = (fbm(u, v, 4, 3, seed ^ 0x7f4a7c15u) - 0.5f) * 0.08f;
  const Worley grain  = worley(u + wu, v + wv, cells, seed);
  const float  crease = smoothstep(0.0f, 0.22f, grain.f2 - grain.f1);
  const float  dome   = std::clamp(1.0f - grain.f1 * 0.7f, 0.0f, 1.0f);
  const float big = crease * (0.75f + 0.25f * dome) * (0.85f + 0.15f * rand(grain.cellX, grain.cellY, seed ^ 0x3c6ef372u));
  const Worley finer = worley(u + wv * 0.5f, v + wu * 0.5f, cells * 3, seed ^ 0xa54ff53au);
  const float  fine  = smoothstep(0.0f, 0.15f, finer.f2 - finer.f1);
  const float  pores = smoothstep(0.74f, 0.9f, noise2(u, v, 160, 160, seed ^ 0x510e527fu));
  const float  fibre = fbm(u, v, 32, 3, seed ^ 0x27d4eb2fu);
  return {.height = 0.75f * big + 0.25f * fine - 0.15f * pores + 0.06f * (fibre - 0.5f),
          .rough  = 0.5f + 0.3f * (1.0f - crease) + 0.2f * pores - 0.1f * dome + 0.1f * (fibre - 0.5f)};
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

uint8_t srgbByte(float linear) {
  const float l = std::clamp(linear, 0.0f, 1.0f);
  return byteOf(l <= 0.0031308f ? l * 12.92f : 1.055f * std::pow(l, 1.0f / 2.4f) - 0.055f);
}

// The relief lit from the upper left: the tile halved, its normals from the height (wrapping, as the tile
// repeats), neutral grey with a little gloss where the roughness map is low (fabrics.rs's preview)
std::vector<uint8_t> previewOf(const std::vector<float>& height, const std::vector<float>& rough, float slope) {
  constexpr uint32_t n = kFabricSize, p = kFabricPreviewSize;
  const auto         half = [&](const std::vector<float>& m, size_t x, size_t y) {
    return (m[2 * y * n + 2 * x] + m[2 * y * n + 2 * x + 1] + m[(2 * y + 1) * n + 2 * x] + m[(2 * y + 1) * n + 2 * x + 1]) * 0.25f;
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
  const auto           light   = normalised({-1.0f, -1.0f, 1.3f});
  const auto           halfway = normalised({light[0], light[1], light[2] + 1.0f});
  std::vector<uint8_t> out(h.size());
  for(size_t i = 0; i < h.size(); ++i) {
    const int64_t x = int64_t(i % p), y = int64_t(i / p);
    const auto    at = [&](int64_t dx, int64_t dy) { return h[size_t(wrap(y + dy, p)) * p + wrap(x + dx, p)]; };
    // x right, y down the image, z out of it
    const float dx    = (at(1, 0) - at(-1, 0)) * 0.5f * slope;
    const float dy    = (at(0, 1) - at(0, -1)) * 0.5f * slope;
    const auto  nrm   = normalised({-dx, -dy, 1.0f});
    const float ndl   = std::max(dot(nrm, light), 0.0f);
    const float gloss = std::pow(1.0f - r[i], 2.0f) * std::pow(std::max(dot(nrm, halfway), 0.0f), 30.0f) * 0.25f;
    out[i]            = srgbByte(0.035f + 0.4f * ndl * (0.8f + 0.2f * h[i]) + gloss);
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
  std::vector<float> height(n * n), rough(n * n);
  core::parallelFor(n, core::backgroundThreads(), [&](size_t y) {
    for(size_t x = 0; x < n; ++x) {
      float h = 0.0f, r = 0.0f;
      for(const auto& [sx, sy] : kSamples) {
        const Sample s = sampleOf(*fabric, (float(x) + sx) / float(n), (float(y) + sy) / float(n));
        h += s.height * 0.25f;
        r += s.rough * 0.25f;
      }
      height[y * n + x] = h;
      rough[y * n + x]  = r;
    }
  });
  // the height's full range, which the renderer's relief is a share of the tile for
  const auto [lo, hi] = std::ranges::minmax(height);
  const float span    = std::max(hi - lo, 1e-6f);
  for(float& h : height)
    h = (h - lo) / span;
  // the multiplier's mean at 0.5, its contrast as the pattern made it
  double sum = 0.0;
  for(const float r : rough)
    sum += r;
  const float mean = float(sum / double(rough.size()));
  for(float& r : rough)
    r = std::clamp(r - mean + 0.5f, 0.0f, 1.0f);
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
