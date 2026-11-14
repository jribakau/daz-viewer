<script lang="ts">
  // The selected prop: where it stands (position, rotation, scale), and what its kind has: a
  // camera's look-through (its lens is the Camera tab's), a light's colour and strength, a figure's
  // or model's statistics. What a figure wears is the Wardrobe tab's. Edits go to the renderer at
  // once (prop.set); the gizmo in the viewport moves the same values.
  import { native } from '../lib/state/native.svelte'
  import { app } from '../lib/state/app.svelte'
  import { exportModel } from '../lib/actions'
  import { aimAt, dropSelected, lookThrough } from '../lib/native/sceneActions'
  import { hasSurfaces, isDaz, KIND_LABEL, kindIcon, kindLabel, ridesOn, TREAT_AS, type PropInfo, type PropLight, type Vec3 } from '../lib/native/props'
  import Slider from './Slider.svelte'
  import Vec3Input from './Vec3Input.svelte'
  import ColorPicker from './ColorPicker.svelte'
  import { LIGHT_SWATCHES } from '../lib/color'
  import Section from './ui/Section.svelte'
  import SelectField from './ui/SelectField.svelte'
  import Icon from './ui/Icon.svelte'
  import { frameBatch } from '../lib/frameBatch'
  import { LINK_MODES, linkable, toggled, type LinkMode } from '../lib/native/lightLink'
  import { lampGroupOptions } from '../lib/lightMix'

  interface Props {
    prop: PropInfo
  }
  let { prop }: Props = $props()

  const fail = (e: unknown) => app.notify(String((e as Error).message ?? e), 'error')
  // Slider and scrub events arrive faster than frames, and prop.set is an ordered command: sent one
  // by one they pile up and keep applying after the pointer stops. The newest value of each field
  // goes at most once per frame and once per answer, as in the Morphs and Pose tabs. A field is
  // "transform.t", "light.radius"...
  const pending = frameBatch<unknown>((latest) => {
    const args: Record<string, unknown> = {}
    for (const [key, value] of latest) {
      const [group, field] = key.split('.')
      if (field === undefined) args[group] = value
      else args[group] = { ...((args[group] as object) ?? {}), [field]: value }
    }
    return native.cmd('prop.set', { prop: prop.id, ...args }).catch(fail)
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
  const looking = $derived(native.viewCamera === prop.id)

  // ---- light
  const light = $derived(prop.light)
  const setLight = (patch: Partial<PropLight>) => set({ light: patch })
  const LIGHT_TYPES = [
    { value: 'point', label: 'Point' },
    { value: 'spot', label: 'Spot' },
    { value: 'directional', label: 'Directional' },
  ]
  // what it lights and what casts its shadows: everything, or the props ticked (light and shadow linking)
  const linkProps = $derived(linkable(native.props, prop.id))
  const deg = (r: number) => (r * 180) / Math.PI
  const rad = (d: number) => (d * Math.PI) / 180

  const label = $derived(kindLabel(prop))
  // what a DAZ object is to the app: a character or a creature wears and drapes, the rest is placed
  const TREAT_OPTIONS = TREAT_AS.map((k) => ({ value: k, label: KIND_LABEL[k] }))
  // what a light or a camera can be turned to look at: anything that takes up room
  const aimOptions = $derived([{ value: '', label: 'Choose…' }, ...native.props.filter((p) => p.id !== prop.id && (hasSurfaces(p.kind) || p.kind === 'group')).map((p) => ({ value: p.id, label: p.name }))])
  // what it can ride on: anything but itself and what rides on it (that would be a loop)
  const carriers = $derived(native.props.filter((p) => p.id !== prop.id && !ridesOn(native.props, p.id, prop.id)))
  const carrierOptions = $derived([{ value: '', label: 'Nothing' }, ...carriers.map((c) => ({ value: c.id, label: c.name }))])
  // on a figure, a bone of it, so the pose carries the prop (a hat on the head), in the Pose tab's order
  const carrierPose = $derived(
    prop.parent && native.prop(prop.parent)?.posable
      ? native.propTopic<{ bones?: Record<string, { label?: string; name?: string; order?: number }> }>('pose/', prop.parent)
      : undefined,
  )
  const boneOptions = $derived([
    { value: '', label: 'The whole figure' },
    ...Object.entries(carrierPose?.bones ?? {})
      .sort(([, a], [, b]) => (a.order ?? 0) - (b.order ?? 0))
      .map(([id, b]) => ({ value: id, label: b.label || b.name || id })),
  ])
</script>

<div class="section head">
  <span class="kind {prop.kind}"><Icon name={kindIcon(prop)} size={16} /></span>
  <div class="title">
    <b title={prop.source ?? prop.name}>{prop.name}</b>
    <span class="muted small">{label}</span>
  </div>
  {#if hasSurfaces(prop.kind)}
    <button class="ghost icon" onclick={() => native.cmd('camera.frame', { prop: prop.id }).catch(() => {})} title="Frame this prop in the view" aria-label="Frame"><Icon name="frame" size={15} /></button>
    <button class="ghost icon" onclick={() => exportModel({ prop: prop.id })} title="Save this prop as GLB, as it is now" aria-label="Export GLB"><Icon name="export" size={15} /></button>
  {/if}
  {#if prop.camera}
    <!-- its lens, exposure and lock are the Camera tab's, which edits the camera looked through -->
    <button class:primary={!looking} class:ghost={looking} onclick={() => lookThrough(looking ? null : prop.id)} title={looking ? 'Back to the free view' : 'Look through this camera: the Camera tab then edits its lens and exposure'}
      ><Icon name={looking ? 'viewfinder' : 'camera'} size={13} />{looking ? 'Free view' : 'Look through'}</button
    >
  {/if}
</div>

{#if isDaz(prop.kind)}
  <div class="section treat">
    <SelectField
      label="Treat as"
      title="What this is to the app. A character or a creature wears clothing, which collides with it and drapes (the Wardrobe and Physics tabs); a set, a vehicle or a prop is placed and posed, with nothing worn. The scene file keeps it"
      value={prop.kind}
      options={TREAT_OPTIONS}
      onchange={(v) => native.cmd('prop.set', { prop: prop.id, kind: v }).catch(fail)}
    />
  </div>
{/if}

<Section title="Transform" id="scene.transform">
  {#snippet actions()}
    {#if hasSurfaces(prop.kind) || prop.kind === 'group'}
      <button class="ghost" onclick={dropSelected} title="Rest it on what is under it, or on the ground: down, or up out of what it is sunk in (End)"><Icon name="drop" size={13} />Drop</button>
    {/if}
    <button class="ghost" onclick={() => set({ transform: { t: [0, 0, 0], e: [0, 0, 0], s: [1, 1, 1] } })} title="Back to the origin, unturned, at its own size"><Icon name="reset" size={13} />Reset</button>
  {/snippet}
  {#if carriers.length}
    <SelectField
      label="Rides on"
      title="A prop that rides on another moves with it, and its place below is relative to it. It stays where it is in the world when this changes"
      value={prop.parent ?? ''}
      options={carrierOptions}
      onchange={(v) => set({ parent: v || null })}
    />
    {#if boneOptions.length > 1}
      <SelectField
        label="On bone"
        title="The bone of the figure it rides on: posing the figure carries it, as a hat goes with the head. Its place below is relative to the bone, and it stays where it is in the world when this changes"
        value={prop.bone ?? ''}
        options={boneOptions}
        onchange={(v) => set({ bone: v || null })}
      />
    {/if}
  {/if}
  <Vec3Input label="Position" title="Metres from the origin, or from the prop it rides on" value={t.t} step={0.01} digits={3} unit="m" onchange={(v) => set({ transform: { t: v } })} />
  <Vec3Input label="Rotation" value={t.e} step={1} digits={1} unit="°" onchange={(v) => set({ transform: { e: v } })} />
  {#if hasSurfaces(prop.kind) || prop.kind === 'group'}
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
      /> Uniform scale</label
    >
  {/if}
  {#if prop.kind === 'camera' && aimOptions.length > 1}
    <SelectField label="Aim at" title="Turn the camera to look at the middle of a prop, once: it doesn't follow when either moves" value="" options={aimOptions} onchange={(v) => v && aimAt(prop.id, v)} />
  {/if}
</Section>


{#if light}
  <Section title="Light" id="scene.light">
    <SelectField label="Type" value={light.type} options={LIGHT_TYPES} onchange={(v) => setLight({ type: v as PropLight['type'] })} />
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
    {#if light.type !== 'point' && aimOptions.length > 1}
      <SelectField label="Aim at" title="Turn it to look at the middle of a prop, once: it doesn't follow when either moves" value="" options={aimOptions} onchange={(v) => v && aimAt(prop.id, v)} />
    {/if}
    <SelectField
      label="Mix group"
      title="Its group in the light mix (Light tab › Light mix), which makes each group brighter or dimmer as a whole: put the key, the fill and the rim in groups of their own to balance them on a finished still"
      value={String(light.group ?? 0)}
      options={lampGroupOptions}
      onchange={(v) => setLight({ group: Number(v) })}
    />
    <p class="hint">Move a light with the gizmo, like any prop.</p>
  </Section>
  <Section title="Lights and shadows" id="scene.lightLink">
    <SelectField
      label="Lights"
      title="What this light falls on: everything, only what you tick, or all but what you tick. A rim light for one figure alone. The floor and the backdrop take it unless it is Only"
      value={light.litMode ?? 'all'}
      options={LINK_MODES}
      onchange={(v) => setLight({ litMode: v as LinkMode })}
    />
    {#if (light.litMode ?? 'all') !== 'all'}
      <div class="links" role="group" aria-label="What this light falls on">
        {#each linkProps as p (p.id)}
          <label class="link"><input type="checkbox" checked={light.litProps?.includes(p.id) ?? false} onchange={() => setLight({ litProps: toggled(light.litProps, p.id) })} /><Icon name={kindIcon(p)} size={13} /><span>{p.name}</span></label>
        {:else}
          <p class="hint">Nothing in the scene to list yet.</p>
        {/each}
      </div>
    {/if}
    <SelectField
      label="Shadows from"
      title="What casts this light's shadows: everything, only what you tick, or all but what you tick. A fill light that a prop in its way does not block. Three lights at once can have shadows of their own"
      value={light.shadowMode ?? 'all'}
      options={LINK_MODES}
      onchange={(v) => setLight({ shadowMode: v as LinkMode })}
    />
    {#if (light.shadowMode ?? 'all') !== 'all'}
      <div class="links" role="group" aria-label="What casts this light's shadows">
        {#each linkProps as p (p.id)}
          <label class="link"><input type="checkbox" checked={light.shadowProps?.includes(p.id) ?? false} onchange={() => setLight({ shadowProps: toggled(light.shadowProps, p.id) })} /><Icon name={kindIcon(p)} size={13} /><span>{p.name}</span></label>
        {:else}
          <p class="hint">Nothing in the scene to list yet.</p>
        {/each}
      </div>
    {/if}
  </Section>
{/if}

{#if prop.stats && hasSurfaces(prop.kind)}
  {@const s = prop.stats}
  <Section title="Model" id="scene.model">
    <div class="info">
      <span>Format</span><b>{isDaz(prop.kind) ? `DUF · ${KIND_LABEL[prop.kind]}` : prop.format}</b>
      <span>Meshes</span><b>{s.meshes}</b>
      <span>Triangles</span><b>{s.triangles.toLocaleString()}</b>
      <span>Materials</span><b>{s.materials}</b>
      {#if prop.posable}<span>Bones</span><b>{s.bones}</b>{/if}
      {#if prop.morphs}<span>Morphs</span><b>{s.morphs}</b>{/if}
    </div>
  </Section>
{/if}

<style>
  .head {
    display: flex;
    align-items: center;
    gap: 10px;
    padding-top: 12px;
  }

  .kind {
    display: grid;
    place-items: center;
    width: 32px;
    height: 32px;
    border-radius: 8px;
    background: var(--panel-2);
    border: 1px solid var(--line);
    flex: none;
  }

  .kind.character {
    color: var(--kind-figure);
  }

  .kind.creature {
    color: var(--kind-creature);
  }

  .kind.vehicle {
    color: var(--kind-vehicle);
  }

  .kind.set {
    color: var(--kind-set);
  }

  .kind.prop {
    color: var(--kind-prop);
  }

  .kind.group {
    color: var(--kind-group);
  }

  .treat {
    padding-top: 2px;
    padding-bottom: 6px;
  }

  .kind.model {
    color: var(--kind-model);
  }

  .kind.camera {
    color: var(--kind-camera);
  }

  .kind.light {
    color: var(--kind-light);
  }

  .title {
    flex: 1;
    min-width: 0;
    display: grid;
  }

  .title b {
    font-weight: 600;
    font-size: 13.5px;
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }

  .links {
    display: grid;
    gap: 2px;
    margin: 2px 0 8px;
    max-height: 168px;
    overflow-y: auto;
  }

  .link {
    display: flex;
    align-items: center;
    gap: 6px;
    padding: 2px 4px;
    border-radius: 4px;
    cursor: pointer;
    min-width: 0;
  }

  .link:hover {
    background: var(--panel-2);
  }

  .link span {
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }

  .uniform {
    justify-content: flex-end;
    gap: 6px;
    margin: 2px 0 0;
    cursor: pointer;
  }

  .info {
    display: grid;
    grid-template-columns: 1fr auto;
    gap: 4px 12px;
  }

  .info span {
    color: var(--muted);
  }

  .info b {
    font-weight: 500;
    text-align: right;
    font-variant-numeric: tabular-nums;
  }
</style>
