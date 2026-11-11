<script lang="ts">
  // The viewport bar's Display: how the viewport draws the scene (shaded, clay, wire, normals), what it
  // draws over it (grid, markers, the axis gizmo, performance stats) and what a click in it does:
  // select, or read out the pixel (lib/native/pixelReadout). Saved with the settings (app.setView); the Display commands are the keys (G, the grid).
  import { app } from '../lib/state/app.svelte'
  import type { DisplayMode } from '../lib/options'
  import Dropdown from './ui/Dropdown.svelte'
  import Switch from './ui/Switch.svelte'
  import Icon from './ui/Icon.svelte'
  import { EXPOSURE_BANDS, EXPOSURE_CLIPPED, EXPOSURE_CRUSHED } from '../lib/native/exposureView'
  import { wipe } from '../lib/native/wipe.svelte'
  import { readout } from '../lib/native/pixelReadout.svelte'
  import { native } from '../lib/state/native.svelte'
  import { stillSampleRange } from '../lib/native/rtx'

  const V = $derived(app.settings.view)

  const DISPLAY: { id: DisplayMode; label: string; title: string }[] = [
    { id: 'shaded', label: 'Shaded', title: 'Materials, lights and shadows' },
    { id: 'clay', label: 'Clay', title: 'One neutral material, to judge shape and pose' },
    { id: 'wireframe', label: 'Wire', title: 'Polygon edges' },
    { id: 'normals', label: 'Normals', title: 'Surface normals as colours' },
    {
      id: 'exposure',
      label: 'Exposure',
      title: 'The shaded image in false colour: a band for each stop of exposure around middle grey, and what the image clips or crushes in colours of their own, to read which lights blow out and where a face sits',
    },
  ]
  // Views that check the scene rather than draw it, a row of their own (the renderer's debug views)
  const CHECKS: { id: DisplayMode; label: string; title: string }[] = [
    { id: 'material', label: 'Material', title: 'A colour for each material: which surface each pixel is, an eye\'s moisture from its cornea, one garment layer from the next' },
    { id: 'object', label: 'Object', title: 'A colour for each part of each prop: a figure\'s body, each garment, the hair' },
    {
      id: 'density',
      label: 'Density',
      title: 'How large the mesh\'s triangles are, from half a millimetre (violet) to half a metre (yellow): where an item came in with less detail, or a mesh is cut finer than it shows',
    },
    {
      id: 'facing',
      label: 'Facing',
      title: 'In magenta, where a surface\'s shading normal (with its normal and detail maps) turns away from you though the surface faces you: dark specks and odd highlights come from there',
    },
    {
      id: 'time',
      label: 'Time',
      title: 'How long each pixel took the GPU against the frame\'s average, from an eighth (violet) to eight times (yellow), and below, what took most of the frame: where to look first when a scene is slow. Each pixel is timed by the clock, so a cheap one that ran beside dear ones reads dearer, in blocks',
    },
    {
      id: 'samples',
      label: 'Samples',
      title: 'On a refining still, how many samples each pixel took before it was judged smooth enough, from the minimum (violet) to the cap (yellow): where a finished still\'s leftover noise was accepted, and what ran to the cap. The moving view shows the picture',
    },
  ]
  const current = $derived([...DISPLAY, ...CHECKS].find((d) => d.id === V.display) ?? DISPLAY[0])
  // The Density view's scale, as the renderer's (debug_colors.h.slang): viridis over 0.5 mm to 50 cm, log
  const DENSITY_STOPS = ['½ mm', '5 mm', '5 cm', '50 cm']
  // The Time view's scale, as the renderer's (pixel_time.h.slang): viridis over an eighth to eight times
  // the frame's average pixel, log; and its `time` topic, what took the frame's time, the dearest first
  const TIME_STOPS = ['⅛×', '½×', '2×', '8×']
  // The Samples view's scale, as the renderer's (adaptiveSamplesRamp in adaptive_stop.h.slang): viridis
  // from the still's minimum to its cap, log
  const samples = $derived(stillSampleRange(app.settings))
  type TimePart = { what: 'sky' | 'ground' | 'water' | 'mesh' | 'rest'; prop?: string; node?: number; name?: string; share: number; cost: number }
  const timeParts = $derived((native.topics.get('time') as { parts?: TimePart[] } | null | undefined)?.parts ?? [])
  function timeLabel(p: TimePart): string {
    if (p.what === 'sky') return 'Background'
    if (p.what === 'ground') return 'Ground'
    if (p.what === 'water') return 'Water'
    if (p.what === 'rest') return 'Everything else'
    return p.name || native.prop(p.prop)?.name || 'A mesh'
  }
</script>

<Dropdown label="Display" variant="ghost" title="How the viewport draws the scene, and what it shows over it">
  {#snippet trigger()}{current.label}<Icon name="chevron-down" size={12} stroke={2.2} />{/snippet}
  <div class="seg" role="group" aria-label="Display mode">
    {#each DISPLAY as d (d.id)}
      <button class:on={V.display === d.id} aria-pressed={V.display === d.id} onclick={() => app.setView({ display: d.id })} title={d.title}>{d.label}</button>
    {/each}
  </div>
  <div class="seg" role="group" aria-label="Check views">
    {#each CHECKS as d (d.id)}
      <button class:on={V.display === d.id} aria-pressed={V.display === d.id} onclick={() => app.setView({ display: d.id })} title={d.title}>{d.label}</button>
    {/each}
  </div>
  {#if V.display === 'density'}
    <div class="ramp" aria-label="Triangle size, violet small to yellow large">
      <i></i>
      <div>{#each DENSITY_STOPS as s (s)}<span>{s}</span>{/each}</div>
    </div>
  {:else if V.display === 'facing'}
    <div class="note"><i></i>the shading normal turns away from you</div>
  {:else if V.display === 'time'}
    <div class="ramp" aria-label="GPU time a pixel, against the frame's average: violet less, yellow more">
      <i></i>
      <div>{#each TIME_STOPS as s (s)}<span>{s}</span>{/each}</div>
    </div>
    {#if timeParts.length}
      <div class="times" role="list" aria-label="What took the frame's time">
        {#each timeParts as p, i (i)}
          <div role="listitem" title={p.prop ? (native.prop(p.prop)?.name ?? '') : ''}>
            <span class="what">{timeLabel(p)}</span>
            <span>{Math.round(p.share * 100)}%</span>
            <span class="cost" title="Its pixels' time against the frame's average pixel">{p.cost.toFixed(1)}×</span>
          </div>
        {/each}
      </div>
    {/if}
  {:else if V.display === 'samples'}
    {#if samples.stops}
      <div class="ramp" aria-label="Samples a pixel of the still took: violet the minimum, yellow the cap">
        <i></i>
        <div><span>{samples.min}</span><span>{samples.cap} (cap)</span></div>
      </div>
    {:else}
      <div class="hint">
        {app.settings.rtxStillQuality === 'exact'
          ? 'Still quality is Exact: every pixel takes the cap, so there is nothing to map.'
          : `The minimum (${samples.min}) is not below the cap (${samples.cap}): every pixel takes the cap. Raise the cap in the Render tab to see a map.`}
      </div>
    {/if}
  {/if}
  {#if V.display === 'exposure'}
    <div class="legend" role="list" aria-label="Exposure bands, in stops from middle grey">
      {#each [EXPOSURE_CRUSHED, ...EXPOSURE_BANDS, EXPOSURE_CLIPPED] as b (b.label)}
        <span role="listitem" title={b.title}><i style:background={b.color}></i>{b.label}</span>
      {/each}
    </div>
  {/if}
  <Switch
    label="Wipe against a kept frame"
    title="Keeps the image as it is now. Change something, then drag the divider across the viewport: the kept frame on its left, the live image on its right. Resizing the viewport drops the kept frame"
    checked={wipe.on}
    onchange={(on) => (on ? wipe.keep() : wipe.end())}
  />
  <Switch label="Grid" title="Ground grid under the model (G)" checked={V.grid} onchange={(on) => app.setView({ grid: on })} />
  <Switch label="Camera and light markers" title="Cameras and lights have no mesh: they show as line markers you can click" checked={V.helpers} onchange={(on) => app.setView({ helpers: on })} />
  <Switch label="Axis gizmo" title="Axis gizmo in the corner; click an axis to look along it" checked={V.gizmo} onchange={(on) => app.setView({ gizmo: on })} />
  <Switch label="Performance stats" title="Frame rate, total CPU and GPU time, input latency and GPU memory, in the viewport's corner" checked={V.stats} onchange={(on) => app.setView({ stats: on })} />
  {#if V.stats}
    <Switch label="Function times" title="Add CPU and GPU time per renderer function to the performance stats" checked={V.statsFunctions} onchange={(on) => app.setView({ statsFunctions: on })} />
  {/if}
  <hr />
  <Switch
    label="Pixel readout"
    title="A click in the viewport reads that pixel instead of selecting: the surface there, its material as the renderer sees it with its textures (colour, roughness, metal, IOR, emission), and how bright the image is there, in cd/m² and in stops from middle grey. It reads again as the still refines, so the numbers settle with the image"
    checked={readout.on}
    onchange={(on) => (on ? readout.start() : readout.end())}
  />
</Dropdown>

<style>
  .seg {
    margin-bottom: 6px;
  }

  .legend {
    display: flex;
    gap: 2px;
    margin-bottom: 6px;
    font-size: 10px;
    color: var(--muted);
  }

  .legend span {
    display: flex;
    flex-direction: column;
    align-items: center;
    flex: 1;
    gap: 2px;
  }

  .legend i {
    display: block;
    width: 100%;
    height: 10px;
    border-radius: 2px;
  }

  .ramp {
    margin-bottom: 6px;
    font-size: 10px;
    color: var(--muted);
  }

  .ramp i {
    display: block;
    height: 10px;
    border-radius: 2px;
    background: linear-gradient(to right, #440154, #3b528b, #21918c, #5ec962, #fde725);
  }

  .ramp div {
    display: flex;
    justify-content: space-between;
    margin-top: 2px;
  }

  .times {
    margin-bottom: 6px;
    font-size: 11px;
  }

  .times div {
    display: flex;
    gap: 8px;
  }

  .times .what {
    flex: 1;
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }

  .times .cost {
    width: 3.5em;
    text-align: right;
    color: var(--muted);
  }

  .note {
    display: flex;
    align-items: center;
    gap: 6px;
    margin-bottom: 6px;
    font-size: 10px;
    color: var(--muted);
  }

  .note i {
    width: 10px;
    height: 10px;
    border-radius: 2px;
    background: rgb(242 51 191);
  }

  .hint {
    margin-bottom: 6px;
    font-size: 10px;
    color: var(--muted);
  }

  hr {
    border: none;
    border-top: 1px solid var(--line);
    margin: 6px 0;
  }
</style>
