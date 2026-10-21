// The foot has to adopt the shoe. A heel's file poses the figure's feet (DAZ applies its scene
// animations to the figure it is put on); the bones go through the cross-generation alias.

import { matchBone } from './bones'

export interface FootChannel {
  bone: string
  axis: string
  value: number
}

const FOOTISH = /foot|toe|heel|metatarsal/i

/** Foot and toe rotations named by a wearable's scene animations. */
export function footChannels(animations: { url?: string; keys?: unknown[][] }[] | undefined): FootChannel[] {
  const out: FootChannel[] = []
  for (const a of animations ?? []) {
    const url = String(a.url ?? '')
    const key = a.keys?.[a.keys.length - 1]
    const value = Array.isArray(key) ? Number(key[1]) : NaN
    if (!Number.isFinite(value)) continue
    let bone = ''
    let prop = ''
    let m = url.match(/^name:\/\/@selection(?:\/([^:#]*))?(?:#[^:]*)?:\?(.*)$/)
    if (m && m[1]) {
      bone = decode(m[1])
      prop = m[2]
    } else {
      m = url.match(/^[^:]*:[^#]*#([^?]+)\?(.*)$/)
      if (!m) continue
      bone = decode(m[1])
      prop = m[2]
    }
    prop = prop.replace(/\/value$/, '')
    const pm = prop.match(/^rotation\/([xyz])$/)
    if (!pm || !FOOTISH.test(bone)) continue
    out.push({ bone, axis: pm[1], value })
  }
  return out
}

function decode(s: string): string {
  try {
    return decodeURIComponent(s)
  } catch {
    return s
  }
}

/** Those channels addressed to the figure's bones. Empty when every value is rest. */
export function retargetFootPose(channels: readonly FootChannel[], targets: readonly string[]): { bone: string; kind: 'rotation'; axis: string; value: number }[] {
  if (!channels.some((c) => Math.abs(c.value) > 0.5)) return []
  const out: { bone: string; kind: 'rotation'; axis: string; value: number }[] = []
  for (const c of channels) {
    const bone = matchBone(c.bone, targets)
    if (!bone) continue
    out.push({ bone, kind: 'rotation', axis: c.axis, value: c.value })
  }
  return out
}
