<script lang="ts">
  // A figure's eyes, at the top of the Material tab: the eyes on now, a grid of the library's eye
  // presets that suit the figure (PresetChooser: a click swaps them cleanly, "Character's own"
  // brings the original back), and the iris and sclera colours. The iris colour and strength bake
  // into the eye texture, so they apply when you let go; a sclera of its own surface (Genesis 8)
  // follows live.
  import { app } from '../lib/state/app.svelte'
  import { library } from '../lib/state/library.svelte'
  import { EYE_SWATCHES, SCLERA_SWATCHES } from '../lib/color'
  import { currentEyes, eyePresets, eyeTargets } from '../lib/eyes'
  import { figureFit, generationLabel } from '../lib/libraryFigures'
  import { productOverride } from '../lib/libraryOverrides'
  import { native } from '../lib/state/native.svelte'
  import { chooseEyes } from '../lib/native/eyes'
  import type { EyesState, MaterialItem } from '../lib/native/materials'
  import type { PropInfo } from '../lib/native/props'
  import ColorPicker from './ColorPicker.svelte'
  import PresetChooser from './PresetChooser.svelte'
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
  // the "Character's own" tile shows the character's eyes, whichever are on now
  const ownThumb = $derived(now.own ? now.thumb : currentEyes({ ...eyes, rel: null, preset: null }, lookup).thumb)
  const fit = $derived(figureFit(prop))
  const presets = $derived(eyePresets(library.index.products, fit, (p) => !!productOverride(library.overrides, p.key)?.hidden))
  const figureName = $derived(fit ? generationLabel(fit) : prop.name || 'this figure')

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

  <PresetChooser
    id="eyes"
    noun="eye presets"
    sub="Eyes"
    {now}
    ownCaption="As the character came"
    presetCaption="Eye preset"
    {presets}
    {ownThumb}
    {figureName}
    {ready}
    onpick={(rel) => chooseEyes(prop.id, rel)}
  />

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
  .link {
    float: right;
    font-size: 11px;
    background: none;
    border: none;
    color: var(--accent, inherit);
    cursor: pointer;
  }
</style>
