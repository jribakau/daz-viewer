<script lang="ts">
  // A garment surface's fabric in the Wardrobe tab: a built-in weave (denim, canvas, linen, knit,
  // satin, corduroy, leather) laid over it as a fine tiled relief and roughness, chosen from preview
  // tiles, "None" first; then its Scale (the weave's size, times its natural size: it keeps that
  // size on any garment, whatever the maps' tiling) and Strength. Live while dragging: the caller
  // batches the values once a frame.
  import EyeGrid from './EyeGrid.svelte'
  import Slider from './Slider.svelte'
  import { FABRICS, FABRIC_DEFAULTS, FABRIC_KEYS, fabricOf, fabricPreviewRel, fabricValues } from '../lib/fabrics'
  import { fabricsReady, thumbUrl } from '../lib/native/textures'
  import type { EyeGroup } from '../lib/eyes'
  import type { MaterialItem } from '../lib/native/materials'
  import Section from './ui/Section.svelte'
  import Icon from './ui/Icon.svelte'

  interface Props {
    item: MaterialItem
    edit: (values: Record<string, unknown>) => void
  }
  let { item, edit }: Props = $props()

  // the previews, once the Rust shell has made sure their files are there
  let thumbs = $state<Record<string, string | null>>({})
  $effect(() => {
    fabricsReady()
      .then(() => Promise.all(FABRICS.map(async (f) => [f.key, await thumbUrl(fabricPreviewRel(f.key), 128)] as const)))
      .then((all) => (thumbs = Object.fromEntries(all)))
      .catch((e) => console.warn('fabric previews', e))
  })

  const groups = $derived<EyeGroup[]>([
    {
      key: 'fabrics',
      product: 'Built-in fabrics',
      tiles: FABRICS.map((f) => ({ key: f.key, name: f.label, rel: f.key, thumb: thumbs[f.key] ?? null, product: f.title, haystack: f.label.toLowerCase(), marked: true })),
    },
  ])
  const current = $derived(fabricOf(item.values, item.edited))
  const scale = $derived(item.values.fabricScale ?? FABRIC_DEFAULTS.fabricScale)
  const strength = $derived(item.values.fabricStrength ?? FABRIC_DEFAULTS.fabricStrength)
  const changed = $derived(FABRIC_KEYS.some((k) => item.edited.includes(k)))
</script>

<Section title="Fabric" id="clothes.fabric">
  {#snippet actions()}
    {#if changed}<button class="ghost" onclick={() => edit(fabricValues(null))} title="No fabric weave on this surface"><Icon name="reset" size={13} />Reset</button>{/if}
  {/snippet}
  <div class="fabric">
    <EyeGrid
      fitting={groups}
      unmarked={[]}
      {current}
      busy={null}
      ownThumb={null}
      ownLabel="None"
      ownHint="No fabric weave: the surface's own maps alone"
      onpick={(key) => edit(fabricValues(FABRICS.find((f) => f.key === key) ?? null))}
    />
    {#if current}
      <Slider label="Scale" value={scale} min={0.1} max={5} step={0.05} unit="×" reset={1} edited={item.edited.includes('fabricScale')} onreset={() => edit({ fabricScale: null })} title="The weave's size, times its natural size: 2 is twice as coarse" oninput={(x) => edit({ fabricScale: x })} />
      <Slider label="Strength" value={strength} max={2} reset={1} edited={item.edited.includes('fabricStrength')} onreset={() => edit({ fabricStrength: null })} title="How deep the weave's relief looks" oninput={(x) => edit({ fabricStrength: x })} />
    {:else}
      <p class="muted small">A weave laid over the surface as fine relief and roughness, at its real size.</p>
    {/if}
  </div>
</Section>

<style>
  .small {
    font-size: 11px;
    margin: 6px 0 0;
  }
  .fabric :global(.box) {
    margin-bottom: 8px;
  }
</style>
