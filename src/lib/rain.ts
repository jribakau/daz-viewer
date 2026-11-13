// Rain in the air (renderer protocol 73, src/rain.hpp): the Light tab's Rain section's track and stops.

/** The Rate slider's ends, mm/h: a drizzle's least to a cloudburst's. */
export const RAIN_LIGHTEST = 0.5
export const RAIN_HARDEST = 100

/** Named rates, mm/h, as the weather reports them. */
export const RAIN_STOPS: readonly { label: string; rate: number }[] = [
  { label: 'Drizzle', rate: 1 },
  { label: 'Light', rate: 2.5 },
  { label: 'Moderate', rate: 5 },
  { label: 'Heavy', rate: 10 },
  { label: 'Downpour', rate: 50 },
]

/** A rate as the slider shows it: two significant figures, to a tenth below 10. */
export function rainText(rate: number): string {
  return rate < 10 ? rate.toFixed(1) : String(Math.round(rate))
}
