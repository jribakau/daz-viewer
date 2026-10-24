<script lang="ts">
  import { app } from '../lib/state/app.svelte'
  import { native } from '../lib/state/native.svelte'
  import Slider from './Slider.svelte'
  import { fovForFocalLength, type DisplayMode, type ViewName } from '../lib/options'

  const C = $derived(app.settings.camera)
  const V = $derived(app.settings.view)
  const bookmarks = $derived(app.settings.cameraBookmarks)

  const LENSES = [24, 35, 50, 85, 135]
  const F_STOPS = [1.2, 1.4, 2, 2.8, 4, 5.6, 8, 11, 16, 22]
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
  const hasSelection = $derived((native.topics.selection as { node?: number | null } | undefined)?.node != null)
  const hasScene = $derived(!!(native.topics.scene as { figure?: string } | undefined)?.figure)

  function viewFrom(name: ViewName) {
    native.cmd('camera.view', { name }).catch((e) => app.notify(String(e), 'error'))
  }

  function saveView() {
    app.saveBookmark(`View ${bookmarks.length + 1}`)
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
      <button onclick={() => viewFrom(v.id)} title="{v.label} view ({v.key})">{v.label}</button>
    {/each}
    <button onclick={() => viewFrom('threeQuarter')} title="Three-quarter view">¾</button>
    <button onclick={() => native.cmd('camera.frame').catch(() => {})} disabled={!hasScene} title="Frame the whole model (F)">Frame all</button>
    <button
      onclick={() => native.cmd('camera.frame', { selected: true }).catch(() => {})}
      disabled={!hasSelection}
      title="Frame the selected mesh (Shift+F)">Frame selected</button>
  </div>
</div>

<div class="section">
  <div class="row between">
    <h3>Saved views</h3>
    <button onclick={saveView} disabled={!native.base} title="Remember the camera position, target and lens">Save view</button>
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
  {/if}
  <p class="muted small">Rendered in RTX; the real-time view stays sharp.</p>
</div>


<div class="section">
  <h3>Display</h3>
  <div class="seg" role="group" aria-label="Display mode">
    {#each DISPLAY as d (d.id)}
      <button class:on={V.display === d.id} onclick={() => app.setView({ display: d.id })} title={d.title}>{d.label}</button>
    {/each}
  </div>
  <label class="field" title="Ground grid under the model (G)"><span>Grid</span><input type="checkbox" checked={V.grid} onchange={(e) => app.setView({ grid: e.currentTarget.checked })} /><span></span></label>
  <label class="field" title="Axis gizmo in the corner; click an axis to look along it"
    ><span>Axis gizmo</span><input type="checkbox" checked={V.gizmo} onchange={(e) => app.setView({ gizmo: e.currentTarget.checked })} /><span></span></label
  >
  <p class="muted small">Shortcuts: F frame · Shift+F frame selected · 1 / 3 / 7 front, right, top (Ctrl: opposite) · G grid · Ctrl+S save image · Ctrl+E export</p>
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
