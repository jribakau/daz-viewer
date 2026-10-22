// Folder listings for a figure load: the figure's Morphs folder and each worn item's own. A
// folder of a Genesis figure holds thousands of files and the walk is on disk, and a session swaps
// characters on the same figure over and over. A listing is kept for a few minutes, so content
// installed by another program shows up soon, and dropped when the app installs or removes
// content (clearListings).

import { findFiles } from '../../ipc'

const KEEP_MS = 120_000

const kept = new Map<string, { at: number; files: Promise<string[]> }>()

/** The files under `root/rel` ending in one of `exts`, as the Rust walk lists them; reused for KEEP_MS. */
export function listFiles(root: string, rel: string, exts: string[]): Promise<string[]> {
  const key = `${root}|${rel}|${exts.join(',')}`.toLowerCase()
  const hit = kept.get(key)
  if (hit && performance.now() - hit.at < KEEP_MS) return hit.files
  const files = findFiles(root, rel, exts)
  kept.set(key, { at: performance.now(), files })
  // a failed walk (no such folder, a drive that is gone) is asked again next time
  files.catch(() => {
    if (kept.get(key)?.files === files) kept.delete(key)
  })
  return files
}

export function clearListings() {
  kept.clear()
}
