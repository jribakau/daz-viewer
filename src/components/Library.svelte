<script lang="ts">
  import { tick, untrack } from 'svelte'
  import { ask } from '@tauri-apps/plugin-dialog'
  import { app } from '../lib/state/app.svelte'
  import { native } from '../lib/state/native.svelte'
  import { library as L, groupedTabs, type LibraryScope } from '../lib/state/library.svelte'
  import { uninstallAsset, cancelInstall, THUMB_SIZE, type AssetPackage, type LibrarySort } from '../lib/ipc'
  import { loadLibraryItem, loadPath, chooseLibraryRoot, pickToInstall, assetsChanged, compactLibrary, takeOffLibraryItem, installArchives, wornItemsFor } from '../lib/actions'
  import { chooseItemColor } from '../lib/native/colors'
  import { irayCandidates } from '../lib/wornSurfaces'
  import { escapeTarget, pickAction } from '../lib/libraryPick'
  import { baseProductFor, productsFor } from '../lib/products'
  import { hiddenFiles, productOverride } from '../lib/libraryOverrides'
  import { matchesTerms, searchTerms } from '../lib/libraryText'
  import { TABS, type AssetKind } from '../lib/libraryKinds'
  import { wireKind } from '../lib/libraryWire'
  import { figureFit, fitLabel, generationLabel } from '../lib/libraryFigures'
  import { pickFile, variantFile, type Item, type Product, type Variant } from '../lib/libraryProducts'
  import { pushRecent, resolveRecent } from '../lib/libraryRecent'
  import { isEyesItem } from '../lib/eyes'
  import { isShaderItem } from '../lib/shaderPresets'
  import { chooseShader } from '../lib/native/shaders'
  import type { SurfaceSelection } from '../lib/native/materials'
  import { chooseEyes } from '../lib/native/eyes'
  import { isMakeupItem, isSkinItem, isTattooItem } from '../lib/skin'
  import { addTattoo, chooseMakeup, chooseSkin } from '../lib/native/skin'
  import CardGrid from './library/CardGrid.svelte'
  import ProductCard from './library/ProductCard.svelte'
  import ColorTray from './library/ColorTray.svelte'
  import ProductPage from './library/ProductPage.svelte'
  import SearchResults from './library/SearchResults.svelte'
  import PackagesList from './library/PackagesList.svelte'
  import { trapFocus } from '../lib/trapFocus'
  import Icon from './ui/Icon.svelte'

  let showMissing = $state(false)
  let scroller = $state<HTMLElement>()
  let panel = $state<HTMLElement>()

  $effect(() => {
    void app.assetsVersion
    void app.settings.dazLibraryRoot
    untrack(() => L.refresh())
  })

  const scope = $derived(app.libraryScope)
  const dazRoot = $derived(app.settings.dazLibraryRoot)
  const terms = $derived(searchTerms(L.filter))
  const searching = $derived(terms.length > 0 && L.area === 'assets' && !L.openProduct)
  const groups = $derived(groupedTabs(L.categoryCounts, L.showUtilities))
  const product = $derived(L.openProduct ? L.productByKey(L.openProduct) : undefined)
  const kindLabel = $derived(TABS.find((t) => t.id === L.kind)?.label ?? 'All')
  const heading = $derived(searching ? `Search: ${L.filter.trim()}` : `${kindLabel} · ${L.grid.length.toLocaleString()} products`)

  const loading = $derived(scope === 'daz' ? L.dazLoading : scope === 'samples' ? false : scope === 'all' ? L.installedLoading || L.dazLoading : L.installedLoading)
  const errors = $derived(
    [scope !== 'daz' && scope !== 'samples' ? L.installedError : null, scope === 'all' || scope === 'daz' ? L.dazError : null].filter((e): e is string => !!e),
  )

  // each list keeps its scroll position, across a product page and across closing the window:
  // the saved position is read before the browser clamps the scroll to the new content, and put
  // back once the new grid has measured itself
  $effect(() => {
    const key = L.viewKey
    const top = untrack(() => L.scroll.get(key) ?? 0)
    void tick().then(() => requestAnimationFrame(() => {
      if (L.viewKey === key) scroller?.scrollTo({ top })
    }))
  })
  const remember = (ev: Event) => L.scroll.set(untrack(() => L.viewKey), (ev.currentTarget as HTMLElement).scrollTop)

  $effect(() => {
    if (scope.startsWith('pkg:') && !L.packages.some((p) => `pkg:${p.id}` === scope) && !L.installedLoading) app.libraryScope = 'installed'
  })

  $effect(() => {
    if (loading) return
    if (L.sub && !L.subs.some(([s]) => s === L.sub)) L.sub = ''
    if (!L.showUtilities && L.kind === 'utilities') L.kind = ''
  })

  // the body clothing goes on: the selected character or creature, or the only one in the scene
  const scene = $derived(native.prop(native.body))
  const wardrobe = $derived(scene?.posable ? { id: scene.id, name: scene.name || 'the figure' } : null)
  $effect(() => {
    const id = wardrobe?.id
    const generation = scene?.generation
    const source = scene?.source
    untrack(() => {
      if (!id) {
        if (L.dressed) {
          L.dressed = null
          L.figureFit = null
          L.fitChoice = ''
        }
        return
      }
      if (L.dressed === id) return
      L.dressed = id
      L.otherFigures = false
      L.fitChoice = ''
      L.figureFit = figureFit({ generation, source })
    })
  })

  const worn = $derived.by(() => {
    const items = native.propTopic<{ items?: Record<string, { rel?: string }> }>('wardrobe/')?.items ?? {}
    return new Set(Object.values(items).map((i) => i.rel?.toLowerCase()).filter((rel): rel is string => !!rel))
  })

  const neededBases = $derived.by(() => {
    const out = new Map<string, { figure: string; packages: Set<string> }>()
    const openPkg = product?.pkg
    const pkgs = openPkg ? [openPkg] : scope === 'all' || scope === 'installed' ? L.packages : []
    for (const p of pkgs) {
      for (const file of L.missing[p.id] ?? []) {
        const hit = baseProductFor(file)
        if (!hit) continue
        const e = out.get(hit.product) ?? { figure: hit.figure, packages: new Set() }
        e.packages.add(p.name)
        out.set(hit.product, e)
      }
    }
    return [...out]
  })
  const otherMissing = $derived(product?.pkg ? (L.missing[product.pkg.id] ?? []).filter((f) => !baseProductFor(f)) : [])

  function setScope(s: LibraryScope) {
    app.libraryScope = s
    // a vendor of the source left may have nothing in this one, and its menu hides with one vendor
    L.vendor = ''
    L.area = 'assets'
    L.openProduct = ''
    showMissing = false
  }

  /** A card's picture, small; the product page's hero asks for the whole picture. */
  function imageOf(p: Product, size: number | undefined = THUMB_SIZE): string | null {
    return p.pkg?.image ? L.assetUrl(p.pkg.image, size) : p.image
  }

  function warnMissing(pkg: AssetPackage | null) {
    const bases = pkg ? productsFor(L.missing[pkg.id] ?? []) : []
    if (bases.length) app.notify(`${pkg!.name} needs ${bases.join(' and ')}, which isn't installed`, 'warn', 8000)
  }

  async function pick(item: Item, ev?: MouseEvent) {
    const action = pickAction(item, worn, L.busy, !!ev?.shiftKey)
    if (action === 'ignore') return
    if (action === 'tray') L.openKey = item.key
    if (action === 'worn') return app.notify(`Already wearing ${item.name}. Its card's Wearing ✕ takes it off.`)
    // a worn piece's click opens its colors; it is not loaded again
    if (item.files.some((f) => worn.has(f.file.toLowerCase())) && !ev?.shiftKey) return
    if (action === 'wear') app.libraryOpen = false
    const productOf = L.productByKey(item.productKey)
    warnMissing(productOf?.pkg ?? null)
    const choice = pickFile(item.files, L.figureFit)
    if (!choice) return
    if (item.productKey.startsWith('sample:')) return loadPath(choice.file, { asProp: !!ev?.shiftKey })
    // eyes, skin and makeup swap cleanly, as the Material tab's sections do, instead of stacking
    const swap = swapOf(item)
    L.busy.add(item.key)
    try {
      if (swap) {
        if (!(await swap(choice.file))) return
      } else {
        // a 3Delight-era piece takes its installed Iray material, when one keeps its look
        const iray = app.settings.autoIrayPresets && !ev?.shiftKey ? irayCandidates(item, productOf ?? undefined) : []
        await loadLibraryItem(choice.file, { asProp: !!ev?.shiftKey, iray, kind: wireKind(item.kind, item.sub, choice.file) })
      }
    } finally {
      L.busy.delete(item.key)
    }
    recent(choice.file)
  }

  async function takeOff(item: Item) {
    const wornFile = item.files.find((f) => worn.has(f.file.toLowerCase()))
    if (wornFile) await takeOffLibraryItem(wornFile.file)
  }

  /** Escape undoes one thing at a time: a menu, the color tray, the search, the product page, the window. */
  function onEscape(e: KeyboardEvent) {
    if (e.key !== 'Escape' || !panel) return
    const search = panel.querySelector<HTMLInputElement>('input[type=search]')
    const target = escapeTarget({
      menuOpen: !!panel.querySelector('details[open], .attach'),
      trayOpen: !!L.openKey,
      searchFocused: document.activeElement === search,
      searchText: !!search?.value,
      productOpen: !!L.openProduct,
    })
    // the menus close themselves on their own Escape
    if (target === 'menu') return
    e.preventDefault()
    e.stopPropagation()
    if (target === 'tray') L.openKey = ''
    else if (target === 'search') L.filter = ''
    else if (target === 'product') L.openProduct = ''
    else close()
  }

  /** How a library item goes on the figure when it is a part of it chosen cleanly (eyes, skin, makeup); null otherwise. */
  function swapOf(item: Item | undefined): ((rel: string) => Promise<boolean>) | null {
    const figure = native.body
    if (!figure) return null
    if (isEyesItem(item)) return (rel) => chooseEyes(figure, rel)
    if (isSkinItem(item)) return (rel) => chooseSkin(figure, rel)
    if (isMakeupItem(item)) return (rel) => chooseMakeup(figure, rel)
    if (isTattooItem(item)) return (rel) => addTattoo(figure, rel)
    // a shader goes on the surface last clicked in the viewport, as DAZ's goes on the selected surfaces
    if (isShaderItem(item))
      return async (rel) => {
        const picked = native.topics.get('selection') as SurfaceSelection | undefined
        if (picked?.prop === figure && picked.surface) return chooseShader(figure, [picked.surface], rel)
        app.notify('Click a surface in the viewport first: a shader goes on the surface picked.')
        return false
      }
    return null
  }

  function recent(rel: string, color?: string) {
    app.updateSettings({ libraryRecent: pushRecent(app.settings.libraryRecent, { rel, color, at: Date.now() }) })
  }

  async function applySwatch(item: Item | undefined, variant: Variant, ev?: MouseEvent) {
    ev?.stopPropagation()
    app.libraryOpen = false
    const wornFits = item?.files.find((f) => worn.has(f.file.toLowerCase()))?.fits ?? []
    const swap = swapOf(item)
    // eyes, skin and makeup go on the figure itself: the file made for it, not for a worn piece
    const choice = swap ? pickFile(variant.files, L.figureFit) : variantFile(variant, wornFits)
    if (!choice) return
    const owner = item ? L.productByKey(item.productKey) : product
    warnMissing(owner?.pkg ?? null)
    if (swap) {
      if (await swap(choice.file)) recent(choice.file)
      return
    }
    // a colour for a piece the figure wears swaps cleanly, as the Material tab's hair colours do,
    // on every piece that file put on (a hair's cap, base and curls)
    const wornFile = item?.files.find((f) => worn.has(f.file.toLowerCase()))?.file
    const body = native.body
    const wornIds = wornFile && body ? wornItemsFor(body, wornFile) : []
    if (wornIds.length && body) {
      if (await chooseItemColor(body, wornIds.length === 1 ? wornIds[0] : wornIds, choice.file)) recent(wornFile!, choice.file)
      return
    }
    try {
      if (item && !wornFits.length) {
        const file = pickFile(item.files, L.figureFit)
        if (file) {
          const answer = await native.cmd<{ job?: number }>('load', { rel: file.file, ...(body ? { prop: body } : {}) })
          if (answer?.job !== undefined) await native.waitJob(answer.job)
        }
      }
      await loadLibraryItem(choice.file)
      const piece = item?.files.find((f) => worn.has(f.file.toLowerCase()))?.file ?? item?.files[0]?.file
      if (piece) recent(piece, choice.file)
    } catch (e) {
      app.notify(`Could not apply ${variant.name}: ${(e as Error).message ?? e}`, 'error', 8000)
    }
  }

  async function uninstall(p: AssetPackage) {
    const ok = await ask(`Remove ${p.name} and its ${p.fileCount} files from the library?`, { title: 'Uninstall', kind: 'warning', okLabel: 'Uninstall' })
    if (!ok) return
    try {
      await uninstallAsset(p.id)
      L.openProduct = ''
      setScope('installed')
      app.notify(`Removed ${p.name}`)
    } catch (e) {
      app.notify(`Could not remove ${p.name}: ${(e as Error).message ?? e}`, 'error', 10000)
    } finally {
      assetsChanged()
    }
  }

  function openPackage(p: AssetPackage) {
    const found = L.productByKey(`pkg:${p.id}`)
    if (found) L.open(found, (L.kind || '') as AssetKind | '')
    else app.libraryScope = `pkg:${p.id}`
  }

  const plural = (n: number, word: string) => `${n.toLocaleString()} ${word}${n === 1 ? '' : 's'}`
  /** Base figures the packages an install just added need and no content folder has. */
  const installNeeds = $derived.by(() => {
    const ids = install?.summary?.installed.map((i) => i.id) ?? []
    return [...new Set(ids.flatMap((id) => productsFor(L.missing[id] ?? [])))]
  })
  const folderName = (path: string) => path.replace(/[\\/]+$/, '').split(/[\\/]/).pop() ?? path
  const close = () => (app.libraryOpen = false)
  const install = $derived(app.install)
  const variantHit = (name: string) => terms.length > 0 && matchesTerms(name.toLowerCase(), terms)
  const openPiece = (p: Product) => p.items.find((i) => i.key === L.openKey)
</script>

{#snippet productTray(p: Product)}
  {@const piece = openPiece(p)}
  {#if piece}<ColorTray item={piece} onswatch={(i, v, ev) => applySwatch(i, v, ev)} onclose={() => (L.openKey = '')} />{/if}
{/snippet}

<!-- in the capture phase, so it decides before the app's shortcuts (commands.svelte.ts) and the menus' own handlers -->
<svelte:window onkeydowncapture={onEscape} />

{#snippet installButton()}
  <button class="primary" onclick={pickToInstall} disabled={install?.running} title="Product archives, a folder of them, or a folder laid out like a DAZ library; Skyrim SE outfit mods too"><Icon name="download" size={14} />Install…</button>
{/snippet}

<div class="backdrop" role="presentation" onclick={(e) => e.target === e.currentTarget && close()}>
  <div class="panel" role="dialog" aria-modal="true" aria-label="Library" tabindex="-1" bind:this={panel} use:trapFocus={{ initial: 'input[type=search]' }}>
    <header class="row">
      <span class="badge-icon"><Icon name="library" size={16} /></span>
      <h2>Library</h2>
      <div class="grow"></div>
      {@render installButton()}
      <button class="ghost icon" onclick={close} aria-label="Close" title="Close (Esc)"><Icon name="close" size={15} /></button>
    </header>

    <div class="body">
      <aside>
        <button class="src" class:on={L.area === 'recent'} onclick={() => { L.area = 'recent'; L.openProduct = '' }}>
          <span class="sname">Recent</span>
          <span class="count muted">{app.settings.libraryRecent.length}</span>
        </button>
        <button class="src" class:on={L.area === 'favorites'} onclick={() => { L.area = 'favorites'; L.openProduct = '' }}>
          <span class="sname">Favourites</span>
          <span class="count muted">{L.favorites.length}</span>
        </button>
        <button class="src" class:on={L.area === 'assets' && L.kind === '' && !L.openProduct} onclick={() => L.showKind('')}>
          <span class="sname">All</span>
          <span class="count muted">{L.listed.length.toLocaleString()}</span>
        </button>
        {#each groups as g (g.label)}
          <span class="group muted">{g.label}</span>
          {#each g.tabs as t (t.id)}
            <button class="src" class:on={L.area === 'assets' && L.kind === t.id && !L.openProduct} onclick={() => L.showKind(t.id)}>
              <span class="sname">{t.label}</span>
              <span class="count muted">{(L.categoryCounts.get(t.id) ?? 0).toLocaleString()}</span>
            </button>
          {/each}
        {/each}
        <label class="util">
          <input type="checkbox" bind:checked={L.showUtilities} />
          Show utilities
        </label>
        {#if L.hiddenCount || L.showHidden}
          <label class="util">
            <input type="checkbox" bind:checked={L.showHidden} />
            Show hidden ({L.hiddenCount})
          </label>
        {/if}
        <button class="src packages" class:on={L.area === 'packages'} onclick={() => (L.area = 'packages')}>
          <span class="sname">Packages</span>
          {#if L.installedLoading && !L.packages.length}
            <span class="spinner" aria-label="Loading"></span>
          {:else}
            <span class="count muted">{L.packages.length}</span>
          {/if}
        </button>
      </aside>

      <section bind:this={scroller} onscroll={remember}>
        {#if install}
          <div class="install" class:running={install.running}>
            <div class="row">
              <b>{install.running ? (install.compact !== undefined ? 'Compacting the library…' : 'Installing…') : install.compact !== undefined ? 'Compaction finished' : install.summary?.cancelled ? 'Install cancelled' : 'Install finished'}</b>
              {#if install.running}<span class="spinner" aria-hidden="true"></span>{/if}
              <div class="grow"></div>
              {#if install.running && install.compact === undefined}<button class="ghost" onclick={() => cancelInstall().catch(() => {})} title="Stop after the step running now; what is already installed stays">Cancel</button>{/if}
              {#if !install.running}<button class="ghost" onclick={() => (app.install = null)}>Dismiss</button>{/if}
            </div>
            {#if install.running}
              <div class="muted log">{install.lines.at(-1) ?? 'Starting'}</div>
            {:else if install.compact}
              {@const c = install.compact}
              {@const gb = (b: number) => `${(b / 1e9).toFixed(2)} GB`}
              <div class="log">
                Compressed {plural(c.compressed, 'file')}: {gb(c.before)} → {gb(c.after)}. Linked {plural(c.linked, 'duplicate copy').replace('copys', 'copies')}, {gb(c.linkedBytes)}.
                <b>{gb(c.before - c.after + c.linkedBytes)} freed.</b>
                {#if c.skipped.length}<br /><span class="warn">Skipped {plural(c.skipped.length, 'file')}: {c.skipped.slice(0, 3).join('; ')}{c.skipped.length > 3 ? '…' : ''}</span>{/if}
              </div>
            {:else if install.summary}
              {@const s = install.summary}
              <div class="log">
                {#if s.cancelled}<span class="warn">Cancelled.</span>{/if}
                Installed {plural(s.installed.length, 'package')}, {plural(s.installed.reduce((n, i) => n + i.files, 0), 'file')}.
                {#if s.updated?.length}<br /><span class="muted">Updated to the version given: {s.updated.join(', ')}</span>{/if}
                {#if s.alreadyInstalled.length}
                  <br /><span class="muted">Already installed: {s.alreadyInstalled.join(', ')}</span>
                  {#if s.alreadyInstalledPaths?.length}<button class="ghost small" onclick={() => installArchives(s.alreadyInstalledPaths, true)} title="Remove what is installed from these and install them again">Reinstall</button>{/if}
                {/if}
                {#if installNeeds.length}<br /><span class="warn">Needs {installNeeds.join(' and ')}, which isn't installed.</span>{/if}
                {#if s.skipped.length}<br /><span class="muted">Skipped {plural(s.skipped.length, 'file')} that aren't content (promo images, UV templates, readmes).</span>{/if}
                {#each s.warnings as w (w)}<br /><span class="warn">{w}</span>{/each}
                {#each s.failed as f (f)}<br /><span class="err">{f}</span>{/each}
              </div>
            {/if}
          </div>
        {/if}

        {#if L.area !== 'packages' && !product}
          <div class="detail">
            <div class="dtext">
              <h3>{heading}{#if loading} <span class="muted">Updating…</span>{/if}</h3>
            </div>
          </div>
        {/if}

        {#if wardrobe && scope !== 'samples' && !product}
          <div class="banner info">
            <b>Dressing {wardrobe.name}.</b>
            {#if L.figureFit}Fits {generationLabel(L.figureFit)}.{/if}
            Clothing and hair go on this figure; select another in the Scene tab to dress it. Shift+click adds an item to the scene as a prop of its own.
          </div>
          {#if L.figureFit}
            <label class="util">
              <input type="checkbox" bind:checked={L.otherFigures} />
              Show items for other figures ({L.otherFigureCount.toLocaleString()})
            </label>
          {/if}
        {/if}
        {#each errors as err (err)}
          <div class="banner error">{err}</div>
        {/each}
        {#each neededBases as [needed, info] (needed)}
          <div class="banner">
            <b>Needs {needed}.</b>
            {info.packages.size} package{info.packages.size === 1 ? '' : 's'} use the {info.figure} base figure, which isn't installed.
          </div>
        {/each}
        {#if otherMissing.length}
          <div class="banner">
            <button class="link" onclick={() => (showMissing = !showMissing)}>
              {otherMissing.length} other referenced file{otherMissing.length === 1 ? ' is' : 's are'} missing {showMissing ? '▴' : '▾'}
            </button>
            {#if showMissing}<ul>{#each otherMissing as f (f)}<li>{f}</li>{/each}</ul>{/if}
          </div>
        {/if}

        {#if L.area === 'assets' && !product}
          <!-- above every view of the assets: the search box stays while its results show, and the
               source menu is there when a source is still empty -->
          <div class="filters row">
            <input type="search" placeholder="Search {plural(L.listed.length, 'product')}" bind:value={L.filter} />
            <select aria-label="Source" value={scope} onchange={(e) => setScope(e.currentTarget.value as LibraryScope)}>
              <option value="all">Everything</option>
              <option value="installed">Installed</option>
              <option value="daz">{dazRoot ? `DAZ library · ${folderName(dazRoot)}` : 'DAZ library (not set)'}</option>
              {#if app.samples.length || app.hdris.length}<option value="samples">Samples</option>{/if}
            </select>
            {#if L.vendors.length > 1}
              <select bind:value={L.vendor} aria-label="Vendor">
                <option value="">Any vendor</option>
                {#each L.vendors as [v, n] (v)}<option value={v}>{v} ({n})</option>{/each}
              </select>
            {/if}
            {#if !L.figureFit && L.fitChoices.length}
              <select bind:value={L.fitChoice} aria-label="Figure">
                <option value="">Any figure</option>
                {#each L.fitChoices as f (fitLabel(f))}
                  <option value={fitLabel(f)}>{generationLabel(f)}</option>
                {/each}
              </select>
            {/if}
            <select aria-label="Order" value={app.settings.librarySort} onchange={(e) => app.updateSettings({ librarySort: e.currentTarget.value as LibrarySort })} title="Installed packages by when they were installed, a DAZ library's products by when their files came to the disk">
              <option value="name">By name</option>
              <option value="newest">Newest first</option>
              <option value="oldest">Oldest first</option>
            </select>
            {#if loading}<span class="spinner" title="Still loading"></span>{:else}<button class="ghost" onclick={() => L.rescan()} title="Read the library folders again, for files added outside the app">Rescan</button>{/if}
          </div>
        {/if}

        {#if L.area === 'recent'}
          {@const recent = resolveRecent(app.settings.libraryRecent, (rel) => L.index.byRel.get(rel.toLowerCase()))}
          <div class="detail">
            <div class="dtext"><h3>Recent</h3></div>
            {#if recent.length}<button onclick={() => app.updateSettings({ libraryRecent: [] })}>Clear</button>{/if}
          </div>
          {#if !recent.length}
            <div class="empty">Pieces and colors you wear show up here.</div>
          {:else}
            {#each recent as row (`${row.entry.rel}\n${row.entry.color ?? ''}`)}
              <button class="src" onclick={() => (row.hit.variant && row.hit.item ? applySwatch(row.hit.item, row.hit.variant) : row.hit.item ? (worn.has(row.entry.rel.toLowerCase()) ? L.open(row.hit.product, '') : pick(row.hit.item)) : undefined)} title={worn.has(row.entry.rel.toLowerCase()) ? 'Wearing: open the product' : undefined}>
                <span class="sname">{row.hit.variant?.name ?? row.hit.item?.name ?? row.hit.product.name}</span>
                <span class="count muted">{row.hit.product.name}</span>
              </button>
            {/each}
          {/if}
        {:else if L.area === 'favorites'}
          <div class="detail">
            <div class="dtext"><h3>Favourites</h3></div>
          </div>
          {#if !L.favorites.length}
            <div class="empty">Products you keep with Favourite on their page show up here.</div>
          {:else}
            <CardGrid items={L.favorites} {scroller} openKey={L.openKey} isOpen={(p) => !!openPiece(p)} tray={productTray}>
              {#snippet card(item, style)}
                <ProductCard product={item} kind="" image={imageOf(item)} {worn} {style} onopen={(p) => L.open(p, '')} onpick={pick} onswatch={applySwatch} onmore={(piece) => (L.openKey = piece.key)} ontakeoff={takeOff} />
              {/snippet}
            </CardGrid>
          {/if}
        {:else if L.area === 'packages'}
          <PackagesList packages={L.packages} missing={L.missing} loading={L.installedLoading} {scope} image={(rel) => L.assetUrl(rel, THUMB_SIZE)} busy={!!install?.running} onopen={openPackage} oncompact={() => compactLibrary()} onuninstall={uninstall} />
        {:else if product}
          <ProductPage
            {product}
            from={L.openedFrom}
            image={imageOf(product, undefined)}
            {scroller}
            {worn}
            openKey={L.openKey}
            figure={L.figureFit}
            showOthers={L.otherFigures}
            favorite={!!productOverride(L.overrides, product.key)?.favorite}
            hidden={!!productOverride(L.overrides, product.key)?.hidden}
            hiddenRels={hiddenFiles(L.overrides, product.key)}
            onback={() => (L.openProduct = '')}
            onuninstall={() => product.pkg && uninstall(product.pkg)}
            onpick={pick}
            onswatch={applySwatch}
            onmore={(item) => (L.openKey = item.key)}
            onclosetray={() => (L.openKey = '')}
            onmove={(item, tab, sub) => L.moveItem(item, tab, sub)}
            onhide={(item) => L.hideItem(item, true)}
            onunhide={(rels) => L.unhideFiles(rels)}
            onattach={(variant, rel) => L.attachVariant(variant, rel)}
            onfavorite={() => L.setProduct(product.key, { favorite: !productOverride(L.overrides, product.key)?.favorite || undefined })}
            onhideproduct={() => L.setProduct(product.key, { hidden: !productOverride(L.overrides, product.key)?.hidden || undefined })}
            ontakeoff={takeOff}
          />
        {:else if scope === 'daz' && !dazRoot}
          <div class="empty">
            Choose your DAZ Studio content library: the folder that contains <b>data</b>, <b>People</b> and <b>Runtime</b>.<br />
            <button class="primary" onclick={chooseLibraryRoot}>Choose folder…</button>
          </div>
        {:else if searching}
          <SearchResults
            products={L.searchResults.products}
            items={L.searchResults.items}
            image={imageOf}
            {scroller}
            onopen={(p) => L.open(p, (L.kind || '') as AssetKind | '')}
            onwear={(found) => (found.variant ? applySwatch(found.item, found.variant) : found.item ? pick(found.item) : L.open(found.product, ''))}
            onclear={() => L.clearFilters()}
          />
        {:else if scope === 'daz' && L.dazInAssets && !loading}
          <div class="empty">
            Everything in this folder is in the installed assets folder inside it, so it's listed under
            <button class="link" onclick={() => setScope('installed')}>Installed</button>.
          </div>
        {:else if !L.grid.length}
          {#if loading}
            <div class="empty">Loading…</div>
          {:else if L.filtered}
            <div class="empty">
              Nothing here matches the search and filters.<br />
              <button onclick={() => L.clearFilters()}>Clear the filters</button>
            </div>
          {:else}
            <div class="empty">
              Nothing here yet.<br />
              <span class="muted">Install product archives you downloaded, or choose the DAZ Studio content library you already have.</span><br />
              {@render installButton()}
              {#if !dazRoot}<button onclick={chooseLibraryRoot}>Choose DAZ library folder…</button>{/if}
            </div>
          {/if}
        {:else}
          {#if L.kind && L.subs.length}
            <div class="chips row" role="group" aria-label="Within {L.kind}">
              <button class="chip" class:on={L.sub === ''} onclick={() => (L.sub = '')}>All</button>
              {#each L.subs as [s, n] (s)}
                <button class="chip" class:on={L.sub === s} onclick={() => (L.sub = s)}>{s} <span class="muted">{n.toLocaleString()}</span></button>
              {/each}
            </div>
          {/if}
          <CardGrid items={L.grid} {scroller} openKey={L.openKey} isOpen={(p) => !!openPiece(p)} tray={productTray} onclear={L.filtered ? () => L.clearFilters() : undefined}>
            {#snippet card(item, style)}
              <ProductCard
                product={item}
                kind={(L.kind || '') as AssetKind | ''}
                image={imageOf(item)}
                {worn}
                open={item.items.some((piece) => piece.key === L.openKey)}
                {style}
                hit={variantHit}
                onopen={(p) => L.open(p, (L.kind || '') as AssetKind | '')}
                onpick={pick}
                onswatch={applySwatch}
                onmore={(piece) => (L.openKey = piece.key)}
                ontakeoff={takeOff}
              />
            {/snippet}
          </CardGrid>
        {/if}
      </section>
    </div>
  </div>
</div>

<style>
  .backdrop {
    position: fixed;
    inset: 0;
    background: rgb(0 0 0 / 0.5);
    display: grid;
    place-items: center;
    z-index: 40;
  }

  .panel {
    width: min(1280px, 94vw);
    height: min(860px, 90vh);
    background: var(--panel);
    border: 1px solid var(--line-2);
    border-radius: 14px;
    display: grid;
    grid-template-rows: auto 1fr;
    overflow: hidden;
    box-shadow: var(--shadow-2);
    animation: rise-in 0.16s var(--ease);
  }

  .badge-icon {
    display: grid;
    place-items: center;
    width: 28px;
    height: 28px;
    border-radius: 8px;
    color: var(--accent);
    background: var(--accent-soft);
  }

  /* focused only to hold the keyboard when nothing in it can take the focus */
  .panel:focus {
    outline: none;
  }

  header {
    padding: 10px 14px 10px 16px;
    border-bottom: 1px solid var(--line);
  }

  h2, h3 { font-size: 15px; margin: 0; }
  .grow { flex: 1; }

  .body {
    display: grid;
    grid-template-columns: 280px 1fr;
    min-height: 0;
  }

  aside {
    border-right: 1px solid var(--line);
    overflow: auto;
    padding: 8px;
    display: grid;
    gap: 2px;
    align-content: start;
  }

  .src {
    display: flex;
    align-items: center;
    gap: 8px;
    padding: 7px 8px;
    text-align: left;
    background: transparent;
    border-color: transparent;
  }

  .src:hover:not(:disabled) { background: var(--panel-2); border-color: transparent; }
  .src.on { background: var(--accent-soft); border-color: transparent; box-shadow: inset 2px 0 0 var(--accent); }
  .sname { flex: 1; }
  .group { font-size: 11px; font-weight: 600; padding: 8px 8px 2px; }
  .count { font-size: 11px; font-variant-numeric: tabular-nums; }

  section {
    display: flex;
    flex-direction: column;
    min-height: 0;
    min-width: 0;
    overflow: auto;
    padding: 12px 14px 14px;
    gap: 10px;
  }

  section > :global(*) { flex: none; }

  .install { border: 1px solid var(--line); border-radius: var(--radius); padding: 8px 10px; background: var(--bg); }
  .install.running { border-color: var(--accent-2); }
  .log { margin-top: 4px; font-size: 12px; overflow-wrap: anywhere; }

  .spinner {
    flex: none; width: 12px; height: 12px;
    border: 2px solid var(--line); border-top-color: var(--accent); border-radius: 50%;
    animation: spin 0.8s linear infinite;
  }
  @keyframes spin { to { transform: rotate(360deg); } }

  .warn { color: var(--warn); }
  .err { color: var(--error); }
  .detail { display: flex; gap: 12px; align-items: center; min-height: 40px; }
  .dtext { flex: 1; display: grid; gap: 3px; min-width: 0; }

  .banner {
    border: 1px solid color-mix(in srgb, var(--warn) 50%, transparent);
    background: color-mix(in srgb, var(--warn) 10%, transparent);
    border-radius: var(--radius);
    padding: 8px 10px;
    font-size: 12px;
    line-height: 1.45;
  }
  .banner.info { border-color: color-mix(in srgb, var(--accent) 45%, transparent); background: color-mix(in srgb, var(--accent) 9%, transparent); }
  .banner.error { border-color: color-mix(in srgb, var(--error) 50%, transparent); background: color-mix(in srgb, var(--error) 10%, transparent); }
  .banner ul { margin: 6px 0 0; padding-left: 18px; max-height: 160px; overflow: auto; }

  button.link { background: none; border: none; padding: 0; color: var(--warn); text-decoration: underline; }
  .filters input { flex: 1; }
  .chip { padding: 3px 9px; border-radius: 999px; font-size: 12px; }
  .util { display: flex; align-items: center; gap: 8px; margin: 10px 6px 4px; font-size: 12px; color: var(--muted); }
  .packages { margin-top: 8px; }
  .empty { padding: 40px 20px; text-align: center; line-height: 1.6; }
  .empty button { margin: 10px 4px 0; }
</style>
