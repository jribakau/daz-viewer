import { describe, expect, it } from 'vitest'
import { EXPOSURE_BANDS, EXPOSURE_CLIPPED, EXPOSURE_CRUSHED } from '../src/lib/native/exposureView'

// The legend lists the colours the tone mapper paints (falseColorExposure): nine stops around middle
// grey, and the clip and crush colours apart from them
describe('the exposure view legend', () => {
  it('has a band a stop wide for each stop from -4 to +4, middle grey at 0', () => {
    expect(EXPOSURE_BANDS.map((b) => b.label)).toEqual(['-4', '-3', '-2', '-1', '0', '+1', '+2', '+3', '+4'])
    expect(EXPOSURE_BANDS[4].color).toBe('#bc3754')
    expect(EXPOSURE_BANDS[4].title).toMatch(/Middle grey/)
    expect(EXPOSURE_BANDS[0].title).toMatch(/and below/)
  })

  it('keeps every colour distinct', () => {
    const colors = [...EXPOSURE_BANDS, EXPOSURE_CLIPPED, EXPOSURE_CRUSHED].map((b) => b.color)
    expect(new Set(colors).size).toBe(colors.length)
  })
})
