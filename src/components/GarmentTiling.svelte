<script lang="ts">
  // A garment surface's map tiling in the Wardrobe tab: how many times its maps repeat across and
  // down (times the tiling it came with; "Keep square" moves both together), their offset and their
  // turn. It moves every map that follows the surface's UVs, not a fabric's weave, which keeps its
  // own size. Live while dragging: the caller batches the values once a frame.
  import { untrack } from 'svelte'
  import Slider from './Slider.svelte'
  import { isDefaultUv, isSquare, tileValues, uvOf, uvResetValues, UV_KEYS } from '../lib/textureSlots'
  import type { MaterialItem } from '../lib/native/materials'
  import Section from './ui/Section.svelte'
  import Icon from './ui/Icon.svelte'

  interface Props {
    item: MaterialItem
    edit: (values: Record<string, unknown>) => void
  }
  let { item, edit }: Props = $props()

  const uv = $derived(uvOf(item.values))
  const changed = $derived(!isDefaultUv(uv) || UV_KEYS.some((k) => item.edited.includes(k)))
  const marked = (...keys: string[]) => keys.some((k) => item.edited.includes(k))
  // square while the two are the same; unticked, they part
  let square = $state(untrack(() => isSquare(uvOf(item.values))))
</script>

<Section title="Tiling" id="clothes.tiling">
  {#snippet actions()}
    {#if changed}<button class="ghost" onclick={() => edit(uvResetValues())} title="The maps as the surface came: its own tiling, no offset, no turn"><Icon name="reset" size={13} />Reset</button>{/if}
  {/snippet}
  {#if square}
    <Slider label="Tiles" edited={marked('uvScaleU', 'uvScaleV')} onreset={() => edit({ uvScaleU: null, uvScaleV: null })} value={uv.uvScaleU} min={0.1} max={20} step={0.05} unit="×" reset={1} title="How many times the maps repeat, times the surface's own tiling" oninput={(x) => edit(tileValues('u', x, true))} />
  {:else}
    <Slider label="Tiles across" edited={marked('uvScaleU')} onreset={() => edit({ uvScaleU: null })} value={uv.uvScaleU} min={0.1} max={20} step={0.05} unit="×" reset={1} title="How many times the maps repeat across (U), times the surface's own tiling" oninput={(x) => edit(tileValues('u', x, false))} />
    <Slider label="Tiles down" edited={marked('uvScaleV')} onreset={() => edit({ uvScaleV: null })} value={uv.uvScaleV} min={0.1} max={20} step={0.05} unit="×" reset={1} title="How many times the maps repeat down (V), times the surface's own tiling" oninput={(x) => edit(tileValues('v', x, false))} />
  {/if}
  <label class="row small square" title="Across and down repeat the same number of times, so the tiles keep the shape the surface gave them. Ticking it gives both the tiling across">
    <input
      type="checkbox"
      checked={square}
      onchange={(e) => {
        square = e.currentTarget.checked
        if (square && !isSquare(uv)) edit(tileValues('u', uv.uvScaleU, true))
      }}
    />
    Keep square
  </label>
  <Slider label="Offset across" edited={marked('uvOffsetU')} onreset={() => edit({ uvOffsetU: null })} value={uv.uvOffsetU} min={-1} max={1} step={0.01} reset={0} title="Slides the maps across, in tiles" oninput={(x) => edit({ uvOffsetU: x })} />
  <Slider label="Offset down" edited={marked('uvOffsetV')} onreset={() => edit({ uvOffsetV: null })} value={uv.uvOffsetV} min={-1} max={1} step={0.01} reset={0} title="Slides the maps down, in tiles" oninput={(x) => edit({ uvOffsetV: x })} />
  <Slider label="Rotation" edited={marked('uvRotation')} onreset={() => edit({ uvRotation: null })} value={uv.uvRotation} min={-180} max={180} step={1} digits={0} unit="°" reset={0} title="Turns the maps counter-clockwise" oninput={(x) => edit({ uvRotation: x })} />
</Section>

<style>
  .small {
    font-size: 11px;
  }
  .square {
    margin: 2px 0 4px;
    color: var(--muted);
  }
</style>
