<script lang="ts">
  // The selected prop: where it stands (position, rotation, scale), and what its kind has: a
  // camera's lens and lock, a light's colour and strength, a figure's or model's statistics, what a
  // figure wears, and the nodes inside it. Edits go to the renderer at once (prop.set); the gizmo in
  // the viewport moves the same values.
  import { native } from '../lib/state/native.svelte'
  import { app } from '../lib/state/app.svelte'
  import { exportModel } from '../lib/actions'
  import { lookThrough } from '../lib/native/sceneActions'
  import type { CameraLens, PropInfo, PropLight, Vec3 } from '../lib/native/props'
  import Slider from './Slider.svelte'
  import Vec3Input from './Vec3Input.svelte'

  interface Props {
    prop: PropInfo
  }
  let { prop }: Props = $props()

  const fail = (e: unknown) => app.notify(String((e as Error).message ?? e), 'error')
  const set = (args: Record<string, unknown>) => native.cmd('prop.set', { prop: prop.id, ...args }).catch(fail)

  const t = $derived(prop.transform)
  let uniform = $state(true)
  const evenScale = $derived(Math.abs(t.s[0] - t.s[1]) < 1e-6 && Math.abs(t.s[1] - t.s[2]) < 1e-6)

  // ---- camera
  const LENSES = [24, 35, 50, 85, 135]
  const F_STOPS = [1.2, 1.4, 2, 2.8, 4, 5.6, 8, 11, 16, 22]
  const cam = $derived(prop.camera)
  const looking = $derived(native.viewCamera === prop.id)
  const setCamera = (patch: Partial<CameraLens> & { locked?: boolean }) => set({ camera: patch })

  // ---- light
  const light = $derived(prop.light)
  const setLight = (patch: Partial<PropLight>) => set({ light: patch })
  const deg = (r: number) => (r * 180) / Math.PI
  const rad = (d: number) => (d * Math.PI) / 180

  // ---- figure
  interface WornItem {
    label: string
    kind: string
    rel: string
    visible: boolean
    own: boolean
  }
  interface Dforce {
    enabled: boolean
    active: boolean
    busy: boolean
  }
  const wardrobe = $derived(native.propTopic<{ items?: Record<string, WornItem> }>('wardrobe/', prop.id)?.items ?? {})
  const worn = $derived(Object.entries(wardrobe).map(([id, item]) => ({ id, item })))
  const dforce = $derived(native.propTopic<Dforce>('dforce/', prop.id))
  const show = (id: string, visible: boolean) => native.cmd('wardrobe.visible', { prop: prop.id, item: id, visible }).catch(fail)
  const takeOff = (id: string) => native.cmd('wardrobe.remove', { prop: prop.id, item: id }).catch(fail)

  const kindLabel = $derived(
    prop.kind === 'figure'
      ? (prop.generation || (prop.posable ? 'DAZ figure' : 'DAZ prop'))
      : prop.kind === 'model'
        ? `${prop.format ?? 'glTF'} model`
        : prop.kind === 'camera'
          ? 'Camera'
          : `${light?.type ?? ''} light`.replace(/^./, (c) => c.toUpperCase()),
  )
  const parentName = $derived(native.prop(prop.parent)?.name ?? null)
</script>

<div class="section">
  <div class="row head">
    <h3 title={prop.source ?? prop.name}>{prop.name}</h3>
    <span class="muted small">{kindLabel}</span>
  </div>
  {#if parentName}
    <p class="muted small">Rides on {parentName}: its place is relative to it.</p>
  {/if}
  <Vec3Input label="Position" value={t.t} step={0.01} digits={3} onchange={(v) => set({ transform: { t: v } })} />
  <Vec3Input label="Rotation" value={t.e} step={1} digits={1} unit="°" onchange={(v) => set({ transform: { e: v } })} />
  {#if prop.kind === 'figure' || prop.kind === 'model'}
    <div class="scale">
      <Vec3Input label="Scale" value={t.s} step={0.01} digits={3} linked={uniform && evenScale} onchange={(v: Vec3) => set({ transform: { s: v } })} />
      <label class="row muted small" title="One scale for all three axes"><input type="checkbox" bind:checked={uniform} /> Uniform</label>
    </div>
  {/if}
  <div class="row buttons">
    <button onclick={() => set({ transform: { t: [0, 0, 0], e: [0, 0, 0], s: [1, 1, 1] } })} title="Back to the origin, unturned, at its own size">Reset</button>
    {#if prop.kind === 'figure' || prop.kind === 'model'}
      <button onclick={() => native.cmd('camera.frame', { prop: prop.id }).catch(() => {})} title="Frame this prop in the view">Frame</button>
      <button onclick={() => exportModel({ prop: prop.id })} title="Save this prop as GLB, as it is now">Export GLB…</button>
    {/if}
  </div>
</div>

{#if cam}
  <div class="section">
    <div class="row head">
      <h3>Camera</h3>
      <button class:primary={!looking} onclick={() => lookThrough(looking ? null : prop.id)}>{looking ? 'Back to the free view' : 'Look through'}</button>
    </div>
    <Slider label="Focal length" title="Lens focal length in mm (35 mm film)" value={cam.focalLength} min={14} max={200} step={1} digits={0} reset={50} oninput={(v) => setCamera({ focalLength: v })} />
    <div class="chips">
      {#each LENSES as mm (mm)}
        <button class:on={Math.round(cam.focalLength) === mm} onclick={() => setCamera({ focalLength: mm })}>{mm}</button>
      {/each}
    </div>
    <label class="field" title="Orbiting while looking through a locked camera doesn't move it"
      ><span>Locked</span><input type="checkbox" checked={cam.locked} onchange={(e) => setCamera({ locked: e.currentTarget.checked })} /><span></span></label
    >
    <label class="field"><span>Depth of field</span><input type="checkbox" checked={cam.dof} onchange={(e) => setCamera({ dof: e.currentTarget.checked })} /><span></span></label>
    {#if cam.dof}
      <label class="field" title="Lower numbers blur more">
        <span>Aperture</span>
        <select value={String(cam.fStop)} onchange={(e) => setCamera({ fStop: +e.currentTarget.value })}>
          {#each F_STOPS as f (f)}<option value={String(f)}>f/{f}</option>{/each}
        </select>
        <span></span>
      </label>
      <label class="field">
        <span>Focus on</span>
        <select value={cam.focusMode} onchange={(e) => setCamera({ focusMode: e.currentTarget.value as 'target' | 'manual' })}>
          <option value="target">Orbit target</option>
          <option value="manual">Fixed distance</option>
        </select>
        <span></span>
      </label>
      {#if cam.focusMode === 'manual'}
        <Slider label="Distance (m)" value={cam.focusDistance} min={0.05} max={Math.max(10, Math.ceil(cam.targetDistance * 3))} step={0.01} oninput={(v) => setCamera({ focusDistance: v })} />
      {/if}
    {/if}
  </div>
{/if}

{#if light}
  <div class="section">
    <h3>Light</h3>
    <label class="field">
      <span>Type</span>
      <select value={light.type} onchange={(e) => setLight({ type: e.currentTarget.value as PropLight['type'] })}>
        <option value="point">Point</option>
        <option value="spot">Spot</option>
        <option value="directional">Directional</option>
      </select>
      <span></span>
    </label>
    <label class="field"><span>Colour</span><input type="color" value={light.color} oninput={(e) => setLight({ color: e.currentTarget.value })} /><span></span></label>
    {#if light.type === 'directional'}
      <Slider label="Strength (lux)" value={light.intensity} min={0} max={20} step={0.1} digits={1} oninput={(v) => setLight({ intensity: v })} />
    {:else}
      <Slider label="Strength (cd)" value={light.intensity} min={0} max={500} step={1} digits={0} oninput={(v) => setLight({ intensity: v })} />
    {/if}
    <Slider
      label={light.type === 'directional' ? 'Softness' : 'Size (m)'}
      title={light.type === 'directional' ? 'How wide the light is in the sky, so how soft its shadows' : 'How large the light is, so how soft its shadows'}
      value={light.radius}
      min={0}
      max={light.type === 'directional' ? 0.2 : 1}
      step={0.005}
      digits={3}
      oninput={(v) => setLight({ radius: v })}
    />
    {#if light.type === 'spot'}
      <Slider label="Cone" unit="°" value={deg(light.outer)} min={1} max={89} step={1} digits={0} oninput={(v) => setLight({ outer: rad(v) })} />
      <Slider label="Hard centre" unit="°" title="Inside this angle the spot is at full strength" value={deg(light.inner)} min={0} max={deg(light.outer)} step={1} digits={0} oninput={(v) => setLight({ inner: rad(v) })} />
    {/if}
    <p class="muted small">Lights show in RTX and in the real-time view. Move them with the gizmo, like any prop.</p>
  </div>
{/if}

{#if prop.stats && (prop.kind === 'figure' || prop.kind === 'model')}
  {@const s = prop.stats}
  <div class="section">
    <h3>Model</h3>
    <div class="info">
      <span>Format</span><b>{prop.kind === 'figure' ? 'DUF · DAZ figure' : prop.format}</b>
      <span>Meshes</span><b>{s.meshes}</b>
      <span>Triangles</span><b>{s.triangles.toLocaleString()}</b>
      <span>Materials</span><b>{s.materials}</b>
      {#if prop.kind === 'figure'}
        <span>Bones</span><b>{s.bones}</b>
        <span>Morphs</span><b>{s.morphs}</b>
      {/if}
    </div>
  </div>
{/if}

{#if prop.kind === 'figure' && worn.length}
  <div class="section">
    <h3>Wardrobe</h3>
    <ul class="worn">
      {#each worn as w (w.id)}
        <li>
          <input type="checkbox" checked={w.item.visible} onchange={(e) => show(w.id, e.currentTarget.checked)} title="Show" />
          <span class="name" title={w.item.rel || 'From the scene file'}>{w.item.label}<small class="muted"> {w.item.kind}</small></span>
          <button class="ghost" onclick={() => takeOff(w.id)} title="Take off">✕</button>
        </li>
      {/each}
    </ul>
    {#if dforce?.active}
      <div class="row">
        <label class="row"><input type="checkbox" checked={dforce.enabled} onchange={(e) => native.cmd('dforce.enable', { prop: prop.id, on: e.currentTarget.checked }).catch(fail)} /> dForce</label>
        <button class="ghost" disabled={!dforce.enabled || dforce.busy} onclick={() => native.cmd('dforce.resimulate', { prop: prop.id }).catch(fail)} title="Settle the cloth again">
          {dforce.busy ? 'Settling…' : 'Resimulate'}
        </button>
      </div>
    {/if}
    <p class="muted small">Open clothing or hair from the library to put it on this figure.</p>
  </div>
{/if}

<style>
  .head {
    justify-content: space-between;
    margin-bottom: 4px;
    gap: 8px;
  }

  .head h3 {
    margin: 0;
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }

  .scale {
    display: grid;
    grid-template-columns: 1fr auto;
    align-items: center;
    gap: 6px;
  }

  .buttons {
    gap: 4px;
    margin-top: 6px;
    flex-wrap: wrap;
  }

  .buttons button {
    padding: 3px 8px;
    font-size: 12px;
  }

  .chips {
    display: flex;
    gap: 4px;
    margin: 2px 0 8px;
  }

  .chips button {
    padding: 2px 8px;
    font-size: 12px;
  }

  .chips button.on {
    background: var(--accent-2);
    border-color: var(--accent-2);
    color: white;
  }

  .info {
    display: grid;
    grid-template-columns: 1fr auto;
    gap: 3px 12px;
  }

  .info span {
    color: var(--muted);
  }

  .info b {
    font-weight: 500;
    text-align: right;
  }

  .worn {
    list-style: none;
    margin: 0;
    padding: 0;
  }

  .worn li {
    display: flex;
    align-items: center;
    gap: 6px;
    padding: 2px 4px;
  }

  .worn .name {
    flex: 1;
    min-width: 0;
    overflow: hidden;
    text-overflow: ellipsis;
  }

  .small {
    font-size: 11px;
    margin: 4px 0 0;
  }
</style>
