<script lang="ts">
  import { app } from '../lib/state/app.svelte'
  import Slider from './Slider.svelte'
  import { fovForFocalLength, type DisplayMode, type ViewName } from '../lib/viewer/view'

  const C = $derived(app.settings.camera)
  const V = $derived(app.settings.view)
  const bookmarks = $derived(app.settings.cameraBookmarks)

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
  const RESOLUTIONS = [
    { value: 0, label: 'Device pixels (auto)' },
    { value: 0.5, label: '0.5× (fastest)' },
    { value: 0.75, label: '0.75×' },
    { value: 1, label: '1×' },
    { value: 1.5, label: '1.5×' },
    { value: 2, label: '2× (sharpest)' },
  ]

  // aspect isn't reactive; the readout follows lens changes, which is what it's for
  const fov = $derived(fovForFocalLength(C.focalLength, app.viewer?.camera.aspect ?? 16 / 9))
  const focusMax = $derived(Math.max(10, Math.ceil((app.viewer?.targetDistance ?? 3) * 3)))
  const hasSelection = $derived(!!app.selected)

  function saveView() {
    app.saveBookmark(`View ${bookmarks.length + 1}`)
  }

  function focusSelection() {
    const d = app.viewer?.selectionDistance()
    if (d) app.setCamera({ focusMode: 'manual', focusDistance: d })
  }

  function frameSelection() {
    if (!app.viewer?.frameSelection()) app.notify('Select a mesh first (click it in the viewport)', 'info')
  }
</script>

<div class="section">
  <h3>Camera</h3>
  <Slider label="Focal length" title="Lens focal length in mm (35 mm film)" value={C.focalLength} min={14} max={200} step={1} digits={0} reset={40} oninput={(v) => app.setCamera({ focalLength: v })} />
  <div class="chips">
    {#each LENSES as mm (mm)}
      <button class:on={Math.round(C.focalLength) === mm} onclick={() => app.setCamera({ focalLength: mm })}>{mm}</button>
    {/each}
    <span class="muted small fov">{fov.toFixed(1)}° vertical</span>
  </div>

  <div class="views">
    {#each VIEWS as v (v.id)}
      <button onclick={() => app.viewer?.viewFrom(v.id)} title="{v.label} view ({v.key})">{v.label}</button>
    {/each}
    <button onclick={() => app.viewer?.viewFrom('threeQuarter')} title="Three-quarter view">¾</button>
    <button onclick={() => app.viewer?.fitCamera(undefined, true)} disabled={!app.model} title="Frame the whole model (F)">Frame all</button>
    <button onclick={frameSelection} disabled={!hasSelection} title="Frame the selected mesh (Shift+F)">Frame selected</button>
  </div>
</div>

<div class="section">
  <div class="row between">
    <h3>Saved views</h3>
    <button onclick={saveView} disabled={!app.viewer} title="Remember the camera position, target and lens">Save view</button>
  </div>
  {#if bookmarks.length}
    <ul class="bookmarks">
      {#each bookmarks as b, i (i)}
        <li>
          <button class="go" onclick={() => app.goToBookmark(b)} title="{b.focalLength.toFixed(0)} mm">{b.name}</button>
          <span class="muted small">{b.focalLength.toFixed(0)} mm</span>
          <button class="ghost" onclick={() => app.deleteBookmark(i)} title="Delete" aria-label="Delete {b.name}">✕</button>
        </li>
      {/each}
    </ul>
  {:else}
    <p class="muted small">Save a camera view to come back to it, for example to render several models from the same angle.</p>
  {/if}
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
    <div class="row focus-tools">
      {#if app.pickingFocus}
        <button class="primary" onclick={() => app.cancelPickFocus()}>Click the model… (cancel)</button>
      {:else}
        <button onclick={() => app.pickFocus()} disabled={!app.model} title="Click a point on the model to focus there">Pick focus point</button>
      {/if}
      <button onclick={focusSelection} disabled={!hasSelection} title="Focus on the centre of the selected mesh">Focus selected</button>
    </div>
    <label class="field" title="Shape of out-of-focus highlights (path tracer)">
      <span>Bokeh shape</span>
      <select value={String(C.apertureBlades)} onchange={(e) => app.setCamera({ apertureBlades: +e.currentTarget.value })}>
        {#each BLADES as b (b)}<option value={String(b)}>{b === 0 ? 'Round' : `${b} blades`}</option>{/each}
      </select>
      <span></span>
    </label>
  {/if}
  <p class="muted small">Rendered by the path tracer and the RTX renderer; the real-time view stays sharp.</p>
</div>

<div class="section">
  <h3>Navigation</h3>
  <Slider label="Orbit speed" value={C.rotateSpeed} min={0.1} max={3} reset={1} oninput={(v) => app.setCamera({ rotateSpeed: v })} />
  <Slider label="Zoom speed" value={C.zoomSpeed} min={0.1} max={3} reset={1} oninput={(v) => app.setCamera({ zoomSpeed: v })} />
  <Slider label="Pan speed" value={C.panSpeed} min={0.1} max={3} reset={1} oninput={(v) => app.setCamera({ panSpeed: v })} />
  <label class="field" title="Ease the camera to a stop after you let go"
    ><span>Smooth motion</span><input type="checkbox" checked={C.damping} onchange={(e) => app.setCamera({ damping: e.currentTarget.checked })} /><span></span></label
  >
  <label class="field" title="Zoom towards the point under the mouse instead of the orbit target"
    ><span>Zoom to cursor</span><input type="checkbox" checked={C.zoomToCursor} onchange={(e) => app.setCamera({ zoomToCursor: e.currentTarget.checked })} /><span></span></label
  >
  <label class="field" title="Orbit around the model continuously"
    ><span>Turntable</span><input type="checkbox" checked={C.autoRotate} onchange={(e) => app.setCamera({ autoRotate: e.currentTarget.checked })} /><span></span></label
  >
  {#if C.autoRotate}
    <Slider label="Turntable speed" value={C.autoRotateSpeed} min={0.2} max={12} step={0.1} digits={1} reset={2} oninput={(v) => app.setCamera({ autoRotateSpeed: v })} />
  {/if}
</div>

<div class="section">
  <h3>Viewport</h3>
  <div class="seg" role="group" aria-label="Display mode">
    {#each DISPLAY as d (d.id)}
      <button class:on={V.display === d.id} onclick={() => app.setView({ display: d.id })} title={d.title}>{d.label}</button>
    {/each}
  </div>
  <label class="field" title="Ground grid under the model (G)"><span>Grid</span><input type="checkbox" checked={V.grid} onchange={(e) => app.setView({ grid: e.currentTarget.checked })} /><span></span></label>
  <label class="field" title="Axis gizmo in the corner; click an axis to look along it"
    ><span>Axis gizmo</span><input type="checkbox" checked={V.gizmo} onchange={(e) => app.setView({ gizmo: e.currentTarget.checked })} /><span></span></label
  >
  <label class="field"><span>Stats overlay</span><input type="checkbox" checked={V.stats} onchange={(e) => app.setView({ stats: e.currentTarget.checked })} /><span></span></label>
  <label class="field"
    ><span>Selection box</span><input type="checkbox" checked={V.selectionBox} onchange={(e) => app.setView({ selectionBox: e.currentTarget.checked })} /><span></span></label
  >
  <label class="field" title="Real-time and path tracer resolution. Lower is faster, higher is sharper.">
    <span>Resolution</span>
    <select value={String(V.pixelRatio)} onchange={(e) => app.setView({ pixelRatio: +e.currentTarget.value })}>
      {#each RESOLUTIONS as r (r.value)}<option value={String(r.value)}>{r.label}</option>{/each}
    </select>
    <span></span>
  </label>
  <label class="field" title="Stop drawing about a second after the view stops changing. Saves GPU power and heat; nothing looks different."
    ><span>Idle when still</span><input type="checkbox" checked={V.idle} onchange={(e) => app.setView({ idle: e.currentTarget.checked })} /><span></span></label
  >
  <p class="muted small">Shortcuts: F frame · Shift+F frame selected · 1 / 3 / 7 front, right, top (Ctrl: opposite) · G grid · P path trace · Ctrl+S save image · Ctrl+E export</p>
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
    display: flex;
    align-items: center;
    gap: 4px;
    margin: 2px 0 10px;
  }

  .chips button {
    padding: 2px 8px;
    font-size: 12px;
  }

  .chips button.on,
  .seg button.on {
    background: var(--accent-2);
    border-color: var(--accent-2);
    color: white;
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

  .bookmarks {
    list-style: none;
    margin: 0;
    padding: 0;
    display: grid;
    gap: 3px;
  }

  .bookmarks li {
    display: flex;
    align-items: center;
    gap: 6px;
  }

  .bookmarks .go {
    flex: 1;
    text-align: left;
    overflow: hidden;
    text-overflow: ellipsis;
  }

  .bookmarks .ghost {
    padding: 2px 6px;
    color: var(--muted);
  }

  .focus-tools {
    margin: 4px 0;
  }

  .focus-tools button {
    flex: 1;
    padding: 4px 6px;
    font-size: 12px;
  }

  .seg {
    display: flex;
    margin-bottom: 6px;
  }

  .seg button {
    flex: 1;
    border-radius: 0;
    padding: 4px 2px;
    font-size: 12px;
  }

  .seg button + button {
    margin-left: -1px;
  }

  .seg button:first-child {
    border-radius: var(--radius) 0 0 var(--radius);
  }

  .seg button:last-child {
    border-radius: 0 var(--radius) var(--radius) 0;
  }
</style>
