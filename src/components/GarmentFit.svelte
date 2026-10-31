<script lang="ts">
  // How close a garment sits on the body: the collider (figure/wardrobe/collider.hpp) pulls it in as
  // far as this says, again as the pose changes, and over whatever is worn under it.
  import { app } from '../lib/state/app.svelte'
  import { native } from '../lib/state/native.svelte'
  import { frameBatch } from '../lib/frameBatch'
  import type { WornItemInfo } from '../lib/native/materials'
  import Section from './ui/Section.svelte'
  import Slider from './Slider.svelte'

  let { figure, id, info }: { figure: string; id: string; info: WornItemInfo } = $props()

  const draped = $derived(!!info.cloth?.on)
  const collision = $derived(native.propTopic<{ collision?: { enabled?: boolean } }>('wardrobe/', figure)?.collision?.enabled !== false)

  const batch = frameBatch<unknown>((latest) => {
    return native.cmd('wardrobe.tight', { prop: figure, item: id, amount: latest.get('amount') }).catch((e) => app.notify(`Could not change ${info.label}: ${(e as Error).message ?? e}`, 'error', 8000))
  })
  $effect(() => () => batch.discard())
</script>

<Section title="Fit" id="clothes.fit">
  <Slider
    label="Skin tight"
    value={info.tight ?? 0}
    reset={0}
    disabled={draped || !collision}
    title="Pulls the garment onto the body: 0 as it was made, 1 on the skin. Fabric hanging more than a few centimetres off stays free, and skin fully under opaque fabric isn't drawn, so it can't show through."
    oninput={(x) => batch.push('amount', x)}
  />
  {#if draped}
    <p class="hint">dForce drapes this garment, so it fits by the simulation instead.</p>
  {:else if !collision}
    <p class="hint">Needs collision, which is off for this figure.</p>
  {/if}
</Section>
