<script module lang="ts">
  // which choosers are open, kept across tabs and figures
  const open = $state<Record<string, boolean>>({})
</script>

<script lang="ts">
  // A part of a figure chosen from the library's material presets (its eyes, skin, makeup): what is
  // on now, a "Change" button, and a searchable grid of the presets that suit the figure, the
  // character's own first. A click swaps them cleanly; the parent sends the command.
  import { app } from '../lib/state/app.svelte'
  import { library } from '../lib/state/library.svelte'
  import { countTiles, filterEyes, relKey, type CurrentEyes, type PresetGroups } from '../lib/eyes'
  import { searchTerms } from '../lib/libraryText'
  import type { AssetKind } from '../lib/libraryKinds'
  import EyeGrid from './EyeGrid.svelte'

  interface Props {
    /** Keeps it open or closed across tabs: 'eyes', 'skin', 'makeup'. */
    id: string
    /** What the grid holds, plural: "eye presets". */
    noun: string
    /** The library's skin sub-kind its presets are under, for "Open the library". */
    sub: string
    /** The library's tab they are under, when that isn't Skin. */
    libraryKind?: AssetKind
    now: CurrentEyes
    /** Under the name: what an own choice is, and a preset without a product. */
    ownCaption: string
    presetCaption: string
    presets: PresetGroups
    /** `relKey`s also on, over the one on now. */
    also?: string[]
    ownThumb: string | null
    ownLabel?: string
    ownHint?: string
    /** "Genesis 9 Female": whom the empty grid says it has nothing for. */
    figureName: string
    ready: boolean
    /** Shown until the figure's add-ons are on. */
    loadingCaption?: string
    onpick: (rel: string | null) => Promise<unknown>
  }
  let { id, noun, sub, libraryKind = 'skin', now, ownCaption, presetCaption, presets, also, ownThumb, ownLabel, ownHint, figureName, ready, loadingCaption = 'Still loading with the character…', onpick }: Props = $props()

  const gridOpen = $derived(!!open[id])
  const nowKey = $derived(now.rel ? relKey(now.rel) : null)

  let query = $state('')
  const terms = $derived(searchTerms(query))
  const fitting = $derived(filterEyes(presets.fitting, terms))
  const unmarked = $derived(filterEyes(presets.unmarked, terms))
  const total = $derived(countTiles(presets.fitting) + countTiles(presets.unmarked))
  const reading = $derived(library.installedLoading || library.dazLoading)

  let busy = $state<string | null>(null)
  async function choose(rel: string | null) {
    if (busy !== null || !ready) return
    busy = rel === null ? 'own' : relKey(rel)
    try {
      await onpick(rel)
    } finally {
      busy = null
    }
  }

  // Escape empties the search box
  function searchKey(e: KeyboardEvent) {
    if (e.key !== 'Escape' || !query) return
    e.stopPropagation()
    query = ''
  }

  function openLibrary() {
    library.area = 'assets'
    library.openProduct = ''
    library.filter = ''
    if (libraryKind === 'utilities') library.showUtilities = true
    library.kind = libraryKind
    library.sub = sub
    app.openLibrary()
  }
</script>

<div class="now">
  <span class="pic">
    {#if now.thumb}<img src={now.thumb} alt="" draggable="false" />{:else}<i aria-hidden="true">◉</i>{/if}
  </span>
  <div class="what">
    <b title={now.name}>{now.name}</b>
    <span class="muted" title={now.product ?? undefined}>{!ready ? loadingCaption : now.own ? ownCaption : (now.product ?? presetCaption)}</span>
  </div>
  <button class="change" class:on={gridOpen} disabled={!ready} aria-expanded={gridOpen} aria-controls="{id}-presets" onclick={() => (open[id] = !gridOpen)}>
    {gridOpen ? 'Done' : 'Change'} <span class="caret" aria-hidden="true">▾</span>
  </button>
</div>

{#if gridOpen && ready}
  <div class="choose" id="{id}-presets">
    {#if total > 0}
      <input type="search" placeholder="Search {total.toLocaleString()} {noun}" aria-label="Search {noun}" bind:value={query} onkeydown={searchKey} />
    {/if}
    {#if total === 0 && reading}
      <p class="muted small state"><span class="dot" aria-hidden="true"></span> Reading the library…</p>
    {:else}
      <EyeGrid {fitting} {unmarked} current={nowKey} {also} {busy} {ownThumb} {ownLabel} {ownHint} disabled={!ready} onpick={choose} />
      {#if total === 0}
        <div class="state">
          <p class="muted small">No {noun} for {figureName} in the library.</p>
          <button onclick={openLibrary}>Open the library</button>
        </div>
      {:else if terms.length && !fitting.length && !unmarked.length}
        <p class="muted small state">No {noun} match "{query.trim()}".</p>
      {/if}
    {/if}
  </div>
{/if}

<style>
  .now {
    display: grid;
    grid-template-columns: 40px minmax(0, 1fr) auto;
    align-items: center;
    gap: 10px;
    margin-bottom: 8px;
  }

  .pic {
    display: block;
  }

  .pic img,
  .pic i {
    display: grid;
    place-items: center;
    width: 40px;
    height: 40px;
    border-radius: 6px;
    object-fit: cover;
    background: var(--panel);
    border: 1px solid var(--line);
    font-style: normal;
    font-size: 18px;
    color: var(--muted);
  }

  .what {
    display: grid;
    min-width: 0;
    gap: 1px;
  }

  .what b,
  .what span {
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }

  .what b {
    font-weight: 600;
  }

  .what span {
    font-size: 11px;
  }

  .change {
    padding: 4px 10px;
  }

  .change.on {
    border-color: var(--accent-2);
  }

  .caret {
    display: inline-block;
    font-size: 10px;
    color: var(--muted);
    transition: transform 0.12s;
  }

  .change.on .caret {
    transform: rotate(180deg);
  }

  .choose {
    display: grid;
    gap: 6px;
    margin-bottom: 8px;
  }

  .choose input[type='search'] {
    width: 100%;
  }

  .small {
    font-size: 11px;
    margin: 0;
  }

  .state {
    display: flex;
    align-items: center;
    justify-content: space-between;
    gap: 8px;
    flex-wrap: wrap;
    padding: 2px 2px 0;
  }

  .dot {
    display: inline-block;
    width: 10px;
    height: 10px;
    border-radius: 50%;
    border: 2px solid rgb(255 255 255 / 0.2);
    border-top-color: var(--accent);
    animation: spin 0.8s linear infinite;
  }

  @keyframes spin {
    to {
      transform: rotate(360deg);
    }
  }
</style>
