<script lang="ts">
  // The pixel readout's card (lib/native/pixelReadout): a mark on the pixel clicked, and beside it what
  // is there and how bright it is, from the renderer's `inspect` topic. It updates as the still
  // refines. Placed beside the mark, on its left or above it near the viewport's edges.
  import { native } from '../lib/state/native.svelte'
  import { readout, brightness, materialRows, figures, type InspectTopic } from '../lib/native/pixelReadout.svelte'
  import type { MaterialsTopic } from '../lib/native/materials'
  import Icon from './ui/Icon.svelte'

  let { width, height }: { width: number; height: number } = $props()

  const CARD_W = 236
  const CARD_H = 250 // about its height with a full list: enough to flip it above the mark near the bottom
  const GAP = 14

  const topic = $derived(native.topics.get('inspect') as InspectTopic | null | undefined)
  const reading = $derived(readout.current(topic) ? topic : null)
  const what = $derived.by(() => {
    const t = reading
    if (!t) return ''
    if (t.hit === 'ground') return 'Ground'
    if (t.hit === 'water') return 'Water'
    if (!t.hit) return 'Nothing: the background'
    const prop = native.prop(t.prop)
    const items = native.propTopic<MaterialsTopic>('materials/', t.prop ?? null)?.items
    const surface = t.surface ? items?.[t.surface]?.name : undefined
    return [surface, prop?.name ?? t.name].filter(Boolean).join(' · ') || 'A surface'
  })
  const light = $derived(reading ? brightness(reading) : null)
  const rows = $derived(reading ? materialRows(reading) : [])
  const left = $derived(readout.point && readout.point.x + GAP + CARD_W > width ? readout.point.x - GAP - CARD_W : (readout.point?.x ?? 0) + GAP)
  const top = $derived(readout.point ? Math.max(4, Math.min(readout.point.y + GAP, height - CARD_H)) : 0)
</script>

{#if readout.point}
  <div class="mark" style:left="{readout.point.x}px" style:top="{readout.point.y}px" aria-hidden="true"></div>
  <!-- svelte-ignore a11y_no_static_element_interactions -->
  <div class="card" style:left="{Math.max(4, left)}px" style:top="{top}px" onpointerdown={(e) => e.stopPropagation()} ondblclick={(e) => e.stopPropagation()}>
    <header>
      <span class="what" title={what}>{reading ? what : 'Reading…'}</span>
      <button class="close" title="Hide this reading (clicks still read out)" aria-label="Hide this reading" onclick={() => (readout.point = null)}>
        <Icon name="close" size={11} stroke={2.4} />
      </button>
    </header>
    {#if reading && light}
      <div class="light"><b>{light.candelas}</b><span>{light.stops}</span></div>
      <div class="note">{light.note}{reading.distance !== undefined ? ` · ${figures(reading.distance)} m away` : ''}</div>
      {#if rows.length}
        <table>
          <tbody>
            {#each rows as r (r.label)}
              <tr>
                <th>{r.label}</th>
                <td>{#if r.swatch}<i class="swatch" style:background={r.swatch}></i>{/if}{r.value}</td>
              </tr>
            {/each}
          </tbody>
        </table>
        <div class="note">At its first hit, as the paths see it, textures applied</div>
      {/if}
    {/if}
  </div>
{/if}

<style>
  .mark {
    position: absolute;
    width: 13px;
    height: 13px;
    margin: -7px 0 0 -7px;
    border: 1.5px solid #fff;
    border-radius: 50%;
    box-shadow:
      0 0 0 1px rgb(0 0 0 / 0.6),
      inset 0 0 0 1px rgb(0 0 0 / 0.6);
    pointer-events: none;
  }

  .card {
    position: absolute;
    width: 236px;
    padding: 7px 10px 8px;
    border-radius: var(--radius-lg);
    background: var(--glass);
    border: 1px solid var(--glass-line);
    backdrop-filter: blur(10px);
    color: var(--text);
    font: 11px/1.45 var(--mono);
  }

  header {
    display: flex;
    align-items: center;
    gap: 6px;
  }

  .what {
    flex: 1;
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
    font-family: var(--sans, inherit);
    font-weight: 600;
  }

  .close {
    display: grid;
    place-items: center;
    width: 18px;
    height: 18px;
    padding: 0;
    border: none;
    border-radius: 4px;
    background: transparent;
    color: var(--muted);
    cursor: pointer;
  }

  .close:hover {
    color: var(--text);
    background: var(--glass-line);
  }

  .light {
    display: flex;
    align-items: baseline;
    justify-content: space-between;
    margin-top: 4px;
    font-size: 13px;
  }

  .light span {
    font-size: 11px;
    color: var(--muted);
  }

  .note {
    color: var(--muted);
    font-size: 10px;
  }

  table {
    width: 100%;
    margin-top: 6px;
    border-collapse: collapse;
  }

  th {
    font-weight: normal;
    color: var(--muted);
    text-align: left;
    padding: 0 8px 0 0;
    white-space: nowrap;
  }

  td {
    text-align: right;
    padding: 0;
  }

  .swatch {
    display: inline-block;
    width: 9px;
    height: 9px;
    margin-right: 5px;
    border-radius: 2px;
    vertical-align: -1px;
    box-shadow: 0 0 0 1px var(--glass-line);
  }
</style>
