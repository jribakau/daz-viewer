<script lang="ts">
  // Posing in the native scene: the renderer's pose topic ("pose/<figure>", published by its pose
  // rig) as one slider per bone channel, with the figure's own limits. Slider moves go to the
  // renderer once per frame (pose.set); the values shown are the ones it took (clamped). A bone
  // picked in the viewport (or here, by its name) is selected for the renderer's rotate gizmo.
  import { tick, untrack } from 'svelte'
  import { open } from '@tauri-apps/plugin-dialog'
  import { native } from '../lib/state/native.svelte'
  import { app } from '../lib/state/app.svelte'
  import { inTauri } from '../lib/ipc'
  import { loadPath } from '../lib/actions'
  import { frameBatch } from '../lib/frameBatch'
  import Slider from './Slider.svelte'
  import PanelTarget from './PanelTarget.svelte'
  import { poseUi } from '../lib/state/poseUi.svelte'
  import { mirrorPose } from '../lib/poseMirror'
  import Icon from './ui/Icon.svelte'
  import Section from './ui/Section.svelte'
  import Switch from './ui/Switch.svelte'

  interface Axis {
    label: string
    kind: 'rotation' | 'translation' | 'scale'
    axis: string
    min: number
    max: number
    value: number
    initial: number
    order: number
  }
  interface Bone {
    name: string
    label: string
    group: string
    order: number
    /** its scene node, to select it */
    node: number
    axes: Record<string, Axis>
  }
  interface Pose {
    figure: string
    changed: number
    eyes?: boolean
    bones: Record<string, Bone>
  }

  const GROUP_ORDER = ['Figure', 'Torso', 'Head & neck', 'Left arm', 'Right arm', 'Left leg', 'Right leg', 'Face', 'Other']


  const pose = $derived(native.propTopic<Pose>('pose/'))

  const selectedBone = $derived((native.topics.get('selection') as { bone?: string } | undefined)?.bone ?? null)
  let list = $state<HTMLElement | null>(null)

  // a bone picked in the viewport: open its group and bring it into view (once: not on every pose
  // patch while it's dragged)
  $effect(() => {
    const id = selectedBone
    const group = id ? untrack(() => pose?.bones[id]?.group) : undefined
    if (!id || !group) return
    poseUi.open[group] = true
    void tick().then(() => list?.querySelector(`[data-bone="${CSS.escape(id)}"]`)?.scrollIntoView({ block: 'nearest' }))
  })

  function select(b: Bone) {
    if (pose) native.cmd('select', { prop: pose.figure, node: b.node }, { touch: false }).catch(() => {})
  }

  const changed = (b: Bone) => Object.values(b.axes).some((a) => a.value !== a.initial)
  const axesOf = (b: Bone) => Object.entries(b.axes).sort((x, y) => x[1].order - y[1].order)

  const groups = $derived.by(() => {
    if (!pose) return []
    const f = poseUi.filter.trim().toLowerCase()
    const out = new Map<string, [string, Bone][]>()
    const bones = Object.entries(pose.bones).sort((a, b) => a[1].order - b[1].order)
    for (const [id, b] of bones) {
      if (poseUi.onlyChanged && !changed(b)) continue
      if (f && !b.label.toLowerCase().includes(f) && !b.name.toLowerCase().includes(f)) continue
      const list = out.get(b.group) ?? []
      list.push([id, b])
      out.set(b.group, list)
    }
    return [...out.entries()].sort((a, b) => GROUP_ORDER.indexOf(a[0]) - GROUP_ORDER.indexOf(b[0]))
  })

  // slider events arrive faster than frames: the newest value of each channel goes once per frame,
  // to the figure it was set on (another picked before the frame comes doesn't take it)
  let waitingFor: string | null = null
  const pending = frameBatch<{ key: string; value: number }>((latest) => {
    const figure = waitingFor ?? pose?.figure
    waitingFor = null
    if (!figure) return
    const values: Record<string, number> = {}
    for (const { key, value } of latest.values()) values[key] = value
    return native.cmd('pose.set', { figure, values }).catch(() => {})
  })
  // a value still waiting when the panel closes (a tab change) is sent, not lost
  $effect(() => () => pending.flush())

  function set(boneId: string, axisKey: string, value: number) {
    const key = `${boneId}/${axisKey}`
    if (waitingFor && waitingFor !== pose?.figure) pending.flush()
    waitingFor = pose?.figure ?? null
    pending.push(key, { key, value })
  }

  // Ctrl+Z puts the pose back
  function reset() {
    pending.flush()
    if (!pose) return
    native.cmd('pose.reset', { figure: pose.figure }).catch((e) => app.notify(`Reset pose: ${(e as Error).message ?? e}`, 'error'))
  }

  // the whole pose as the panel has it, mirrored left <-> right, in one pose.set (one undo step)
  function mirror() {
    pending.flush()
    if (!pose) return
    const values: Record<string, number> = {}
    for (const [id, b] of Object.entries(pose.bones)) for (const [key, a] of Object.entries(b.axes)) values[`${id}/${key}`] = a.value
    const mirrored = mirrorPose(values)
    const changed = Object.fromEntries(Object.entries(mirrored).filter(([k, v]) => values[k] !== v))
    if (!Object.keys(changed).length) return
    native.cmd('pose.set', { figure: pose.figure, values: changed, label: 'Mirror pose' }).catch((e) => app.notify(`Mirror pose: ${(e as Error).message ?? e}`, 'error'))
  }

  async function loadPose() {
    const root = app.settings.dazLibraryRoot
    const path = await open({
      title: 'Open a DAZ pose preset',
      defaultPath: root ? `${root}/People` : undefined,
      filters: [{ name: 'DAZ pose preset', extensions: ['duf'] }],
    })
    if (typeof path === 'string') await loadPath(path)
  }

  function eyesOnCamera() {
    if (pose) native.cmd('pose.eyes', { figure: pose.figure }).catch((e) => app.notify(String(e), 'error'))
  }

  // Physics mode (renderer protocol 21): the figure is a ragdoll whose motors hold the pose these
  // channels set, and a drag in the viewport pulls a part of it; leaving keeps the pose it reached
  interface PhysicsTopic {
    available: boolean
    on: boolean
    awake: boolean
    pulling: boolean
    strength: number
    /** body groups with a Hold of their own (protocol 23) */
    parts?: Record<string, number>
    /** every body group the figure's parts are in */
    groups?: string[]
    /** the parts held where they are (protocol 26) */
    pins?: { bone: string; label: string; turn: boolean }[]
    gravity: boolean
    letFall: boolean
  }
  const physics = $derived(pose ? native.propTopic<PhysicsTopic>('physics/', pose.figure) : null)
  const physicsFail = (e: unknown) => app.notify(`Could not change Physics mode: ${(e as Error).message ?? e}`, 'error', 8000)
  function physicsSet(args: Record<string, unknown>) {
    if (pose) native.cmd('physics.set', { prop: pose.figure, ...args }).catch(physicsFail)
  }
  // Hold's drag: the newest value, at most once a frame
  const holdBatch = frameBatch<number>((latest) => (pose ? native.cmd('physics.set', { prop: pose.figure, ...Object.fromEntries(latest) }).catch(physicsFail) : undefined))
  $effect(() => () => holdBatch.flush())
  // a body group's own Hold: loose arms while a clip walks the rest
  const partBatch = frameBatch<number>((latest) => (pose ? native.cmd('physics.set', { prop: pose.figure, parts: Object.fromEntries(latest) }).catch(physicsFail) : undefined))
  $effect(() => () => partBatch.flush())
  const bodyGroups = $derived([...(physics?.groups ?? [])].sort((a, b) => GROUP_ORDER.indexOf(a) - GROUP_ORDER.indexOf(b)))
  // a pin holds the selected bone's part (a finger: its hand) where it is now
  const selectedLabel = $derived(selectedBone ? (pose?.bones[selectedBone]?.label ?? selectedBone) : null)
  function pinSelected() {
    if (pose && selectedBone) native.cmd('physics.pin', { prop: pose.figure, bone: selectedBone, on: true }).catch(physicsFail)
  }
  function unpin(bone: string) {
    if (pose) native.cmd('physics.pin', { prop: pose.figure, bone, on: false }).catch(physicsFail)
  }
  function unhold(group: string) {
    partBatch.flush()
    physicsSet({ parts: { [group]: null } })
  }

  function axisLabel(a: Axis): string {
    // a rotation is in degrees; the unit goes on the label, the number column has no room for it
    if (a.kind === 'rotation') return `${a.label} (°)`
    if (a.kind === 'translation') return `Move ${a.axis.toUpperCase()}`
    return a.axis === 'general' ? 'Scale' : `Scale ${a.axis.toUpperCase()}`
  }
  const step = (a: Axis) => (a.kind === 'rotation' ? 0.5 : a.kind === 'translation' ? 0.1 : 0.01)
  // free channels (figure root, hip) have huge limits; keep their sliders usable
  const range = (a: Axis): [number, number] =>
    a.kind === 'rotation' ? [Math.max(a.min, -180), Math.min(a.max, 180)] : a.kind === 'translation' ? [Math.max(a.min, -200), Math.min(a.max, 200)] : [Math.max(a.min, 0), Math.min(a.max, 3)]

  const isOpen = (g: string) => poseUi.open[g] ?? (!!poseUi.filter || poseUi.onlyChanged || g === 'Figure' || g === 'Torso')

  // the sidebar's body scrolls; back from another tab, the list is where it was
  $effect(() => {
    const s = list?.parentElement
    if (!s) return
    s.scrollTop = untrack(() => poseUi.scroll)
    const keep = () => (poseUi.scroll = s.scrollTop)
    s.addEventListener('scroll', keep, { passive: true })
    return () => s.removeEventListener('scroll', keep)
  })
</script>

{#if !pose}
  <PanelTarget id={null} kinds={['figure']} />
  <div class="empty">No posable figure selected.<br /><span class="muted">Select a DAZ figure in the Scene tab or the viewport.</span></div>
{:else}
  <PanelTarget id={pose.figure} kinds={['figure']} />
  <div class="section sticky">
    <input type="search" placeholder="Search bones" bind:value={poseUi.filter} />
    <div class="row between">
      <label class="row muted small only"><input type="checkbox" class="switch" bind:checked={poseUi.onlyChanged} /> Posed only <span class="tally">{pose.changed}</span></label>
      <div class="row tools">
        {#if inTauri}<button class="ghost" onclick={loadPose} title="Apply a DAZ pose preset (.duf) to this figure"><Icon name="folder" size={13} />Load…</button>{/if}
        <button class="ghost icon" disabled={pose.changed === 0} onclick={mirror} title="Swap the left and right sides of the pose" aria-label="Mirror"><Icon name="mirror" size={14} /></button>
        <button class="ghost icon" disabled={pose.changed === 0} onclick={reset} title="Reset the pose (Ctrl+Z brings it back)" aria-label="Reset pose"><Icon name="reset" size={14} /></button>
      </div>
    </div>
    <button class="eyes" onclick={eyesOnCamera} disabled={!pose.eyes} title="Rotate the eyes so they look at the camera"><Icon name="eye" size={14} />Eyes on camera</button>
    <p class="muted hint">{physics?.on && poseUi.pull ? 'Drag the body to pull it; the sliders set the pose its muscles hold' : 'Click the body to pick a bone, drag the rings to rotate'}</p>
  </div>
  {#if physics?.available}
    <div class="physics">
      <Section
        title={physics.on && physics.pulling ? 'Physics · pulling' : 'Physics'}
        id="pose.physics"
        tip="Physics mode: the figure is a ragdoll. Its muscles hold the pose the sliders set, gravity pulls it, and it can't bend past its joint limits. Off, it keeps the pose it reached"
        toggle={{ checked: physics.on, onchange: (on) => physicsSet({ on }), title: 'Physics mode' }}
      >
        <Switch label="Drag pulls" title="A drag on the body in the viewport pulls the part under the pointer, and it stays where you let go. Off, a click picks a bone for the rotate rings" checked={poseUi.pull} onchange={(on) => (poseUi.pull = on)} />
        <Slider label="Hold" title="How hard the muscles hold the pose: 0 is limp, and the body hangs from the hip; 1 is rigid. Above 0 the pose holds against gravity, and Hold sets how far a pull bends it" value={physics.strength} min={0} max={1} step={0.05} reset={0.8} oninput={(v) => holdBatch.push('strength', v)} />
        {#if bodyGroups.length > 1}
          <p class="muted small parts">Hold by part</p>
          {#each bodyGroups as group (group)}
            {@const own = physics.parts?.[group]}
            <Slider
              label={group}
              title="The {group}'s own Hold, in place of the one above: loose arms swing while a clip moves the rest. Its mark gives it back the figure's Hold"
              value={own ?? physics.strength}
              min={0}
              max={1}
              step={0.05}
              edited={own !== undefined}
              onreset={() => unhold(group)}
              oninput={(v) => partBatch.push(group, v)}
            />
          {/each}
        {/if}
        <Switch label="Gravity" title="Gravity pulls the body down; the muscles still hold the pose" checked={physics.gravity} onchange={(gravity) => physicsSet({ gravity })} />
        <Switch label="Let it fall" title="Lets go of the hip, so the whole body falls to the ground and lies there" checked={physics.letFall} onchange={(letFall) => physicsSet({ letFall })} />
        <div class="row between pins">
          <span class="muted small">Pins</span>
          <button class="ghost" disabled={!selectedBone} onclick={pinSelected} title="Hold the selected bone's part where it is now, turn and all: a hand on a wall, the feet on the floor. Pick a bone in the list below">
            {selectedLabel ? `Pin ${selectedLabel}` : 'Pin the selected part'}
          </button>
        </div>
        {#each physics.pins ?? [] as pin (pin.bone)}
          <div class="row between pin">
            <span>{pin.label}</span>
            <button class="ghost icon" onclick={() => unpin(pin.bone)} title="Let it go" aria-label="Unpin {pin.label}"><Icon name="close" size={12} /></button>
          </div>
        {/each}
      </Section>
    </div>
  {/if}
  <div bind:this={list}>
    {#each groups as [group, bones] (group)}
      <details class="section" open={isOpen(group)} ontoggle={(e) => {
          // only what the user opened or closed: a search opening every group is not a choice to keep
          const open = (e.currentTarget as HTMLDetailsElement).open
          if (open !== isOpen(group)) poseUi.open[group] = open
        }}>
        <summary><span class="chev"><Icon name="chevron-right" size={12} stroke={2.4} /></span><h3>{group}<span class="tally">{bones.length}</span></h3></summary>
        {#if isOpen(group)}
          {#each bones as [id, b] (id)}
            <div class="bone" class:posed={changed(b)} class:selected={id === selectedBone} data-bone={id}>
              <button class="name" title="Select {b.name} for the rotate gizmo" onclick={() => select(b)}>{b.label}</button>
              {#each axesOf(b) as [key, a] (key)}
                {@const [lo, hi] = range(a)}
                <Slider
                  label={axisLabel(a)}
                  title="{b.name} {a.kind} {a.axis} ({a.min}…{a.max})"
                  value={a.value}
                  min={lo}
                  max={hi}
                  step={step(a)}
                  digits={a.kind === 'scale' ? 2 : 1}
                  reset={a.initial}
                  oninput={(v) => set(id, key, v)}
                />
              {/each}
            </div>
          {/each}
        {/if}
      </details>
    {/each}
  </div>
{/if}

<style>
  input[type='search'] {
    width: 100%;
    margin-bottom: 6px;
  }

  .between {
    justify-content: space-between;
    flex-wrap: wrap;
  }

  .sticky {
    position: sticky;
    top: 0;
    background: color-mix(in srgb, var(--panel) 94%, transparent);
    backdrop-filter: blur(8px);
    z-index: 2;
  }

  .only {
    gap: 6px;
    cursor: pointer;
  }

  .tools {
    gap: 2px;
  }

  .tools button {
    min-height: 24px;
    font-size: 12px;
  }

  .tools .icon {
    width: 24px;
  }

  summary {
    display: flex;
    align-items: center;
    gap: 4px;
    cursor: pointer;
    list-style: none;
  }

  summary::-webkit-details-marker {
    display: none;
  }

  summary h3 {
    margin: 0;
  }

  summary:hover h3 {
    color: var(--text);
  }

  .chev {
    display: inline-flex;
    color: var(--faint);
    transition: transform 0.15s var(--ease);
  }

  details[open] > summary .chev {
    transform: rotate(90deg);
  }

  details[open] > summary {
    margin-bottom: 6px;
  }

  .bone {
    padding: 4px 0 6px;
    border-top: 1px solid var(--line);
  }

  .bone:first-of-type {
    border-top: none;
  }

  .name {
    display: block;
    width: 100%;
    padding: 1px 4px;
    margin: 0 -4px 2px;
    border: none;
    border-radius: 4px;
    background: transparent;
    color: inherit;
    font-weight: 500;
    text-align: left;
    cursor: pointer;
  }

  .name:hover:not(:disabled) {
    background: var(--panel-2);
  }

  .posed .name {
    color: var(--accent);
  }

  .selected .name {
    background: var(--accent-soft);
    box-shadow: inset 2px 0 0 var(--accent);
  }

  .hint {
    margin: 6px 0 0;
  }

  .eyes {
    width: 100%;
    margin-top: 6px;
  }

  .physics {
    border-bottom: 1px solid var(--line);
  }

  .parts {
    margin: 8px 0 2px;
  }

  .pins {
    margin-top: 8px;
  }

  .pin {
    padding: 2px 0 2px 8px;
  }

  .pin .icon {
    width: 22px;
    min-height: 22px;
  }
</style>
