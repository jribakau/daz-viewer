<script lang="ts">
  // The selected prop: where it stands (position, rotation, scale), and what its kind has: a
  // camera's lens and lock, a light's colour and strength, a figure's or model's statistics, what a
  // figure wears, and the nodes inside it. Edits go to the renderer at once (prop.set); the gizmo in
  // the viewport moves the same values.
  import { native } from '../lib/state/native.svelte'
  import { app } from '../lib/state/app.svelte'
  import { exportModel } from '../lib/actions'
  import { lookThrough } from '../lib/native/sceneActions'
  import { ridesOn, type CameraLens, type PropInfo, type PropLight, type Vec3 } from '../lib/native/props'
  import Slider from './Slider.svelte'
  import Vec3Input from './Vec3Input.svelte'
  import ColorPicker from './ColorPicker.svelte'
  import { LIGHT_SWATCHES } from '../lib/color'
  import { frameBatch } from '../lib/frameBatch'

  interface Props {
    prop: PropInfo
  }
  let { prop }: Props = $props()

  const fail = (e: unknown) => app.notify(String((e as Error).message ?? e), 'error')
  // Slider and scrub events arrive faster than frames, and prop.set is an ordered command: sent one
  // by one they pile up and keep applying after the pointer stops. The newest value of each field
  // goes once per frame, as in the Morphs and Pose tabs. A field is "transform.t", "light.radius"...
  const pending = frameBatch<unknown>((latest) => {
    const args: Record<string, unknown> = {}
    for (const [key, value] of latest) {
      const [group, field] = key.split('.')
      if (field === undefined) args[group] = value
      else args[group] = { ...((args[group] as object) ?? {}), [field]: value }
    }
    native.cmd('prop.set', { prop: prop.id, ...args }).catch(fail)
  })
  // a value still waiting when the inspector goes (another prop, another tab) is sent, not lost
  $effect(() => () => pending.flush())
  function set(args: Record<string, unknown>) {
    for (const [group, value] of Object.entries(args)) {
      if (value && typeof value === 'object' && !Array.isArray(value)) for (const [field, v] of Object.entries(value)) pending.push(`${group}.${field}`, v)
      else pending.push(group, value)
    }
  }

  const t = $derived(prop.transform)
  let uniform = $state(true)
  const evenScale = $derived(Math.abs(t.s[0] - t.s[1]) < 1e-6 && Math.abs(t.s[1] - t.s[2]) < 1e-6)

  // ---- camera
  const LENSES = [24, 35, 50, 85, 135]
  const F_STOPS = [1.2, 1.4, 2, 2.8, 4, 5.6, 8, 11, 16, 22]
  const BLADES = [0, 5, 6, 7, 8, 9]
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
    /** dForce on this item: whether it has polygons to simulate, whether its file brings settings, whether it drapes now, and the dynamics strength set */
    cloth?: { able: boolean; native: boolean; on: boolean; strength: number }
  }
  interface Dforce {
    enabled: boolean
    /** "settle": one settle once the pose stops changing; "live": a step every frame, following a drag; "gpu": live on the experimental GPU solver */
    mode: 'settle' | 'live' | 'gpu'
    active: boolean
    busy: boolean
  }
  interface Collision {
    enabled: boolean
    busy: boolean
    /** meshes held out of the body right now */
    corrected: number
  }
  const wardrobeTopic = $derived(native.propTopic<{ items?: Record<string, WornItem>; collision?: Collision }>('wardrobe/', prop.id))
  const wardrobe = $derived(wardrobeTopic?.items ?? {})
  const worn = $derived(Object.entries(wardrobe).map(([id, item]) => ({ id, item })))
  const collision = $derived(wardrobeTopic?.collision)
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
  // what it can ride on: anything but itself and what rides on it (that would be a loop)
  const carriers = $derived(native.props.filter((p) => p.id !== prop.id && !ridesOn(native.props, p.id, prop.id)))
</script>

<div class="section">
  <div class="row head">
    <h3 title={prop.source ?? prop.name}>{prop.name}</h3>
    <span class="muted small">{kindLabel}</span>
  </div>
  {#if carriers.length}
    <label class="field" title="A prop that rides on another moves with it, and its place below is relative to it. It stays where it is in the world when this changes">
      <span>Rides on</span>
      <select value={prop.parent ?? ''} onchange={(e) => set({ parent: e.currentTarget.value || null })}>
        <option value="">Nothing</option>
        {#each carriers as c (c.id)}<option value={c.id}>{c.name}</option>{/each}
      </select>
      <span></span>
    </label>
  {/if}
  <Vec3Input label="Position" title="Metres from the origin, or from the prop it rides on" value={t.t} step={0.01} digits={3} unit="m" onchange={(v) => set({ transform: { t: v } })} />
  <Vec3Input label="Rotation" value={t.e} step={1} digits={1} unit="°" onchange={(v) => set({ transform: { e: v } })} />
  {#if prop.kind === 'figure' || prop.kind === 'model'}
    <Vec3Input label="Scale" value={t.s} step={0.01} digits={3} min={0.001} linked={uniform && evenScale} onchange={(v: Vec3) => set({ transform: { s: v } })} />
    <!-- ticked only while it is so: ticking it on an uneven scale gives all three axes X's scale -->
    <label class="row muted small uniform" title="One scale for all three axes; ticking it gives all three the X scale"
      ><input
        type="checkbox"
        checked={uniform && evenScale}
        onchange={(e) => {
          uniform = e.currentTarget.checked
          if (uniform && !evenScale) set({ transform: { s: [t.s[0], t.s[0], t.s[0]] } })
        }}
      /> Uniform</label
    >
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
    <Slider label="Focal length" title="Lens focal length in mm (35 mm film)" value={cam.focalLength} min={14} max={200} step={1} digits={0} reset={40} oninput={(v) => setCamera({ focalLength: v })} />
    <div class="chips">
      {#each LENSES as mm (mm)}
        <button class:on={Math.round(cam.focalLength) === mm} aria-pressed={Math.round(cam.focalLength) === mm} onclick={() => setCamera({ focalLength: mm })}>{mm}</button>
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
      <label class="field" title="The aperture's shape, which out-of-focus highlights take">
        <span>Blades</span>
        <select value={String(cam.blades)} onchange={(e) => setCamera({ blades: +e.currentTarget.value })}>
          {#each BLADES as n (n)}<option value={String(n)}>{n ? n : 'Round'}</option>{/each}
        </select>
        <span></span>
      </label>
      {#if cam.blades}
        <Slider label="Blade rotation (°)" value={cam.bladeRotation} min={0} max={Math.round(360 / cam.blades)} step={1} digits={0} reset={0} oninput={(v) => setCamera({ bladeRotation: v })} />
      {/if}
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
    <ColorPicker label="Colour" value={light.color} swatches={LIGHT_SWATCHES} swatchesLabel="Colour temperature" oninput={(c) => setLight({ color: c })} />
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
      <Slider label="Cone" unit="°" value={deg(light.outer)} min={1} max={89} step={1} digits={0} oninput={(v) => setLight({ outer: rad(v), ...(deg(light.inner) > v ? { inner: rad(v) } : {}) })} />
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
          {#if w.item.cloth?.able}
            <label
              class="cloth"
              title={w.item.cloth.native
                ? 'Simulate this item as cloth (its file brings the dForce settings); off holds it as it conforms'
                : "Simulate this item as cloth at DAZ Studio's default dForce settings, as Add dForce Modifier would"}
            >
              <input type="checkbox" checked={w.item.cloth.on} onchange={(e) => native.cmd('wardrobe.cloth', { prop: prop.id, item: w.id, on: e.currentTarget.checked }).catch(fail)} />
              Cloth
            </label>
            {#if w.item.cloth.on}
              <input
                class="strength"
                type="range"
                min="0"
                max="1"
                step="0.05"
                value={w.item.cloth.strength}
                title="Dynamics strength: 1 fully simulated, lower keeps it closer to the skin"
                onchange={(e) => native.cmd('wardrobe.cloth', { prop: prop.id, item: w.id, strength: +e.currentTarget.value }).catch(fail)}
              />
            {/if}
          {/if}
          <button class="ghost" onclick={() => takeOff(w.id)} title="Take off">✕</button>
        </li>
      {/each}
    </ul>
    {#if collision}
      <label class="row" title="Push worn items out of the body where a pose or a shape puts them inside it (DAZ Studio's smoothing modifier). Items dForce drapes collide in the simulation instead">
        <input type="checkbox" checked={collision.enabled} onchange={(e) => native.cmd('wardrobe.collision', { prop: prop.id, on: e.currentTarget.checked }).catch(fail)} />
        Collide with body{#if collision.enabled && collision.busy}<small class="muted"> fitting…</small>{/if}
      </label>
    {/if}
    {#if dforce?.active}
      <div class="row">
        <label class="row"><input type="checkbox" checked={dforce.enabled} onchange={(e) => native.cmd('dforce.enable', { prop: prop.id, on: e.currentTarget.checked }).catch(fail)} /> dForce</label>
        <select value={dforce.mode ?? 'settle'} disabled={!dforce.enabled} onchange={(e) => native.cmd('dforce.mode', { prop: prop.id, mode: e.currentTarget.value }).catch(fail)} title="Settle: the cloth settles once the pose stops changing. Live: it follows every frame, as you pose">
          <option value="settle">Settle</option>
          <option value="live">Live</option>
          {#if native.features.dforceGpu || dforce.mode === 'gpu'}
            <option value="gpu">Live (GPU, experimental)</option>
          {/if}
        </select>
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

  .uniform {
    justify-content: flex-end;
    gap: 4px;
    margin: 0 0 2px;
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
    margin: 2px 0 8px;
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
  .worn .cloth {
    display: inline-flex;
    align-items: center;
    gap: 2px;
    font-size: 0.85em;
    opacity: 0.85;
    white-space: nowrap;
  }
  .worn .strength {
    width: 56px;
  }
</style>
