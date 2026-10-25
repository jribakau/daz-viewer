<script lang="ts">
  import { app } from '../lib/state/app.svelte'
  import { native } from '../lib/state/native.svelte'
  import Slider from './Slider.svelte'
  import { fovForFocalLength, type DisplayMode, type ViewName } from '../lib/options'
  import { addCamera, lookThrough } from '../lib/native/sceneActions'

  // the lens of the view in use: the free view's, or the camera's the viewport looks through
  const C = $derived(app.lens)
  const V = $derived(app.settings.view)
  const cameras = $derived(native.props.filter((p) => p.kind === 'camera'))
  const viewCamera = $derived(native.prop(native.viewCamera))

  const LENSES = [24, 35, 50, 85, 135]
  const F_STOPS = [1.2, 1.4, 2, 2.8, 4, 5.6, 8, 11, 16, 22]
  const BLADES = [0, 5, 6, 7, 8, 9]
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

<div class="section">
  <div class="row between">
    <h3>View</h3>
    <button onclick={addCamera} disabled={!native.base} title="Place a camera where the view is, to come back to it or render from it">Camera from view</button>
  </div>
  <label class="field" title="The free view orbits on its own; looking through a camera, orbiting moves that camera unless it is locked (0 cycles the cameras)">
    <span>Look through</span>
    <select value={viewCamera?.id ?? ''} onchange={(e) => void lookThrough(e.currentTarget.value || null)}>
      <option value="">Perspective (free view)</option>
      {#each cameras as c (c.id)}<option value={c.id}>{c.name}{c.camera?.locked ? ' (locked)' : ''}</option>{/each}
    </select>
    <span></span>
  </label>
  {#if viewCamera}
    <p class="muted small">
      {viewCamera.camera?.locked ? `${viewCamera.name} is locked: unlock it in the Scene tab to move it.` : `Orbiting, panning and zooming move ${viewCamera.name}.`}
    </p>
  {/if}
</div>

<div class="section">
  <h3>{viewCamera ? `Lens of ${viewCamera.name}` : 'Lens'}</h3>
  <Slider label="Focal length" title="Lens focal length in mm (35 mm film)" value={C.focalLength} min={14} max={200} step={1} digits={0} reset={40} oninput={(v) => app.setCamera({ focalLength: v })} />
  <div class="chips">
    {#each LENSES as mm (mm)}
      <button class:on={Math.round(C.focalLength) === mm} aria-pressed={Math.round(C.focalLength) === mm} onclick={() => app.setCamera({ focalLength: mm })}>{mm}</button>
    {/each}
    <span class="muted small fov">{fov.toFixed(1)}° vertical</span>
  </div>

  <div class="views">
    {#each VIEWS as v (v.id)}
      <button onclick={() => viewFrom(v.id)} title="{v.label} view ({v.key})">{v.label}</button>
    {/each}
    <button onclick={() => viewFrom('threeQuarter')} title="Three-quarter view">¾</button>
    <button onclick={() => native.cmd('camera.frame').catch(() => {})} disabled={!hasScene} title="Frame the whole scene (F)">Frame all</button>
    <button
      onclick={() => native.cmd('camera.frame', { selected: true }).catch(() => {})}
      disabled={!hasSelection}
      title="Frame the selection (Shift+F)">Frame selected</button>
  </div>
</div>

<div class="section">
  <div class="row between">
    <h3>Depth of field</h3>
    <input type="checkbox" checked={C.dof} onchange={(e) => app.setCamera({ dof: e.currentTarget.checked })} aria-label="Depth of field" />
  </div>
  {#if C.dof}
    <label class="field" title="Lower numbers blur more">
      <span>Aperture</span>
      <select value={String(C.fStop)} onchange={(e) => app.setCamera({ fStop: +e.currentTarget.value })}>
        {#each F_STOPS as f (f)}<option value={String(f)}>f/{f}</option>{/each}
      </select>
      <span></span>
    </label>
    <label class="field" title="The aperture's shape, which out-of-focus highlights take">
      <span>Blades</span>
      <select value={String(C.blades)} onchange={(e) => app.setCamera({ blades: +e.currentTarget.value })}>
        {#each BLADES as n (n)}<option value={String(n)}>{n ? n : 'Round'}</option>{/each}
      </select>
      <span></span>
    </label>
    {#if C.blades}
      <Slider label="Blade rotation (°)" value={C.bladeRotation} min={0} max={Math.round(360 / C.blades)} step={1} digits={0} reset={0} oninput={(v) => app.setCamera({ bladeRotation: v })} />
    {/if}
    <label class="field">
      <span>Focus on</span>
      <select value={C.focusMode} onchange={(e) => app.setCamera({ focusMode: e.currentTarget.value as 'target' | 'manual' })}>
        <option value="target">Orbit target</option>
        <option value="manual">Fixed distance</option>
      </select>
      <span></span>
    </label>
    {#if C.focusMode === 'manual'}
      <Slider label="Distance (m)" value={C.focusDistance} min={0.05} max={focusMax} step={0.01} oninput={(v) => app.setCamera({ focusDistance: v })} />
    {/if}
  {/if}
  <p class="muted small">Rendered in RTX; the real-time view stays sharp.</p>
</div>


<div class="section">
  <h3>Display</h3>
  <div class="seg" role="group" aria-label="Display mode">
    {#each DISPLAY as d (d.id)}
      <button class:on={V.display === d.id} aria-pressed={V.display === d.id} onclick={() => app.setView({ display: d.id })} title={d.title}>{d.label}</button>
    {/each}
  </div>
  <label class="field" title="Ground grid under the model (G)"><span>Grid</span><input type="checkbox" checked={V.grid} onchange={(e) => app.setView({ grid: e.currentTarget.checked })} /><span></span></label>
  <label class="field" title="Cameras and lights have no mesh: they show as line markers you can click"
    ><span>Helpers</span><input type="checkbox" checked={V.helpers} onchange={(e) => app.setView({ helpers: e.currentTarget.checked })} /><span></span></label
  >
  <label class="field" title="Axis gizmo in the corner; click an axis to look along it"
    ><span>Axis gizmo</span><input type="checkbox" checked={V.gizmo} onchange={(e) => app.setView({ gizmo: e.currentTarget.checked })} /><span></span></label
  >
  <label class="field" title="Frame rate, CPU and GPU time per renderer pass, input latency and GPU memory, in the viewport's corner"
    ><span>Performance stats</span><input type="checkbox" checked={V.stats} onchange={(e) => app.setView({ stats: e.currentTarget.checked })} /><span></span></label
  >
  <p class="muted small">
    Press ? (or F1) for the keyboard shortcuts.
  </p>
</div>

<style>
  .small {
    font-size: 11px;
    line-height: 1.45;
  }

  .between {
    justify-content: space-between;
    margin-bottom: 6px;
  }

  .between h3 {
    margin: 0;
  }

  .chips {
    margin: 2px 0 10px;
  }

  .fov {
    margin-left: auto;
  }

  .views {
    display: grid;
    grid-template-columns: repeat(4, 1fr);
    gap: 4px;
  }

  .views button {
    padding: 4px 2px;
    font-size: 12px;
  }

  /* Front Back Right Left / Top Bottom ¾ / Frame all, Frame selected */
  .views button:nth-last-child(-n + 3) {
    grid-column: span 2;
  }

  .seg {
    margin-bottom: 6px;
  }

  .seg button {
    flex: 1;
    padding: 4px 2px;
    font-size: 12px;
  }
</style>
