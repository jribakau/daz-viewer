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
  const current = $derived(DISPLAY.find((d) => d.id === V.display) ?? DISPLAY[0])
</script>

<Dropdown label="Display" variant="ghost" title="How the viewport draws the scene, and what it shows over it">
  {#snippet trigger()}{current.label}<Icon name="chevron-down" size={12} stroke={2.2} />{/snippet}
  <div class="seg" role="group" aria-label="Display mode">
    {#each DISPLAY as d (d.id)}
      <button class:on={V.display === d.id} aria-pressed={V.display === d.id} onclick={() => app.setView({ display: d.id })} title={d.title}>{d.label}</button>
    {/each}
  </div>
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
    label="Click to select"
    title="A click in the viewport selects what it hits. Off, clicks leave the selection as it is (select in the Scene tab instead), and a double-click still centres the view"
    checked={V.select}
    disabled={readout.on}
    onchange={(on) => app.setView({ select: on })}
  />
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

  hr {
    border: none;
    border-top: 1px solid var(--line);
    margin: 6px 0;
  }
</style>
