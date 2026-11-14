// The light mix (Light tab › Light mix; the renderer's shaders/light_mix.h.slang): every light is in one
// group, and each group's light is switched, made brighter or dimmer by stops, and tinted as a whole.
// A picture is the sum of what each light gives it, so a still that kept its groups apart takes a
// change with nothing rendered again.

/** The groups, in the renderer's order (shaderio LIGHT_GROUP_*). */
export const MIX_GROUPS = ['sky', 'sun', 'glow', 'lamps', 'lamps2', 'lamps3'] as const
export type MixGroup = (typeof MIX_GROUPS)[number]

/** One group's level: whether its light is on, how many stops brighter, and the colour it is multiplied by ("#rrggbb"). */
export interface MixLevel {
  on: boolean
  stops: number
  tint: string
}

export type LightMix = Record<MixGroup, MixLevel>

export const NEUTRAL_LEVEL: MixLevel = { on: true, stops: 0, tint: '#ffffff' }

/** Every group as it is lit. */
export const neutralMix = (): LightMix => Object.fromEntries(MIX_GROUPS.map((g) => [g, { ...NEUTRAL_LEVEL }])) as LightMix

/** The slider's reach, stops either way: a sixteenth to sixteen times the light. */
export const MIX_STOPS = 4

export const MIX_LABELS: Record<MixGroup, string> = {
  sky: 'Sky',
  sun: 'Sun',
  glow: 'Glowing surfaces',
  lamps: 'Lamps',
  lamps2: 'Lamps 2',
  lamps3: 'Lamps 3',
}

export const MIX_HINTS: Record<MixGroup, string> = {
  sky: 'The environment: the sky or the HDRI, with the air and the clouds. What is seen of it behind the scene follows.',
  sun: "The sun's direct light, or the moon's at night. The sky it lights is the Sky's.",
  glow: 'Every surface that gives light: bulbs, screens, candles, signs.',
  lamps: 'The lights you added to the scene, unless a light is put in another group (Scene tab, the light, Mix group).',
  lamps2: 'The lights put in the second lamp group.',
  lamps3: 'The lights put in the third lamp group.',
}

/** A lamp's group (a light's `group`, 0 to 2) as the mix names it. */
export const LAMP_GROUPS: MixGroup[] = ['lamps', 'lamps2', 'lamps3']
export const lampGroupOptions = LAMP_GROUPS.map((g, i) => ({ value: String(i), label: MIX_LABELS[g] }))

export const levelNeutral = (l: MixLevel) => l.on && l.stops === 0 && l.tint.toLowerCase() === '#ffffff'

/** Whether the mix leaves every group as it is lit. */
export const mixNeutral = (mix: LightMix) => MIX_GROUPS.every((g) => levelNeutral(mix[g]))

/** The mix with one group's level changed. */
export const withLevel = (mix: LightMix, group: MixGroup, patch: Partial<MixLevel>): LightMix => ({ ...mix, [group]: { ...mix[group], ...patch } })

/** A mix from whatever a file or a topic holds: every group present, each value in range. */
export function completeMix(mix: Partial<Record<MixGroup, Partial<MixLevel>>> | null | undefined): LightMix {
  const out = neutralMix()
  for (const g of MIX_GROUPS) {
    const l = mix?.[g]
    if (!l) continue
    if (typeof l.on === 'boolean') out[g].on = l.on
    if (typeof l.stops === 'number' && Number.isFinite(l.stops)) out[g].stops = Math.min(Math.max(l.stops, -8), 8)
    if (typeof l.tint === 'string' && /^#[0-9a-f]{6}$/i.test(l.tint)) out[g].tint = l.tint
  }
  return out
}

/** The groups the panel lists: the fixed ones, and a lamp group once a light is in it or its level is not neutral. */
export function shownGroups(mix: LightMix, lampGroups: Iterable<number>): MixGroup[] {
  const used = new Set(lampGroups)
  return MIX_GROUPS.filter((g) => {
    const lamp = LAMP_GROUPS.indexOf(g)
    return lamp <= 0 || used.has(lamp) || !levelNeutral(mix[g])
  })
}

/** Stops as the slider shows them: "+1.5", "0", "-2". */
export function stopsText(stops: number): string {
  const tenths = Math.round(stops * 10) / 10
  return (tenths > 0 ? '+' : '') + String(tenths === 0 ? 0 : tenths)
}
