// The installed library as the app lists it: the saved index `assets_packages` writes
// (assets/.cache/library-installed.json), with each file's product metadata, body facts and the
// presentation of the asset it loads. `pnpm library:index` rebuilds it without starting the app.

import { readFileSync, existsSync } from 'node:fs'
import { join } from 'node:path'
import type { AssetPackage } from '../../src/lib/ipc'
import type { FileInfo } from '../../src/lib/libraryKinds'

const INDEX = join(process.cwd(), 'assets', '.cache', 'library-installed.json')

export interface AuditFile extends FileInfo {
  pkgId: string
  pkgName: string
}

export function libraryPresent(): boolean {
  return existsSync(INDEX)
}

/**
 * One row per .duf a package lists, in the order assets_packages returns them (packages by name,
 * files as the record stores them). A file two packages installed is two rows, as the list shows it.
 */
export function loadAuditFiles(): AuditFile[] {
  const index = JSON.parse(readFileSync(INDEX, 'utf8')) as { version: number; value: AssetPackage[] }
  if (index.version < 2) throw new Error(`${INDEX} is version ${index.version}; run pnpm library:index`)
  return index.value.flatMap((pkg) =>
    pkg.items.map((i) => ({ rel: i.rel, name: i.name, meta: i.meta, dufType: i.dufType, duf: i.duf, dsf: i.dsf, pkgId: pkg.id, pkgName: pkg.name })),
  )
}
