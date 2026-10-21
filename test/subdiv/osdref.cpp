// OpenSubdiv reference: reads a mesh as whitespace-separated text on stdin, refines it uniformly
// and prints every level's vertex positions, face vertices and face-corner UVs as JSON.
//
// Input: level boundaryMode(0 edge-only, 1 edge-and-corner) nv nuv nf
//        nv x (x y z), nuv x (u v), nf x (n v0..vn-1 uv0..uvn-1)
// Options as DAZ Studio subdivides: Catmark, sharp boundary edges, UVs linear at corners only.
//
// Build against OpenSubdiv's CPU library (configure OpenSubdiv with the GPU backends off):
//   g++ -O2 -std=c++17 -I<OpenSubdiv>/opensubdiv/.. osdref.cpp <build>/lib/libosdCPU.a -o osdref
#include <opensubdiv/far/topologyDescriptor.h>
#include <opensubdiv/far/primvarRefiner.h>
#include <cstdio>
#include <vector>
using namespace OpenSubdiv;
struct V3 { float p[3]; void Clear(void* = 0) { p[0] = p[1] = p[2] = 0; } void AddWithWeight(V3 const& s, float w) { for (int i = 0; i < 3; i++) p[i] += w * s.p[i]; } };
struct V2 { float p[2]; void Clear(void* = 0) { p[0] = p[1] = 0; } void AddWithWeight(V2 const& s, float w) { for (int i = 0; i < 2; i++) p[i] += w * s.p[i]; } };
int main() {
  int level, mode, nv, nuv, nf;
  if (scanf("%d %d %d %d %d", &level, &mode, &nv, &nuv, &nf) != 5) return 1;
  std::vector<V3> pos(nv); std::vector<V2> uv(nuv);
  for (auto& v : pos) scanf("%f %f %f", &v.p[0], &v.p[1], &v.p[2]);
  for (auto& v : uv) scanf("%f %f", &v.p[0], &v.p[1]);
  std::vector<int> counts(nf), verts, uvi;
  for (int f = 0; f < nf; f++) {
    scanf("%d", &counts[f]);
    for (int i = 0; i < counts[f]; i++) { int v; scanf("%d", &v); verts.push_back(v); }
    for (int i = 0; i < counts[f]; i++) { int v; scanf("%d", &v); uvi.push_back(v); }
  }
  typedef Far::TopologyDescriptor Descriptor;
  Sdc::Options options;
  options.SetVtxBoundaryInterpolation(mode ? Sdc::Options::VTX_BOUNDARY_EDGE_AND_CORNER : Sdc::Options::VTX_BOUNDARY_EDGE_ONLY);
  options.SetFVarLinearInterpolation(Sdc::Options::FVAR_LINEAR_CORNERS_ONLY);
  Descriptor desc;
  desc.numVertices = nv; desc.numFaces = nf; desc.numVertsPerFace = counts.data(); desc.vertIndicesPerFace = verts.data();
  Descriptor::FVarChannel ch; ch.numValues = nuv; ch.valueIndices = uvi.data();
  desc.numFVarChannels = 1; desc.fvarChannels = &ch;
  Far::TopologyRefiner* r = Far::TopologyRefinerFactory<Descriptor>::Create(desc, Far::TopologyRefinerFactory<Descriptor>::Options(Sdc::SCHEME_CATMARK, options));
  Far::TopologyRefiner::UniformOptions ro(level); ro.fullTopologyInLastLevel = true;
  r->RefineUniform(ro);
  std::vector<V3> P(r->GetNumVerticesTotal()); std::vector<V2> U(r->GetNumFVarValuesTotal(0));
  std::copy(pos.begin(), pos.end(), P.begin()); std::copy(uv.begin(), uv.end(), U.begin());
  Far::PrimvarRefiner pr(*r);
  V3* src = P.data(); V2* usrc = U.data();
  printf("[");
  for (int l = 0; l <= level; l++) {
    if (l > 0) {
      V3* dst = src + r->GetLevel(l - 1).GetNumVertices(); pr.Interpolate(l, src, dst); src = dst;
      V2* udst = usrc + r->GetLevel(l - 1).GetNumFVarValues(0); pr.InterpolateFaceVarying(l, usrc, udst, 0); usrc = udst;
    }
    Far::TopologyLevel const& L = r->GetLevel(l);
    printf("%s{\"positions\":[", l ? "," : "");
    for (int v = 0; v < L.GetNumVertices(); v++) printf("%s%.7g,%.7g,%.7g", v ? "," : "", src[v].p[0], src[v].p[1], src[v].p[2]);
    printf("],\"faces\":[");
    for (int f = 0; f < L.GetNumFaces(); f++) {
      Far::ConstIndexArray fv = L.GetFaceVertices(f), fu = L.GetFaceFVarValues(f, 0);
      printf("%s[", f ? "," : "");
      for (int i = 0; i < fv.size(); i++) printf("%s%d", i ? "," : "", fv[i]);
      printf("]");
    }
    printf("],\"uvs\":[");
    for (int f = 0; f < L.GetNumFaces(); f++) {
      Far::ConstIndexArray fu = L.GetFaceFVarValues(f, 0);
      printf("%s[", f ? "," : "");
      for (int i = 0; i < fu.size(); i++) printf("%s%.7g,%.7g", i ? "," : "", usrc[fu[i]].p[0], usrc[fu[i]].p[1]);
      printf("]");
    }
    printf("]}");
  }
  printf("]\n");
  return 0;
}
