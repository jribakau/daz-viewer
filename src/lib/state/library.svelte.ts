// The Library window's lists. It lives outside the component so reopening the window doesn't rescan,
// and the search and filters stay as they were left. The index is rebuilt from the file lists; it
// is never mutated in place.

import { SvelteSet } from 'svelte/reactivity'
import { app } from './app.svelte'
import { assetPackages, libraryCached, libraryOverrides, missingAssetDeps, scanLibrary, setLibraryOverrides, FolderSource, THUMB_SIZE, type AssetPackage, type Described } from '../ipc'
import { emptyOverrides, newerOverrides, parseOverrides, productOverride, withFiles, withProduct, type LibraryOverrides, type ProductOverride } from '../libraryOverrides'
import { getAssetsDir, contentDirs } from '../actions'
import { searchTerms } from '../libraryText'
import { GROUPS, SUBS, TABS, type AssetKind } from '../libraryKinds'
import { fitLabel, suits, type Fit } from '../libraryFigures'
import { viewKey } from '../libraryPick'
import { shaderGroups } from '../shaderPresets'
import {
  buildLibrary,
  categoryCounts as countCategories,
  productsIn,
  searchLibrary,
  sortProducts,
  type Found,
  type Item,
  type LibraryFile,
  type Product,
  type Variant,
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

/** How long the index's inputs have to stay still before it is built ahead of an open. */
const INDEX_SETTLE_MS = 1000

function contentFile(source: EntrySource, item: Described & { rel: string; name: string; added?: number }, thumb: string | null, pkg: AssetPackage | null): LibraryFile {
  return { source, rel: item.rel, name: item.name, thumb, pkg, meta: item.meta, dufType: item.dufType, duf: item.duf, dsf: item.dsf, added: item.added }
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
  /** 'packages' is the install list; 'assets' is the type browser; 'recent' and 'favorites' are lists of their own. */
  area = $state<'assets' | 'packages' | 'recent' | 'favorites'>('assets')
  /** Products and items the user hid stay listed, marked. */
  showHidden = $state(false)
  /** Only this vendor's products, or '' for every vendor. */
  vendor = $state('')
  /** What the user changed about where items go (libraryOverrides.ts). */
  overrides = $state.raw<LibraryOverrides>(emptyOverrides())
  private overridesLoaded = false
  /** Why the overrides file can't be saved over (it couldn't be read, or a newer app wrote it), else null. */
  private overridesLocked: string | null = null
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
  /** Pieces whose load is in flight, by item key: a second click does nothing. */
  busy = new SvelteSet<string>()
  /** How far each list was scrolled, by `viewKey`, kept while the window is closed. */
  scroll = new Map<string, number>()

  /** The list on screen, for `scroll` (libraryPick.ts). */
  get viewKey() {
    return viewKey({ area: this.area, scope: app.libraryScope, kind: this.kind, sub: this.sub, product: this.openProduct, filter: this.filter })
  }

  /** Clears the search and every filter the user set, for an empty list. */
  clearFilters() {
    this.filter = ''
    this.vendor = ''
    this.fitChoice = ''
    this.sub = ''
  }

  get filtered() {
    return !!(this.filter.trim() || this.vendor || this.fitChoice || this.sub)
  }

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

  // the index reads only the files' overrides: a product's (a favourite, a hidden product) keeps that
  // object, so it doesn't build the index again, half a second on a big library
  private fileOverrides = $derived(this.overrides.files)
  index = $derived.by(() => buildLibrary(this.files, { version: 1, files: this.fileOverrides, products: {} }))

  /** The shader presets a surface can take, by folder. */
  shaders = $derived.by(() => shaderGroups(this.files))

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
      if (!this.showHidden && productOverride(this.overrides, p.key)?.hidden) return false
      if (this.vendor && p.vendor !== this.vendor) return false
      if (!this.showUtilities && p.kinds.every((k) => k === 'utilities') && !p.colors.length) return false
      if (!want) return true
      return !p.fits.length || p.fits.some((f) => suits([f], want))
    })
  })

  categoryCounts = $derived(countCategories(this.listed))

  /** The products kept as favourites, in this source, whatever figure they fit. */
  favorites = $derived(sortProducts(this.scoped.filter((p) => productOverride(this.overrides, p.key)?.favorite), app.settings.librarySort))

  /** Vendors in this source with their product counts, most products first. */
  vendors = $derived.by(() => {
    const counts = new Map<string, number>()
    for (const p of this.scoped) if (!p.addOnOf && p.vendor) counts.set(p.vendor, (counts.get(p.vendor) ?? 0) + 1)
    return [...counts].sort((a, b) => b[1] - a[1] || a[0].localeCompare(b[0], undefined, { sensitivity: 'base' }))
  })

  /** Products hidden in this source. */
  hiddenCount = $derived(this.scoped.filter((p) => productOverride(this.overrides, p.key)?.hidden).length)

  /** Products in the open category, in the order chosen. */
  grid = $derived(sortProducts(productsIn(this.listed, (this.kind || '') as AssetKind | '', this.sub), app.settings.librarySort))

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

  /** Reads both sources again: files added to the DAZ folder outside the app, a package changed on disk. */
  rescan() {
    this.installedKey = ''
    void this.loadInstalled()
    void this.loadDaz(true)
  }

  /** Loads both sources unless they're current; cheap to call on every open. */
  refresh() {
    void this.loadInstalled()
    void this.loadDaz()
  }

  /**
   * Builds the index ahead of whoever opens the window. It is lazy and takes about half a second on a
   * big library (35,000 files), which the first open would otherwise wait for. So: once the files
   * have stopped arriving and nothing is being scanned, at the next idle moment, once per change.
   */
  private keepIndexReady() {
    $effect.root(() => {
      $effect(() => {
        void this.files
        void this.overrides
        if (this.installedLoading || this.dazLoading) return
        let idle = 0
        const settled = setTimeout(() => {
          idle = requestIdleCallback(() => void this.index, { timeout: 3000 })
        }, INDEX_SETTLE_MS)
        return () => {
          clearTimeout(settled)
          cancelIdleCallback(idle)
        }
      })
    })
  }

  /** Shows the saved index at once, then refreshes it. A refresh that started first is left alone. */
  async warm() {
    this.keepIndexReady()
    void this.loadOverrides()
    try {
      const cached = await libraryCached(app.settings.dazLibraryRoot)
      if (this.installedToken === 0 && cached.installed) {
        const dir = await getAssetsDir()
        if (dir && this.installedToken === 0) {
          this.assetsDir = dir
          this.assetsSource ??= await FolderSource.mount(dir)
          const src = this.assetsSource
          this.packages = cached.installed
          this.installed = cached.installed.flatMap((p) => p.items.map((i) => contentFile('installed', i, i.thumb && src.url(i.thumb, THUMB_SIZE), p)))
        }
      }
      const root = app.settings.dazLibraryRoot
      if (this.dazToken === 0 && cached.daz && root) {
        const src = await FolderSource.mount(root)
        if (this.dazToken === 0) this.daz = cached.daz.map((i) => contentFile('daz', i, i.thumb && src.url(i.thumb, THUMB_SIZE), null))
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
      this.installed = packages.flatMap((p) => p.items.map((i) => contentFile('installed', i, i.thumb && src.url(i.thumb, THUMB_SIZE), p)))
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
      this.daz = own.map((i) => contentFile('daz', i, i.thumb && src.url(i.thumb, THUMB_SIZE), null))
    } catch (e) {
      if (token !== this.dazToken) return
      this.daz = []
      this.dazError = message(e)
    } finally {
      if (token === this.dazToken) this.dazLoading = false
    }
  }

  async loadOverrides() {
    if (this.overridesLoaded) return
    this.overridesLoaded = true
    try {
      const { value, setAside } = await libraryOverrides()
      // not JSON: kept aside (lib.rs), so starting afresh loses nothing
      if (setAside) app.notify(`The Library's moves, hides and favourites: ${setAside}`, 'warn', 12000)
      if (newerOverrides(value)) {
        this.overridesLocked = 'a newer version of the app wrote them'
        app.notify(`The Library's moves, hides and favourites were saved by a newer version of the app: they aren't shown, and aren't saved over`, 'warn', 12000)
      }
      this.overrides = parseOverrides(value)
    } catch (e) {
      // the file is there, unread
      this.overridesLocked = 'they could not be read'
      app.notify(`Could not read the Library's moves, hides and favourites: ${message(e)}. They aren't saved over until the app starts again.`, 'error', 12000)
    }
  }

  private saveOverrides(next: LibraryOverrides) {
    if (this.overridesLocked) {
      app.notify(`Not saved: the Library's earlier changes are kept, as ${this.overridesLocked}`, 'warn', 8000)
      return
    }
    this.overrides = next
    // one write after another: two clicks' writes racing could leave the older one on disk
    this.overridesSaving = this.overridesSaving.then(() => setLibraryOverrides(next)).catch((e) => app.notify(`Could not save the Library change: ${message(e)}`, 'error', 8000))
  }
  private overridesSaving: Promise<unknown> = Promise.resolve()

  /** Puts an item on another tab and chip, or back where the library puts it with `tab` undefined. */
  moveItem(item: Item, tab: AssetKind | undefined, sub?: string) {
    this.saveOverrides(withFiles(this.overrides, item.files.map((f) => f.file), { tab, sub: tab ? (sub ?? '') : undefined }))
  }

  /** Hides an item, or shows it again. */
  hideItem(item: Item, hidden: boolean) {
    this.saveOverrides(withFiles(this.overrides, item.files.map((f) => f.file), { hidden: hidden || undefined, product: item.productKey }))
  }

  /** Shows files hidden from a product again. */
  unhideFiles(rels: string[]) {
    this.saveOverrides(withFiles(this.overrides, rels, { hidden: undefined }))
  }

  /** Puts a color on the piece that holds `pieceRel`, on the whole set with '', or back where the library puts it with undefined. */
  attachVariant(variant: Variant, pieceRel: string | undefined) {
    this.saveOverrides(withFiles(this.overrides, variant.files.map((f) => f.file), { attachTo: pieceRel }))
  }

  setProduct(key: string, patch: Partial<Omit<ProductOverride, 'at'>>) {
    this.saveOverrides(withProduct(this.overrides, key, patch))
  }

  /** URL of a file in the assets folder, e.g. a package's product image; with `size`, as a thumbnail. */
  assetUrl(rel: string | null, size?: number): string | null {
    return rel && this.assetsSource ? this.assetsSource.url(rel, size) : null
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

/** The visible tabs under the sidebar's group headings; a group with none is left out. */
export function groupedTabs(counts: Map<AssetKind, number>, utilities: boolean) {
  const shown = visibleTabs(counts, utilities)
  return GROUPS.map((g) => ({ label: g.label, tabs: g.tabs.map((id) => shown.find((t) => t.id === id)).filter((t): t is (typeof TABS)[number] => !!t) })).filter((g) => g.tabs.length)
}
