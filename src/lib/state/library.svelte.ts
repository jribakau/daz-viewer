// Everything the Library window lists, as one flat list: packages installed into the assets folder,
// the DAZ library folder, and the downloaded samples. It lives outside the component so reopening
// the window doesn't rescan a large DAZ library, and the search and filters stay as they were left.

import { app } from './app.svelte'
import { assetPackages, missingAssetDeps, scanLibrary, extOf, FolderSource, type AssetMeta, type AssetPackage } from '../ipc'
import { getAssetsDir, contentDirs } from '../actions'
import { mergeSorted } from '../libraryText'
import { place, type AssetKind } from '../libraryKinds'

export type EntrySource = 'installed' | 'daz' | 'sample'

/** Which part of the library the window shows: everything, all installed packages, one package, a folder. */
export type LibraryScope = 'all' | 'installed' | `pkg:${string}` | 'daz' | 'samples'

export interface Entry {
  /** Unique across sources. */
  key: string
  /** Where the file was found. */
  source: EntrySource
  /** Content-relative path for installed and DAZ library items; an absolute path for samples. */
  path: string
  name: string
  /** Thumbnail URL. */
  thumb: string | null
  /** The installed package it belongs to. */
  pkg: AssetPackage | null
  /** e.g. "Genesis 8 Female"; empty outside People/. */
  figure: string
  /** Folder category, e.g. "Clothing". Kept for the card subtitle and the search. */
  category: string
  /** Product folder under the category, e.g. "Voss Hair". */
  group: string
  /** Card subtitle: the group plus the innermost folder, which tells "Iray" and "3Delight" copies apart. */
  label: string
  /** Lowercased text the search matches. */
  haystack: string
  /** The type tab it belongs on. */
  kind: AssetKind
  /** Chip within that tab. */
  sub: string
  /** A script, shader, reset pose or readme, hidden until asked for. */
  isUtility: boolean
  /** Color and material presets of this piece. */
  variants: Entry[]
  /** The piece this preset recolors, when it is a swatch rather than its own card. */
  parent?: Entry
  meta?: AssetMeta
  dufType?: string
}

/** The assets folder's path inside `root` as a lowercase prefix ("daz/"), or null when it isn't inside. */
function assetsUnder(root: string, assets: string): string | null {
  const norm = (p: string) => p.replace(/\\/g, '/').replace(/\/$/, '').toLowerCase()
  const r = norm(root)
  const a = norm(assets)
  if (a === r) return ''
  return a.startsWith(`${r}/`) ? `${a.slice(r.length + 1)}/` : null
}

const collator = new Intl.Collator(undefined, { sensitivity: 'base', numeric: true })
const compareEntries = (a: Entry, b: Entry) => collator.compare(a.category, b.category) || collator.compare(a.label, b.label) || collator.compare(a.name, b.name)
const message = (e: unknown) => (e as Error)?.message ?? String(e)

/** Sorts DAZ content into figure, category and product folder from its library path. */
function describe(rel: string): Pick<Entry, 'figure' | 'category' | 'group' | 'label'> {
  const parts = rel.split('/')
  const inPeople = parts[0].toLowerCase() === 'people' && parts.length >= 4
  const dirs = parts.slice(0, -1)
  const [figure, category, groupAt] = inPeople ? [parts[1], parts[2], 3] : ['', parts[0], 1]
  const group = dirs[groupAt] ?? ''
  const inner = dirs.length > groupAt + 1 ? dirs.at(-1)! : ''
  const label = [group, inner].filter(Boolean).join(' · ') || category
  return { figure, category, group, label }
}

function contentEntry(source: EntrySource, rel: string, name: string, thumb: string | null, pkg: AssetPackage | null, meta?: AssetMeta, dufType?: string): Entry {
  const d = describe(rel)
  // what the search matches: the name, where it sits in the library (product, figure, category,
  // path), the package it came from, and the product metadata's own names
  const haystack = [name, d.group, d.figure, d.category, rel, pkg?.name, meta?.product, meta?.artist, meta?.contentType].filter(Boolean).join('\n').toLowerCase()
  return {
    key: `${source}:${pkg?.id ?? ''}:${rel}`,
    source,
    path: rel,
    name,
    thumb,
    pkg,
    ...d,
    haystack,
    kind: 'other',
    sub: '',
    isUtility: false,
    variants: [],
    meta,
    dufType,
  }
}

/** A sample model or HDRI; `name` is its path under samples/, e.g. "khronos/DamagedHelmet.glb". */
function sampleEntry(name: string, path: string, category: string): Entry {
  const parts = name.split('/')
  const file = parts.pop()!
  const group = parts[0] ?? ''
  const base = file.replace(/\.[^.]+$/, '')
  return {
    key: `sample:${path}`,
    source: 'sample',
    path,
    name: base,
    thumb: null,
    pkg: null,
    figure: '',
    category,
    group,
    label: [group, extOf(file).toUpperCase()].filter(Boolean).join(' · '),
    haystack: `${base}\n${group}\n${category}`.toLowerCase(),
    kind: category === 'HDRIs' ? 'scene' : 'props',
    sub: category === 'HDRIs' ? 'HDRIs' : 'Models',
    isUtility: false,
    variants: [],
  }
}

/**
 * Fills in each file's tab and folds color presets under the piece they recolor. One pass over
 * the merged list; the pieces and their presets may come from different sources.
 */
function linkEntries(entries: Entry[]) {
  for (const e of entries) {
    e.variants = []
    e.parent = undefined
  }
  const content = entries.filter((e) => e.source !== 'sample')
  const placed = place(content.map((e) => ({ rel: e.path, name: e.name, meta: e.meta, dufType: e.dufType })))
  content.forEach((e, i) => {
    e.kind = placed[i].kind
    e.sub = placed[i].sub
    e.isUtility = placed[i].isUtility
  })
  content.forEach((e, i) => {
    const parent = placed[i].parent
    if (parent === undefined) return
    const card = content[parent]
    e.parent = card
    card.variants.push(e)
  })
  for (const e of content) e.variants.sort((a, b) => collator.compare(a.name, b.name))
}

class LibraryStore {
  filter = $state('')
  figure = $state('')
  /** The type tab, or '' for every type. */
  kind = $state('')
  /** The chip within `kind`, or '' for all of them. */
  sub = $state('')
  /** Scripts, shaders, reset poses and readmes. */
  showUtilities = $state(false)
  /** 'packages' is the install list; 'assets' is the type browser. */
  area = $state<'assets' | 'packages'>('assets')
  /** The card whose colors are open. Survives closing the window, so a color can be tried and the list reopened. */
  openKey = $state('')
  /** The wardrobe the figure filter was last set for, so it's set once per loaded figure. */
  /** The figure the list last picked the folder for. */
  dressing: string | null = null

  assetsDir = $state('')
  packages = $state.raw<AssetPackage[]>([])
  /** Per package id, the referenced library files no content folder has. */
  missing = $state.raw<Record<string, string[]>>({})
  installedLoading = $state(false)
  installedError = $state<string | null>(null)
  private installed = $state.raw<Entry[]>([])
  private installedKey = ''
  private installedToken = 0
  private assetsSource: FolderSource | null = null

  /** The folder `daz` was scanned from. */
  dazRoot = $state<string | null>(null)
  dazLoading = $state(false)
  dazError = $state<string | null>(null)
  /** Items the DAZ library scan found inside the assets folder, which are listed as installed instead. */
  dazInAssets = $state(0)
  private daz = $state.raw<Entry[]>([])
  private dazToken = 0

  private samples = $derived([
    ...app.samples.map((s) => sampleEntry(s.name, s.path, 'Models')),
    ...app.hdris.map((h) => sampleEntry(h.name, h.path, 'HDRIs')),
  ])

  // each source is sorted on its own, so an install sorts the installed list (small) and not the
  // DAZ library's (up to 100k entries), and entries below merges them in one pass
  private installedSorted = $derived([...this.installed].sort(compareEntries))
  private dazSorted = $derived([...this.daz].sort(compareEntries))
  private samplesSorted = $derived([...this.samples].sort(compareEntries))

  /** Every entry, sorted by category, product and name. DAZ library items an installed package also has are left out. */
  entries = $derived.by(() => {
    const installedRels = new Set(this.installedSorted.map((e) => e.path.toLowerCase()))
    const daz = this.dazSorted.filter((e) => !installedRels.has(e.path.toLowerCase()))
    const merged = mergeSorted([this.installedSorted, daz, this.samplesSorted], compareEntries)
    linkEntries(merged)
    return merged
  })

  /** Cards only: color presets are on the piece they recolor, not cards of their own. */
  cards = $derived(this.entries.filter((e) => !e.parent))

  counts = $derived.by(() => {
    const out = { installed: 0, daz: 0, sample: 0 } satisfies Record<EntrySource, number>
    for (const e of this.entries) out[e.source]++
    return out
  })

  /** Loads both sources unless they're current; cheap to call on every open. */
  refresh() {
    void this.loadInstalled()
    void this.loadDaz()
  }

  /** Lists installed packages, again after installs, uninstalls or a change of DAZ library (which changes what's missing). */
  async loadInstalled() {
    const key = `${app.assetsVersion}|${app.settings.dazLibraryRoot}`
    if (key === this.installedKey) return
    this.installedKey = key
    const token = ++this.installedToken
    this.installedLoading = true
    this.installedError = null
    try {
      const dir = await getAssetsDir()
      if (!dir) throw new Error('The assets folder is not available')
      this.assetsDir = dir
      this.assetsSource ??= await FolderSource.mount(dir)
      const src = this.assetsSource
      const packages = await assetPackages()
      if (token !== this.installedToken) return
      this.packages = packages
      this.installed = packages.flatMap((p) => p.items.map((i) => contentEntry('installed', i.rel, i.name, i.thumb && src.url(i.thumb), p, i.meta, i.dufType)))
      this.installedLoading = false
      // the dependency scan reads every .duf, so it fills in after the list shows
      const missing = await missingAssetDeps(await contentDirs())
      if (token === this.installedToken) this.missing = missing
    } catch (e) {
      if (token !== this.installedToken) return
      this.installedError = message(e)
      this.installedKey = ''
    } finally {
      if (token === this.installedToken) this.installedLoading = false
    }
  }

  /** Scans the DAZ library folder for .duf files when it changed since the last scan, or always with `force`. */
  async loadDaz(force = false) {
    const root = app.settings.dazLibraryRoot
    if (!force && root === this.dazRoot) return
    const token = ++this.dazToken
    this.dazRoot = root
    this.dazError = null
    if (!root) {
      this.daz = []
      this.dazLoading = false
      return
    }
    this.dazLoading = true
    try {
      const src = await FolderSource.mount(root)
      const [items, assets] = await Promise.all([scanLibrary(root), getAssetsDir()])
      if (token !== this.dazToken) return
      // a DAZ library folder that contains the assets folder would list every installed item again
      const inside = assets ? assetsUnder(root, assets) : null
      const own = items.filter((i) => inside === null || !i.rel.toLowerCase().startsWith(inside))
      this.dazInAssets = items.length - own.length
      this.daz = own.map((i) => contentEntry('daz', i.rel, i.name, i.thumb && src.url(i.thumb), null, i.meta, i.dufType))
    } catch (e) {
      if (token !== this.dazToken) return
      this.daz = []
      this.dazError = message(e)
    } finally {
      if (token === this.dazToken) this.dazLoading = false
    }
  }

  /** URL of a file in the assets folder, e.g. a package's product image. */
  assetUrl(rel: string | null): string | null {
    return rel && this.assetsSource ? this.assetsSource.url(rel) : null
  }
}

export const library = new LibraryStore()
