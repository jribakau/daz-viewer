// The Display menu's exposure view: the renderer's tone mapper paints whole stops around middle grey
// in nine bands of inferno, each a stop wide and centred on its stop, and what the image clips or
// crushes in colours of their own (falseColorExposure in nvshaders/tonemap_functions.h.slang). The
// legend shows the same colours; keep the two in step.

export interface ExposureBand {
  /** sRGB, as the shader writes it */
  color: string
  label: string
  title: string
}

const stop = (k: number) => (k === 0 ? '0' : k > 0 ? `+${k}` : `${k}`)
const INFERNO = ['#160b39', '#420a68', '#6a176e', '#932667', '#bc3754', '#dd513a', '#f37819', '#fca50a', '#f6d746']

export const EXPOSURE_BANDS: readonly ExposureBand[] = INFERNO.map((color, i) => {
  const k = i - 4
  const edge = k === -4 ? ' and below' : k === 4 ? ' and above' : ''
  return {
    color,
    label: stop(k),
    title: k === 0 ? 'Middle grey (18%), within half a stop' : `${Math.abs(k)} stop${Math.abs(k) > 1 ? 's' : ''} ${k > 0 ? 'over' : 'under'} middle grey${edge}`,
  }
})

export const EXPOSURE_CLIPPED: ExposureBand = { color: '#00ff4d', label: 'Clip', title: 'The image clips here: a channel at its top' }
export const EXPOSURE_CRUSHED: ExposureBand = { color: '#1a73ff', label: 'Crush', title: 'The image crushes here: black in every channel' }
