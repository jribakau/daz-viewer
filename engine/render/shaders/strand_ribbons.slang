// Strand hair's ribbons drawn again over its cage as it stands (strand_settle.h's expandRibbon,
// scene::expandStrands' numbers): one thread a strand, its points' edges and normals, and its
// segments' middles, written into the scene's positions and normals, which its BLAS is built again over.

#include "strand_settle.h"

[[vk::push_constant]] ConstantBuffer<RibbonPush> g_push;

[shader("compute")]
[numthreads(64, 1, 1)]
void main(uint3 id: SV_DispatchThreadID)
{
  if(id.x >= g_push.strandCount)
    return;
  const GpuRibbonStrand strand = g_push.strands[g_push.firstStrand + id.x];
  expandRibbon(strand, g_push.sets[strand.set], g_push.cage, g_push.pointCage, g_push.halfWidth, g_push.shift, g_push.positions,
               g_push.normals);
}
