// The user's moves in the Library (libraryOverrides.ts), written by `pnpm library:audit` as rows
// that hold what the classifier sees of each file and the tab the user chose for it.

import { existsSync, mkdirSync, readFileSync, writeFileSync } from 'node:fs'
import { join } from 'node:path'
import type { AssetKind, FileInfo } from '../../src/lib/libraryKinds'

export const ROWS = join(process.cwd(), 'test', 'fixtures', 'library-overrides.rows.json')

export interface OverrideRow extends FileInfo {
  tab: AssetKind
  sub: string
  /** The classifier put it there on its own when the rows were written. */
  agreed: boolean
}

export function readOverrideRows(): OverrideRow[] {
  return existsSync(ROWS) ? (JSON.parse(readFileSync(ROWS, 'utf8')) as OverrideRow[]) : []
}

/** Rows kept from earlier runs stay, a row's `agreed` only ever goes from false to true. */
export function writeOverrideRows(rows: OverrideRow[]): string {
  const before = new Map(readOverrideRows().map((r) => [r.rel.toLowerCase(), r]))
  for (const row of rows) {
    const old = before.get(row.rel.toLowerCase())
    before.set(row.rel.toLowerCase(), { ...row, agreed: row.agreed || !!old?.agreed })
  }
  mkdirSync(join(ROWS, '..'), { recursive: true })
  writeFileSync(ROWS, `${JSON.stringify([...before.values()].sort((a, b) => a.rel.localeCompare(b.rel)), null, 1)}\n`)
  return ROWS
}
