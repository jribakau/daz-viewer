<script lang="ts">
  // The View tab: how the camera sees the scene. Which camera the viewport looks through and the
  // standard views, the lens of the view in use (the free view's, or that camera's), its exposure
  // and the picture's colour (ExposurePanel), and how the viewport draws. What lights the scene is
  // the Light tab's.
  import { app } from '../lib/state/app.svelte'
  import { native } from '../lib/state/native.svelte'
  import { fovForFocalLength, type DisplayMode, type ViewName } from '../lib/options'
  import { addCamera, lookThrough } from '../lib/native/sceneActions'
  import LensControls from './LensControls.svelte'
  import ExposurePanel from './ExposurePanel.svelte'
  import Section from './ui/Section.svelte'
  import Switch from './ui/Switch.svelte'
  import Icon from './ui/Icon.svelte'

  // the lens of the view in use: the free view's, or the camera's the viewport looks through
  const C = $derived(app.lens)
  const V = $derived(app.settings.view)
  const cameras = $derived(native.props.filter((p) => p.kind === 'camera'))
  const viewCamera = $derived(native.prop(native.viewCamera))

  const VIEWS: { id: ViewName; label: string; key: string }[] = [
    { id: 'front', label: 'Front', key: '1' },
    { id: 'back', label: 'Back', key: 'Ctrl+1' },
    { id: 'right', label: 'Right', key: '3' },
    { id: 'left', label: 'Left', key: 'Ctrl+3' },
    { id: 'top', label: 'Top', key: '7' },
    { id: 'bottom', label: 'Bottom', key: 'Ctrl+7' },
  ]
  const DISPLAY: { id: DisplayMode; label: string; title: string }[] = [
    { id: 'shaded', label: 'Shaded', title: 'Materials, lights and shadows' },
    { id: 'clay', label: 'Clay', title: 'One neutral material, to judge shape and pose' },
    { id: 'wireframe', label: 'Wire', title: 'Polygon edges' },
    { id: 'normals', label: 'Normals', title: 'Surface normals as colours' },
  ]

  // the frame's aspect, as the renderer draws it
  const fov = $derived(fovForFocalLength(C.focalLength, native.size.width > 0 && native.size.height > 0 ? native.size.width / native.size.height : 16 / 9))
  // the orbit distance, from the camera topic, sets how far manual focus reaches
  const targetDistance = $derived.by(() => {
    const cam = native.topics.camera as { position?: number[]; target?: number[] } | undefined
    if (!cam?.position || !cam.target) return 3
    return Math.hypot(cam.position[0] - cam.target[0], cam.position[1] - cam.target[1], cam.position[2] - cam.target[2])
  })
  const focusMax = $derived(Math.max(10, Math.ceil(targetDistance * 3)))
  const hasSelection = $derived(native.selectedProp != null)
  const hasScene = $derived(native.props.length > 0)

  function viewFrom(name: ViewName) {
    native.cmd('camera.view', { name }).catch((e) => app.notify(String(e), 'error'))
  }
</script>

<Section title="Camera" id="view.camera">
  {#snippet actions()}
    <button class="ghost" onclick={addCamera} disabled={!native.base} title="Place a camera where the view is, to come back to it or render from it"><Icon name="plus" size={13} stroke={2.2} />Camera from view</button>
  {/snippet}
  <label class="field" title="The free view orbits on its own; looking through a camera, orbiting moves that camera unless it is locked (0 cycles the cameras)">
    <span>Look through</span>
    <select class="wide" value={viewCamera?.id ?? ''} onchange={(e) => void lookThrough(e.currentTarget.value || null)}>
      <option value="">Perspective (free view)</option>
      {#each cameras as c (c.id)}<option value={c.id}>{c.name}{c.camera?.locked ? ' (locked)' : ''}</option>{/each}
    </select>
  </label>
  {#if viewCamera}
    <p class="hint">
      {viewCamera.camera?.locked ? `${viewCamera.name} is locked: unlock it in the Scene tab to move it.` : `Orbiting, panning and zooming move ${viewCamera.name}.`}
    </p>
  {/if}
  <div class="views">
    {#each VIEWS as v (v.id)}
      <button onclick={() => viewFrom(v.id)} title="{v.label} view ({v.key})">{v.label}</button>
    {/each}
    <button onclick={() => viewFrom('threeQuarter')} title="Three-quarter view">¾</button>
    <button onclick={() => native.cmd('camera.frame').catch(() => {})} disabled={!hasScene} title="Frame the whole scene (F)"><Icon name="frame" size={13} />Frame all</button>
    <button onclick={() => native.cmd('camera.frame', { selected: true }).catch(() => {})} disabled={!hasSelection} title="Frame the selection (Shift+F)"><Icon name="frame" size={13} />Selected</button>
  </div>
</Section>

<LensControls id="view" title={viewCamera ? `Lens of ${viewCamera.name}` : 'Lens'} lens={C} set={(patch) => app.setCamera(patch)} {focusMax} {fov} />

<ExposurePanel />

<Section title="Display" id="view.display">
  <div class="seg display" role="group" aria-label="Display mode">
    {#each DISPLAY as d (d.id)}
      <button class:on={V.display === d.id} aria-pressed={V.display === d.id} onclick={() => app.setView({ display: d.id })} title={d.title}>{d.label}</button>
    {/each}
  </div>
  <Switch label="Grid" title="Ground grid under the model (G)" checked={V.grid} onchange={(on) => app.setView({ grid: on })} />
  <Switch label="Camera and light markers" title="Cameras and lights have no mesh: they show as line markers you can click" checked={V.helpers} onchange={(on) => app.setView({ helpers: on })} />
  <Switch label="Click to select" title="A click in the viewport selects what it hits. Off, clicks leave the selection as it is (select in the Scene tab instead), and a double-click still centres the view" checked={V.select} onchange={(on) => app.setView({ select: on })} />
  <Switch label="Axis gizmo" title="Axis gizmo in the corner; click an axis to look along it" checked={V.gizmo} onchange={(on) => app.setView({ gizmo: on })} />
  <Switch label="Performance stats" title="Frame rate, total CPU and GPU time, input latency and GPU memory, in the viewport's corner" checked={V.stats} onchange={(on) => app.setView({ stats: on })} />
  <Switch label="Function times" title="Add CPU and GPU time per renderer function to the performance stats" checked={V.statsFunctions} disabled={!V.stats} onchange={(on) => app.setView({ statsFunctions: on })} />
  <p class="hint">Ctrl+K, ? or F1 lists every command and its shortcut.</p>
</Section>

<style>
  .wide {
    grid-column: 2 / 4;
    width: 100%;
  }

  .views {
    display: grid;
    grid-template-columns: repeat(4, 1fr);
    gap: 4px;
    margin-top: 8px;
  }

  .views button {
    padding: 3px 2px;
    font-size: 12px;
  }

  /* Front Back Right Left / Top Bottom ¾ / Frame all, Frame selected */
  .views button:nth-last-child(-n + 3) {
    grid-column: span 2;
  }

  .display {
    margin-bottom: 6px;
  }
</style>
