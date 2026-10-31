<script lang="ts">
  // One value of a surface as its table says (surfaceValues.ts): its control, its label and tooltip,
  // whether it goes live or on release, its mark and its way back to the surface's own.
  import { untrack } from 'svelte'
  import ColorPicker from './ColorPicker.svelte'
  import Slider from './Slider.svelte'
  import SelectField from './ui/SelectField.svelte'
  import Switch from './ui/Switch.svelte'
  import { appliesOnRelease, isEdited, isFactor, isMixed, labelOf, resetOf, titleOf, type ValueDef } from '../lib/surfaceValues'
  import type { MaterialItem } from '../lib/native/materials'

  interface Props {
    def: ValueDef
    /** The surface shown. */
    item: MaterialItem
    /** Every surface the edit goes to, `item` among them. */
    items: MaterialItem[]
    edit: (values: Record<string, unknown>) => void
  }
  let { def, item, items, edit }: Props = $props()

  const value = $derived(item.values[def.key] as never)
  const label = $derived(labelOf(def, item))
  const title = $derived(titleOf(def, item, items))
  const edited = $derived(isEdited(items, def.key))
  const onrelease = $derived(appliesOnRelease(def.key, items))
  const set = (v: unknown) => edit({ [def.key]: v })
  // only a change has a way back: on anything else a double click would be an undo step for nothing
  const onreset = $derived(edited ? () => edit(resetOf(def.key)) : undefined)
  // a surface past the usual range keeps one that reaches it, fixed for this surface: a range that
  // shrank with the value would move under the pointer
  const top = untrack(() => (def.control === 'slider' ? (def.grows ? Math.max(def.max ?? 1, Math.ceil(Number(item.values[def.key]) || 0)) : (def.max ?? 1)) : 1))
</script>

{#if def.control === 'slider'}
  <Slider
    {label}
    {title}
    {edited}
    {onreset}
    value={Number(value ?? 0)}
    max={top}
    step={def.step}
    digits={def.digits}
    unit={isFactor(item, def.key) ? '×' : ''}
    mixed={isMixed(items, def.key)}
    oninput={onrelease ? undefined : set}
    onchange={onrelease ? set : undefined}
  />
{:else if def.control === 'color'}
  <!-- a bake per step of a drag would run for long after it: applied on release, as the eyes' and skin's are -->
  <ColorPicker
    {label}
    {title}
    {edited}
    {onreset}
    value={(value as string | null | undefined) ?? null}
    start={def.start}
    swatches={def.swatches}
    swatchesLabel={def.swatchesLabel}
    oninput={onrelease ? undefined : set}
    onchange={onrelease ? set : undefined}
  />
{:else if def.control === 'select'}
  <SelectField {label} {title} {edited} {onreset} {value} options={def.options} onchange={set} />
{:else}
  <Switch {label} {title} {edited} {onreset} checked={value} onchange={set} />
{/if}
