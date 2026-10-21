// Partial uploads of CPU-morphed vertex buffers. three's WebGPU backend uploads only the listed
// update ranges of an attribute when it has any, and clears them once uploaded, so every upload of
// these buffers is expressed as a range, a whole-buffer one standing for a full upload: ranges
// added by several changes within one frame then all reach the GPU.

import type * as THREE from 'three/webgpu'

/** Marks three.js vertices [lo, hi] of `attr` for upload. */
export function uploadRange(attr: THREE.BufferAttribute, [lo, hi]: [number, number]) {
  const size = attr.array.length
  // a whole-buffer upload already pending covers this one
  if (!attr.updateRanges.some((r) => r.start === 0 && r.count >= size)) {
    const start = Math.max(0, lo) * attr.itemSize
    attr.addUpdateRange(start, Math.min(size, (hi + 1) * attr.itemSize) - start)
  }
  attr.needsUpdate = true
}

/** Marks all of `attr` for upload. */
export const uploadAll = (attr: THREE.BufferAttribute) => uploadRange(attr, [0, attr.count - 1])
