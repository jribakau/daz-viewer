// The real library, measured. Skipped by `pnpm test`; `pnpm library:audit` sets LIBRARY_AUDIT.
// The first run writes assets/.cache/library-audit-baseline.json from place(); later runs print
// what moved against it. The baseline is gitignored with the rest of assets/.

import { mkdirSync, readFileSync, writeFileSync, existsSync } from 'node:fs'
import { join } from 'node:path'
import { describe, expect, it } from 'vitest'
import { classify, place, TABS, type AssetKind } from '../src/lib/libraryKinds'
import { buildLibrary, categoryCounts, type LibraryFile } from '../src/lib/libraryProducts'
import { parseOverrides } from '../src/lib/libraryOverrides'
import { writeOverrideRows, type OverrideRow } from './audit/overrideRows'
import { libraryPresent, loadAuditFiles, type AuditFile } from './audit/libraryData'

const BASELINE = join(process.cwd(), 'assets', '.cache', 'library-audit-baseline.json')

interface Row {
  kind: AssetKind
  sub: string
  utility: boolean
  /** `${pkgId}\\t${rel}` of the piece, when this file is a swatch of one. */
  parent: string | null
}

interface Baseline {
  version: 1
  files: number
  rows: Record<string, Row>
}

const keyOf = (f: AuditFile) => `${f.pkgId}\t${f.rel}`

function rowsOf(files: AuditFile[]): Record<string, Row> {
  const placed = place(files)
  const rows: Record<string, Row> = {}
  files.forEach((f, i) => {
    const parent = placed[i].parent
    rows[keyOf(f)] = {
      kind: placed[i].kind,
      sub: placed[i].sub,
      utility: placed[i].isUtility,
      parent: parent === undefined ? null : keyOf(files[parent]),
    }
  })
  return rows
}

function report(files: AuditFile[], rows: Record<string, Row>, baseline: Baseline | null) {
  const lines: string[] = []
  const say = (s: string) => lines.push(s)
  const cards = (kind?: AssetKind) =>
    files.filter((f) => {
      const row = rows[keyOf(f)]
      return !row.utility && !row.parent && (!kind || row.kind === kind)
    })
  say(`files ${files.length}`)
  say('category        products  items  cards')
  for (const tab of TABS) {
    const inKind = files.filter((f) => {
      const row = rows[keyOf(f)]
      return tab.id === 'utilities' ? row.utility : row.kind === tab.id && !row.utility
    })
    const products = new Set(inKind.map((f) => f.pkgId))
    const cardCount = inKind.filter((f) => !rows[keyOf(f)].parent).length
    say(`${tab.label.padEnd(16)} ${String(products.size).padStart(8)} ${String(inKind.length).padStart(6)} ${String(cardCount).padStart(6)}`)
  }
  const colors = files.filter((f) => rows[keyOf(f)].sub === 'Colors' && !rows[keyOf(f)].utility)
  const onPiece = colors.filter((f) => rows[keyOf(f)].parent)
  const loose = colors.filter((f) => !rows[keyOf(f)].parent)
  say(`colors ${colors.length}: on a piece ${onPiece.length}, on a product 0, loose ${loose.length}`)
  say(`loose samples: ${loose.slice(0, 8).map((f) => f.rel.split('/').pop()).join(', ')}`)
  const byRel = new Map<string, number>()
  for (const f of files) byRel.set(f.rel.toLowerCase(), (byRel.get(f.rel.toLowerCase()) ?? 0) + 1)
  const dupes = [...byRel.values()].filter((n) => n > 1).length
  say(`files installed by more than one package: ${dupes}`)
  const figure = (folder: string) => cards().filter((f) => f.rel.toLowerCase().includes(`people/${folder.toLowerCase()}/`)).length
  say(`cards under People/Genesis 9: ${figure('Genesis 9')}; People/Genesis 8 Female: ${figure('Genesis 8 Female')}`)
  say(`cards in all: ${cards().length}`)

  if (baseline) {
    const changes = new Map<string, AuditFile[]>()
    for (const f of files) {
      const before = baseline.rows[keyOf(f)]
      const after = rows[keyOf(f)]
      if (!before || before.kind === after.kind) continue
      const label = `${before.kind} → ${after.kind}`
      const list = changes.get(label) ?? []
      list.push(f)
      changes.set(label, list)
    }
    say(`category changes: ${[...changes.values()].reduce((n, l) => n + l.length, 0)}`)
    for (const [label, list] of [...changes.entries()].sort((a, b) => b[1].length - a[1].length)) {
      say(`  ${label} (${list.length}) ${list.slice(0, 4).map((f) => f.name).join('; ')}`)
    }
  }
  console.log(lines.join('\n'))
}

describe.skipIf(process.env.LIBRARY_AUDIT !== '1')('library audit', () => {
  it('measures the installed library and writes the baseline on the first run', () => {
    expect(libraryPresent(), 'assets/.cache/library-installed.json (pnpm library:index)').toBe(true)
    const files = loadAuditFiles()
    expect(files.length).toBeGreaterThan(1000)
    const started = performance.now()
    const rows = rowsOf(files)
    console.log(`place() ${files.length} files in ${Math.round(performance.now() - started)} ms`)
    const baseline = existsSync(BASELINE) ? (JSON.parse(readFileSync(BASELINE, 'utf8')) as Baseline) : null
    report(files, rows, baseline)
    if (!baseline) {
      mkdirSync(join(BASELINE, '..'), { recursive: true })
      const fresh: Baseline = { version: 1, files: files.length, rows }
      writeFileSync(BASELINE, JSON.stringify(fresh))
      console.log(`wrote ${BASELINE}`)
    }

    const libraryFiles: LibraryFile[] = files.map((f) => ({
      ...f,
      source: 'installed',
      thumb: null,
      pkg: { id: f.pkgId, name: f.pkgName, sku: null, source: '', installedAt: '', fileCount: 0, image: null, bytes: 0, items: [] },
    }))
    const builtAt = performance.now()
    const index = buildLibrary(libraryFiles)
    const ms = Math.round(performance.now() - builtAt)
    const counts = categoryCounts(index.products)
    const lines: string[] = [`buildLibrary ${files.length} files in ${ms} ms`, 'category        products']
    for (const tab of TABS) lines.push(`${tab.label.padEnd(16)} ${String(counts.get(tab.id) ?? 0).padStart(8)}`)
    let onPiece = 0
    let onProduct = 0
    for (const product of index.products) {
      onProduct += product.colors.reduce((n, c) => n + c.files.length, 0)
      for (const item of product.items) onPiece += item.variants.reduce((n, c) => n + c.files.length, 0)
    }
    const colorFiles = onPiece + onProduct
    const looseCards = index.products.filter((p) => !p.addOnOf).reduce((n, p) => n + p.colors.length, 0)
    lines.push(`colors ${colorFiles}: on a piece ${onPiece} (${colorFiles ? Math.round((100 * onPiece) / colorFiles) : 0}%), on a product ${onProduct}`)
    for (const product of index.products.filter((p) => p.colors.length).slice(0, 8)) {
      const pieces = product.items.filter((i) => i.role === 'piece' && !i.isUtility).slice(0, 4).map((i) => `${i.kind}:${i.name}`)
      lines.push(`  set ${product.colors.slice(0, 3).map((c) => c.name).join(', ')} | ${pieces.join('; ')}`)
    }
    lines.push(`products ${index.products.length}, add-ons ${index.products.filter((p) => p.addOnOf).length}, set-color rows ${looseCards}`)
    const merged = index.products.reduce((n, p) => n + p.items.filter((i) => i.files.length > 1).length, 0)
    lines.push(`items with more than one file: ${merged}`)
    // what decided each file's tab, and how each color found its piece
    const sources = new Map<string, number>()
    for (const f of files) {
      const s = classify(f).source
      sources.set(s, (sources.get(s) ?? 0) + 1)
    }
    lines.push(`decided by: ${[...sources].sort((a, b) => b[1] - a[1]).map(([s, n]) => `${s} ${n}`).join(', ')}`)
    const links = new Map<string, number>()
    for (const product of index.products) {
      for (const variant of [...product.colors, ...product.items.flatMap((i) => i.variants)]) links.set(variant.link, (links.get(variant.link) ?? 0) + variant.files.length)
    }
    lines.push(`colors linked by: ${[...links].sort((a, b) => b[1] - a[1]).map(([s, n]) => `${s} ${n}`).join(', ')}`)
    const skinSubs = new Map<string, number>()
    for (const item of index.products.flatMap((p) => p.items)) if (item.kind === 'skin') skinSubs.set(item.sub || '-', (skinSubs.get(item.sub || '-') ?? 0) + 1)
    lines.push(`skin chips: ${[...skinSubs].sort((a, b) => b[1] - a[1]).map(([s, n]) => `${s} ${n}`).join(', ')}`)
    const other = index.products.flatMap((p) => p.items.filter((i) => i.kind === 'other' && !i.isUtility).map((i) => ({ p, i })))
    lines.push(`items in Other: ${other.length}${other.length ? ` (${other.slice(0, 6).map((o) => o.i.name).join('; ')})` : ''}`)
    const setRows = index.products.filter((p) => !p.addOnOf && p.colors.length)
    lines.push(`products with whole-set colors: ${setRows.length}, colors on them ${setRows.reduce((n, p) => n + p.colors.length, 0)}`)
    const hairEarrings = index.products.flatMap((p) => p.items).filter((i) => i.kind === 'hair' && /earring/i.test(i.name))
    const creatures = index.products.flatMap((p) => p.items).filter((i) => i.kind === 'characters' && /dragon|vehicle|eyebrow|brow/i.test(i.name))
    lines.push(`earrings listed as hair: ${hairEarrings.length}; creatures or brows listed as characters: ${creatures.length}`)
    // the user's moves, as rows the classifier is measured against (test/libraryOverrideRows.test.ts)
    const overridesFile = join(process.cwd(), 'assets', '.installer', 'library-overrides.json')
    if (existsSync(overridesFile)) {
      const o = parseOverrides(JSON.parse(readFileSync(overridesFile, 'utf8')))
      const byRel = new Map(files.map((f) => [f.rel.toLowerCase(), f]))
      const rows: OverrideRow[] = []
      for (const [rel, fo] of Object.entries(o.files)) {
        const f = byRel.get(rel)
        if (!f || !fo.tab) continue
        const c = classify(f)
        rows.push({ rel: f.rel, name: f.name, meta: f.meta, dufType: f.dufType, duf: f.duf, dsf: f.dsf, tab: fo.tab, sub: fo.sub ?? '', agreed: c.kind === fo.tab && (fo.sub ?? '') === c.sub })
      }
      const attached = Object.values(o.files).filter((f) => f.attachTo !== undefined).length
      lines.push(`overrides: ${rows.length} moves (${rows.filter((r) => r.agreed).length} the library now agrees with), ${attached} attached colors, ${Object.keys(o.products).length} products`)
      if (rows.length) lines.push(`wrote ${writeOverrideRows(rows)}`)
    }
    console.log(lines.join('\n'))
    expect(ms).toBeLessThan(500)
    expect(hairEarrings).toHaveLength(0)
    expect(creatures).toHaveLength(0)
    // the rest name a whole set, or two pieces equally; they sit on the product rather than a piece
    expect(onPiece / colorFiles).toBeGreaterThan(0.88)
    expect(other.length).toBeLessThan(5)
  }, 180_000)
})
