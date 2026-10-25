<script module lang="ts">
  // open or closed, kept across tabs and figures
  let gridOpen = $state(false)
</script>

<script lang="ts">
  // A figure's eyes, at the top of the Material tab: the eyes on now, a grid of the library's eye
  // presets that suit the figure (a click swaps them cleanly, "Character's own" brings the original
  // back), and the iris and sclera colours. The iris colour and strength bake into the eye texture,
  // so they apply when you let go; a sclera of its own surface (Genesis 8) follows live.
  import { app } from '../lib/state/app.svelte'
  import { library } from '../lib/state/library.svelte'
  import { EYE_SWATCHES, SCLERA_SWATCHES } from '../lib/color'
  import { currentEyes, eyePresets, eyeTargets, filterEyes, countTiles, relKey } from '../lib/eyes'
  import { figureFit, generationLabel } from '../lib/libraryFigures'
  import { productOverride } from '../lib/libraryOverrides'
  import { searchTerms } from '../lib/libraryText'
  import { native } from '../lib/state/native.svelte'
  import { chooseEyes } from '../lib/native/eyes'
  import type { EyesState, MaterialItem } from '../lib/native/materials'
  import type { PropInfo } from '../lib/native/props'
  import ColorPicker from './ColorPicker.svelte'
  import EyeGrid from './EyeGrid.svelte'
  import Slider from './Slider.svelte'

  interface Props {
    prop: PropInfo
    items: Record<string, MaterialItem>
    eyes: EyesState
  }
  let { prop, items, eyes }: Props = $props()

  const ready = $derived(eyes.ready)
  const lookup = (key: string) => library.index.byRel.get(key)
  const now = $derived(currentEyes(eyes, lookup))
  const nowKey = $derived(now.rel ? relKey(now.rel) : null)
  // the "Character's own" tile shows the character's eyes, whichever are on now
  const ownThumb = $derived(now.own ? now.thumb : currentEyes({ ...eyes, rel: null, preset: null }, lookup).thumb)

  // ---- the presets: read only while the grid is open
  let query = $state('')
  const fit = $derived(figureFit(prop))
  const presets = $derived(eyePresets(library.index.products, fit, (p) => !!productOverride(library.overrides, p.key)?.hidden))
  const terms = $derived(searchTerms(query))
  const fitting = $derived(filterEyes(presets.fitting, terms))
  const unmarked = $derived(filterEyes(presets.unmarked, terms))
  const total = $derived(countTiles(presets.fitting) + countTiles(presets.unmarked))
  const reading = $derived(library.installedLoading || library.dazLoading)
  const figureName = $derived(fit ? generationLabel(fit) : prop.name || 'this figure')

  let busy = $state<string | null>(null)
  async function choose(rel: string | null) {
    if (busy !== null || !ready) return
    busy = rel === null ? 'own' : relKey(rel)
    try {
      await chooseEyes(prop.id, rel)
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
    library.kind = 'skin'
    library.sub = 'Eyes'
    app.openLibrary()
  }

  // ---- colours: the iris goes to both eyes whatever surface is picked below
  const targets = $derived(eyeTargets(items))
  const irisValues = $derived(targets.iris.length ? items[targets.iris[0]]?.values : undefined)
  const scleraValues = $derived(targets.sclera.length ? items[targets.sclera[0]]?.values : undefined)
  const irisColor = $derived(irisValues?.irisColor ?? null)
  const irisStrength = $derived(irisValues?.irisStrength ?? 1)
  const scleraColor = $derived(scleraValues?.scleraColor ?? null)
  const coloured = $derived(irisColor !== null || scleraColor !== null)

  function set(ids: string[], values: Record<string, unknown>) {
    if (!ids.length) return
    native.cmd('material.set', { prop: prop.id, material: ids, values }).catch((e) => app.notify(`Could not colour the eyes: ${(e as Error).message ?? e}`, 'error', 8000))
  }
  const setIris = (values: Record<string, unknown>) => set(targets.iris, values)
  const setSclera = (c: string) => set(targets.sclera, { scleraColor: c })
  function resetColours() {
    if (irisColor !== null) setIris({ irisColor: null, irisStrength: null })
    if (scleraColor !== null) set(targets.sclera, { scleraColor: null })
  }

  const BAKED = 'Baked into the eye texture: applied when you let go'
</script>

<div class="section eyes">
  <h3>Eyes {#if coloured}<button class="link" onclick={resetColours} disabled={!ready} title="Back to the colours the eyes came with">Reset colours</button>{/if}</h3>

  <div class="now">
    <span class="pic">
      {#if now.thumb}<img src={now.thumb} alt="" draggable="false" />{:else}<i aria-hidden="true">◉</i>{/if}
    </span>
    <div class="what">
      <b title={now.name}>{now.name}</b>
      <span class="muted" title={now.product ?? undefined}>{!ready ? 'Still loading with the character…' : now.own ? 'As the character came' : (now.product ?? 'Eye preset')}</span>
    </div>
    <button class="change" class:on={gridOpen} disabled={!ready} aria-expanded={gridOpen} aria-controls="eye-presets" onclick={() => (gridOpen = !gridOpen)}>
      {gridOpen ? 'Done' : 'Change'} <span class="caret" aria-hidden="true">▾</span>
    </button>
  </div>

  {#if gridOpen && ready}
    <div class="choose" id="eye-presets">
      {#if total > 0}
        <input type="search" placeholder="Search {total.toLocaleString()} eye presets" aria-label="Search eye presets" bind:value={query} onkeydown={searchKey} />
      {/if}
      {#if total === 0 && reading}
        <p class="muted small state"><span class="dot" aria-hidden="true"></span> Reading the library…</p>
      {:else}
        <EyeGrid {fitting} {unmarked} current={nowKey} {busy} {ownThumb} disabled={!ready} onpick={choose} />
        {#if total === 0}
          <div class="state">
            <p class="muted small">No eye presets for {figureName} in the library.</p>
            <button onclick={openLibrary}>Open the library</button>
          </div>
        {:else if terms.length && !fitting.length && !unmarked.length}
          <p class="muted small state">No eye presets match "{query.trim()}".</p>
        {/if}
      {/if}
    </div>
  {/if}

  {#if targets.iris.length}
    <ColorPicker
      label="Iris colour"
      value={irisColor}
      start="#6b4226"
      swatches={EYE_SWATCHES}
      swatchesLabel="Eye colours"
      title={BAKED}
      disabled={!ready}
      onchange={(c) => setIris({ irisColor: c })}
    />
    {#if irisColor !== null}
      <Slider label="Strength" value={irisStrength} reset={1} title={BAKED} disabled={!ready} oninput={() => {}} onchange={(x) => setIris({ irisStrength: x })} />
    {/if}
  {/if}
  {#if targets.sclera.length}
    {#if targets.scleraBaked}
      <ColorPicker label="Sclera" value={scleraColor} start="#ffffff" swatches={SCLERA_SWATCHES} swatchesLabel="Whites" title={BAKED} disabled={!ready} onchange={setSclera} />
    {:else}
      <ColorPicker label="Sclera" value={scleraColor} start="#ffffff" swatches={SCLERA_SWATCHES} swatchesLabel="Whites" disabled={!ready} oninput={setSclera} />
    {/if}
  {/if}
</div>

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

  .link {
    float: right;
    font-size: 11px;
    background: none;
    border: none;
    color: var(--accent, inherit);
    cursor: pointer;
  }
</style>
