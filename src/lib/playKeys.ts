// Play mode's keys (the renderer's fv::play::Key, native/vk_gltf_renderer/src/fv_play.hpp): each key a
// bit of the `k` its `play` input events carry, and what the HUD says to press.

export const PLAY_KEY = {
  forward: 1 << 0,
  back: 1 << 1,
  left: 1 << 2,
  right: 1 << 3,
  up: 1 << 4,
  down: 1 << 5,
  fast: 1 << 6,
  rollLeft: 1 << 7,
  rollRight: 1 << 8,
  use: 1 << 9,
  view: 1 << 10,
  torch: 1 << 11,
  shipHere: 1 << 12,
  eye: 1 << 13,
  carHere: 1 << 14,
} as const

/** KeyboardEvent.code to its bit: WASD or the arrows move, Space and Ctrl (or C) rise and sink, Shift runs and boosts */
export const PLAY_KEYS: Readonly<Record<string, number>> = {
  KeyW: PLAY_KEY.forward,
  ArrowUp: PLAY_KEY.forward,
  KeyS: PLAY_KEY.back,
  ArrowDown: PLAY_KEY.back,
  KeyA: PLAY_KEY.left,
  ArrowLeft: PLAY_KEY.left,
  KeyD: PLAY_KEY.right,
  ArrowRight: PLAY_KEY.right,
  Space: PLAY_KEY.up,
  ControlLeft: PLAY_KEY.down,
  ControlRight: PLAY_KEY.down,
  KeyC: PLAY_KEY.down,
  ShiftLeft: PLAY_KEY.fast,
  ShiftRight: PLAY_KEY.fast,
  KeyQ: PLAY_KEY.rollLeft,
  KeyE: PLAY_KEY.rollRight,
  KeyF: PLAY_KEY.use,
  KeyV: PLAY_KEY.view,
  KeyL: PLAY_KEY.torch,
  KeyB: PLAY_KEY.shipHere,
  KeyX: PLAY_KEY.eye,
  KeyN: PLAY_KEY.carHere,
}

/** The bits of the keys held */
export function playKeys(held: Iterable<string>): number {
  let k = 0
  for (const code of held) k |= PLAY_KEYS[code] ?? 0
  return k
}

/** What the renderer says of play mode: its `play` topic (fv_host_play.cpp) */
export interface PlayTopic {
  active: boolean
  mode?: 'walk' | 'enter' | 'fly' | 'drive' | 'exit' | 'figure'
  /** the DAZ figure walked from behind (mode `figure`): its name */
  figure?: string | null
  prompt?: string
  /** the ship's or the car's prop, while in it or getting in or out */
  ship?: string | null
  vehicle?: 'ship' | 'car' | null
  ships?: number
  cars?: number
  view?: 'chase' | 'cockpit'
  /** m/s */
  speed?: number
  /** a car's: drive or reverse */
  gear?: 'D' | 'R' | null
  handbrake?: boolean
  height?: number
  /** the share of `range` asked: -0.25 (backing) to 1 */
  throttle?: number
  /** what full throttle is where the ship is, m/s: it follows the room it has, up to the world's cap */
  range?: number
  boost?: boolean
  /** the torch is on (it shines while on foot) */
  torch?: boolean
  /** the view's exposure adapts as the walker's eye does (X) */
  eye?: boolean
}

/** The keys to press, for what one is doing */
export function playHints(t: PlayTopic): string[] {
  const eye = `X eye adapt ${t.eye === false ? 'on' : 'off'}`
  if (t.mode === 'fly')
    return ['Mouse steer', 'W S throttle', 'A D slide', 'Space Ctrl up, down', 'Q E roll', 'Shift boost', `V ${t.view === 'cockpit' ? 'chase camera' : 'cockpit'}`, eye, '[ ] time', 'Esc stop']
  if (t.mode === 'drive')
    return ['W drive', 'S brake, reverse', 'A D steer', 'Space handbrake', 'Shift power', 'Mouse look', `V ${t.view === 'cockpit' ? 'chase camera' : 'driver’s seat'}`, eye, '[ ] time', 'Esc stop']
  if (t.mode === 'figure') return ['WASD walk', 'Shift run', 'Mouse look around', 'Wheel nearer, further', eye, '[ ] time', 'Esc stop']
  if (t.mode === 'walk') {
    const near = t.ships && t.cars ? 'a ship or car' : t.cars ? 'a car' : 'a ship'
    return ['WASD walk', 'Shift run', 'Space jump', `L torch ${t.torch ? 'off' : 'on'}`, eye, 'B ship here', 'N car here', ...(t.ships || t.cars ? [`F get in, near ${near}`] : []), '[ ] time', 'Esc stop']
  }
  return []
}

/** A walked figure's pace for the HUD: metres a second to a tenth, standing still under a tenth */
export function paceText(metresPerSecond: number): string {
  const v = Math.abs(metresPerSecond)
  return v < 0.05 ? 'Standing' : `${v.toFixed(1)} m/s`
}

/** A car's speed for the HUD: kilometres an hour */
export function carSpeedText(metresPerSecond: number): string {
  return `${Math.round(Math.abs(metresPerSecond) * 3.6)} km/h`
}

/** Speed for the HUD: metres a second, kilometres a second once it is that fast */
export function speedText(metresPerSecond: number): string {
  const v = Math.abs(metresPerSecond)
  return v >= 1000 ? `${(v / 1000).toFixed(1)} km/s` : `${Math.round(v)} m/s`
}

/** Height for the HUD: metres, kilometres from 10 km */
export function heightText(metres: number): string {
  return metres >= 10000 ? `${(metres / 1000).toFixed(1)} km` : `${Math.round(metres)} m`
}
