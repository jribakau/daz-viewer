// The sun's shadow filter. three's PCF filter takes 5 taps in a disk turned by a per-pixel noise;
// over a solid caster that only grains the penumbra, but hair is thousands of strands finer than
// the taps, so each pixel's 5 taps hit or miss at random and the hair's shadow comes out as
// speckle. The map is drawn once per scene change and the noise is fixed to the screen, so TRAA
// never averages it away. This one takes more taps in a fixed disk instead: with the map's linear
// comparison, each a 2×2 PCF of its own, they overlap into a smooth average.

import { Fn, float, reference, renderGroup, texture, vec2 } from 'three/tsl'

// three's TSL typings don't follow a filter's inputs (see layers.ts), so nodes pass untyped
// eslint-disable-next-line @typescript-eslint/no-explicit-any
type N = any

const TAPS = 32
// a Vogel disk: even coverage at any tap count, and no grid to show as banding
const DISK = Array.from({ length: TAPS }, (_, i) => {
  const r = Math.sqrt((i + 0.5) / TAPS)
  const a = i * 2.399963229728653
  return [Math.cos(a) * r, Math.sin(a) * r] as const
})

/** A smooth PCF over `shadow.radius` texels; set as a light's `shadow.filterNode`. */
export const smoothShadowFilter = Fn(({ depthTexture, shadowCoord, shadow, depthLayer }: N) => {
  const mapSize: N = (reference('mapSize', 'vec2', shadow) as N).setGroup(renderGroup)
  const radius: N = (reference('radius', 'float', shadow) as N).setGroup(renderGroup)
  const step = radius.div(mapSize.x)
  let lit: N = float(0)
  for (const [x, y] of DISK) {
    let depth: N = texture(depthTexture, shadowCoord.xy.add(vec2(x, y).mul(step)))
    if (depthTexture.isArrayTexture) depth = depth.depth(depthLayer)
    lit = lit.add(depth.compare(shadowCoord.z))
  }
  return lit.div(TAPS)
})
