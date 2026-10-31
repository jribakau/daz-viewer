<script lang="ts">
  // A surface's values, as the Material tab and the Clothes tab both edit them: the Surface section
  // (a prop's or garment's looks, base colour, roughness, metalness, normal and bump strength,
  // opacity, alpha mode, double sided) and the Physical one (specular, clearcoat, a fabric's sheen,
  // emission). Each change goes to the caller's `edit` as `material.set` values; a value a person
  // changed is marked. The caller keys it per surface, so a picker's draft never moves to the next.
  import ColorPicker from './ColorPicker.svelte'
  import Slider from './Slider.svelte'
  import { LIGHT_SWATCHES } from '../lib/color'
  import { LOOKS, lookOf, lookValues } from '../lib/materialLooks'
  import type { MaterialItem } from '../lib/native/materials'
  import Section from './ui/Section.svelte'
  import SelectField from './ui/SelectField.svelte'
  import Switch from './ui/Switch.svelte'
  import Icon from './ui/Icon.svelte'

  const ALPHA = [
    { value: 'opaque', label: 'Opaque' },
    { value: 'cutout', label: 'Cutout' },
    { value: 'blend', label: 'Blend (hashed)' },
  ]

  interface Props {
    item: MaterialItem
    edit: (values: Record<string, unknown>) => void
    /** The Surface heading's reset, shown when given: what it says and what it does. */
    reset?: { label: string; run: () => void } | null
    /** A colour edit cooks a texture on some surface it goes to, not only `item`. */
    colorBaked?: boolean
  }
  let { item, edit, reset = null, colorBaked = item.colorBaked ?? false }: Props = $props()

  const v = $derived(item.values)
  const edited = (k: string) => item.edited.includes(k)
  // looks and sheen are for what is made of stuff: props and garments, not skin, eyes or hair
  const stuff = $derived(item.kind === 'other')
  const look = $derived(stuff ? lookOf(item.values, item.edited) : null)
  const sheen = $derived(v.sheenColor ?? null)
</script>

<Section title="Surface" id="material.surface">
  {#snippet actions()}
    {#if reset}<button class="ghost" onclick={reset.run}><Icon name="reset" size={13} />{reset.label}</button>{/if}
  {/snippet}
  {#if stuff}
    <div class="looks" role="group" aria-label="Look">
      {#each LOOKS as l (l.key)}
        <button class:on={look === l.key} aria-pressed={look === l.key} title={l.title} onclick={() => edit(lookValues(l))}>{l.label}</button>
      {/each}
    </div>
  {/if}
  <!-- a bake per step of a drag would run for long after it: applied on release, as the eyes' and skin's are -->
  <ColorPicker
    label="Base color{edited('color') ? ' •' : ''}"
    value={v.color}
    title={colorBaked ? "Baked into the surface's texture: applied when you let go" : undefined}
    oninput={colorBaked ? undefined : (c) => edit({ color: c })}
    onchange={colorBaked ? (c) => edit({ color: c }) : undefined}
  />
  <Slider label="Roughness" value={v.roughness} oninput={(x) => edit({ roughness: x })} />
  <Slider label="Metalness" value={v.metalness} oninput={(x) => edit({ metalness: x })} />
  {#if v.normalStrength !== undefined && v.normalStrength !== null}
    <Slider label="Normal strength" value={v.normalStrength} max={3} oninput={(x) => edit({ normalStrength: x })} />
  {/if}
  {#if v.bumpStrength !== undefined && v.bumpStrength !== null}
    <Slider label="Bump strength" value={v.bumpStrength} max={2} oninput={() => {}} onchange={(x) => edit({ bumpStrength: x })} title="Baked into the normal map: applied when you let go" />
  {/if}
  <Slider label="Opacity" value={v.opacity} oninput={(x) => edit({ opacity: x })} />
  <SelectField label="Alpha mode" value={v.alphaMode} options={ALPHA} onchange={(a) => edit({ alphaMode: a })} />
  <Switch label="Double sided" checked={v.doubleSided} onchange={(on) => edit({ doubleSided: on })} />
</Section>

<Section title="Physical" id="material.physical">
  <Slider label="Specular" value={v.specular} oninput={(x) => edit({ specular: x })} />
  <Slider label="Clearcoat" value={v.clearcoat} oninput={(x) => edit({ clearcoat: x })} />
  {#if v.clearcoat > 0}
    <Slider label="Coat roughness" value={v.clearcoatRoughness} oninput={(x) => edit({ clearcoatRoughness: x })} />
  {/if}
  {#if stuff}
    <ColorPicker
      label="Sheen{edited('sheenColor') ? ' •' : ''}"
      value={sheen}
      start="#ffffff"
      title="A soft rim of light at grazing angles, as velvet, satin and brushed cotton catch it"
      oninput={(c) => edit({ sheenColor: c })}
    />
    {#if sheen !== null}
      <Slider label="Sheen roughness" value={v.sheenRoughness ?? 0.5} reset={0.5} oninput={(x) => edit({ sheenRoughness: x })} />
      <p class="row end"><button class="link" onclick={() => edit({ sheenColor: null, sheenRoughness: null })} title="Back to the surface's own: no sheen">No sheen</button></p>
    {/if}
  {/if}
  <ColorPicker label="Emissive{edited('emissive') ? ' •' : ''}" value={v.emissive} swatches={LIGHT_SWATCHES} swatchesLabel="Colour temperature" oninput={(c) => edit({ emissive: c })} />
  <Slider label="Emissive power" value={v.emissiveIntensity} max={20} step={0.1} digits={1} oninput={(x) => edit({ emissiveIntensity: x })} />
  {#if item.translucency}
    <p class="muted small">Translucency {item.translucency.toFixed(2)}: the path tracer scatters light under the skin; Real-time shows plain skin.</p>
  {/if}
</Section>

<style>
  .small {
    font-size: 11px;
    margin: 6px 0;
  }
  .looks {
    display: grid;
    grid-template-columns: repeat(3, minmax(0, 1fr));
    gap: 4px;
    margin-bottom: 8px;
  }
  .looks button {
    padding: 3px 4px;
    font-size: 11px;
  }
  .looks button.on {
    background: var(--accent-soft);
    border-color: var(--accent-line);
    color: var(--text);
  }
  .end {
    justify-content: flex-end;
    margin: 0 0 4px;
  }
</style>
