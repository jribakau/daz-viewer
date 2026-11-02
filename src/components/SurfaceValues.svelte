<script lang="ts">
  // A surface's values, as the Material tab and the Wardrobe tab both edit them, by the table in
  // surfaceValues.ts: what it is made of (Surface, with a prop's or garment's looks), its Highlights,
  // its Opacity and its Glow, the last two shut until a surface has something to say there. Each
  // change goes to the caller's `edit` as `material.set` values. The caller keys it per surface, so a
  // picker's draft never moves to the next.
  import { LOOKS, lookOf, lookValues } from '../lib/materialLooks'
  import { isEdited, rowsOf, SURFACE_VALUES, valuesReset } from '../lib/surfaceValues'
  import type { MaterialItem } from '../lib/native/materials'
  import SurfaceValueRow from './SurfaceValueRow.svelte'
  import Section from './ui/Section.svelte'
  import Icon from './ui/Icon.svelte'

  interface Props {
    /** The surface shown. */
    item: MaterialItem
    /** Every surface an edit goes to, `item` among them. */
    items: MaterialItem[]
    edit: (values: Record<string, unknown>) => void
  }
  let { item, items, edit }: Props = $props()

  const v = $derived(item.values)
  // looks are for what is made of stuff: props and garments, not skin, eyes or hair
  const stuff = $derived(item.kind === 'other')
  const look = $derived(stuff ? lookOf(item.values, item.edited) : null)
  const anyEdited = $derived(SURFACE_VALUES.some((d) => isEdited(items, d.key)))
  const sees = $derived(v.opacity < 1 || v.alphaMode !== 'opaque' || isEdited(items, 'opacity') || isEdited(items, 'alphaMode'))
  const glows = $derived(v.emissive !== '#000000' || isEdited(items, 'emissive'))
</script>

{#snippet rows(section: 'surface' | 'highlights' | 'opacity' | 'glow')}
  {#each rowsOf(items, section) as def (def.key)}
    <SurfaceValueRow {def} {item} {items} {edit} />
  {/each}
{/snippet}

<Section title="Surface" id="material.surface">
  {#snippet actions()}
    {#if anyEdited}<button class="ghost" onclick={() => edit(valuesReset())} title="The values below back to the surface's own. Its maps, tiling, fabric and tint stay"><Icon name="reset" size={13} />{items.length > 1 ? `Reset ${items.length}` : 'Reset'}</button>{/if}
  {/snippet}
  {#if stuff}
    <div class="looks" role="group" aria-label="Look">
      {#each LOOKS as l (l.key)}
        <button class:on={look === l.key} aria-pressed={look === l.key} title={l.title} onclick={() => edit(lookValues(l))}>{l.label}</button>
      {/each}
    </div>
  {/if}
  {@render rows('surface')}
</Section>

<Section title="Highlights" id="material.highlights">
  {@render rows('highlights')}
</Section>

<Section title="Opacity" id="material.opacity" closed={!sees}>
  {@render rows('opacity')}
</Section>

<Section title="Glow" id="material.glow" closed={!glows}>
  {@render rows('glow')}
</Section>

<style>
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
</style>
