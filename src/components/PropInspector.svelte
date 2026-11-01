<script module lang="ts">
  // the worn sets opened to their pieces ("prop|i:3"), kept across tabs and props
  let openSets = $state<Record<string, boolean>>({})
</script>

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
  import LensControls from './LensControls.svelte'
  import Section from './ui/Section.svelte'
  import SelectField from './ui/SelectField.svelte'
  import Switch from './ui/Switch.svelte'
  import Icon from './ui/Icon.svelte'
  import { frameBatch } from '../lib/frameBatch'
  import { oneStep } from '../lib/native/oneStep'
  import { isOpen, setOpen } from '../lib/ui/folds'
  import type { WornItemInfo } from '../lib/native/materials'
  import { clothStrength, clothSwitch, keepShape, STRAND_VOLUME, wornEntryState, wornShelves, type WornEntry, type WornPiece, type WornShelf } from '../lib/wornSurfaces'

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
  const cam = $derived(prop.camera)
  const looking = $derived(native.viewCamera === prop.id)
  const setCamera = (patch: Partial<CameraLens> & { locked?: boolean }) => set({ camera: patch })

  // ---- light
  const light = $derived(prop.light)
  const setLight = (patch: Partial<PropLight>) => set({ light: patch })
  const LIGHT_TYPES = [
    { value: 'point', label: 'Point' },
    { value: 'spot', label: 'Spot' },
    { value: 'directional', label: 'Directional' },
  ]
  const deg = (r: number) => (r * 180) / Math.PI
  const rad = (d: number) => (d * Math.PI) / 180

  // ---- figure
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
  const wardrobeTopic = $derived(native.propTopic<{ items?: Record<string, WornItemInfo>; collision?: Collision }>('wardrobe/', prop.id))
  const wardrobe = $derived(wardrobeTopic?.items ?? {})
  const shelves = $derived(wornShelves(wardrobe))
  const rows = $derived(shelves.reduce((n, s) => n + s.entries.length, 0))
  const collision = $derived(wardrobeTopic?.collision)
  const dforce = $derived(native.propTopic<Dforce>('dforce/', prop.id))
  const show = (id: string, visible: boolean) => native.cmd('wardrobe.visible', { prop: prop.id, item: id, visible }).catch(fail)
  const takeOff = (id: string) => native.cmd('wardrobe.remove', { prop: prop.id, item: id }).catch(fail)
  // a set's switch or button goes to each piece it changes, as one step of the history
  const onPieces = (label: string, pieces: WornPiece[], cmd: string, args: Record<string, unknown>) =>
    oneStep((c, a) => native.cmd(c, a), label, pieces.map((p) => [cmd, { prop: prop.id, item: p.id, ...args }]), fail)
  // a heading folds as a section does; Body, rarely wanted, starts shut
  const shelfId = (shelf: WornShelf) => `scene.wardrobe.${shelf.key}`
  const shelfOpen = (shelf: WornShelf) => isOpen(app.settings.folded, shelfId(shelf), shelf.key !== 'body')
  const foldShelf = (shelf: WornShelf) => app.updateSettings({ folded: setOpen(app.settings.folded, shelfId(shelf), !shelfOpen(shelf), shelf.key !== 'body') })
  const setId = (entry: WornEntry) => `${prop.id}|${entry.key}`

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
  const carrierOptions = $derived([{ value: '', label: 'Nothing' }, ...carriers.map((c) => ({ value: c.id, label: c.name }))])
  // on a figure, a bone of it, so the pose carries the prop (a hat on the head), in the Pose tab's order
  const carrierPose = $derived(
    prop.parent && native.prop(prop.parent)?.kind === 'figure'
      ? native.propTopic<{ bones?: Record<string, { label?: string; name?: string; order?: number }> }>('pose/', prop.parent)
      : undefined,
  )
  const boneOptions = $derived([
    { value: '', label: 'The whole figure' },
    ...Object.entries(carrierPose?.bones ?? {})
      .sort(([, a], [, b]) => (a.order ?? 0) - (b.order ?? 0))
      .map(([id, b]) => ({ value: id, label: b.label || b.name || id })),
  ])
  const kindIcon = $derived(prop.kind === 'figure' ? 'figure' : prop.kind === 'model' ? 'cube' : prop.kind === 'camera' ? 'camera' : light?.type === 'spot' ? 'spot' : light?.type === 'directional' ? 'sun' : 'bulb')
</script>

<div class="section head">
  <span class="kind {prop.kind}"><Icon name={kindIcon} size={16} /></span>
  <div class="title">
    <b title={prop.source ?? prop.name}>{prop.name}</b>
    <span class="muted small">{kindLabel}</span>
  </div>
  {#if prop.kind === 'figure' || prop.kind === 'model'}
    <button class="ghost icon" onclick={() => native.cmd('camera.frame', { prop: prop.id }).catch(() => {})} title="Frame this prop in the view" aria-label="Frame"><Icon name="frame" size={15} /></button>
    <button class="ghost icon" onclick={() => exportModel({ prop: prop.id })} title="Save this prop as GLB, as it is now" aria-label="Export GLB"><Icon name="export" size={15} /></button>
  {/if}
</div>

<Section title="Transform" id="scene.transform">
  {#snippet actions()}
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
      /> Uniform scale</label
    >
  {/if}
</Section>

{#if cam}
  <Section title="Camera" id="scene.camera">
    {#snippet actions()}
      <button class:primary={!looking} class:ghost={looking} onclick={() => lookThrough(looking ? null : prop.id)}><Icon name={looking ? 'viewfinder' : 'camera'} size={13} />{looking ? 'Free view' : 'Look through'}</button>
    {/snippet}
    <Switch label="Locked" title="Orbiting while looking through a locked camera doesn't move it" checked={cam.locked} onchange={(on) => setCamera({ locked: on })} />
  </Section>
  <LensControls id="camera" lens={cam} set={setCamera} focusMax={Math.max(10, Math.ceil(cam.targetDistance * 3))} />
{/if}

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
    <p class="hint">Lights show in RTX and in the real-time view. Move them with the gizmo, like any prop.</p>
  </Section>
{/if}

{#snippet pieceRow(w: WornPiece, part: boolean)}
  <li class:hidden={!w.item.visible} class:part>
    <button class="ghost icon eye" onclick={() => show(w.id, !w.item.visible)} title={w.item.visible ? 'Hide' : 'Show'} aria-label={w.item.visible ? `Hide ${w.item.label}` : `Show ${w.item.label}`} aria-pressed={!w.item.visible}>
      <Icon name={w.item.visible ? 'eye' : 'eye-off'} size={14} />
    </button>
    <button
      class="ghost icon keep"
      class:on={w.item.keepFull}
      aria-pressed={!!w.item.keepFull}
      onclick={() => native.cmd('wardrobe.keepFull', { prop: prop.id, item: w.id, on: !w.item.keepFull }).catch(fail)}
      title={w.item.keepFull ? 'Keep full: short of GPU memory, its textures come down only when nothing else can. Click for Auto.' : 'Auto: its textures come down with the others when GPU memory is short. Click for Keep full.'}
      aria-label={w.item.keepFull ? `Set ${w.item.label} to Auto` : `Keep ${w.item.label} full`}
    >
      <Icon name="star" size={14} fill={!!w.item.keepFull} />
    </button>
    <span class="name" title={w.item.rel || 'From the scene file'}>{w.item.label}{#if w.item.reduced}<small class="reduced" title="Drawn with {w.item.reduced} to fit GPU memory. The rest comes back by itself when there is room.">Reduced</small>{/if}</span>
    {#if w.item.cloth?.able}
      {#if w.item.cloth.on && !w.item.cloth.strands}
        {@const cloth = w.item.cloth}
        <label class="cloth" title={`Keep shape: left moves as cloth, right follows the body. ${(cloth.loosest ?? 1) > 1 ? 'A quarter along' : 'The left end'} is as its file has it`}>
          Shape
          <input
            class="strength"
            type="range"
            min="0"
            max="1"
            step="0.05"
            value={keepShape(cloth)}
            style:--fill="{keepShape(cloth) * 100}%"
            onchange={(e) => native.cmd('wardrobe.cloth', { prop: prop.id, item: w.id, strength: clothStrength(+e.currentTarget.value, cloth.loosest) }).catch(fail)}
          />
        </label>
      {/if}
      <label class="cloth" title={clothSwitch(w.item).title}>
        {clothSwitch(w.item).label}
        <input type="checkbox" class="switch" checked={w.item.cloth.on} onchange={(e) => native.cmd('wardrobe.cloth', { prop: prop.id, item: w.id, on: e.currentTarget.checked }).catch(fail)} />
      </label>
    {/if}
    <button class="ghost icon off" onclick={() => takeOff(w.id)} title="Take off" aria-label="Take off {w.item.label}"><Icon name="close" size={13} /></button>
  </li>
  {#if w.item.visible && w.item.cloth?.on && w.item.cloth.strands}
    <li class="volume" class:part>
      <Slider
        label="Volume"
        title="How much body the hair keeps against gravity: 0 droops the most, 1 stays fullest"
        value={w.item.cloth.volume ?? STRAND_VOLUME}
        step={0.05}
        reset={STRAND_VOLUME}
        onchange={(volume) => native.cmd('wardrobe.cloth', { prop: prop.id, item: w.id, volume }).catch(fail)}
      />
    </li>
  {/if}
{/snippet}

{#snippet setRow(e: WornEntry)}
  {@const s = wornEntryState(e)}
  {@const n = e.pieces.length}
  {@const open = !!openSets[setId(e)]}
  {@const anyShown = s.shown.length > 0}
  {@const anyKept = s.kept.length > 0}
  <li class:hidden={!anyShown}>
    <button
      class="ghost icon eye"
      class:partial={anyShown && s.shown.length < n}
      onclick={() => onPieces(`${anyShown ? 'Hide' : 'Show'} ${e.label}`, e.pieces.filter((p) => !!p.item.visible === anyShown), 'wardrobe.visible', { visible: !anyShown })}
      title={s.shown.length < n && anyShown ? `${s.shown.length} of ${n} parts shown. Click to hide them all` : anyShown ? 'Hide all its parts' : 'Show all its parts'}
      aria-label={anyShown ? `Hide ${e.label}` : `Show ${e.label}`}
      aria-pressed={!anyShown}
    >
      <Icon name={anyShown ? 'eye' : 'eye-off'} size={14} />
    </button>
    <button
      class="ghost icon keep"
      class:on={anyKept}
      class:partial={anyKept && s.kept.length < n}
      aria-pressed={anyKept}
      onclick={() => onPieces(`${anyKept ? 'Auto' : 'Keep full'}: ${e.label}`, e.pieces.filter((p) => !!p.item.keepFull === anyKept), 'wardrobe.keepFull', { on: !anyKept })}
      title={anyKept ? `Keep full on ${s.kept.length} of ${n} parts: short of GPU memory, their textures come down only when nothing else can. Click for Auto.` : 'Auto: its textures come down with the others when GPU memory is short. Click for Keep full.'}
      aria-label={anyKept ? `Set ${e.label} to Auto` : `Keep ${e.label} full`}
    >
      <Icon name="star" size={14} fill={anyKept} />
    </button>
    <button class="ghost name set" aria-expanded={open} onclick={() => (openSets[setId(e)] = !open)} title="{e.pieces[0].item.rel}. Click for its {n} parts">
      <span class="chev" class:open><Icon name="chevron-right" size={12} stroke={2.4} /></span>
      <span class="label">{e.label}</span>
      <small class="muted">{n} parts</small>
      {#if s.reduced}<small class="reduced" title="A part is drawn with {s.reduced} to fit GPU memory. The rest comes back by itself when there is room.">Reduced</small>{/if}
    </button>
    {#if s.able.length}
      {@const sw = clothSwitch(s.able[0].item)}
      {@const anyDraped = s.draped.length > 0}
      <label class="cloth" title={`${sw.title}. On a set, every part that can`}>
        {sw.label}{#if anyDraped && s.draped.length < s.able.length} {s.draped.length}/{s.able.length}{/if}
        <input type="checkbox" class="switch" checked={anyDraped} onchange={(ev) => onPieces(`${sw.label} ${ev.currentTarget.checked ? 'on' : 'off'}: ${e.label}`, s.able.filter((p) => !!p.item.cloth?.on !== ev.currentTarget.checked), 'wardrobe.cloth', { on: ev.currentTarget.checked })} />
      </label>
    {/if}
    <button class="ghost icon off" onclick={() => onPieces(`Take off ${e.label}`, e.pieces, 'wardrobe.remove', {})} title="Take off all its parts" aria-label="Take off {e.label}"><Icon name="close" size={13} /></button>
  </li>
  {#if open}
    {#each e.pieces as w (w.id)}{@render pieceRow(w, true)}{/each}
  {:else if s.strands.length}
    <li class="volume">
      <Slider
        label="Volume"
        title="How much body the hair keeps against gravity, on every part that falls: 0 droops the most, 1 stays fullest"
        value={s.strands[0].item.cloth?.volume ?? STRAND_VOLUME}
        step={0.05}
        reset={STRAND_VOLUME}
        onchange={(volume) => onPieces(`Volume: ${e.label}`, s.strands, 'wardrobe.cloth', { volume })}
      />
    </li>
  {/if}
{/snippet}

{#if prop.kind === 'figure' && shelves.length}
  <Section title="Wardrobe" id="scene.wardrobe" count={rows}>
    {#each shelves as shelf (shelf.key)}
      {@const shut = !shelfOpen(shelf)}
      <button class="ghost shelf" aria-expanded={!shut} onclick={() => foldShelf(shelf)}>
        <span class="chev" class:open={!shut}><Icon name="chevron-right" size={12} stroke={2.4} /></span>
        {shelf.title}
        <span class="tally">{shelf.entries.length}</span>
      </button>
      {#if !shut}
        <ul class="worn" aria-label={shelf.title}>
          {#each shelf.entries as e (e.key)}
            {#if e.pieces.length > 1}{@render setRow(e)}{:else}{@render pieceRow(e.pieces[0], false)}{/if}
          {/each}
        </ul>
      {/if}
    {/each}
    {#if collision}
      <Switch
        label={collision.enabled && collision.busy ? 'Collide with body · fitting…' : 'Collide with body'}
        title="Push worn items out of the body where a pose or a shape puts them inside it (DAZ Studio's smoothing modifier). Items dForce drapes collide in the simulation instead"
        checked={collision.enabled}
        onchange={(on) => native.cmd('wardrobe.collision', { prop: prop.id, on }).catch(fail)}
      />
    {/if}
    {#if dforce?.active}
      <Switch label="dForce" title="Drape the cloth over the posed body" checked={dforce.enabled} onchange={(on) => native.cmd('dforce.enable', { prop: prop.id, on }).catch(fail)} />
      {#if dforce.enabled}
        <div class="field">
          <span title="The cloth settles once the pose stops changing">Drape</span>
          <button class="ghost icon" disabled={dforce.busy} onclick={() => native.cmd('dforce.resimulate', { prop: prop.id }).catch(fail)} title={dforce.busy ? 'Settling…' : 'Settle the cloth again'} aria-label="Resimulate">
            {#if dforce.busy}<span class="spinner"></span>{:else}<Icon name="reset" size={14} />{/if}
          </button>
        </div>
      {/if}
    {/if}
    <p class="hint">Open clothing or hair from the library to put it on this figure.</p>
  </Section>
{/if}

{#if prop.stats && (prop.kind === 'figure' || prop.kind === 'model')}
  {@const s = prop.stats}
  <Section title="Model" id="scene.model">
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

  .kind.figure {
    color: var(--kind-figure);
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

  .shelf {
    display: flex;
    align-items: center;
    justify-content: flex-start;
    gap: 4px;
    width: 100%;
    min-height: 24px;
    margin-top: 2px;
    padding: 0 2px;
    font-size: 11px;
    font-weight: 600;
    color: var(--muted);
    text-align: left;
  }

  .shelf .tally {
    font-weight: 400;
    opacity: 0.8;
  }

  .chev {
    display: inline-flex;
    flex: none;
    transition: transform 0.12s var(--ease);
  }

  .chev.open {
    transform: rotate(90deg);
  }

  .worn {
    list-style: none;
    margin: 0 0 6px;
    padding: 0;
  }

  .worn li {
    display: flex;
    align-items: center;
    gap: 6px;
    min-height: 30px;
    padding: 0 2px;
    border-radius: var(--radius);
  }

  .worn li:hover {
    background: var(--panel-2);
  }

  .worn li.hidden .name {
    color: var(--muted);
  }

  .worn .icon {
    width: 24px;
    min-height: 24px;
    color: var(--muted);
  }

  .worn .keep:not(.on) {
    opacity: 0.35;
  }
  .worn .keep.on {
    color: var(--accent);
  }
  .worn .eye:hover,
  .worn .off:hover {
    color: var(--text);
  }

  /* some of a set's parts are so, not all */
  .worn .eye.partial,
  .worn .keep.partial {
    opacity: 0.6;
  }

  .worn li.part {
    padding-left: 18px;
  }

  .worn .name {
    flex: 1;
    min-width: 0;
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }

  .worn .name small {
    margin-left: 6px;
  }

  .worn .name.set {
    display: flex;
    align-items: center;
    justify-content: flex-start;
    gap: 2px;
    min-height: 24px;
    padding: 0;
    font: inherit;
    text-align: left;
    color: inherit;
  }

  .worn .name.set .label {
    min-width: 0;
    overflow: hidden;
    text-overflow: ellipsis;
  }

  .worn .name.set small {
    flex: none;
    margin-left: 4px;
  }

  .worn .name small.reduced {
    color: var(--accent-text);
  }

  .worn .cloth {
    display: inline-flex;
    align-items: center;
    gap: 6px;
    font-size: 11px;
    color: var(--muted);
    white-space: nowrap;
    cursor: pointer;
  }

  .worn .strength {
    width: 56px;
  }

  .worn li.volume {
    display: block;
    padding: 0 26px 6px 28px;
  }

  .worn li.volume.part {
    padding-left: 46px;
  }

  .worn li.volume:hover {
    background: none;
  }

  .field .icon {
    justify-self: end;
  }
</style>
