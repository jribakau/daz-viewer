// The real library, measured. Skipped by `pnpm test`; `pnpm library:audit` sets LIBRARY_AUDIT.
// The first run writes assets/.cache/library-audit-baseline.json from place(); later runs print
// what moved against it. The baseline is gitignored with the rest of assets/.

import { mkdirSync, readFileSync, writeFileSync, existsSync } from 'node:fs'
import { join } from 'node:path'
import { describe, expect, it } from 'vitest'
import { place, TABS, type AssetKind } from '../src/lib/libraryKinds'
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
    expect(libraryPresent(), 'assets/.installer and assets/.cache/library-meta.json').toBe(true)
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
  }, 180_000)
})
