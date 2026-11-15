// Play mode's clock: the game's time runs at a scale of real time, which [ and ] step slower and
// faster. For now what it moves is the sky: the sun along its day's arc, and with it the moon and the
// stars (sunPath.ts), a step of the lighting at a time (play.svelte.ts).

/** The scales the keys step through: stopped, real time, ten times, a minute a second, ten minutes a second, an hour a second. */
export const TIME_SCALES = [0, 1, 10, 60, 600, 3600] as const

/**
 * The game's seconds the sky waits for before it moves: a twentieth of a degree of the sun's at most,
 * so a slow clock sends the lighting now and then, not every frame, and a fast one every frame.
 */
export const SKY_STEP_SECONDS = 10

/** The scale one step faster (`by` 1) or slower (-1) than `scale`, held at the ends; a scale between two steps goes to the next one that way. */
export function stepScale(scale: number, by: 1 | -1): number {
  if (by > 0) return TIME_SCALES.find((s) => s > scale) ?? TIME_SCALES[TIME_SCALES.length - 1]
  return [...TIME_SCALES].reverse().find((s) => s < scale) ?? TIME_SCALES[0]
}

/** The hour `gameSeconds` after `hour`, round the clock past midnight: 0 up to 24. */
export function hourAfter(hour: number, gameSeconds: number): number {
  const h = (hour + gameSeconds / 3600) % 24
  return h < 0 ? h + 24 : h
}

/** How the HUD says a scale. */
export function scaleText(scale: number): string {
  if (scale <= 0) return 'Stopped'
  if (scale === 1) return 'Real time'
  return `×${scale.toLocaleString('en-US')}`
}
