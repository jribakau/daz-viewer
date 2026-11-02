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
  import { oneStep, type Command } from '../lib/native/oneStep'
  import { MAKEUP_SWATCHES, SKIN_SWATCHES } from '../lib/color'
  import { figureFit, generationLabel } from '../lib/libraryFigures'
  import { productOverride } from '../lib/libraryOverrides'
  import { currentChoice, makeupLabel, makeupPresets, makeupTargets, skinPresets, toneTargets } from '../lib/skin'
  import { chooseMakeup, chooseSkin, removeTattoo, setTattoo } from '../lib/native/skin'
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

  // one click, one step of the history: undo puts the tone and every part's makeup back together
  function resetColours() {
    const commands: Command[] = []
    const reset = (ids: string[], values: Record<string, unknown>) => ids.length && commands.push(['material.set', { prop: prop.id, material: ids, values }])
    if (tone !== null) reset(tones, { tone: null, toneStrength: null })
    for (const p of parts) reset(p.ids, { makeupColor: null, makeupWeight: null })
    void oneStep((c, a) => native.cmd(c, a), 'Reset the skin colours', commands, (e) => app.notify(`Could not change the skin: ${(e as Error).message ?? e}`, 'error', 8000))
  }

  const BAKED = "Baked into the skin's textures: applied when you let go"

  // ---- the tattoos on it
  const tattoos = $derived(skin.tattoos ?? [])
  function openTattoos() {
    library.area = 'assets'
    library.openProduct = ''
    library.filter = ''
    library.kind = 'skin'
    library.sub = 'Tattoos'
    app.openLibrary()
  }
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
      <Slider label="Strength" value={toneStrength} reset={1} title={BAKED} disabled={!ready} onchange={(x) => set(tones, { toneStrength: x })} />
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
    <Slider label="{p.label} strength" value={v.makeupWeight ?? 1} title={BAKED} disabled={!ready} onchange={(x) => set(p.ids, { makeupWeight: x })} />
  {:else}
    <p class="muted small">No makeup layer on {prop.name}'s skin: a makeup preset brings one.</p>
  {/each}

  <div class="tattoos-head">
    <h4>Tattoos{#if tattoos.length}<span class="tally">{tattoos.length}</span>{/if}</h4>
    {#if tattoos.length > 1}<button class="ghost" disabled={!ready} onclick={() => removeTattoo(prop.id)} title="Takes every tattoo off (Ctrl+Z brings them back)">Remove all</button>{/if}
    <button class="ghost" onclick={openTattoos} title="The library's tattoos: one you open goes on top of these"><Icon name="plus" size={13} />Add</button>
  </div>
  {#each tattoos as t (t.rel)}
    {@const shown = currentChoice(t.rel, null, lookup, '')}
    <div class="tattoo" class:off={!t.on}>
      <span class="pic">{#if shown.thumb}<img src={shown.thumb} alt="" draggable="false" />{/if}</span>
      <span class="name" title={shown.product ? `${shown.name}, ${shown.product}` : shown.name}>{shown.name}</span>
      <button class="ghost icon" disabled={!ready} aria-pressed={!t.on} aria-label="{t.on ? 'Hide' : 'Show'} {shown.name}" title={t.on ? 'Hide' : 'Show'} onclick={() => setTattoo(prop.id, t.rel, { on: !t.on })}><Icon name={t.on ? 'eye' : 'eye-off'} size={14} /></button>
      <button class="ghost icon" disabled={!ready} aria-label="Remove {shown.name}" title="Remove (Ctrl+Z brings it back)" onclick={() => removeTattoo(prop.id, t.rel)}><Icon name="close" size={14} /></button>
    </div>
    {#if t.layered && t.on}
      <Slider label="Opacity" value={t.opacity} disabled={!ready} reset={1} title={BAKED} onchange={(x) => setTattoo(prop.id, t.rel, { opacity: x })} />
    {/if}
  {:else}
    <p class="muted small">None on {prop.name}. Each one you add stays its own here, to hide, fade or remove.</p>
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

  .tattoos-head {
    display: flex;
    align-items: center;
    gap: 4px;
    margin-top: 10px;
  }

  .tattoos-head h4 {
    flex: 1;
    display: flex;
    align-items: center;
    gap: 6px;
    margin: 0;
  }

  .tattoos-head button {
    min-height: 24px;
    padding: 1px 8px;
    gap: 4px;
    font-size: 12px;
  }

  .tattoo {
    display: flex;
    align-items: center;
    gap: 8px;
    min-height: 32px;
    margin-top: 4px;
  }

  .pic {
    flex: none;
    width: 28px;
    height: 28px;
    overflow: hidden;
    border-radius: var(--radius-sm);
    background: var(--panel-2);
  }

  .pic img {
    display: block;
    width: 100%;
    height: 100%;
    object-fit: cover;
  }

  .name {
    flex: 1;
    min-width: 0;
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }

  .tattoo.off .name,
  .tattoo.off .pic {
    opacity: 0.45;
  }

  .tattoo button {
    flex: none;
    width: 24px;
    min-height: 24px;
    padding: 0;
  }
</style>
