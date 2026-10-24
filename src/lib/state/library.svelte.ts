// The Library window's lists. It lives outside the component so reopening the window doesn't rescan,
// and the search and filters stay as they were left. The index is rebuilt from the file lists; it
// is never mutated in place.

import { app } from './app.svelte'
import { assetPackages, libraryCached, missingAssetDeps, scanLibrary, FolderSource, type AssetPackage } from '../ipc'
import { getAssetsDir, contentDirs } from '../actions'
import { searchTerms } from '../libraryText'
import { SUBS, TABS, type AssetKind } from '../libraryKinds'
import { fitLabel, suits, type Fit } from '../libraryFigures'
import {
  buildLibrary,
  categoryCounts as countCategories,
  productsIn,
  searchLibrary,
  type Found,
  type LibraryFile,
  type Product,
} from '../libraryProducts'

export type { Found, Product }
export type EntrySource = 'installed' | 'daz' | 'sample'

/** Which part of the library the window shows: everything, all installed packages, one package, a folder. */
export type LibraryScope = 'all' | 'installed' | `pkg:${string}` | 'daz' | 'samples'

/** The assets folder's path inside `root` as a lowercase prefix ("daz/"), or null when it isn't inside. */
function assetsUnder(root: string, assets: string): string | null {
  const norm = (p: string) => p.replace(/\\/g, '/').replace(/\/$/, '').toLowerCase()
  const r = norm(root)
  const a = norm(assets)
  if (a === r) return ''
  return a.startsWith(`${r}/`) ? `${a.slice(r.length + 1)}/` : null
}

const message = (e: unknown) => (e as Error)?.message ?? String(e)

function contentFile(source: EntrySource, rel: string, name: string, thumb: string | null, pkg: AssetPackage | null, meta?: LibraryFile['meta'], dufType?: string): LibraryFile {
  return { source, rel, name, thumb, pkg, meta, dufType }
}

function sampleFile(name: string, path: string, kind: AssetKind, sub: string): LibraryFile {
  const base = name.split('/').pop()!.replace(/\.[^.]+$/, '')
  return { source: 'sample', rel: path, name: base, thumb: null, pkg: null, sampleKind: kind, sampleSub: sub }
}

class LibraryStore {
  filter = $state('')
  /** The type tab, or '' for every type. */
  kind = $state('')
  /** The chip within `kind`, or '' for all of them. */
  sub = $state('')
  /** Scripts, shaders, reset poses and readmes. */
  showUtilities = $state(false)
  /** 'packages' is the install list; 'assets' is the type browser; 'recent' is stage 5. */
  area = $state<'assets' | 'packages' | 'recent'>('assets')
  /** The piece whose colors are open in a grid. */
  openKey = $state('')
  /** The product page, or '' for the category grid. */
  openProduct = $state('')
  /** The category the product page was opened from, so that section comes first. */
  openedFrom = $state<AssetKind | ''>('')
  /** With a figure loaded, other generations stay behind this. */
  otherFigures = $state(false)
  /** The loaded figure. Null shows every figure; the window sets it when a figure is on screen. */
  figureFit = $state<Fit | null>(null)
  /** Without a figure loaded: '' is any figure, otherwise a `fitLabel`. */
  fitChoice = $state('')
  /** Which figure the list last took its fit from, so it is set once per loaded figure. */
  dressed: string | null = null

  assetsDir = $state('')
  packages = $state.raw<AssetPackage[]>([])
  /** Per package id, the referenced library files no content folder has. */
  missing = $state.raw<Record<string, string[]>>({})
  installedLoading = $state(false)
  installedError = $state<string | null>(null)
  private installed = $state.raw<LibraryFile[]>([])
  private installedKey = ''
  private installedToken = 0
  private assetsSource: FolderSource | null = null

  /** The folder `daz` was scanned from. */
  dazRoot = $state<string | null>(null)
  dazLoading = $state(false)
  dazError = $state<string | null>(null)
  /** Items the DAZ library scan found inside the assets folder, which are listed as installed instead. */
  dazInAssets = $state(0)
  private daz = $state.raw<LibraryFile[]>([])
  private dazToken = 0

  private samples = $derived<LibraryFile[]>([
    ...app.samples.map((s) => sampleFile(s.name, s.path, 'props', 'Models')),
    ...app.hdris.map((h) => sampleFile(h.name, h.path, 'scene', 'HDRIs')),
  ])

  /** Installed files first, so a file two packages share is kept once, from the first package. */
  private files = $derived.by(() => {
    const installedRels = new Set(this.installed.map((f) => f.rel.toLowerCase()))
    const daz = this.daz.filter((f) => !installedRels.has(f.rel.toLowerCase()))
    return [...this.installed, ...daz, ...this.samples]
  })

  index = $derived.by(() => buildLibrary(this.files))

  private scoped = $derived.by(() => {
    const scope = app.libraryScope
    return this.index.products.filter((p) => {
      if (scope === 'installed') return p.key.startsWith('pkg:')
      if (scope === 'daz') return p.key.startsWith('meta:') || p.key.startsWith('path:')
      if (scope === 'samples') return p.key.startsWith('sample:')
      if (scope.startsWith('pkg:')) return p.key === scope
      return true
    })
  })

  /** The generations present in this source, for the figure select used when nothing is loaded. */
  fitChoices = $derived.by(() => {
    const seen = new Map<string, Fit>()
    for (const product of this.scoped) {
      if (product.addOnOf) continue
      for (const fit of product.fits) {
        const key = fitLabel(fit)
        if (!seen.has(key)) seen.set(key, fit)
      }
    }
    return [...seen.values()]
  })

  /** Source, utilities and figure, before the category narrows it. Add-ons stay out of the grids. */
  listed = $derived.by(() => {
    const figure = this.figureFit
    const chosen = !figure && this.fitChoice ? this.fitChoices.find((f) => fitLabel(f) === this.fitChoice) : undefined
    const want = figure && !this.otherFigures ? figure : chosen
    return this.scoped.filter((p) => {
      if (p.addOnOf) return false
      if (!this.showUtilities && p.kinds.every((k) => k === 'utilities') && !p.colors.length) return false
      if (!want) return true
      return !p.fits.length || p.fits.some((f) => suits([f], want))
    })
  })

  categoryCounts = $derived(countCategories(this.listed))

  /** Products in the open category. */
  grid = $derived(productsIn(this.listed, (this.kind || '') as AssetKind | '', this.sub))

  searchResults = $derived(searchLibrary(this.listed, searchTerms(this.filter)))

  /** Chips for the open category, with counts of products. */
  subs = $derived.by(() => {
    const counts = new Map<string, number>()
    for (const product of productsIn(this.listed, (this.kind || '') as AssetKind | '', '')) {
      for (const item of product.items) {
        if (item.isUtility || (this.kind && item.kind !== this.kind) || !item.sub) continue
        counts.set(item.sub, (counts.get(item.sub) ?? 0) + 1)
      }
    }
    const order = (this.kind && SUBS[this.kind as AssetKind]) || []
    return [...counts].sort((a, b) => (order.indexOf(a[0]) < 0 ? 99 : order.indexOf(a[0])) - (order.indexOf(b[0]) < 0 ? 99 : order.indexOf(b[0])) || a[0].localeCompare(b[0]))
  })

  productByKey(key: string): Product | undefined {
    return this.index.products.find((p) => p.key === key)
  }

  /** How many products would appear if other figures were shown, beyond the ones that fit. */
  otherFigureCount = $derived.by(() => {
    if (!this.figureFit || this.otherFigures) return 0
    const shown = new Set(this.listed.map((p) => p.key))
    return this.scoped.filter((p) => !p.addOnOf && !shown.has(p.key)).length
  })

  /** Loads both sources unless they're current; cheap to call on every open. */
  refresh() {
    void this.loadInstalled()
    void this.loadDaz()
  }

  /** Shows the saved index at once, then refreshes it. A refresh that started first is left alone. */
  async warm() {
    try {
      const cached = await libraryCached(app.settings.dazLibraryRoot)
      if (this.installedToken === 0 && cached.installed) {
        const dir = await getAssetsDir()
        if (dir && this.installedToken === 0) {
          this.assetsDir = dir
          this.assetsSource ??= await FolderSource.mount(dir)
          const src = this.assetsSource
          this.packages = cached.installed
          this.installed = cached.installed.flatMap((p) => p.items.map((i) => contentFile('installed', i.rel, i.name, i.thumb && src.url(i.thumb), p, i.meta, i.dufType)))
        }
      }
      const root = app.settings.dazLibraryRoot
      if (this.dazToken === 0 && cached.daz && root) {
        const src = await FolderSource.mount(root)
        if (this.dazToken === 0) this.daz = cached.daz.map((i) => contentFile('daz', i.rel, i.name, i.thumb && src.url(i.thumb), null, i.meta, i.dufType))
      }
    } catch (e) {
      console.warn('library cache', e)
    }
    this.refresh()
  }

  /** Lists installed packages, again after installs, uninstalls or a change of DAZ library. */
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
      this.installed = packages.flatMap((p) => p.items.map((i) => contentFile('installed', i.rel, i.name, i.thumb && src.url(i.thumb), p, i.meta, i.dufType)))
      this.installedLoading = false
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
      const inside = assets ? assetsUnder(root, assets) : null
      const own = items.filter((i) => inside === null || !i.rel.toLowerCase().startsWith(inside))
      // the scan prunes the assets folder, so a library pointed at it comes back empty
      const norm = (p: string) => p.replace(/\\/g, '/').replace(/\/$/, '').toLowerCase()
      const rootN = norm(root)
      const assetsN = assets ? norm(assets) : ''
      const covers = !!assetsN && (rootN === assetsN || assetsN.startsWith(`${rootN}/`) || rootN.startsWith(`${assetsN}/`))
      this.dazInAssets = covers && own.length === 0 ? 1 : items.length - own.length
      this.daz = own.map((i) => contentFile('daz', i.rel, i.name, i.thumb && src.url(i.thumb), null, i.meta, i.dufType))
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

  showKind(kind: string) {
    this.area = 'assets'
    this.kind = kind
    this.sub = ''
    this.openProduct = ''
  }

  open(product: Product, from: AssetKind | '') {
    this.area = 'assets'
    this.openProduct = product.key
    this.openedFrom = from
    this.openKey = ''
  }
}

export const library = new LibraryStore()

/** Tabs that have a product, utilities included only when asked for. */
export function visibleTabs(counts: Map<AssetKind, number>, utilities: boolean) {
  return TABS.filter((t) => (t.id === 'utilities' ? utilities : true) && (counts.get(t.id) ?? 0) > 0)
}
