// The benchmark's regression gate: a run's numbers and images reduced to a snapshot, and a snapshot
// judged against an earlier one. A change passes when nothing it measures got worse than the noise
// allows and no image moved; it is reported better where it is.
//
//   pnpm bench --save bench/.baseline            # snapshot the working tree
//   pnpm bench --check bench/.baseline           # judge the working tree against it
//   pnpm bench --ref origin/master --check       # judge the working tree against master, in one run
//
// Three kinds of check, by what a number is:
//   time   milliseconds. Noisy, and the software GPU is slower than a real one, so a metric fails
//          only when it is worse by more than a relative margin and an absolute floor.
//   exact  bytes, memory, request counts. They don't depend on the machine: a small margin only.
//   image  two pictures of the same scene. The software rasterizer is deterministic, so a picture
//          that moved moved because the code changed what is drawn.

import { existsSync, mkdirSync, readFileSync, writeFileSync } from 'node:fs'
import { join } from 'node:path'

export const median = (xs) => {
  const s = xs.filter((x) => typeof x === 'number').sort((a, b) => a - b)
  return s.length ? s[Math.floor((s.length - 1) / 2)] : null
}
export const get = (o, path) => path.split('.').reduce((v, k) => v?.[k], o)

/** Per-scenario metrics of the page's runs: [path in a run, label]. */
export const METRICS = [
  ['figure.returnedMs', 'figure: loadModel returned'],
  ['figure.visibleMs', 'figure: first frame'],
  ['figure.texturedMs', 'figure: textures in'],
  ['figure.residentMB', 'figure: texture MB at first frame'],
  ['figure.atEnd.residentMB', 'figure: texture MB at the end'],
  ['wear.visibleMs', 'shirt: first frame'],
  ['wear.texturedMs', 'shirt: textures in'],
  ['zoom.texturedMs', 'close-up: textures in'],
  ['zoom.residentMB', 'close-up: texture MB'],
  ['idle.framesPerS', 'idle: frame loop runs per second'],
  ['idle.drawsPerS', 'idle: draws per second'],
  ['idle.wakeMs', 'idle: a change is drawn after (ms)'],
  ['served.MB', 'texture server: MB served'],
  ['served.requests', 'texture server: requests'],
]

/** The RTX flow's numbers: [path in the run's `rtx`, key]. */
const RTX_METRICS = [
  ['base.exportMs', 'export figure'],
  ['full.exportMs', 'export figure + shirt'],
  ['part.exportMs', 'export shirt alone'],
  ['full.MB', 'GLB MB figure + shirt'],
  ['part.MB', 'GLB MB shirt'],
  ['renderer.startMs', 'renderer start'],
  ['renderer.reloadFullMs', 'renderer reload'],
  ['renderer.addPartMs', 'renderer merge shirt'],
  ['renderer.removeMs', 'renderer hide shirt'],
  ['renderer.poseEditMs', 'live edit bone'],
  ['renderer.sparseVertexEditMs', 'live edit 2,000 vertices'],
  ['renderer.fullVertexEditMs', 'live edit every vertex'],
]

// ---------------------------------------------------------------- snapshots

/**
 * What a tree's runs came to: `metrics` (flat key -> median) and `images` (key -> base64 PNG).
 * `rtxImage` reads the PNG the renderer wrote.
 */
export function snapshotOf({ results, name, scenarios, rtxImage = () => null, adapter = null }) {
  const metrics = {}
  const images = {}
  for (const sc of scenarios) {
    const runs = results[sc]?.[name] ?? []
    for (const [path] of METRICS) metrics[`${sc}/${path}`] = median(runs.map((r) => get(r, path)))
    metrics[`${sc}/pageErrors`] = runs.reduce((n, r) => n + r.errors.length, 0)
    const slider = new Set(runs.flatMap((r) => Object.keys(r.sliders ?? {})))
    for (const k of slider) {
      // not frameGapMs.median: a drag spans a dozen frames at most on a software GPU, whose frames last seconds,
      // so the median is either a few ms or a whole frame depending on the run
      for (const path of ['inputMs.median', 'inputMs.p95', 'frameGapMs.p95', 'lateMs']) metrics[`${sc}/slider ${k}/${path}`] = median(runs.map((r) => get(r.sliders?.[k], path)))
    }
    const final = runs.find((r) => r.screenshot)
    if (final?.screenshot) images[`${sc}/final`] = final.screenshot
    if (final?.screenshotZoom) images[`${sc}/close-up`] = final.screenshotZoom
  }
  const rtx = results[scenarios[0]]?.[name]?.[0]?.rtx
  if (rtx) {
    for (const [path, key] of RTX_METRICS) if (get(rtx, path) != null) metrics[`rtx/${key}`] = get(rtx, path)
    for (const [file, key] of [[rtx.renderer?.fullImage, 'reloaded'], [rtx.renderer?.partImage, 'merged']]) {
      const png = rtxImage(file)
      if (png) images[`rtx/${key}`] = png
    }
  }
  return { adapter, scenarios, metrics, images }
}

export function saveSnapshot(dir, snap) {
  mkdirSync(join(dir, 'images'), { recursive: true })
  const { images, ...rest } = snap
  for (const [key, png] of Object.entries(images)) writeFileSync(join(dir, 'images', `${key.replace(/\//g, '__')}.png`), Buffer.from(png, 'base64'))
  writeFileSync(join(dir, 'summary.json'), JSON.stringify({ ...rest, images: Object.keys(images) }, null, 1))
}

export function loadSnapshot(dir) {
  const file = join(dir, 'summary.json')
  if (!existsSync(file)) throw new Error(`no snapshot in ${dir} (make one with --save)`)
  const { images: keys, ...rest } = JSON.parse(readFileSync(file, 'utf8'))
  const images = {}
  for (const key of keys) images[key] = readFileSync(join(dir, 'images', `${key.replace(/\//g, '__')}.png`)).toString('base64')
  return { ...rest, images }
}

// ---------------------------------------------------------------- rules

/** How a metric is judged. Margins are what repeated runs of one tree vary by (bench/README.md). */
export function ruleFor(key) {
  if (/pageErrors$/.test(key)) return { kind: 'zero' }
  if (/residentMB$|requests$|(^|[ .\/])MB($| )/.test(key)) return { kind: 'exact', rel: 0.02, floor: 0.2 }
  if (/idle\./.test(key)) return { kind: 'time', rel: 0.3, floor: 2 }
  if (/inputMs/.test(key)) return { kind: 'time', rel: 0.4, floor: 1 }
  if (/frameGapMs/.test(key)) return { kind: 'time', rel: 0.4, floor: 10 }
  if (/lateMs$/.test(key)) return { kind: 'time', rel: 0.4, floor: 30 }
  // the renderer's calls wait on frames of a software GPU: noisier than the page
  if (key.startsWith('rtx/')) return { kind: 'time', rel: 0.5, floor: 400 }
  return { kind: 'time', rel: 0.25, floor: 250 }
}

/** How far a picture may differ from its reference: the mean per channel (0-255) and pixels off by more than 16. */
export const IMAGE_LIMITS = { mean: 0.05, over: 20 }

// ---------------------------------------------------------------- judging

/**
 * Judges `cur` against `base`. `diff(a, b)` compares two base64 PNGs: { mean, over }. Returns
 * rows { key, base, cur, status, note } where status is ok, better, FAIL, new or gone, and the
 * list of failures. `scale` widens every time margin (a noisier machine).
 */
export async function judge(base, cur, diff, { scale = 1 } = {}) {
  const rows = []
  const keys = [...new Set([...Object.keys(base.metrics), ...Object.keys(cur.metrics)])].sort()
  for (const key of keys) {
    const b = base.metrics[key]
    const c = cur.metrics[key]
    if (b == null && c == null) continue
    if (b == null) {
      rows.push({ key, base: b, cur: c, status: 'new' })
      continue
    }
    if (c == null) {
      rows.push({ key, base: b, cur: c, status: 'gone', note: 'in the baseline, not measured now' })
      continue
    }
    const rule = ruleFor(key)
    let status = 'ok'
    let note = ''
    if (rule.kind === 'zero') {
      if (c > 0) [status, note] = ['FAIL', `${c} page errors`]
    } else {
      const rel = rule.rel * (rule.kind === 'time' ? scale : 1)
      const floor = rule.floor * (rule.kind === 'time' ? scale : 1)
      const worse = c - b
      if (worse > floor && c > b * (1 + rel)) [status, note] = ['FAIL', `${pct(c, b)} worse`]
      else if (-worse > floor && c < b * (1 - rel)) [status, note] = ['better', `${pct(b, c)} better`]
    }
    rows.push({ key, base: b, cur: c, status, note })
  }
  for (const key of Object.keys(cur.images)) {
    if (!base.images[key]) {
      rows.push({ key: `image ${key}`, status: 'new' })
      continue
    }
    const d = await diff(base.images[key], cur.images[key])
    const bad = d.mean > IMAGE_LIMITS.mean || d.over > IMAGE_LIMITS.over
    rows.push({ key: `image ${key}`, base: 'reference', cur: `mean ${d.mean}, ${d.over} px off`, status: bad ? 'FAIL' : 'ok', note: bad ? 'the picture changed' : '' })
  }
  // the merged and reloaded RTX images must agree with each other whatever the baseline says
  if (cur.images['rtx/reloaded'] && cur.images['rtx/merged']) {
    const d = await diff(cur.images['rtx/reloaded'], cur.images['rtx/merged'])
    const bad = d.mean > IMAGE_LIMITS.mean || d.over > IMAGE_LIMITS.over
    rows.push({ key: 'image rtx merged = reloaded', base: 'same picture', cur: `mean ${d.mean}, ${d.over} px off`, status: bad ? 'FAIL' : 'ok', note: bad ? 'putting an item on two ways gave two pictures' : '' })
  }
  return { rows, failures: rows.filter((r) => r.status === 'FAIL') }
}

const pct = (a, b) => `${Math.round(((a - b) / b) * 100)}%`

/** The verdict as text: every failure and improvement, and how many held. */
export function formatVerdict({ rows, failures }, baseName, curName) {
  const show = (r) => `  ${r.status.padEnd(6)} ${r.key.padEnd(58)} ${String(r.base ?? '–').padStart(12)} -> ${String(r.cur ?? '–').padEnd(26)} ${r.note ?? ''}`
  const lines = [`# Gate: ${curName} against ${baseName}`, '']
  for (const status of ['FAIL', 'better', 'gone', 'new']) {
    const group = rows.filter((r) => r.status === status)
    if (group.length) lines.push(...group.map(show), '')
  }
  const ok = rows.filter((r) => r.status === 'ok').length
  lines.push(failures.length ? `FAILED: ${failures.length} of ${rows.length} checks (${ok} held)` : `PASSED: ${ok} of ${rows.length} checks held, nothing worse`)
  return lines.join('\n')
}
