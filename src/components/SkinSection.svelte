<script lang="ts">
  // A figure's skin, in the Material tab under its eyes: the skin preset on now and the library's
  // skin presets that suit the figure (a click swaps them cleanly, "Character's own" brings the
  // original back), a skin tone that moves every skin surface by the same shift (their seams stay
  // matched), and the makeup over it: presets that replace each other without touching the skin, and
  // each makeup layer's colour and strength. Tone and makeup colours bake into the skin's textures,
  // so they apply when you let go.
  import { app } from '../lib/state/app.svelte'
  import { library } from '../lib/state/library.svelte'
  import { native } from '../lib/state/native.svelte'
  import { MAKEUP_SWATCHES, SKIN_SWATCHES } from '../lib/color'
  import { figureFit, generationLabel } from '../lib/libraryFigures'
  import { productOverride } from '../lib/libraryOverrides'
  import { currentChoice, makeupLabel, makeupPresets, makeupTargets, skinPresets, toneTargets } from '../lib/skin'
  import { chooseMakeup, chooseSkin } from '../lib/native/skin'
  import type { MaterialItem, SkinState } from '../lib/native/materials'
  import type { PropInfo } from '../lib/native/props'
  import ColorPicker from './ColorPicker.svelte'
  import PresetChooser from './PresetChooser.svelte'
  import Slider from './Slider.svelte'
  import Section from './ui/Section.svelte'
  import Icon from './ui/Icon.svelte'

  interface Props {
    prop: PropInfo
    items: Record<string, MaterialItem>
    skin: SkinState
  }
  let { prop, items, skin }: Props = $props()

  const ready = $derived(skin.ready)
  const lookup = (key: string) => library.index.byRel.get(key)
  const fit = $derived(figureFit(prop))
  const hidden = (p: { key: string }) => !!productOverride(library.overrides, p.key)?.hidden
  const figureName = $derived(fit ? generationLabel(fit) : prop.name || 'this figure')
  const nowSkin = $derived(currentChoice(skin.rel, skin.preset, lookup, "Character's own"))
  const nowMakeup = $derived(currentChoice(skin.makeup, null, lookup, "The skin's own"))
  const skins = $derived(skinPresets(library.index.products, fit, hidden))
  const makeups = $derived(makeupPresets(library.index.products, fit, hidden))

  function set(ids: string[], values: Record<string, unknown>) {
    if (!ids.length) return
    native.cmd('material.set', { prop: prop.id, material: ids, values }).catch((e) => app.notify(`Could not change the skin: ${(e as Error).message ?? e}`, 'error', 8000))
  }

  // ---- the tone: every skin surface at once
  const tones = $derived(toneTargets(items, skin))
  const toneValues = $derived(tones.length ? items[tones[0]]?.values : undefined)
  const tone = $derived(toneValues?.tone ?? null)
  const toneStrength = $derived(toneValues?.toneStrength ?? 1)
  // how far light spreads under it: the flesh surfaces have it under measured skin
  const scattering = $derived(tones.filter((id) => items[id]?.values.scatterScale !== undefined))
  const scatterScale = $derived(scattering.length ? (items[scattering[0]].values.scatterScale ?? 1) : 1)

  // ---- makeup: one colour per part (lips, face), each over the surfaces that part is on
  const parts = $derived.by(() => {
    const out: { label: string; ids: string[] }[] = []
    for (const id of makeupTargets(items, skin)) {
      const label = makeupLabel(items[id].name)
      const part = out.find((p) => p.label === label)
      if (part) part.ids.push(id)
      else out.push({ label, ids: [id] })
    }
    return out
  })
  const madeUp = $derived(parts.some((p) => p.ids.some((id) => items[id]?.edited.some((k) => k === 'makeupColor' || k === 'makeupWeight'))))
  const coloured = $derived(tone !== null || madeUp)

  function resetColours() {
    if (tone !== null) set(tones, { tone: null, toneStrength: null })
    for (const p of parts) set(p.ids, { makeupColor: null, makeupWeight: null })
  }

  const BAKED = "Baked into the skin's textures: applied when you let go"
</script>

<Section title="Skin" id="material.skin">
  {#snippet actions()}
    {#if coloured}<button class="ghost" onclick={resetColours} disabled={!ready} title="Back to the tone and makeup colours the skin came with"><Icon name="reset" size={13} />Reset colours</button>{/if}
  {/snippet}

  <PresetChooser
    id="skin"
    noun="skin presets"
    sub="Skin"
    now={nowSkin}
    ownCaption="As the character came"
    presetCaption="Skin preset"
    presets={skins}
    ownThumb={null}
    ownHint="The skin the character came with"
    {figureName}
    {ready}
    onpick={(rel) => chooseSkin(prop.id, rel)}
  />

  {#if tones.length}
    <ColorPicker label="Skin tone" value={tone} start="#c08a62" swatches={SKIN_SWATCHES} swatchesLabel="Skin tones" title={BAKED} disabled={!ready} onchange={(c) => set(tones, { tone: c })} />
    {#if tone !== null}
      <Slider label="Strength" value={toneStrength} reset={1} title={BAKED} disabled={!ready} oninput={() => {}} onchange={(x) => set(tones, { toneStrength: x })} />
    {/if}
  {/if}
  {#if scattering.length}
    <Slider
      label="Scatter distance"
      value={scatterScale}
      min={0.1}
      max={3}
      step={0.05}
      reset={1}
      unit="×"
      title="How far light spreads under the skin in RTX, times measured human skin's (1): lower is firmer and shows more pore detail, higher is softer and more translucent"
      disabled={!ready}
      oninput={() => {}}
      onchange={(x) => set(scattering, { scatterScale: x })}
    />
  {/if}

  <h4>Makeup</h4>
  <PresetChooser
    id="makeup"
    noun="makeup presets"
    sub="Makeup"
    now={nowMakeup}
    ownCaption="As the skin came"
    presetCaption="Makeup"
    presets={makeups}
    ownThumb={null}
    ownLabel="Skin's own"
    ownHint="The makeup the skin came with: what the last makeup preset set comes off"
    {figureName}
    {ready}
    onpick={(rel) => chooseMakeup(prop.id, rel)}
  />
  {#each parts as p (p.label)}
    {@const v = items[p.ids[0]].values}
    <ColorPicker
      label={p.label}
      value={v.makeupColor ?? null}
      start="#c0596b"
      swatches={MAKEUP_SWATCHES}
      swatchesLabel="Makeup"
      title={BAKED}
      disabled={!ready}
      onchange={(c) => set(p.ids, { makeupColor: c })}
    />
    <Slider label="{p.label} strength" value={v.makeupWeight ?? 1} title={BAKED} disabled={!ready} oninput={() => {}} onchange={(x) => set(p.ids, { makeupWeight: x })} />
  {:else}
    <p class="muted small">No makeup layer on {prop.name}'s skin: a makeup preset brings one.</p>
  {/each}
</Section>

<style>
  h4 {
    margin: 10px 0 6px;
    font-size: 12px;
    font-weight: 600;
  }

  .small {
    font-size: 11px;
    margin: 0 0 6px;
  }

</style>
