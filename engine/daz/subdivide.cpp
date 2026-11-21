#include "engine/daz/subdivide.hpp"

#include <algorithm>
#include <array>
#include <optional>
#include <unordered_map>
#include <utility>

namespace fv::daz {

namespace {
// Catmark's rules' facts: a crease vertex keeps three quarters of itself and takes an eighth of each
// neighbour along it; a smooth edge's point is a quarter of each end and of each face's centre, a
// sharp one's half of each end
constexpr double kCreaseSelf = 0.75, kCreaseNeighbour = 0.125;
constexpr double kSmoothEdge = 0.25, kSharpEdge = 0.5;
// a quad's corners, and the corners a child face of a polygon has
constexpr int kQuad = 4;

// One level's topology, as OpenSubdiv's Vtr::Level keeps it
struct Level {
  int                  nv = 0, nf = 0, ne = 0;
  std::vector<int32_t> faceStart, faceVerts, faceEdges, edgeVerts;
  std::vector<int32_t> edgeFaceStart, edgeFaces;
  std::vector<int32_t> vertFaceStart, vertFaces, vertFaceCorner;
  std::vector<int32_t> vertEdgeStart, vertEdges;
  std::vector<uint8_t> edgeSharp, edgeNonManifold;  // infinitely sharp: boundary or non-manifold edges
  std::vector<uint8_t> vertSharp, vertNonManifold;  // infinitely sharp: sharpened corners, non-manifold vertices
  // face-varying values (UVs), one a face corner, two floats a value; empty without
  std::vector<int32_t> faceValues;
  std::vector<float>   values;
  bool                 hasValues = false;
};

// Prefix sums of per-key counts (in start[k + 1]), in place; a copy of the starts to fill from
std::vector<int32_t> starts(std::vector<int32_t>& start) {
  for(size_t i = 1; i < start.size(); ++i)
    start[i] += start[i - 1];
  return std::vector<int32_t>(start.begin(), start.end() - 1);
}

// The relations derived from faces, face-edges and edge-vertices (edge-faces, vertex-faces,
// vertex-edges), each list in the order its items are met: faces in order, corners in order
void relate(Level& l) {
  const size_t corners = l.faceVerts.size();
  l.edgeFaceStart.assign(size_t(l.ne) + 1, 0);
  l.vertFaceStart.assign(size_t(l.nv) + 1, 0);
  l.vertEdgeStart.assign(size_t(l.nv) + 1, 0);
  for(size_t c = 0; c < corners; ++c) {
    ++l.edgeFaceStart[size_t(l.faceEdges[c]) + 1];
    ++l.vertFaceStart[size_t(l.faceVerts[c]) + 1];
  }
  for(int i = 0; i < l.ne * 2; ++i)
    ++l.vertEdgeStart[size_t(l.edgeVerts[size_t(i)]) + 1];
  auto ef = starts(l.edgeFaceStart), vf = starts(l.vertFaceStart), ve = starts(l.vertEdgeStart);
  l.edgeFaces.assign(corners, 0);
  l.vertFaces.assign(corners, 0);
  l.vertFaceCorner.assign(corners, 0);
  for(int f = 0; f < l.nf; ++f)
    for(int c = l.faceStart[size_t(f)]; c < l.faceStart[size_t(f) + 1]; ++c) {
      l.edgeFaces[size_t(ef[size_t(l.faceEdges[size_t(c)])]++)] = f;
      const int at                                              = vf[size_t(l.faceVerts[size_t(c)])]++;
      l.vertFaces[size_t(at)]                                   = f;
      l.vertFaceCorner[size_t(at)]                              = c - l.faceStart[size_t(f)];
    }
  l.vertEdges.assign(size_t(l.ne) * 2, 0);
  for(int e = 0; e < l.ne; ++e) {
    l.vertEdges[size_t(ve[size_t(l.edgeVerts[2 * size_t(e)])]++)]     = e;
    l.vertEdges[size_t(ve[size_t(l.edgeVerts[2 * size_t(e) + 1])]++)] = e;
  }
}

// The faces about a manifold vertex in order, each with its corner
struct Ring {
  std::vector<int> faces, corners;
  bool             boundary = false;
};

// Its ring, none when its faces don't make one fan
std::optional<Ring> ringOf(const Level& l, int v) {
  const int s = l.vertFaceStart[size_t(v)], n = l.vertFaceStart[size_t(v) + 1] - s;
  if(n == 0)
    return std::nullopt;
  const auto nextEdge = [&](int k) {
    const int f = l.vertFaces[size_t(s + k)];
    return l.faceEdges[size_t(l.faceStart[size_t(f)] + l.vertFaceCorner[size_t(s + k)])];
  };
  const auto prevEdge = [&](int k) {
    const int f = l.vertFaces[size_t(s + k)], fs = l.faceStart[size_t(f)], size = l.faceStart[size_t(f) + 1] - fs;
    const int c = l.vertFaceCorner[size_t(s + k)];
    return l.faceEdges[size_t(fs + (c ? c - 1 : size - 1))];
  };
  const auto faceCount = [&](int e) { return l.edgeFaceStart[size_t(e) + 1] - l.edgeFaceStart[size_t(e)]; };
  // a boundary vertex starts at the face whose leading edge (to its next corner) is a boundary
  int  start    = 0;
  bool boundary = false;
  for(int k = 0; k < n; ++k)
    if(faceCount(nextEdge(k)) == 1) {
      if(boundary)
        return std::nullopt;
      boundary = true;
      start    = k;
    }
  Ring                 ring;
  std::vector<uint8_t> seen(size_t(n), 0);
  for(int k = start;;) {
    if(seen[size_t(k)])
      return std::nullopt;
    seen[size_t(k)] = 1;
    ring.faces.push_back(l.vertFaces[size_t(s + k)]);
    ring.corners.push_back(l.vertFaceCorner[size_t(s + k)]);
    const int e = prevEdge(k);
    if(faceCount(e) == 1)
      break;
    if(faceCount(e) != 2)
      return std::nullopt;
    // the other face across e, entered through its leading edge
    int next = -1;
    for(int j = 0; j < n; ++j)
      if(j != k && nextEdge(j) == e)
        next = j;
    if(next < 0)
      return std::nullopt;
    if(next == start)
      break;
    k = next;
  }
  ring.boundary = boundary;
  if(int(ring.faces.size()) != n)
    return std::nullopt;
  return ring;
}

// The cage as OpenSubdiv's base level: edges in the order first used, non-manifold features sharpened
Level baseLevel(const PolygonMesh& mesh, const UvSet* uvs, bool sharpCorners) {
  Level l;
  l.nf = int(mesh.polygonCount());
  l.nv = int(mesh.positions.size());
  l.faceStart.assign(mesh.polygonStart.begin(), mesh.polygonStart.end());
  l.faceVerts.assign(mesh.corners.begin(), mesh.corners.end());
  l.faceEdges.assign(mesh.corners.size(), 0);
  std::vector<uint8_t> edgeNm;
  // per edge, how many faces use it and the last one: all the build needs to know of its faces
  std::vector<int>                     edgeFaceCount, edgeLastFace;
  std::unordered_map<int64_t, int32_t> firstEdge;
  for(int f = 0; f < l.nf; ++f) {
    const int fs = l.faceStart[size_t(f)], size = l.faceStart[size_t(f) + 1] - fs;
    for(int i = 0; i < size; ++i) {
      const int     v0 = l.faceVerts[size_t(fs + i)], v1 = l.faceVerts[size_t(fs + (i + 1) % size)];
      const int64_t key = int64_t(std::min(v0, v1)) * l.nv + std::max(v0, v1);
      int           e   = -1;
      if(v0 != v1)
        if(const auto found = firstEdge.find(key); found != firstEdge.end())
          e = found->second;
      bool newIsNm = v0 == v1;
      if(e >= 0) {
        if(edgeLastFace[size_t(e)] == f) {
          edgeNm[size_t(e)] = 1;
          newIsNm           = true;
          e                 = -1;
        } else if(edgeFaceCount[size_t(e)] > 1 || v0 == l.edgeVerts[2 * size_t(e)])
          edgeNm[size_t(e)] = 1;
      }
      if(e < 0) {
        e = int(edgeFaceCount.size());
        l.edgeVerts.push_back(v0);
        l.edgeVerts.push_back(v1);
        edgeNm.push_back(newIsNm ? 1 : 0);
        edgeFaceCount.push_back(0);
        edgeLastFace.push_back(-1);
        if(v0 != v1 && !firstEdge.contains(key))
          firstEdge[key] = e;
      }
      ++edgeFaceCount[size_t(e)];
      edgeLastFace[size_t(e)]     = f;
      l.faceEdges[size_t(fs + i)] = e;
    }
  }
  l.ne = int(edgeFaceCount.size());
  l.edgeSharp.assign(size_t(l.ne), 0);
  l.edgeNonManifold = std::move(edgeNm);
  l.vertSharp.assign(size_t(l.nv), 0);
  l.vertNonManifold.assign(size_t(l.nv), 0);
  if(uvs && !uvs->uvs.empty()) {
    l.faceValues.resize(mesh.corners.size());
    for(size_t p = 0; p < mesh.polygonCount(); ++p)
      for(uint32_t c = mesh.polygonStart[p]; c < mesh.polygonStart[p + 1]; ++c) {
        const uint32_t value = uvs->of(uint32_t(p), mesh.corners[c]);
        l.faceValues[c]      = int32_t(value < uvs->uvs.size() ? value : 0);
      }
    for(const glm::vec2& uv : uvs->uvs) {
      l.values.push_back(uv.x);
      l.values.push_back(uv.y);
    }
    l.hasValues = true;
  }
  relate(l);
  for(int e = 0; e < l.ne; ++e) {
    if(l.edgeNonManifold[size_t(e)])
      l.vertNonManifold[size_t(l.edgeVerts[2 * size_t(e)])] = l.vertNonManifold[size_t(l.edgeVerts[2 * size_t(e) + 1])] = 1;
    if(l.edgeFaceStart[size_t(e) + 1] - l.edgeFaceStart[size_t(e)] < 2 || l.edgeNonManifold[size_t(e)])
      l.edgeSharp[size_t(e)] = 1;
  }
  for(int v = 0; v < l.nv; ++v) {
    const int faces = l.vertFaceStart[size_t(v) + 1] - l.vertFaceStart[size_t(v)];
    const int edges = l.vertEdgeStart[size_t(v) + 1] - l.vertEdgeStart[size_t(v)];
    if(!l.vertNonManifold[size_t(v)] && faces && !ringOf(l, v))
      l.vertNonManifold[size_t(v)] = 1;
    const bool corner = faces == 1 && edges == 2;
    if((corner && sharpCorners) || l.vertNonManifold[size_t(v)])
      l.vertSharp[size_t(v)] = 1;
  }
  return l;
}

// One stencil row being summed, a repeated column merged into its first: a parent's slot is looked
// up, not searched for. Columns keep the order they were first added in; weights sum in doubles.
class Row {
public:
  explicit Row(int parents)
      : m_slot(size_t(parents), 0)
      , m_stamp(size_t(parents), 0) {}

  void add(int column, double weight) {
    if(m_stamp[size_t(column)] == m_id) {
      weights[size_t(m_slot[size_t(column)])] += weight;
      return;
    }
    m_stamp[size_t(column)] = m_id;
    m_slot[size_t(column)]  = int32_t(columns.size());
    columns.push_back(column);
    weights.push_back(weight);
  }
  void clear() {
    columns.clear();
    weights.clear();
    ++m_id;
  }

  std::vector<int32_t> columns;
  std::vector<double>  weights;

private:
  std::vector<int32_t> m_slot;
  std::vector<int32_t> m_stamp;
  int32_t              m_id = 1;
};

void addFaceCenter(const Level& l, int f, double w, Row& row) {
  const int fs = l.faceStart[size_t(f)], size = l.faceStart[size_t(f) + 1] - fs;
  for(int c = fs; c < fs + size; ++c)
    row.add(l.faceVerts[size_t(c)], w / size);
}

int otherEnd(const Level& l, int e, int v) {
  return l.edgeVerts[2 * size_t(e)] == v ? l.edgeVerts[2 * size_t(e) + 1] : l.edgeVerts[2 * size_t(e)];
}

void vertexRow(const Level& l, int v, Row& row) {
  if(l.vertSharp[size_t(v)])
    return row.add(v, 1.0);
  int sharp = 0, a = -1, b = -1;
  for(int k = l.vertEdgeStart[size_t(v)]; k < l.vertEdgeStart[size_t(v) + 1]; ++k) {
    const int e = l.vertEdges[size_t(k)];
    if(!l.edgeSharp[size_t(e)])
      continue;
    (sharp == 0 ? a : b) = otherEnd(l, e, v);
    ++sharp;
  }
  if(sharp > 2)
    return row.add(v, 1.0);
  if(sharp == 2) {
    row.add(v, kCreaseSelf);
    row.add(a, kCreaseNeighbour);
    row.add(b, kCreaseNeighbour);
    return;
  }
  const int    n = l.vertFaceStart[size_t(v) + 1] - l.vertFaceStart[size_t(v)];
  const double w = 1.0 / (double(n) * n);
  for(int k = l.vertEdgeStart[size_t(v)]; k < l.vertEdgeStart[size_t(v) + 1]; ++k)
    row.add(otherEnd(l, l.vertEdges[size_t(k)], v), w);
  for(int k = l.vertFaceStart[size_t(v)]; k < l.vertFaceStart[size_t(v) + 1]; ++k)
    addFaceCenter(l, l.vertFaces[size_t(k)], w, row);
  row.add(v, double(n - 2) / n);
}

void edgeRow(const Level& l, int e, Row& row) {
  const int a = l.edgeVerts[2 * size_t(e)], b = l.edgeVerts[2 * size_t(e) + 1];
  if(l.edgeSharp[size_t(e)]) {
    row.add(a, kSharpEdge);
    row.add(b, kSharpEdge);
    return;
  }
  row.add(a, kSmoothEdge);
  row.add(b, kSmoothEdge);
  for(int k = l.edgeFaceStart[size_t(e)]; k < l.edgeFaceStart[size_t(e) + 1]; ++k)
    addFaceCenter(l, l.edgeFaces[size_t(k)], kSmoothEdge, row);
}

using Uv = std::array<double, 2>;

// (value, uv) pairs in the order met: that order numbers the child values
struct ValueList {
  std::vector<std::pair<int, Uv>> items;

  bool has(int value) const {
    return std::ranges::any_of(items, [&](const auto& item) { return item.first == value; });
  }
  void set(int value, Uv uv) {
    for(auto& [v, x] : items)
      if(v == value) {
        x = uv;
        return;
      }
    items.emplace_back(value, uv);
  }
};

// The child values of a vertex on a UV seam, a parent value each. Each value's faces make a span about
// the vertex: a face alone is a UV corner and stays put, a span split again by a seam or a sharp edge
// is sharp too, and any other span refines as a crease between the values at its two ends.
ValueList seamVertexValues(const Level& p, int v, const std::vector<uint8_t>& seam) {
  const auto& fv = p.faceValues;
  const auto& pv = p.values;
  ValueList   out;
  const int   s = p.vertFaceStart[size_t(v)], n = p.vertFaceStart[size_t(v) + 1] - s;
  const auto  valueIn = [&](int f, int corner) { return fv[size_t(p.faceStart[size_t(f)] + corner)]; };
  const auto  keep    = [&](int value) {
    out.set(value, {double(pv[2 * size_t(value)]), double(pv[2 * size_t(value) + 1])});
  };
  std::optional<Ring> ring;
  if(!p.vertNonManifold[size_t(v)])
    ring = ringOf(p, v);
  if(!ring || p.vertSharp[size_t(v)]) {
    for(int k = s; k < s + n; ++k)
      if(!out.has(valueIn(p.vertFaces[size_t(k)], p.vertFaceCorner[size_t(k)])))
        keep(valueIn(p.vertFaces[size_t(k)], p.vertFaceCorner[size_t(k)]));
    return out;
  }
  const auto& faces    = ring->faces;
  const auto& corners  = ring->corners;
  const bool  boundary = ring->boundary;
  const int   m        = int(faces.size());
  const auto  value    = [&](int i) { return valueIn(faces[size_t(i)], corners[size_t(i)]); };
  const auto  size     = [&](int f) { return p.faceStart[size_t(f) + 1] - p.faceStart[size_t(f)]; };
  const auto  leading  = [&](int i) {
    return p.faceEdges[size_t(p.faceStart[size_t(faces[size_t(i)])] + corners[size_t(i)])];
  };
  const auto trailing = [&](int i) {
    const int f = faces[size_t(i)], c = corners[size_t(i)];
    return p.faceEdges[size_t(p.faceStart[size_t(f)] + (c ? c - 1 : size(f) - 1))];
  };
  const auto nextValue = [&](int i) {
    return valueIn(faces[size_t(i)], (corners[size_t(i)] + 1) % size(faces[size_t(i)]));
  };
  const auto prevValue = [&](int i) {
    const int c = corners[size_t(i)];
    return valueIn(faces[size_t(i)], c ? c - 1 : size(faces[size_t(i)]) - 1);
  };
  const auto crease = [&](int val, int first, int last) {
    const size_t a = size_t(nextValue(first)), b = size_t(prevValue(last)), x = size_t(val);
    out.set(val, {kCreaseSelf * pv[2 * x] + kCreaseNeighbour * (double(pv[2 * a]) + pv[2 * b]),
                  kCreaseSelf * pv[2 * x + 1] + kCreaseNeighbour * (double(pv[2 * a + 1]) + pv[2 * b + 1])});
  };

  // every face has the same value: a seam ends here (or a one-face corner); the span runs from a seam
  // edge round to it
  bool single = true;
  for(int i = 1; i < m; ++i)
    if(value(i) != value(0))
      single = false;
  if(single && !boundary) {
    int  start = -1, sharp = 0;
    bool discontinuous = false;
    for(int i = 0; i < m; ++i) {
      const int e = leading(i);
      if(seam[size_t(e)]) {
        if(start >= 0)
          discontinuous = true;
        else
          start = i;
      } else if(p.edgeSharp[size_t(e)])
        ++sharp;
    }
    if(discontinuous || sharp || start < 0 || m == 1)
      keep(value(0));
    else
      crease(value(0), start, (start + m - 1) % m);
    return out;
  }

  // runs of equal values about the ring (round it for an inner vertex), split where the value changes
  int rot = 0;
  if(!boundary)
    while(rot < m && value(rot) == value((rot + m - 1) % m))
      ++rot;
  struct Run {
    int value, first, last, size, count, inner;
  };
  std::vector<Run> runs;  // in the order met
  for(int i = 0; i < m;) {
    const int first = (rot + i) % m;
    const int val   = value(first);
    int       last = first, length = 1, inner = 0;
    while(i + length < m && value((rot + i + length) % m) == val) {
      // the edge between two faces of the span: a seam or a sharp edge inside it makes it sharp
      const int e = trailing(last);
      if(seam[size_t(e)] || p.edgeSharp[size_t(e)])
        ++inner;
      last = (rot + i + length) % m;
      ++length;
    }
    if(const auto found = std::ranges::find(runs, val, &Run::value); found != runs.end()) {
      ++found->count;
      found->size += length;
    } else
      runs.push_back({val, first, last, length, 1, inner});
    i += length;
  }
  for(const Run& r : runs) {
    if(r.count > 1 || r.inner || r.size == 1)
      keep(r.value);
    else
      crease(r.value, r.first, r.last);
  }
  return out;
}

// The parent's UVs refined onto the child as OpenSubdiv refines them with FVAR_LINEAR_CORNERS_ONLY:
// where they are continuous they follow the vertex rules; along a UV seam each side refines as a
// crease of its own, and a UV corner (a value of one face only) stays put
void refineValues(const Level& p, Level& c) {
  const auto& fv = p.faceValues;
  const auto& pv = p.values;
  const int   nv = p.nv, nf = p.nf, ne = p.ne;

  // the value at each end of an edge, as one of its faces has them; an edge its faces disagree on is
  // a seam
  int        ends[2]       = {0, 0};
  const auto edgeEndValues = [&](int e, int k) {
    const int f = p.edgeFaces[size_t(k)], fs = p.faceStart[size_t(f)], size = p.faceStart[size_t(f) + 1] - fs;
    int       j = 0;
    while(j < size && p.faceEdges[size_t(fs + j)] != e)
      ++j;
    const int  a = fv[size_t(fs + j)], b = fv[size_t(fs + (j + 1) % size)];
    const bool forward = p.faceVerts[size_t(fs + j)] == p.edgeVerts[2 * size_t(e)];
    ends[0]            = forward ? a : b;
    ends[1]            = forward ? b : a;
  };
  std::vector<uint8_t> seam(size_t(ne), 0), mismatch(size_t(nv), 0);
  for(int e = 0; e < ne; ++e) {
    const int s = p.edgeFaceStart[size_t(e)], n = p.edgeFaceStart[size_t(e) + 1] - s;
    if(n < 2)
      continue;
    edgeEndValues(e, s);
    const int a0 = ends[0], b0 = ends[1];
    for(int k = s + 1; k < s + n; ++k) {
      edgeEndValues(e, k);
      if(ends[0] != a0 || ends[1] != b0)
        seam[size_t(e)] = 1;
    }
    if(seam[size_t(e)])
      mismatch[size_t(p.edgeVerts[2 * size_t(e)])] = mismatch[size_t(p.edgeVerts[2 * size_t(e) + 1])] = 1;
  }
  // with smooth geometric corners, OpenSubdiv sharpens a UV corner of a one-face boundary vertex
  for(int v = 0; v < nv; ++v) {
    const int faces = p.vertFaceStart[size_t(v) + 1] - p.vertFaceStart[size_t(v)];
    const int edges = p.vertEdgeStart[size_t(v) + 1] - p.vertEdgeStart[size_t(v)];
    if(!mismatch[size_t(v)] && faces == 1 && edges > faces && !p.vertSharp[size_t(v)])
      mismatch[size_t(v)] = 1;
  }

  // the child values, two each
  std::vector<double> out;
  out.reserve(size_t(nv + nf + ne) * 2);
  const auto push = [&](double u, double v) {
    out.push_back(u);
    out.push_back(v);
    return int(out.size() / 2) - 1;
  };
  // every face's centre in UV space, kept as floats
  std::vector<float> centers(size_t(nf) * 2);
  for(int f = 0; f < nf; ++f) {
    const int fs = p.faceStart[size_t(f)], size = p.faceStart[size_t(f) + 1] - fs;
    double    u = 0.0, w = 0.0;
    for(int k = fs; k < fs + size; ++k) {
      u += pv[2 * size_t(fv[size_t(k)])];
      w += pv[2 * size_t(fv[size_t(k)]) + 1];
    }
    centers[2 * size_t(f)]     = float(u / size);
    centers[2 * size_t(f) + 1] = float(w / size);
  }

  // children of vertices: one value a parent value at the vertex; most vertices have one
  std::vector<int32_t>                  vertSingle(size_t(nv), -1);
  std::unordered_map<uint64_t, int32_t> vertValue;  // (seam vertex, parent value): child value
  const auto keyOf = [](int a, int b) { return (uint64_t(uint32_t(a)) << 32) | uint32_t(b); };
  // the value at the far end of an edge from v, along the edge
  const auto farValue = [&](int v, int e) {
    edgeEndValues(e, p.edgeFaceStart[size_t(e)]);
    return p.edgeVerts[2 * size_t(e)] == v ? ends[1] : ends[0];
  };
  for(int v = 0; v < nv; ++v) {
    const int s = p.vertFaceStart[size_t(v)], n = p.vertFaceStart[size_t(v) + 1] - s;
    if(n == 0)
      continue;
    if(!mismatch[size_t(v)]) {
      const size_t value = size_t(fv[size_t(p.faceStart[size_t(p.vertFaces[size_t(s)])] + p.vertFaceCorner[size_t(s)])]);
      // the vertex's own rule on the UVs: a corner stays, a crease follows its two sharp edges
      int sharpEdges = 0;
      for(int k = p.vertEdgeStart[size_t(v)]; k < p.vertEdgeStart[size_t(v) + 1]; ++k)
        if(p.edgeSharp[size_t(p.vertEdges[size_t(k)])])
          ++sharpEdges;
      double u = 0.0, w = 0.0;
      if(p.vertSharp[size_t(v)] || sharpEdges > 2) {
        u += pv[2 * value];
        w += pv[2 * value + 1];
      } else if(sharpEdges == 2) {
        for(int k = p.vertEdgeStart[size_t(v)]; k < p.vertEdgeStart[size_t(v) + 1]; ++k) {
          if(!p.edgeSharp[size_t(p.vertEdges[size_t(k)])])
            continue;
          const size_t x = size_t(farValue(v, p.vertEdges[size_t(k)]));
          u += pv[2 * x] * kCreaseNeighbour;
          w += pv[2 * x + 1] * kCreaseNeighbour;
        }
        u += pv[2 * value] * kCreaseSelf;
        w += pv[2 * value + 1] * kCreaseSelf;
      } else {
        const double k2 = 1.0 / (double(n) * n);
        for(int k = s; k < s + n; ++k) {
          u += centers[2 * size_t(p.vertFaces[size_t(k)])] * k2;
          w += centers[2 * size_t(p.vertFaces[size_t(k)]) + 1] * k2;
        }
        for(int k = p.vertEdgeStart[size_t(v)]; k < p.vertEdgeStart[size_t(v) + 1]; ++k) {
          const size_t x = size_t(farValue(v, p.vertEdges[size_t(k)]));
          u += pv[2 * x] * k2;
          w += pv[2 * x + 1] * k2;
        }
        u += pv[2 * value] * (double(n - 2) / n);
        w += pv[2 * value + 1] * (double(n - 2) / n);
      }
      vertSingle[size_t(v)] = push(u, w);
      continue;
    }
    for(const auto& [value, uv] : seamVertexValues(p, v, seam).items)
      vertValue[keyOf(v, value)] = push(uv[0], uv[1]);
  }
  // children of faces
  std::vector<int32_t> faceValue(static_cast<size_t>(nf));
  for(int f = 0; f < nf; ++f)
    faceValue[size_t(f)] = push(centers[2 * size_t(f)], centers[2 * size_t(f) + 1]);
  // children of edges: one value, or one a side of a seam
  std::unordered_map<uint64_t, int32_t> edgeValue;  // (seam edge, face): child value
  std::vector<int32_t>                  edgeSingle(size_t(ne), -1);
  for(int e = 0; e < ne; ++e) {
    const int s = p.edgeFaceStart[size_t(e)], n = p.edgeFaceStart[size_t(e) + 1] - s;
    if(n == 0)
      continue;
    if(seam[size_t(e)]) {
      for(int k = s; k < s + n; ++k) {
        edgeEndValues(e, k);
        const size_t a = size_t(ends[0]), b = size_t(ends[1]);
        edgeValue[keyOf(e, p.edgeFaces[size_t(k)])] =
            push((double(pv[2 * a]) + pv[2 * b]) / 2, (double(pv[2 * a + 1]) + pv[2 * b + 1]) / 2);
      }
      continue;
    }
    edgeEndValues(e, s);
    const size_t a = size_t(ends[0]), b = size_t(ends[1]);
    double       u = 0.0, w = 0.0;
    if(p.edgeSharp[size_t(e)]) {
      u = (double(pv[2 * a]) + pv[2 * b]) * kSharpEdge;
      w = (double(pv[2 * a + 1]) + pv[2 * b + 1]) * kSharpEdge;
    } else {
      u = (double(pv[2 * a]) + pv[2 * b]) * kSmoothEdge;
      w = (double(pv[2 * a + 1]) + pv[2 * b + 1]) * kSmoothEdge;
      for(int k = s; k < s + n; ++k) {
        const size_t centre = size_t(faceValue[size_t(p.edgeFaces[size_t(k)])]);
        u += out[2 * centre] * kSmoothEdge;
        w += out[2 * centre + 1] * kSmoothEdge;
      }
    }
    edgeSingle[size_t(e)] = push(u, w);
  }

  // the child faces' corners
  c.faceValues.assign(c.faceVerts.size(), 0);
  const auto valueOfEdge = [&](int e, int f) {
    return seam[size_t(e)] ? edgeValue.at(keyOf(e, f)) : edgeSingle[size_t(e)];
  };
  for(int f = 0; f < nf; ++f) {
    const int fs = p.faceStart[size_t(f)], size = p.faceStart[size_t(f) + 1] - fs;
    for(int j = 0; j < size; ++j) {
      const size_t cf     = size_t(fs + j);
      const int    jPrev  = j ? j - 1 : size - 1;
      const int    corner = p.faceVerts[size_t(fs + j)];
      const int    rot    = size == kQuad ? j : 0;
      c.faceValues[cf * kQuad + size_t(rot & 3)] =
          vertSingle[size_t(corner)] >= 0 ? vertSingle[size_t(corner)] : vertValue.at(keyOf(corner, fv[size_t(fs + j)]));
      c.faceValues[cf * kQuad + size_t((rot + 1) & 3)] = valueOfEdge(p.faceEdges[size_t(fs + j)], f);
      c.faceValues[cf * kQuad + size_t((rot + 2) & 3)] = faceValue[size_t(f)];
      c.faceValues[cf * kQuad + size_t((rot + 3) & 3)] = valueOfEdge(p.faceEdges[size_t(fs + jPrev)], f);
    }
  }
  c.values.resize(out.size());
  for(size_t k = 0; k < out.size(); ++k)
    c.values[k] = float(out[k]);
  c.hasValues = true;
}

// One refinement step: the child level, and the stencils that make its vertices from the parent's
Level refineLevel(const Level& p, scene::Subdivision::Stencils& stencils) {
  const int  nv = p.nv, nf = p.nf, ne = p.ne;
  const int  corners = int(p.faceVerts.size());
  const auto vChild  = [](int v) { return v; };
  const auto fChild  = [nv](int f) { return nv + f; };
  const auto eChild  = [nv, nf](int e) { return nv + nf + e; };
  const int  cnv     = nv + nf + ne;

  // the stencils, rows in child vertex order
  stencils.rowStart.assign(size_t(cnv) + 1, 0);
  stencils.column.clear();
  stencils.weight.clear();
  Row        row(nv);
  const auto emit = [&](int r) {
    for(size_t i = 0; i < row.columns.size(); ++i) {
      stencils.column.push_back(uint32_t(row.columns[i]));
      stencils.weight.push_back(float(row.weights[i]));
    }
    stencils.rowStart[size_t(r) + 1] = uint32_t(stencils.column.size());
    row.clear();
  };
  for(int v = 0; v < nv; ++v) {
    vertexRow(p, v, row);
    emit(vChild(v));
  }
  for(int f = 0; f < nf; ++f) {
    addFaceCenter(p, f, 1.0, row);
    emit(fChild(f));
  }
  for(int e = 0; e < ne; ++e) {
    edgeRow(p, e, row);
    emit(eChild(e));
  }

  Level c;
  c.nv = cnv;
  c.nf = corners;
  c.ne = corners + 2 * ne;
  // child edges: one a parent face corner (the face's centre to the edge's middle), then two a parent edge
  c.edgeVerts.assign(size_t(c.ne) * 2, 0);
  c.edgeSharp.assign(size_t(c.ne), 0);
  c.edgeNonManifold.assign(size_t(c.ne), 0);
  const auto faceChildEdge = [&](int f, int j) { return p.faceStart[size_t(f)] + j; };
  const auto edgeChildEdge = [corners](int e, int j) { return corners + 2 * e + j; };
  for(int f = 0; f < nf; ++f)
    for(int k = p.faceStart[size_t(f)], j = 0; k < p.faceStart[size_t(f) + 1]; ++k, ++j) {
      const size_t ce         = size_t(faceChildEdge(f, j));
      c.edgeVerts[2 * ce]     = fChild(f);
      c.edgeVerts[2 * ce + 1] = eChild(p.faceEdges[size_t(k)]);
    }
  for(int e = 0; e < ne; ++e)
    for(int j = 0; j < 2; ++j) {
      const size_t ce         = size_t(edgeChildEdge(e, j));
      c.edgeVerts[2 * ce]     = eChild(e);
      c.edgeVerts[2 * ce + 1] = vChild(p.edgeVerts[2 * size_t(e) + size_t(j)]);
      c.edgeSharp[ce]         = p.edgeSharp[size_t(e)];
      c.edgeNonManifold[ce]   = p.edgeNonManifold[size_t(e)];
    }

  // child faces: a quad a parent face corner, oriented as OpenSubdiv orients them
  c.faceStart.resize(size_t(c.nf) + 1);
  for(int i = 0; i <= c.nf; ++i)
    c.faceStart[size_t(i)] = i * kQuad;
  c.faceVerts.assign(size_t(c.nf) * kQuad, 0);
  c.faceEdges.assign(size_t(c.nf) * kQuad, 0);
  for(int f = 0; f < nf; ++f) {
    const int fs = p.faceStart[size_t(f)], size = p.faceStart[size_t(f) + 1] - fs;
    for(int j = 0; j < size; ++j) {
      const size_t cf     = size_t(fs + j);
      const int    jPrev  = j ? j - 1 : size - 1;
      const int    corner = p.faceVerts[size_t(fs + j)];
      const int    ePrev = p.faceEdges[size_t(fs + jPrev)], eNext = p.faceEdges[size_t(fs + j)];
      const int    p0 = p.edgeVerts[2 * size_t(ePrev)], p1 = p.edgeVerts[2 * size_t(ePrev) + 1];
      const int    n0 = p.edgeVerts[2 * size_t(eNext)], n1 = p.edgeVerts[2 * size_t(eNext) + 1];
      const int    cornerInPrev = p0 != p1 ? (p0 != corner ? 1 : 0) : 1;
      const int    cornerInNext = n0 != n1 ? (n0 != corner ? 1 : 0) : 0;
      // a quad's children are turned so child j starts at corner j; other faces' all start at their corner
      const int    rot = size == kQuad ? j : 0;
      const size_t o0 = cf * kQuad + size_t(rot & 3), o1 = cf * kQuad + size_t((rot + 1) & 3);
      const size_t o2 = cf * kQuad + size_t((rot + 2) & 3), o3 = cf * kQuad + size_t((rot + 3) & 3);
      c.faceVerts[o0] = vChild(corner);
      c.faceVerts[o1] = eChild(eNext);
      c.faceVerts[o2] = fChild(f);
      c.faceVerts[o3] = eChild(ePrev);
      c.faceEdges[o0] = edgeChildEdge(eNext, cornerInNext);
      c.faceEdges[o1] = faceChildEdge(f, j);
      c.faceEdges[o2] = faceChildEdge(f, jPrev);
      c.faceEdges[o3] = edgeChildEdge(ePrev, cornerInPrev);
    }
  }

  c.vertSharp.assign(size_t(cnv), 0);
  c.vertNonManifold.assign(size_t(cnv), 0);
  std::ranges::copy(p.vertSharp, c.vertSharp.begin());
  std::ranges::copy(p.vertNonManifold, c.vertNonManifold.begin());
  for(int e = 0; e < ne; ++e)
    c.vertNonManifold[size_t(eChild(e))] = p.edgeNonManifold[size_t(e)];

  relate(c);
  if(p.hasValues)
    refineValues(p, c);
  return c;
}
}  // namespace

Subdivided subdivide(const PolygonMesh& mesh, const UvSet* uvs, size_t groups, int levels, bool sharpCorners) {
  Level                l = baseLevel(mesh, uvs, sharpCorners);
  Subdivided           out{.subdivision = std::make_shared<scene::Subdivision>()};
  scene::Subdivision&  subdivision = *out.subdivision;
  std::vector<int32_t> parent(size_t(l.nf));  // each face's cage polygon
  for(int f = 0; f < l.nf; ++f)
    parent[size_t(f)] = f;
  subdivision.cageCount = uint32_t(l.nv);
  for(int k = 0; k < levels; ++k) {
    scene::Subdivision::Stencils stencils;
    Level                        child = refineLevel(l, stencils);
    subdivision.levels.push_back(std::move(stencils));
    // child face (parent face, corner j) is numbered by the parent's face corner
    std::vector<int32_t> next(size_t(child.nf));
    for(int f = 0; f < l.nf; ++f)
      for(int c = l.faceStart[size_t(f)]; c < l.faceStart[size_t(f) + 1]; ++c)
        next[size_t(c)] = parent[size_t(f)];
    parent = std::move(next);
    l      = std::move(child);
  }

  // the finest quads, and a drawn vertex for each finest vertex and UV value its quads use together
  std::unordered_map<uint64_t, uint32_t> drawnOf;
  out.groups.resize(groups);
  for(int f = 0; f < l.nf; ++f) {
    const int fs = l.faceStart[size_t(f)];
    if(l.faceStart[size_t(f) + 1] - fs != kQuad)
      continue;  // a level unrefined: not a quad
    glm::uvec4 quad, drawn;
    for(glm::length_t c = 0; c < kQuad; ++c) {
      const auto     vertex = uint32_t(l.faceVerts[size_t(fs + c)]);
      const uint32_t value  = l.hasValues ? uint32_t(l.faceValues[size_t(fs + c)]) : 0;
      const auto [at, added] = drawnOf.try_emplace(uint64_t(vertex) << 32 | value, uint32_t(subdivision.vertexOf.size()));
      if(added) {
        subdivision.vertexOf.push_back(vertex);
        if(l.hasValues)
          subdivision.texCoords.emplace_back(l.values[2 * size_t(value)], l.values[2 * size_t(value) + 1]);
      }
      quad[c]  = vertex;
      drawn[c] = at->second;
    }
    subdivision.quads.push_back(quad);
    out.quadFace.push_back(uint32_t(parent[size_t(f)]));
    const uint32_t group = mesh.materialOf[size_t(parent[size_t(f)])];
    if(group < groups)
      out.groups[group].insert(out.groups[group].end(), {drawn.x, drawn.y, drawn.z, drawn.x, drawn.z, drawn.w});
  }
  return out;
}

}  // namespace fv::daz
