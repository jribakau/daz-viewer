// Which Genesis figure a library file was built for, and whether it suits the figure on screen.
// An empty fit list is figure-neutral and suits every figure. Pure, so the product index and the
// tests can run without the renderer.

import { figurePart } from './libraryTargets'

export type Gen = 'g9' | 'g81' | 'g8' | 'g3' | 'g2' | 'g1'

export interface Fit {
  gen: Gen
  gender?: 'female' | 'male'
}

const GEN_LABEL: Record<Gen, string> = { g9: 'G9', g81: 'G8.1', g8: 'G8', g3: 'G3', g2: 'G2', g1: 'G1' }
const GEN_NAME: Record<Gen, string> = {
  g9: 'Genesis 9',
  g81: 'Genesis 8.1',
  g8: 'Genesis 8',
  g3: 'Genesis 3',
  g2: 'Genesis 2',
  g1: 'Genesis',
}

export function fitLabel(fit: Fit): string {
  const gender = fit.gender === 'female' ? 'F' : fit.gender === 'male' ? 'M' : ''
  return `${GEN_LABEL[fit.gen]}${gender}`
}

/** "Genesis 9 Female", as the renderer publishes it. */
export function generationLabel(fit: Fit): string {
  const gender = fit.gender === 'female' ? ' Female' : fit.gender === 'male' ? ' Male' : ''
  return `${GEN_NAME[fit.gen]}${gender}`
}

function genderIn(text: string): Fit['gender'] {
  if (/\bfemale\b|\bfemales\b/.test(text)) return 'female'
  if (/\bmale\b|\bmales\b/.test(text)) return 'male'
  return undefined
}

/** The figure folder of a library path: `People/Genesis 8.1 Female/…`. Empty when the path names none. */
export function fitsFromFolder(rel: string): Fit[] {
  const parts = rel.replace(/\\/g, '/').split('/')
  if (parts[0]?.toLowerCase() !== 'people' || !parts[1]) return []
  const fit = figureIn(parts[1].toLowerCase())
  return fit ? [fit] : []
}

/**
 * A compatibility entry. `/Genesis 9/Base` and `/Genesis 8/Female` name a figure;
 * `/AnySurface` suits every figure; a piece's own base names neither.
 */
export function fitsFromCompat(compat: string): Fit | 'neutral' | null {
  const text = compat.replace(/\\/g, '/').toLowerCase()
  if (text.includes('anysurface')) return 'neutral'
  return figureIn(text)
}

/** `G9`, `G8F`, `G8.1F`, and "for Genesis 9, 8 and 8.1 Female". */
export function fitsFromName(name: string): Fit[] {
  // "8.1" becomes "8 1" so it can't be read as Genesis 8
  let text = ` ${name.toLowerCase().replace(/(\d)\.(\d)/g, '$1 $2').replace(/[_/]+/g, ' ')} `
  const listed: { gen: Gen; gender?: Fit['gender'] }[] = []
  const take = (re: RegExp, gen: Gen, gender?: Fit['gender']) => {
    if (!re.test(text)) return
    listed.push({ gen, gender })
    text = text.replace(re, ' ')
  }
  take(/\bg\s*8\s*1\s*f\b|\bg81f\b/, 'g81', 'female')
  take(/\bg\s*8\s*1\s*m\b|\bg81m\b/, 'g81', 'male')
  take(/genesis\s*8\s*1|\bg\s*8\s*1\b|\bg81\b/, 'g81')
  if (/\bgenesis\b|\bg8/.test(text) && /\b8\s*1\b/.test(text)) {
    listed.push({ gen: 'g81' })
    text = text.replace(/\b8\s*1\b/, ' ')
  }
  take(/\bg\s*9\s*f\b|\bg9f\b/, 'g9', 'female')
  take(/\bg\s*9\s*m\b|\bg9m\b/, 'g9', 'male')
  take(/genesis\s*9\b|\bg\s*9\b|\bg9\b/, 'g9')
  take(/\bg\s*8\s*f\b|\bg8f\b/, 'g8', 'female')
  take(/\bg\s*8\s*m\b|\bg8m\b/, 'g8', 'male')
  take(/genesis\s*8\b|\bg\s*8\b|\bg8\b/, 'g8')
  take(/\bg\s*3\s*f\b|\bg3f\b/, 'g3', 'female')
  take(/\bg\s*3\s*m\b|\bg3m\b/, 'g3', 'male')
  take(/genesis\s*3\b|\bg\s*3\b|\bg3\b/, 'g3')
  take(/\bg\s*2\s*f\b|\bg2f\b/, 'g2', 'female')
  take(/\bg\s*2\s*m\b|\bg2m\b/, 'g2', 'male')
  take(/genesis\s*2\b|\bg\s*2\b|\bg2\b/, 'g2')
  take(/\bgenesis\b|\bg\s*1\s*[fm]\b|\bg1[fm]\b/, 'g1')
  // "Genesis 9, 8 and 8.1" leaves a bare 8 once 8.1 and Genesis 9 are taken
  if (listed.length) {
    if (/\b9\b/.test(text)) listed.push({ gen: 'g9' })
    if (/\b8\b/.test(text)) listed.push({ gen: 'g8' })
    if (/\b3\b/.test(text)) listed.push({ gen: 'g3' })
    if (/\b2\b/.test(text)) listed.push({ gen: 'g2' })
  }
  if (!listed.length) return []
  const shared = genderIn(name.toLowerCase())
  return dedupe(listed.map((f) => ({ gen: f.gen, gender: f.gender ?? shared })))
}

interface FitSource {
  rel: string
  name: string
  meta?: { compatibilities?: string[] }
  /** The presentation of the asset it loads: `preferredBase` is "/Genesis 9/Base". */
  dsf?: { preferredBase?: string }
  /** What it refers to: the base figure's own files say which figure. */
  duf?: { refs?: string[] }
}

/**
 * The figure a file was built for: its name, else what its product says it fits or its asset was
 * made for, else the folder it is in, else the base figure it refers to.
 */
export function fileFits(file: FitSource): Fit[] {
  const named = fitsFromName(file.name)
  const folder = fitsFromFolder(file.rel)
  const fromCompat: Fit[] = []
  let neutral = false
  const compats = [...(file.meta?.compatibilities ?? []), ...(file.dsf?.preferredBase ? [file.dsf.preferredBase] : [])]
  for (const compat of compats) {
    const fit = fitsFromCompat(compat)
    if (fit === 'neutral') neutral = true
    else if (fit) fromCompat.push(fit)
  }
  let fits = named.length ? named : fromCompat.length ? fromCompat : folder.length ? folder : figureRefs(file.duf?.refs ?? [])
  // "Boots G8" in People/Genesis 8 Female/ is the female copy; the folder knows the gender
  if (named.length && folder.length === 1 && folder[0].gender) {
    fits = fits.map((fit) => (sameGen(fit.gen, folder[0].gen) && !fit.gender ? { ...fit, gender: folder[0].gender } : fit))
  }
  if (!fits.length && neutral) return []
  return dedupe(fits)
}

/** "data/DAZ 3D/Genesis 8/Female 8_1/…" is Genesis 8.1 Female. */
function figureRefs(refs: string[]): Fit[] {
  const fits: Fit[] = []
  for (const ref of refs) {
    if (figurePart(ref) !== 'figure') continue
    const fit = figureIn(ref.toLowerCase().split('/').slice(2, 4).join('/'))
    if (fit) fits.push(fit)
  }
  return dedupe(fits)
}

/** A name with the generation taken off, so the G8 and G9 copies of one piece share a key. */
export function stripFigureTokens(name: string): string {
  let text = name.replace(/[_./]+/g, ' ')
  text = text.replace(/\bfor\s+genesis\b[^/]*/gi, ' ')
  text = text.replace(/\bgenesis\s*(?:8\s*\.?\s*1|9|8|3|2|1)?\b/gi, ' ')
  text = text.replace(/\bg\s*8\s*\.?\s*1\s*[fm]?\b/gi, ' ')
  text = text.replace(/\bg\s*(?:9|8|3|2|1)\s*[fm]?\b/gi, ' ')
  text = text.replace(/\b(?:females|female|males|male)\b/gi, ' ')
  return text.replace(/\s+/g, ' ').trim().toLowerCase()
}

/** An item with no fits is figure-neutral. Genesis 8 and 8.1 wear each other's clothes. Gender matters only when both sides know it. */
export function suits(itemFits: Fit[], figure: Fit | null): boolean {
  if (!figure || !itemFits.length) return true
  return itemFits.some((fit) => sameGen(fit.gen, figure.gen) && (!fit.gender || !figure.gender || fit.gender === figure.gender))
}

/** The renderer's "Genesis 8.1 Female", or a library folder. */
export function fitFromGeneration(label: string): Fit | null {
  return figureIn(label.toLowerCase())
}

/** A figure prop's fit: the generation the renderer published, else the People folder it was opened from. */
export function figureFit(p: { generation?: string; source?: string } | null | undefined): Fit | null {
  if (!p) return null
  return (p.generation ? fitFromGeneration(p.generation) : null) ?? (p.source ? (fitsFromFolder(p.source)[0] ?? null) : null)
}

function figureIn(text: string): Fit | null {
  const gender = genderIn(text)
  let gen: Gen | null = null
  if (/genesis\s*8\s*[._]?\s*1|8\s*[._]\s*1/.test(text)) gen = 'g81'
  else if (/genesis\s*9\b|\bg\s*9\b/.test(text)) gen = 'g9'
  else if (/genesis\s*8\b|\bg\s*8\b/.test(text)) gen = 'g8'
  else if (/genesis\s*3\b/.test(text)) gen = 'g3'
  else if (/genesis\s*2\b/.test(text)) gen = 'g2'
  else if (/\bgenesis\b/.test(text)) gen = 'g1'
  if (!gen) return null
  // "G8F" / "8.1F" carries the gender even when the word "female" is absent
  const attached = !gender && gen === 'g81' && /8\s*[._]?\s*1\s*f\b/.test(text) ? 'female' : !gender && gen === 'g81' && /8\s*[._]?\s*1\s*m\b/.test(text) ? 'male' : !gender && /\bg\s*8\s*f\b/.test(text) ? 'female' : !gender && /\bg\s*8\s*m\b/.test(text) ? 'male' : gender
  return attached ? { gen, gender: attached } : { gen }
}

function sameGen(a: Gen, b: Gen): boolean {
  return a === b || ((a === 'g8' || a === 'g81') && (b === 'g8' || b === 'g81'))
}

function dedupe(fits: Fit[]): Fit[] {
  const seen = new Set<string>()
  const out: Fit[] = []
  for (const fit of fits) {
    const key = `${fit.gen}:${fit.gender ?? ''}`
    if (seen.has(key)) continue
    seen.add(key)
    out.push(fit)
  }
  return out
}
