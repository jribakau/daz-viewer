// The installed library, loaded the way the Rust shell builds the Library's list:
// package records filtered like package_view, and the metadata cache's .dsx assets and .duf types.
// The audit reads this instead of asking the app, which is not started.

import { readdirSync, readFileSync, existsSync } from 'node:fs'
import { join } from 'node:path'
import type { AssetMeta } from '../../src/lib/ipc'
import type { FileInfo } from '../../src/lib/libraryKinds'

const ROOT = join(process.cwd(), 'assets')
const PACKAGES = join(ROOT, '.installer', 'packages')
const META = join(ROOT, '.cache', 'library-meta.json')

export interface AuditFile extends FileInfo {
  pkgId: string
  pkgName: string
}

interface PackageRecord {
  id: string
  name: string
  files?: string[]
}

interface DsxEntry {
  assets?: Record<string, AssetMeta>
}

interface DufEntry {
  ty?: string
}

interface MetaCache {
  dsx?: Record<string, DsxEntry>
  duf?: Record<string, DufEntry>
}

/** Library-relative path from a cache key, which is an absolute path in either spelling of assets/daz. */
function relOf(cacheKey: string): string | null {
  const mark = '/assets/daz/'
  const at = cacheKey.toLowerCase().lastIndexOf(mark)
  return at < 0 ? null : cacheKey.slice(at + mark.length)
}

export function libraryPresent(): boolean {
  return existsSync(PACKAGES) && existsSync(META)
}

/**
 * One row per .duf a package lists, in the order assets_packages returns them (packages by name,
 * files as the record stores them). A file two packages installed is two rows, as the list shows
 * it today. Metadata is the first .dsx that names the file, in file-name order, matching describe.
 */
export function loadAuditFiles(): AuditFile[] {
  const meta = JSON.parse(readFileSync(META, 'utf8')) as MetaCache
  const byRel = new Map<string, AssetMeta>()
  for (const name of Object.keys(meta.dsx ?? {}).sort()) {
    for (const [rel, asset] of Object.entries(meta.dsx?.[name]?.assets ?? {})) {
      if (!byRel.has(rel)) byRel.set(rel, asset)
    }
  }
  // the dev build looks files up under src-tauri/../assets, so that spelling wins when both exist
  const dufType = new Map<string, string>()
  const dufEntries = Object.entries(meta.duf ?? {}).sort((a, b) => Number(a[0].includes('/../')) - Number(b[0].includes('/../')))
  for (const [key, entry] of dufEntries) {
    const rel = relOf(key)
    if (rel && entry.ty) dufType.set(rel, entry.ty)
  }

  const packages: PackageRecord[] = readdirSync(PACKAGES)
    .filter((name) => name.toLowerCase().endsWith('.json'))
    .map((name) => JSON.parse(readFileSync(join(PACKAGES, name), 'utf8')) as PackageRecord)
  packages.sort((a, b) => a.name.toLowerCase().localeCompare(b.name.toLowerCase()))

  const files: AuditFile[] = []
  for (const pkg of packages) {
    for (const rel of pkg.files ?? []) {
      const lower = rel.toLowerCase()
      if (!lower.endsWith('.duf') || lower.startsWith('data/') || lower.startsWith('runtime/')) continue
      const stem = rel.slice(0, -4)
      const key = lower
      files.push({
        rel,
        name: stem.split('/').pop() ?? stem,
        pkgId: pkg.id,
        pkgName: pkg.name,
        meta: byRel.get(key),
        dufType: byRel.has(key) ? undefined : dufType.get(key),
      })
    }
  }
  return files
}
