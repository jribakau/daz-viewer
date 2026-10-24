<script lang="ts">
  import { untrack } from 'svelte'
  import { ask } from '@tauri-apps/plugin-dialog'
  import { app } from '../lib/state/app.svelte'
  import { native } from '../lib/state/native.svelte'
  import { library as L, type Entry, type LibraryScope } from '../lib/state/library.svelte'
  import { uninstallAsset, extOf, type AssetPackage } from '../lib/ipc'
  import { loadLibraryItem, loadPath, chooseLibraryRoot, pickArchivesToInstall, pickFolderToInstall, assetsChanged } from '../lib/actions'
  import { baseProductFor, productsFor } from '../lib/products'
  import { fitColumns, placedWindow, rowTop } from './virtualGrid'
  import { matchesTerms, searchTerms } from '../lib/libraryText'
  import { SUBS, TABS, type AssetKind } from '../lib/libraryKinds'

  // The grid renders only the rows in view (virtualGrid.ts): a DAZ library lists tens of thousands
  // of items. Its columns are set here rather than by CSS auto-fill, so both agree on the count.
  const CARD_MIN = 120
  const GAP = 10
  /** The color tray inserted under the open card's row. */
  const TRAY = 96

  let showMissing = $state(false)

  // reloads only what changed while the window was closed: installs, uninstalls, the DAZ library folder
  $effect(() => {
    void app.assetsVersion
    void app.settings.dazLibraryRoot
    untrack(() => L.refresh())
  })

  const scope = $derived(app.libraryScope)
  const pkg = $derived(scope.startsWith('pkg:') ? (L.packages.find((p) => `pkg:${p.id}` === scope) ?? null) : null)
  const dazRoot = $derived(app.settings.dazLibraryRoot)

  // color presets hang off the piece they recolor, so the grid lists cards
  const scoped = $derived.by(() => {
    const all = L.cards
    if (scope === 'all') return all
    if (scope === 'installed') return all.filter((e) => e.source === 'installed')
    if (scope === 'daz') return all.filter((e) => e.source === 'daz')
    if (scope === 'samples') return all.filter((e) => e.source === 'sample')
    return all.filter((e) => e.pkg === pkg)
  })

  const loading = $derived(
    scope === 'daz' ? L.dazLoading : scope === 'samples' ? false : scope === 'all' ? L.installedLoading || L.dazLoading : L.installedLoading,
  )
  const errors = $derived(
    [scope !== 'daz' && scope !== 'samples' ? L.installedError : null, scope === 'all' || scope === 'daz' ? L.dazError : null].filter(
      (e): e is string => !!e,
    ),
  )

  const figures = $derived([...new Set(scoped.map((e) => e.figure).filter(Boolean))].sort())
  const terms = $derived(searchTerms(L.filter))
  const searched = (e: Entry) => !terms.length || matchesTerms(e.haystack, terms) || e.variants.some((v) => matchesTerms(v.haystack, terms))
  const tabCounts = $derived.by(() => {
    const counts = new Map<string, number>()
    for (const e of scoped) {
      if ((L.figure && e.figure !== L.figure) || (!L.showUtilities && e.isUtility)) continue
      counts.set(e.kind, (counts.get(e.kind) ?? 0) + 1)
    }
    return counts
  })
  const tabs = $derived(TABS.filter((t) => (t.id === 'utilities' ? L.showUtilities : true) && (tabCounts.get(t.id) ?? 0) > 0))
  const allCount = $derived([...tabCounts.values()].reduce((n, c) => n + c, 0))

  // the open tab, before the sub-chip narrows it, so every chip keeps its count
  const inTab = $derived(scoped.filter((e) => (!L.figure || e.figure === L.figure) && (L.showUtilities || !e.isUtility) && (!L.kind || e.kind === L.kind) && searched(e)))
  const subs = $derived.by(() => {
    const counts = new Map<string, number>()
    for (const e of inTab) if (e.sub) counts.set(e.sub, (counts.get(e.sub) ?? 0) + 1)
    const order = (L.kind && SUBS[L.kind as AssetKind]) || []
    return [...counts].sort((a, b) => (order.indexOf(a[0]) < 0 ? 99 : order.indexOf(a[0])) - (order.indexOf(b[0]) < 0 ? 99 : order.indexOf(b[0])) || a[0].localeCompare(b[0]))
  })
  const shown = $derived(L.sub ? inTab.filter((e) => e.sub === L.sub) : inTab)

  let scroller = $state<HTMLElement>()
  let grid = $state<HTMLElement>()
  let gridWidth = $state(0)
  /** A card's height plus the gap, measured from a rendered card (cards are all one height). */
  let pitch = $state(0)
  /** How far the viewport's top is below the grid's top edge. */
  let top = $state(0)
  let viewHeight = $state(0)
  const columns = $derived(fitColumns(gridWidth, CARD_MIN, GAP))
  // until a card has been measured: square thumbnail, two lines of text, and the swatch row
  const estimate = $derived((gridWidth - (columns - 1) * GAP) / columns + 96 + GAP)
  const rowPitch = $derived(pitch || estimate)
  const openIndex = $derived(shown.findIndex((e) => e.key === L.openKey))
  const openCard = $derived(openIndex >= 0 ? shown[openIndex] : null)
  const tray = $derived(openCard && openCard.variants.length ? { afterRow: Math.floor(openIndex / columns), height: TRAY } : undefined)
  const win = $derived(placedWindow(shown.length, columns, rowPitch, top, viewHeight, tray))

  /** Cards are positioned, so a tray can sit under one row and push the rows below it down. */
  function cardStyle(index: number): string {
    const col = index % columns
    const width = `((100% - ${(columns - 1) * GAP}px) / ${columns})`
    return `top:${rowTop(Math.floor(index / columns), rowPitch, tray)}px;left:calc(${col} * (${width} + ${GAP}px));width:calc(${width})`
  }

  function measure() {
    if (!scroller || !grid) return
    top = scroller.getBoundingClientRect().top - grid.getBoundingClientRect().top
    viewHeight = scroller.clientHeight
    gridWidth = grid.clientWidth
    const card = grid.querySelector<HTMLElement>('.item')
    if (card) pitch = card.offsetHeight + GAP
  }

  $effect(() => {
    const s = scroller
    const g = grid
    if (!s || !g) return
    // the grid resizes with the window and when its rows change; the section when banners come and go
    const ro = new ResizeObserver(measure)
    ro.observe(s)
    ro.observe(g)
    s.addEventListener('scroll', measure, { passive: true })
    measure()
    return () => {
      ro.disconnect()
      s.removeEventListener('scroll', measure)
    }
  })

  // a new search or filter starts at the top of its results
  $effect(() => {
    void [L.filter, L.figure, L.kind, L.sub, scope, L.area]
    untrack(() => scroller?.scrollTo({ top: 0 }))
  })

  // a package that was uninstalled falls back to the installed list
  $effect(() => {
    if (scope.startsWith('pkg:') && !pkg && !L.installedLoading) app.libraryScope = 'installed'
  })

  // filters that match nothing in the new scope fall back to "All"; not mid-scan, while the list is still filling
  $effect(() => {
    if (loading) return
    if (L.figure && !figures.includes(L.figure)) L.figure = ''
    if (L.sub && !subs.some(([s]) => s === L.sub)) L.sub = ''
    if (!L.showUtilities && L.kind === 'utilities') L.kind = ''
  })

  /** Missing base figures across the packages in view, with the product that provides each. */
  const neededBases = $derived.by(() => {
    const out = new Map<string, { figure: string; packages: Set<string> }>()
    const pkgs = pkg ? [pkg] : scope === 'all' || scope === 'installed' ? L.packages : []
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
  const otherMissing = $derived(pkg ? (L.missing[pkg.id] ?? []).filter((f) => !baseProductFor(f)) : [])

  function setScope(s: LibraryScope) {
    app.libraryScope = s
    L.area = 'assets'
    showMissing = false
  }

  function showKind(kind: string) {
    L.area = 'assets'
    L.kind = kind
    L.sub = ''
  }

  // the figure being dressed (one with a skeleton): its clothing, hair and anatomy are what the list shows first
  const wardrobe = $derived.by(() => {
    const scene = native.topics.scene as { figure?: string; name?: string } | undefined
    return scene?.figure && native.posable ? { id: scene.figure, name: scene.name || 'the figure', folder: app.figureFolder } : null
  })
  $effect(() => {
    const w = wardrobe
    untrack(() => {
      if (!w || L.dressing === w.id) return
      L.dressing = w.id
      if (w.folder && (L.entries.some((e) => e.figure === w.folder) || L.dazLoading || L.installedLoading)) L.figure = w.folder
    })
  })
  const worn = $derived.by(() => {
    const items = (native.topics.wardrobe as { items?: Record<string, { rel?: string }> } | undefined)?.items ?? {}
    return new Set(Object.values(items).map((i) => i.rel?.toLowerCase()).filter(Boolean))
  })

  function warnMissing(e: Entry) {
    const bases = e.pkg ? productsFor(L.missing[e.pkg.id] ?? []) : []
    if (bases.length) app.notify(`${e.pkg!.name} needs ${bases.join(' and ')}, which isn't installed`, 'warn', 8000)
  }

  async function pick(e: Entry, ev?: MouseEvent) {
    // a piece with colors stays open, so one of them can be chosen; anything else closes
    if (e.variants.length && !ev?.shiftKey) L.openKey = e.key
    else app.libraryOpen = false
    if (e.source === 'sample') return loadPath(e.path)
    warnMissing(e)
    // Shift+click opens it on its own instead of putting it on the figure
    await loadLibraryItem(e.path, { replace: !!ev?.shiftKey })
  }

  /** Wears the piece when it isn't on yet, then applies the color. The wear finishes first, or the color has nothing to land on. */
  async function applySwatch(card: Entry, variant: Entry, ev: MouseEvent) {
    ev.stopPropagation()
    app.libraryOpen = false
    warnMissing(card)
    try {
      if (!worn.has(card.path.toLowerCase())) {
        const answer = await native.cmd<{ job?: number }>('load', { rel: card.path })
        if (answer?.job !== undefined) await native.waitJob(answer.job)
      }
      await loadLibraryItem(variant.path)
    } catch (e) {
      app.notify(`Could not apply ${variant.name}: ${(e as Error).message ?? e}`, 'error', 8000)
    }
  }

  async function uninstall(p: AssetPackage) {
    const ok = await ask(`Remove ${p.name} and its ${p.fileCount} files from the library?`, { title: 'Uninstall', kind: 'warning', okLabel: 'Uninstall' })
    if (!ok) return
    try {
      await uninstallAsset(p.id)
      setScope('installed')
      app.notify(`Removed ${p.name}`)
    } catch (e) {
      app.notify(`Could not remove ${p.name}: ${(e as Error).message ?? e}`, 'error', 10000)
    } finally {
      assetsChanged()
    }
  }

  const plural = (n: number, word: string) => `${n.toLocaleString()} ${word}${n === 1 ? '' : 's'}`
  const fmtDate = (iso: string) => (iso ? new Date(iso).toLocaleDateString(undefined, { year: 'numeric', month: 'short', day: 'numeric' }) : '')
  const folderName = (path: string) => path.replace(/[\\/]+$/, '').split(/[\\/]/).pop() ?? path
  const sourceOf = (e: Entry) => e.pkg?.name ?? (e.source === 'daz' ? 'DAZ library' : 'Samples')
  const variantHit = (v: Entry) => terms.length > 0 && matchesTerms(v.haystack, terms)
  const close = () => (app.libraryOpen = false)
  const install = $derived(app.install)
</script>

<div class="backdrop" role="presentation" onclick={(e) => e.target === e.currentTarget && close()}>
  <div class="panel" role="dialog" aria-label="Library">
    <header class="row">
      <h2>Library</h2>
      <div class="grow"></div>
      <button class="primary" onclick={pickArchivesToInstall} disabled={install?.running}>Install archives…</button>
      <button onclick={pickFolderToInstall} disabled={install?.running} title="Install every archive in a folder, or a folder laid out like a DAZ library">Install folder…</button>
      <button class="ghost" onclick={close} aria-label="Close">✕</button>
    </header>

    <div class="body">
      <aside>
        <button class="src" class:on={L.area === 'assets' && L.kind === ''} onclick={() => showKind('')}>
          <span class="sname">All</span>
          <span class="count muted">{allCount.toLocaleString()}</span>
        </button>
        {#each tabs as t (t.id)}
          <button class="src" class:on={L.area === 'assets' && L.kind === t.id} onclick={() => showKind(t.id)}>
            <span class="sname">{t.label}</span>
            <span class="count muted">{(tabCounts.get(t.id) ?? 0).toLocaleString()}</span>
          </button>
        {/each}
        <label class="util">
          <input type="checkbox" bind:checked={L.showUtilities} />
          Show utilities
        </label>
        <button class="src packages" class:on={L.area === 'packages'} onclick={() => (L.area = 'packages')}>
          <span class="sname">Packages</span>
          {#if L.installedLoading && !L.packages.length}
            <span class="spinner" aria-label="Loading"></span>
          {:else}
            <span class="count muted">{L.packages.length}</span>
          {/if}
        </button>
      </aside>

      <section bind:this={scroller}>
        {#if install}
          <div class="install" class:running={install.running}>
            <div class="row">
              <b>{install.running ? 'Installing…' : 'Install finished'}</b>
              {#if install.running}<span class="spinner" aria-hidden="true"></span>{/if}
              <div class="grow"></div>
              {#if !install.running}<button class="ghost" onclick={() => (app.install = null)}>Dismiss</button>{/if}
            </div>
            {#if install.running}
              <div class="muted log">{install.lines.at(-1) ?? 'Starting'}</div>
            {:else if install.summary}
              {@const s = install.summary}
              <div class="log">
                Installed {plural(s.installed.length, 'package')}, {plural(s.installed.reduce((n, i) => n + i.files, 0), 'file')}.
                {#if s.alreadyInstalled.length}<br /><span class="muted">Already installed: {s.alreadyInstalled.join(', ')}</span>{/if}
                {#if s.skipped.length}<br /><span class="muted">Skipped {plural(s.skipped.length, 'file')} that aren't content (promo images, UV templates, readmes).</span>{/if}
                {#each s.warnings as w (w)}<br /><span class="warn">{w}</span>{/each}
                {#each s.failed as f (f)}<br /><span class="err">{f}</span>{/each}
              </div>
              {#if s.alreadyInstalled.length && !s.installed.length}
                <p class="muted small">To reinstall, uninstall the package first.</p>
              {/if}
            {/if}
          </div>
        {/if}

        <div class="detail">
          {#if L.area === 'packages'}
            <div class="dtext">
              <h3>Packages</h3>
              <span class="muted small path" title={L.assetsDir}>{plural(L.packages.length, 'package')} in {L.assetsDir || 'the assets folder'}. Choose one to browse it by type.</span>
            </div>
          {:else if pkg}
            {#if pkg.image}<img src={L.assetUrl(pkg.image)} alt="" />{/if}
            <div class="dtext">
              <h3>{pkg.name}</h3>
              <span class="muted small">
                {#if pkg.sku}SKU {pkg.sku} · {/if}{plural(pkg.fileCount, 'file')} · installed {fmtDate(pkg.installedAt)}
              </span>
              <span class="muted small path" title={pkg.source}>{pkg.source}</span>
            </div>
            <button class="danger" onclick={() => uninstall(pkg)} disabled={install?.running}>Uninstall</button>
          {:else if scope === 'daz'}
            <div class="dtext">
              <h3>DAZ library{dazRoot ? ` · ${folderName(dazRoot)}` : ''}</h3>
              <span class="muted small path" title={dazRoot}>{dazRoot ?? 'A DAZ Studio content folder on disk, read in place'}</span>
            </div>
            <button onclick={chooseLibraryRoot}>{dazRoot ? 'Change…' : 'Choose folder…'}</button>
            {#if dazRoot}<button onclick={() => L.loadDaz(true)} disabled={L.dazLoading}>Rescan</button>{/if}
          {:else if scope === 'installed'}
            <div class="dtext">
              <h3>Installed packages</h3>
              <span class="muted small path" title={L.assetsDir}>{plural(L.packages.length, 'package')} in {L.assetsDir || 'the assets folder'}</span>
            </div>
          {:else if scope === 'samples'}
            <div class="dtext">
              <h3>Samples</h3>
              <span class="muted small">Test models and HDRIs downloaded by <code>pnpm samples</code></span>
            </div>
          {:else}
            <div class="dtext">
              <h3>Everything</h3>
              <span class="muted small">Installed packages, the DAZ library{L.counts.sample ? ' and samples' : ''} in one list</span>
            </div>
          {/if}
        </div>

        {#if wardrobe && scope !== 'samples'}
          <div class="banner info">
            <b>Dressing {wardrobe.name}.</b>
            Clothing, hair, anatomy and props go on the figure, fitted to its shape and pose; click a worn item again to take it off.
            A piece's colors are the swatches on its card. <span class="muted">Shift+click opens an item on its own.</span>
          </div>
        {/if}
        {#each errors as err (err)}
          <div class="banner error">{err}</div>
        {/each}
        {#each neededBases as [product, info] (product)}
          <div class="banner">
            <b>Needs {product}.</b>
            {#if pkg}This package uses{:else}{info.packages.size} package{info.packages.size === 1 ? '' : 's'} use{/if} the {info.figure} base figure, which isn't installed, so
            {pkg ? 'its items' : 'they'} won't load. {product} is free from DAZ 3D: install its archive here, or set the
            <button class="link" onclick={() => setScope('daz')}>DAZ library</button> to a folder that already has it.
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

        {#if L.area === 'packages'}
          {#if !L.packages.length}
            <div class="empty">
              {#if L.installedLoading}
                Loading…
              {:else}
                <b>No packages installed yet.</b><br />
                Press <b>Install archives…</b> or drop .zip, .rar or .7z product archives onto the window.
              {/if}
            </div>
          {:else}
            <div class="packages-list">
              {#each L.packages as p (p.id)}
                <button class="pkg" class:on={scope === `pkg:${p.id}`} onclick={() => setScope(`pkg:${p.id}`)} title={p.source}>
                  {#if p.image}
                    <img class="pimg" src={L.assetUrl(p.image)} alt="" loading="lazy" />
                  {:else}
                    <div class="pimg">{p.name.slice(0, 2)}</div>
                  {/if}
                  <div class="ptext">
                    <span class="pname">{p.name}</span>
                    <span class="muted small">
                      {plural(p.items.length, 'item')} · {plural(p.fileCount, 'file')}
                      {#if L.missing[p.id]?.length}<span class="warn-dot" title="Needs content that isn't installed">●</span>{/if}
                    </span>
                  </div>
                </button>
              {/each}
            </div>
          {/if}
        {:else if scope === 'daz' && !dazRoot}
          <div class="empty">
            Choose your DAZ Studio content library: the folder that contains <b>data</b>, <b>People</b> and <b>Runtime</b>.<br />
            Its figures, clothing, hair and poses show up here alongside installed packages, and DAZ files resolve against it.<br />
            <button class="primary" onclick={chooseLibraryRoot}>Choose folder…</button>
          </div>
        {:else if !scoped.length}
          {#if loading}
            <div class="empty">{scope === 'daz' ? 'Scanning the DAZ library…' : 'Loading…'}</div>
          {:else if errors.length}
            <!-- the banners above say what went wrong -->
          {:else if scope === 'daz' && L.dazInAssets}
            <div class="empty">
              Everything in this folder is in the installed assets folder inside it, so it's listed under
              <button class="link" onclick={() => setScope('installed')}>Installed</button>.<br />
              <span class="muted">Point the DAZ library at a DAZ Studio content folder elsewhere to browse that too.</span>
            </div>
          {:else if scope === 'daz'}
            <div class="empty">
              No .duf files found in this folder.<br />
              Install <b>Genesis 9 Starter Essentials</b> into it with DAZ Central or Daz Install Manager, then press Rescan.
            </div>
          {:else}
            <div class="empty">
              <b>{scope === 'all' ? 'The library is empty.' : 'No packages installed yet.'}</b><br />
              Press <b>Install archives…</b> or drop .zip, .rar or .7z product archives onto the window.<br />
              <span class="muted">DAZ store downloads, Install Manager packages and bundles with archives nested inside all work.</span>
              {#if scope === 'all' && !dazRoot}<br />Or <button class="link" onclick={() => setScope('daz')}>use an existing DAZ library folder</button>.{/if}
            </div>
          {/if}
        {:else}
          <div class="filters row">
            <input type="search" placeholder="Search {plural(L.kind ? (tabCounts.get(L.kind) ?? 0) : allCount, 'item')}" bind:value={L.filter} />
            <select
              aria-label="Source"
              value={scope}
              onchange={(e) => setScope(e.currentTarget.value as LibraryScope)}
            >
              <option value="all">Everything</option>
              <option value="installed">Installed</option>
              <option value="daz">{dazRoot ? 'DAZ library' : 'DAZ library (not set)'}</option>
              {#if L.counts.sample}<option value="samples">Samples</option>{/if}
              {#if pkg}<option value={scope}>{pkg.name}</option>{/if}
            </select>
            {#if figures.length > 1}
              <select bind:value={L.figure} aria-label="Figure">
                <option value="">All figures</option>
                {#each figures as f (f)}<option value={f}>{f}</option>{/each}
              </select>
            {/if}
            {#if loading}<span class="spinner" title="Still loading"></span>{/if}
          </div>
          {#if L.kind && subs.length}
            <div class="chips row" role="group" aria-label="Within {L.kind}">
              <button class="chip" class:on={L.sub === ''} onclick={() => (L.sub = '')}>All</button>
              {#each subs as [s, n] (s)}
                <button class="chip" class:on={L.sub === s} onclick={() => (L.sub = s)}>{s} <span class="muted">{n.toLocaleString()}</span></button>
              {/each}
            </div>
          {/if}
          <div class="grid" bind:this={grid} style:height="{win.span}px">
            {#each shown.slice(win.start, win.end) as e, i (e.key)}
              <div class="item" class:worn={worn.has(e.path.toLowerCase())} class:open={e.key === L.openKey} style={cardStyle(win.start + i)}>
                <button class="main" onclick={(ev) => pick(e, ev)} title={`${e.name}
${sourceOf(e)}
${e.path}${e.variants.length ? `\n${e.variants.length} colors` : ''}`}>
                  {#if worn.has(e.path.toLowerCase())}<span class="badge">Wearing</span>{/if}
                  {#if e.thumb}
                    <img src={e.thumb} alt="" loading="lazy" decoding="async" />
                  {:else}
                    <div class="noimg">{extOf(e.path).toUpperCase()}</div>
                  {/if}
                  <span class="name">{e.name}</span>
                  <span class="cat muted">{e.label}</span>
                </button>
                <div class="swatches">
                  {#each e.variants.slice(0, 5) as v (v.key)}
                    <button class="dot" class:hit={variantHit(v)} title={v.name} onclick={(ev) => applySwatch(e, v, ev)}>
                      {#if v.thumb}<img src={v.thumb} alt="" loading="lazy" />{:else}<i></i>{/if}
                    </button>
                  {/each}
                  {#if e.variants.length > 5}
                    <button class="more" title="All colors" onclick={(ev) => { ev.stopPropagation(); L.openKey = e.key }}>+{e.variants.length - 5}</button>
                  {/if}
                </div>
              </div>
            {/each}
            {#if openCard && tray}
              <div class="tray" style:top="{rowTop(tray.afterRow, rowPitch) + rowPitch - GAP}px">
                {#each openCard.variants as v (v.key)}
                  <button class="swatch" class:hit={variantHit(v)} onclick={(ev) => applySwatch(openCard, v, ev)} title={v.name}>
                    {#if v.thumb}<img src={v.thumb} alt="" />{:else}<i></i>{/if}
                    <span>{v.name}</span>
                  </button>
                {/each}
              </div>
            {/if}
            {#if !shown.length}<p class="muted none">Nothing matches.</p>{/if}
          </div>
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
    border: 1px solid var(--line);
    border-radius: 10px;
    display: grid;
    grid-template-rows: auto 1fr;
    overflow: hidden;
    box-shadow: 0 20px 60px rgb(0 0 0 / 0.5);
  }

  header {
    padding: 10px 14px;
    border-bottom: 1px solid var(--line);
  }

  h2,
  h3 {
    font-size: 15px;
    margin: 0;
  }

  .grow {
    flex: 1;
  }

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

  .src,
  .pkg {
    text-align: left;
    white-space: normal;
    background: transparent;
    border-color: transparent;
  }

  .src {
    display: flex;
    align-items: center;
    gap: 8px;
    padding: 7px 8px;
  }

  .sname {
    flex: 1;
  }

  .count {
    font-size: 11px;
    font-variant-numeric: tabular-nums;
  }

  .pkg {
    display: grid;
    grid-template-columns: 44px 1fr;
    gap: 8px;
    align-items: center;
    padding: 5px;
  }

  .src.on,
  .pkg.on {
    background: var(--panel-2);
    border-color: var(--accent-2);
  }

  .pimg {
    width: 44px;
    height: 44px;
    object-fit: cover;
    border-radius: 4px;
    background: var(--bg);
    display: grid;
    place-content: center;
    color: var(--muted);
    font-size: 11px;
  }

  .ptext {
    display: grid;
    min-width: 0;
  }

  .pname {
    font-size: 12px;
    line-height: 1.25;
    overflow: hidden;
    display: -webkit-box;
    -webkit-line-clamp: 2;
    line-clamp: 2;
    -webkit-box-orient: vertical;
  }

  .small {
    font-size: 11px;
  }

  .warn-dot {
    color: var(--warn);
    margin-left: 4px;
  }

  section {
    display: flex;
    flex-direction: column;
    min-height: 0;
    min-width: 0;
    overflow: auto;
    padding: 12px 14px 14px;
    gap: 10px;
  }

  /* the section scrolls; its children keep their height instead of shrinking to fit */
  section > :global(*) {
    flex: none;
  }

  .install {
    border: 1px solid var(--line);
    border-radius: var(--radius);
    padding: 8px 10px;
    background: var(--bg);
  }

  .install.running {
    border-color: var(--accent-2);
  }

  .log {
    margin-top: 4px;
    font-size: 12px;
    overflow-wrap: anywhere;
  }

  .spinner {
    flex: none;
    width: 12px;
    height: 12px;
    border: 2px solid var(--line);
    border-top-color: var(--accent);
    border-radius: 50%;
    animation: spin 0.8s linear infinite;
  }

  @keyframes spin {
    to {
      transform: rotate(360deg);
    }
  }

  .warn {
    color: var(--warn);
  }

  .err {
    color: var(--error);
  }

  .detail {
    display: flex;
    gap: 12px;
    align-items: center;
    min-height: 40px;
  }

  .detail img {
    width: 96px;
    height: 96px;
    object-fit: cover;
    border-radius: 6px;
    background: var(--bg);
  }

  .dtext {
    flex: 1;
    display: grid;
    gap: 3px;
    min-width: 0;
  }

  .path {
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }

  button.danger:hover:not(:disabled) {
    border-color: var(--error);
    color: var(--error);
  }

  .banner {
    border: 1px solid color-mix(in srgb, var(--warn) 50%, transparent);
    background: color-mix(in srgb, var(--warn) 10%, transparent);
    border-radius: var(--radius);
    padding: 8px 10px;
    font-size: 12px;
    line-height: 1.45;
  }

  .banner.info {
    border-color: color-mix(in srgb, var(--accent) 45%, transparent);
    background: color-mix(in srgb, var(--accent) 9%, transparent);
  }

  .banner.error {
    border-color: color-mix(in srgb, var(--error) 50%, transparent);
    background: color-mix(in srgb, var(--error) 10%, transparent);
  }

  .banner ul {
    margin: 6px 0 0;
    padding-left: 18px;
    max-height: 160px;
    overflow: auto;
    overflow-wrap: anywhere;
  }

  button.link {
    background: none;
    border: none;
    padding: 0;
    color: var(--warn);
    text-decoration: underline;
  }

  .empty button.link {
    color: var(--accent);
  }

  .empty button.primary {
    margin-top: 12px;
  }

  .filters input {
    flex: 1;
  }

  .chips {
    flex-wrap: wrap;
    gap: 4px;
  }

  .chip {
    padding: 3px 9px;
    border-radius: 999px;
    font-size: 12px;
  }

  .chip.on {
    background: var(--accent-2);
    border-color: var(--accent-2);
    color: white;
  }

  .chip.on .muted {
    color: rgb(255 255 255 / 0.75);
  }

  .util {
    display: flex;
    align-items: center;
    gap: 8px;
    margin: 10px 6px 4px;
    font-size: 12px;
    color: var(--muted);
  }

  .packages {
    margin-top: 8px;
  }

  .packages-list {
    display: grid;
    gap: 4px;
  }

  .grid {
    position: relative;
  }

  .item {
    position: absolute;
    display: grid;
    gap: 4px;
  }

  .main {
    position: relative;
    display: grid;
    gap: 4px;
    padding: 6px;
    text-align: left;
    white-space: normal;
    background: transparent;
    border-color: transparent;
  }

  .item.open .main,
  .item:hover .main {
    border-color: var(--line);
  }

  .item.worn .main {
    border-color: var(--accent);
  }

  .swatches {
    display: flex;
    align-items: center;
    gap: 4px;
    min-height: 22px;
    padding: 0 6px;
  }

  .dot,
  .swatch i,
  .dot i {
    width: 18px;
    height: 18px;
    border-radius: 50%;
    background: var(--bg);
    border: 1px solid var(--line);
    padding: 0;
    overflow: hidden;
    flex: none;
  }

  .dot img,
  .swatch img {
    width: 100%;
    height: 100%;
    object-fit: cover;
    display: block;
  }

  .dot.hit,
  .swatch.hit {
    outline: 2px solid var(--accent);
  }

  .more {
    padding: 0 4px;
    font-size: 11px;
    color: var(--muted);
    background: none;
    border: none;
  }

  .tray {
    position: absolute;
    left: 0;
    right: 0;
    display: flex;
    gap: 6px;
    overflow-x: auto;
    padding: 6px;
    border: 1px solid var(--line);
    border-radius: 6px;
    background: var(--bg);
  }

  .swatch {
    display: grid;
    justify-items: center;
    gap: 3px;
    width: 72px;
    flex: none;
    padding: 4px;
    background: transparent;
    text-align: center;
  }

  .swatch img,
  .swatch i {
    width: 48px;
    height: 48px;
    border-radius: 4px;
  }

  .swatch span {
    font-size: 10px;
    line-height: 1.2;
    max-width: 100%;
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }

  .none {
    position: absolute;
    top: 0;
  }

  .badge {
    position: absolute;
    top: 10px;
    left: 10px;
    padding: 1px 6px;
    border-radius: 4px;
    font-size: 11px;
    background: var(--accent);
    color: #fff;
  }

  .main img,
  .noimg {
    width: 100%;
    aspect-ratio: 1;
    object-fit: cover;
    border-radius: 4px;
    background: var(--bg);
  }

  .noimg {
    display: grid;
    place-content: center;
    color: var(--muted);
  }

  .name {
    font-size: 12px;
    line-height: 1.25;
    /* two lines at most, and room for two always: the virtual grid needs every card one height */
    display: -webkit-box;
    -webkit-box-orient: vertical;
    -webkit-line-clamp: 2;
    line-clamp: 2;
    overflow: hidden;
    overflow-wrap: anywhere;
    height: 2.5em;
  }

  .cat {
    font-size: 10px;
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }

  .empty {
    padding: 40px 20px;
    text-align: center;
    line-height: 1.6;
  }
</style>
