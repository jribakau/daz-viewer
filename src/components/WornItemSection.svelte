<script lang="ts">
  // A worn item's colour, in the Wardrobe tab (the row picked; a hair worn as several pieces from one
  // file is one row, coloured together) and in the Material tab for the body's brows and lashes:
  // its colour presets from the library (a click swaps them cleanly; "As worn" brings back the colour
  // it came with) and a tint that moves its average colour anywhere while keeping its detail (a
  // hair's strands, roots and highlights; a fabric's weave). The tint bakes into its texture, so it
  // applies when you let go.
  import { app } from '../lib/state/app.svelte'
  import { library } from '../lib/state/library.svelte'
  import { native } from '../lib/state/native.svelte'
  import { HAIR_SWATCHES } from '../lib/color'
  import { fileTitle, relKey } from '../lib/eyes'
  import { colorChoices, isHair, tintTargets } from '../lib/wornSurfaces'
  import { chooseItemColor } from '../lib/native/colors'
  import type { MaterialItem, WornItemInfo } from '../lib/native/materials'
  import type { PropInfo } from '../lib/native/props'
  import ColorPicker from './ColorPicker.svelte'
  import EyeGrid from './EyeGrid.svelte'
  import Slider from './Slider.svelte'
  import Section from './ui/Section.svelte'
  import Icon from './ui/Icon.svelte'

  interface Props {
    prop: PropInfo
    /** The worn items' ids ("i:3"): one, or a hair's pieces. */
    pieces: string[]
    /** The first piece: its kind, file and colour stand for them all. */
    worn: WornItemInfo
    /** The name the section shows. */
    name?: string
    items: Record<string, MaterialItem>
    /** Their surfaces. */
    surfaces: string[]
    /** The section's heading. */
    title?: string
    /** Its fold, remembered under this id. */
    fold?: string
  }
  let { prop, pieces, worn, name, items, surfaces, title = 'Colour', fold = 'wardrobe.colour' }: Props = $props()

  const hair = $derived(isHair(worn))
  const kind = $derived(hair ? 'Hair' : worn.kind || 'Item')
  const label = $derived(name || worn.label || kind)
  const hit = $derived(library.index.byRel.get(relKey(worn.rel ?? '')))
  const tiles = $derived(colorChoices(hit, worn.rel ?? ''))
  const groups = $derived(tiles.length ? [{ key: 'colours', product: 'Colours', tiles }] : [])
  // as worn until a colour went on
  const nowKey = $derived(typeof worn.color === 'string' ? relKey(worn.color) : null)
  const nowName = $derived(
    typeof worn.color === 'string' ? (tiles.find((t) => relKey(t.rel) === nowKey)?.name ?? fileTitle(worn.color)) : 'As worn',
  )
  const reading = $derived(library.installedLoading || library.dazLoading)

  let busy = $state<string | null>(null)
  async function choose(rel: string | null) {
    if (busy !== null) return
    busy = rel === null ? 'own' : relKey(rel)
    try {
      await chooseItemColor(prop.id, pieces.length === 1 ? pieces[0] : pieces, rel)
    } finally {
      busy = null
    }
  }

  // ---- the tint: every hair surface of it at once
  const targets = $derived(tintTargets(items, surfaces))
  const values = $derived(targets.length ? items[targets[0]]?.values : undefined)
  const tint = $derived(values?.recolor ?? null)
  const strength = $derived(values?.recolorStrength ?? 1)

  function set(values: Record<string, unknown>) {
    if (!targets.length) return
    native.cmd('material.set', { prop: prop.id, material: targets, values }).catch((e) => app.notify(`Could not tint ${label}: ${(e as Error).message ?? e}`, 'error', 8000))
  }
  const BAKED = 'Baked into its texture: applied when you let go'
</script>

<Section {title} id={fold}>
  {#snippet actions()}
    {#if tint !== null}<button class="ghost" onclick={() => set({ recolor: null, recolorStrength: null })} title="Back to the colour of the preset on it"><Icon name="reset" size={13} />Reset tint</button>{/if}
  {/snippet}
  <div class="worn">
    {#if tiles.length}
      <p class="muted small now">Colour: <b>{nowName}</b>{#if worn.colorAuto} · its installed Iray material, picked as it went on (a 3Delight item){/if}</p>
      <EyeGrid fitting={groups} unmarked={[]} current={nowKey} {busy} ownThumb={hit?.item?.thumb ?? null} ownLabel="As worn" ownHint="The colour {label} was worn with" onpick={choose} />
    {:else if reading}
      <p class="muted small">Reading the library…</p>
    {:else}
      <p class="muted small">No colour presets for {label} in the library: the tint below colours it.</p>
    {/if}

    {#if hair}
      <ColorPicker label="Tint" value={tint} start="#6a4a33" swatches={HAIR_SWATCHES} swatchesLabel="Hair colours" title={BAKED} onchange={(c) => set({ recolor: c })} />
    {:else}
      <ColorPicker label="Tint" value={tint} start="#808080" title={BAKED} onchange={(c) => set({ recolor: c })} />
    {/if}
    {#if tint !== null}
      <Slider label="Strength" value={strength} reset={1} title={BAKED} onchange={(x) => set({ recolorStrength: x })} />
    {/if}
  </div>
</Section>

<style>
  .now {
    margin: 0 0 6px;
  }

  .small {
    font-size: 11px;
  }

  .worn :global(.box) {
    margin-bottom: 8px;
  }
</style>
