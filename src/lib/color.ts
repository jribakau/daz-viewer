// Colours as the panels edit them: '#rrggbb' text, sRGB. The picker works in HSV (hue, saturation,
// brightness), which is what its square and hue strip show. Pure, so the tests can run it.

export type Rgb = [number, number, number]

/** Hue 0..360, saturation and brightness 0..1. */
export interface Hsv {
  h: number
  s: number
  v: number
}

export interface Swatch {
  color: string
  name: string
}

const clamp = (v: number, lo: number, hi: number) => Math.min(hi, Math.max(lo, v))

/** `#abc`, `abc`, `#aabbcc`, `aabbcc` or `rgb(r, g, b)` as lowercase `#rrggbb`; null when it is none of them. */
export function parseColor(text: string): string | null {
  const t = text.trim().toLowerCase()
  const short = /^#?([0-9a-f])([0-9a-f])([0-9a-f])$/.exec(t)
  if (short) return `#${short[1]}${short[1]}${short[2]}${short[2]}${short[3]}${short[3]}`
  const long = /^#?([0-9a-f]{6})$/.exec(t)
  if (long) return `#${long[1]}`
  const rgb = /^rgb\(\s*(\d{1,3})\s*[,\s]\s*(\d{1,3})\s*[,\s]\s*(\d{1,3})\s*\)$/.exec(t)
  if (rgb) {
    const parts = rgb.slice(1).map(Number)
    return parts.every((n) => n <= 255) ? rgbToHex(parts as Rgb) : null
  }
  return null
}

/** 0..255 per channel. */
export function hexToRgb(hex: string): Rgb {
  const n = parseInt(hex.replace('#', ''), 16) || 0
  return [(n >> 16) & 255, (n >> 8) & 255, n & 255]
}

export function rgbToHex(rgb: Rgb): string {
  return `#${rgb.map((c) => Math.round(clamp(c, 0, 255)).toString(16).padStart(2, '0')).join('')}`
}

export function rgbToHsv([r, g, b]: Rgb): Hsv {
  const [R, G, B] = [r / 255, g / 255, b / 255]
  const max = Math.max(R, G, B)
  const d = max - Math.min(R, G, B)
  let h = 0
  if (d > 0) {
    if (max === R) h = ((G - B) / d) % 6
    else if (max === G) h = (B - R) / d + 2
    else h = (R - G) / d + 4
    h = (h * 60 + 360) % 360
  }
  return { h, s: max > 0 ? d / max : 0, v: max }
}

export function hsvToRgb({ h, s, v }: Hsv): Rgb {
  const f = (n: number) => {
    const k = (n + h / 60) % 6
    return (v - v * s * Math.max(0, Math.min(k, 4 - k, 1))) * 255
  }
  return [f(5), f(3), f(1)]
}

/**
 * The HSV of a colour. A grey has no hue and black no saturation: those come from `prev`, so the
 * picker's hue strip and square stay where they were when the colour passes through grey or black.
 */
export function hexToHsv(hex: string, prev?: Hsv): Hsv {
  const hsv = rgbToHsv(hexToRgb(hex))
  if (!prev) return hsv
  if (hsv.v === 0) return { h: prev.h, s: prev.s, v: 0 }
  if (hsv.s === 0) return { h: prev.h, s: 0, v: hsv.v }
  return hsv
}

export function hsvToHex(hsv: Hsv): string {
  return rgbToHex(hsvToRgb(hsv))
}

/** The colour of a black body at `k` kelvin, 1000 to 40000 K (Tanner Helland's fit). */
export function kelvinToHex(k: number): string {
  const t = clamp(k, 1000, 40000) / 100
  const r = t <= 66 ? 255 : 329.698727446 * (t - 60) ** -0.1332047592
  const g = t <= 66 ? 99.4708025861 * Math.log(t) - 161.1195681661 : 288.1221695283 * (t - 60) ** -0.0755148492
  const b = t >= 66 ? 255 : t <= 19 ? 0 : 138.5177312231 * Math.log(t - 10) - 305.0447927307
  return rgbToHex([r, g, b])
}

/** The colours used last, newest first: `hex` goes to the front, once, whatever its case. */
export function pushRecentColor(list: string[], hex: string, max = 12): string[] {
  const c = hex.toLowerCase()
  return [c, ...list.filter((e) => e.toLowerCase() !== c)].slice(0, max)
}

/** Iris colours: the colour the iris averages to once recoloured. */
export const EYE_SWATCHES: Swatch[] = [
  { color: '#3b2416', name: 'Dark brown' },
  { color: '#6b4226', name: 'Brown' },
  { color: '#a8701f', name: 'Amber' },
  { color: '#8a7a3d', name: 'Hazel' },
  { color: '#4f7a3a', name: 'Green' },
  { color: '#6f8270', name: 'Grey-green' },
  { color: '#3f6fa8', name: 'Blue' },
  { color: '#7fa6c9', name: 'Light blue' },
  { color: '#8a9096', name: 'Grey' },
  { color: '#6e5a9e', name: 'Violet' },
]

/** Hair colours: natural shades first, then a few dyes. A tint moves the hair's average colour here, keeping its strands. */
/** Skin tones, palest to deepest: what a skin tone's swatches offer. */
export const SKIN_SWATCHES: Swatch[] = [
  { color: '#f3d9c9', name: 'Porcelain' },
  { color: '#e8c1a5', name: 'Fair' },
  { color: '#dbaa88', name: 'Light' },
  { color: '#cfa178', name: 'Light olive' },
  { color: '#c08a62', name: 'Medium' },
  { color: '#a9784f', name: 'Olive' },
  { color: '#9a6440', name: 'Tan' },
  { color: '#7c4c30', name: 'Brown' },
  { color: '#5e3a24', name: 'Dark brown' },
  { color: '#432a1b', name: 'Deep' },
]

/** Makeup colours: lipsticks, then shadows and blush. */
export const MAKEUP_SWATCHES: Swatch[] = [
  { color: '#b9796a', name: 'Nude' },
  { color: '#c0596b', name: 'Rose' },
  { color: '#e0708f', name: 'Pink' },
  { color: '#e2624f', name: 'Coral' },
  { color: '#b3141f', name: 'Red' },
  { color: '#7a1f3d', name: 'Berry' },
  { color: '#5a2a48', name: 'Plum' },
  { color: '#6b3b2a', name: 'Brown' },
  { color: '#3a3438', name: 'Smoky' },
  { color: '#b88a3c', name: 'Gold' },
  { color: '#3d5a8c', name: 'Blue' },
  { color: '#e59a80', name: 'Peach blush' },
]

export const HAIR_SWATCHES: Swatch[] = [
  { color: '#1c1714', name: 'Black' },
  { color: '#3b2a20', name: 'Dark brown' },
  { color: '#6a4a33', name: 'Brown' },
  { color: '#8a4a2a', name: 'Auburn' },
  { color: '#b0562b', name: 'Copper' },
  { color: '#b58a5c', name: 'Dark blonde' },
  { color: '#d9b77e', name: 'Golden blonde' },
  { color: '#e8dcc4', name: 'Platinum' },
  { color: '#9a9590', name: 'Grey' },
  { color: '#d9a0b8', name: 'Pastel pink' },
  { color: '#4f6fb0', name: 'Blue' },
  { color: '#6a3a7a', name: 'Plum' },
]

/** The white of the eye: a multiply, so white leaves it as the texture has it. */
export const SCLERA_SWATCHES: Swatch[] = [
  { color: '#ffffff', name: 'White (as painted)' },
  { color: '#f6f0e1', name: 'Ivory' },
  { color: '#f3e7d8', name: 'Warm white' },
  { color: '#f2d6d0', name: 'Slightly red' },
  { color: '#f1e8c4', name: 'Slightly yellow' },
]

const LIGHTS: [number, string][] = [
  [1900, 'Candle'],
  [2700, 'Warm bulb'],
  [3200, 'Halogen'],
  [4000, 'Cool white'],
  [5000, 'Noon sun'],
  [5600, 'Photo daylight'],
  [6500, 'Daylight'],
  [8000, 'Overcast'],
  [10000, 'Blue sky'],
]

/** Colour temperatures for lights and glowing surfaces. */
export const LIGHT_SWATCHES: Swatch[] = LIGHTS.map(([k, name]) => ({ color: kelvinToHex(k), name: `${name} ${k} K` }))

// ---- harmony: colours that go together, turned on a painter's wheel

/**
 * The painter's wheel (red, yellow and blue primaries) against the screen's hue (HSV's, with red,
 * green and blue): where red, orange, yellow, green, blue and violet sit on each, [painter's, screen's]
 * degrees. Harmonies turn on the painter's wheel, so red's opposite is green, blue's orange and
 * yellow's violet, as an artist's colour wheel has them; on the screen's wheel blue's would be yellow.
 */
const RYB_STOPS: [number, number][] = [
  [0, 0],
  [60, 30],
  [120, 60],
  [180, 120],
  [240, 225],
  [300, 280],
  [360, 360],
]

function remap(h: number, from: 0 | 1): number {
  const x = ((h % 360) + 360) % 360
  const to = 1 - from
  for (let i = 1; i < RYB_STOPS.length; i++) {
    const a = RYB_STOPS[i - 1]
    const b = RYB_STOPS[i]
    if (x <= b[from]) return a[to] + ((x - a[from]) / (b[from] - a[from])) * (b[to] - a[to])
  }
  return x
}

/** A screen hue (HSV degrees) as the painter's wheel's. */
export const rgbHueToRyb = (h: number) => remap(h, 1)
/** A painter's wheel hue as the screen's (HSV degrees). */
export const rybHueToRgb = (h: number) => remap(h, 0)

/** The painter's wheel as a CSS conic gradient, red at the top and round clockwise. */
export const RYB_WHEEL_CSS = `conic-gradient(${Array.from({ length: 13 }, (_, i) => `${hsvToHex({ h: rybHueToRgb(i * 30), s: 0.85, v: 0.95 })} ${i * 30}deg`).join(', ')})`

export type HarmonyScheme = 'complementary' | 'split' | 'triadic' | 'analogous' | 'square' | 'mono'

export interface HarmonySchemeInfo {
  id: HarmonyScheme
  name: string
  title: string
  /** Where the partners stand from the colour, painter's degrees. */
  turns: number[]
}

export const HARMONY_SCHEMES: HarmonySchemeInfo[] = [
  { id: 'complementary', name: 'Complementary', title: 'The colour opposite on the wheel: the strongest contrast, as teal against orange', turns: [180] },
  { id: 'split', name: 'Split complementary', title: 'The two either side of the opposite: contrast, softer than the opposite itself', turns: [150, 210] },
  { id: 'triadic', name: 'Triadic', title: 'Three evenly round the wheel: lively and balanced, best with one leading', turns: [120, 240] },
  { id: 'analogous', name: 'Analogous', title: 'The neighbours on the wheel: calm, all of a piece', turns: [-30, 30] },
  { id: 'square', name: 'Square', title: 'Four evenly round the wheel: rich, best with one leading and the others small', turns: [90, 180, 270] },
  { id: 'mono', name: 'Monochrome', title: 'Lighter and darker of the one colour', turns: [] },
]

export const isHarmonyScheme = (v: unknown): v is HarmonyScheme => HARMONY_SCHEMES.some((s) => s.id === v)

/** Below this saturation a colour has too little hue to turn: a grey's harmonies are only its own lighter and darker. */
export const HUELESS = 0.06

export interface HarmonyRow {
  /** Painter's degrees from the colour (0 its own). */
  turn: number
  /** Painter's hue of the row, for the wheel. */
  ryb: number
  /** Light, as the colour is, dark; the monochrome row has five, lightest to darkest. */
  tones: Swatch[]
}

const turnName = (turn: number) => (turn === 180 ? 'Opposite' : turn === 0 ? 'Its own' : `${turn > 0 ? '+' : '−'}${Math.abs(turn)}°`)

/**
 * The colours of `scheme` for `anchor`: a row per partner hue (the monochrome scheme's one row the
 * anchor's own), each as a light tint for a light or a pale wall, the anchor's own saturation and
 * brightness, and a dark shade for a backdrop. Null for a grey's partners: it has no hue to turn.
 */
export function harmonyRows(anchor: string, scheme: HarmonyScheme): HarmonyRow[] | null {
  const { h, s, v } = rgbToHsv(hexToRgb(anchor))
  const info = HARMONY_SCHEMES.find((x) => x.id === scheme) ?? HARMONY_SCHEMES[0]
  const ryb = rgbHueToRyb(h)
  const at = (turn: number, hsv: Hsv, label: string): Swatch => {
    const color = hsvToHex(hsv)
    return { color, name: `${turnName(turn)}, ${label}` }
  }
  // pale, with enough of the hue left to read; a grey stays grey
  const tint = (hue: number) => ({ h: hue, s: s < HUELESS ? s : Math.max(0.06, s * 0.35), v: Math.min(1, 0.55 + v * 0.45) })
  const shade = (hue: number) => ({ h: hue, s: Math.min(1, s * 1.05), v: v * 0.42 })
  if (info.id === 'mono')
    return [
      {
        turn: 0,
        ryb,
        tones: [
          at(0, { h, s: s * 0.18, v: Math.min(1, 0.75 + v * 0.25) }, 'lightest'),
          at(0, tint(h), 'light'),
          at(0, { h, s, v }, 'as it is'),
          at(0, shade(h), 'dark'),
          at(0, { h, s: Math.min(1, s * 1.1), v: v * 0.2 }, 'darkest'),
        ],
      },
    ]
  if (s < HUELESS) return null
  return info.turns.map((turn) => {
    const r = (((ryb + turn) % 360) + 360) % 360
    const hue = rybHueToRgb(r)
    return { turn, ryb: r, tones: [at(turn, tint(hue), 'light'), at(turn, { h: hue, s, v }, 'as it is'), at(turn, shade(hue), 'dark')] }
  })
}
