<script lang="ts">
  import { untrack } from 'svelte'
  import { ask } from '@tauri-apps/plugin-dialog'
  import { app } from '../lib/state/app.svelte'
  import { native } from '../lib/state/native.svelte'
  import { library as L, type Entry, type LibraryScope } from '../lib/state/library.svelte'
  import { uninstallAsset, extOf, type AssetPackage } from '../lib/ipc'
  import { loadLibraryItem, loadPath, chooseLibraryRoot, pickArchivesToInstall, pickFolderToInstall, assetsChanged } from '../lib/actions'
  import { baseProductFor, productsFor } from '../lib/products'
  import { fitColumns, gridWindow } from './virtualGrid'
  import { matchesTerms, searchTerms } from '../lib/libraryText'

  // The grid renders only the rows in view (virtualGrid.ts): a DAZ library lists tens of thousands
  // of items. Its columns are set here rather than by CSS auto-fill, so both agree on the count.
  const CARD_MIN = 120
  const GAP = 10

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

  const scoped = $derived.by(() => {
    const all = L.entries
    if (scope === 'all') return all
    if (scope === 'installed') return all.filter((e) => e.kind === 'installed')
    if (scope === 'daz') return all.filter((e) => e.kind === 'daz')
    if (scope === 'samples') return all.filter((e) => e.kind === 'sample')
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
  const categories = $derived.by(() => {
    const counts = new Map<string, number>()
    for (const e of scoped) if (!L.figure || e.figure === L.figure) counts.set(e.category, (counts.get(e.category) ?? 0) + 1)
    return [...counts].sort((a, b) => a[0].localeCompare(b[0]))
  })

  const shown = $derived.by(() => {
    // every word must match, wherever it is: "voss hair g9" finds Voss's hair for Genesis 9
    const terms = searchTerms(L.filter)
    return scoped.filter((e) => (!L.figure || e.figure === L.figure) && (!L.category || e.category === L.category) && matchesTerms(e.haystack, terms))
  })

  let scroller = $state<HTMLElement>()
  let grid = $state<HTMLElement>()
  let gridWidth = $state(0)
  /** A card's height plus the gap, measured from a rendered card (cards are all one height). */
  let pitch = $state(0)
  /** How far the viewport's top is below the grid's top edge. */
  let top = $state(0)
  let viewHeight = $state(0)
  const columns = $derived(fitColumns(gridWidth, CARD_MIN, GAP))
  // until a card has been measured: square thumbnails plus about two lines of text
  const estimate = $derived((gridWidth - (columns - 1) * GAP) / columns + 70 + GAP)
  const win = $derived(gridWindow(shown.length, columns, pitch || estimate, top, viewHeight))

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
    void [L.filter, L.figure, L.category, scope]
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
    if (L.category && !categories.some(([c]) => c === L.category)) L.category = ''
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
    showMissing = false
  }

  // the figure being dressed (one with a skeleton): its clothing, hair and anatomy are what the list shows first
  const wardrobe = $derived.by(() => {
    const scene = native.topics.scene as { figure?: string; name?: string } | undefined
    const posable = Object.entries(native.topics).some(([k, v]) => k.startsWith('pose/') && Object.keys((v as { bones?: object } | null)?.bones ?? {}).length > 0)
    return scene?.figure && posable ? { id: scene.figure, name: scene.name || 'the figure', folder: app.figureFolder } : null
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

  async function pick(e: Entry, ev?: MouseEvent) {
    app.libraryOpen = false
    if (e.kind === 'sample') return loadPath(e.path)
    // the loader explains missing files itself; this just says it up front for the whole package
    const bases = e.pkg ? productsFor(L.missing[e.pkg.id] ?? []) : []
    if (bases.length) app.notify(`${e.pkg!.name} needs ${bases.join(' and ')}, which isn't installed`, 'warn', 8000)
    // Shift+click opens it on its own instead of putting it on the figure
    await loadLibraryItem(e.path, { replace: !!ev?.shiftKey })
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
  const sourceOf = (e: Entry) => e.pkg?.name ?? (e.kind === 'daz' ? 'DAZ library' : 'Samples')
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
        <button class="src" class:on={scope === 'all'} onclick={() => setScope('all')}>
          <span class="sname">Everything</span>
          <span class="count muted">{L.entries.length.toLocaleString()}</span>
        </button>
        <button class="src" class:on={scope === 'daz'} onclick={() => setScope('daz')} title={dazRoot ?? 'Choose your DAZ content library folder'}>
          <span class="sname">DAZ library</span>
          {#if !dazRoot}
            <span class="count muted">not set</span>
          {:else if L.dazLoading}
            <span class="spinner" aria-label="Scanning"></span>
          {:else}
            <span class="count muted">{L.counts.daz.toLocaleString()}</span>
          {/if}
        </button>
        {#if L.counts.sample}
          <button class="src" class:on={scope === 'samples'} onclick={() => setScope('samples')}>
            <span class="sname">Samples</span>
            <span class="count muted">{L.counts.sample}</span>
          </button>
        {/if}

        <div class="heading">Installed</div>
        <button class="src" class:on={scope === 'installed'} onclick={() => setScope('installed')}>
          <span class="sname">All packages</span>
          {#if L.installedLoading && !L.packages.length}
            <span class="spinner" aria-label="Loading"></span>
          {:else}
            <span class="count muted">{L.packages.length}</span>
          {/if}
        </button>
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
                {plural(p.items.length, 'item')}
                {#if L.missing[p.id]?.length}<span class="warn-dot" title="Needs content that isn't installed">●</span>{/if}
              </span>
            </div>
          </button>
        {/each}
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
          {#if pkg}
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
            Material, shape and pose presets apply to whatever they were made for. <span class="muted">Shift+click opens an item on its own.</span>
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

        {#if scope === 'daz' && !dazRoot}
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
            <input type="search" placeholder="Search {plural(scoped.length, 'item')}" bind:value={L.filter} />
            {#if figures.length > 1}
              <select bind:value={L.figure} aria-label="Figure">
                <option value="">All figures</option>
                {#each figures as f (f)}<option value={f}>{f}</option>{/each}
              </select>
            {/if}
            {#if loading}<span class="spinner" title="Still loading"></span>{/if}
          </div>
          <div class="chips row" role="group" aria-label="Category">
            <button class="chip" class:on={L.category === ''} onclick={() => (L.category = '')}>All</button>
            {#each categories as [c, n] (c)}
              <button class="chip" class:on={L.category === c} onclick={() => (L.category = c)}>{c} <span class="muted">{n.toLocaleString()}</span></button>
            {/each}
          </div>
          <div
            class="grid"
            bind:this={grid}
            style:grid-template-columns="repeat({columns}, minmax(0, 1fr))"
            style:gap="{GAP}px"
            style:padding-top="{win.before}px"
            style:padding-bottom="{win.after}px"
          >
            {#each shown.slice(win.start, win.end) as e (e.key)}
              <button class="item" class:worn={worn.has(e.path.toLowerCase())} onclick={(ev) => pick(e, ev)} title={`${e.name}
${sourceOf(e)}
${e.path}`}>
                {#if worn.has(e.path.toLowerCase())}<span class="badge">Wearing</span>{/if}
                {#if e.thumb}
                  <img src={e.thumb} alt="" loading="lazy" decoding="async" />
                {:else}
                  <div class="noimg">{extOf(e.path).toUpperCase()}</div>
                {/if}
                <span class="name">{e.name}</span>
                <span class="cat muted">{e.label}</span>
              </button>
            {/each}
            {#if !shown.length}<p class="muted">Nothing matches.</p>{/if}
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

  .heading {
    margin: 12px 6px 4px;
    font-size: 11px;
    font-weight: 600;
    letter-spacing: 0.06em;
    text-transform: uppercase;
    color: var(--muted);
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

  .grid {
    display: grid;
    align-content: start;
  }

  .item {
    position: relative;
    display: grid;
    gap: 4px;
    padding: 6px;
    text-align: left;
    white-space: normal;
  }

  .item.worn {
    border-color: var(--accent);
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

  .item img,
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
