<script lang="ts">
  // The Camera tab: the camera the viewport looks through, the free view or a camera prop, and how
  // it takes the scene: its lens and depth of field (LensControls), its exposure and the picture's
  // colour (ExposurePanel). The standard views and how the viewport draws are on the viewport's bar;
  // what lights the scene is the Light tab's. (Its id is still "view", as saved settings have it.)
  import { app } from '../lib/state/app.svelte'
  import { native } from '../lib/state/native.svelte'
  import { fovForFocalLength } from '../lib/options'
  import { addCamera, lookThrough } from '../lib/native/sceneActions'
  import LensControls from './LensControls.svelte'
  import ExposurePanel from './ExposurePanel.svelte'
  import Section from './ui/Section.svelte'
  import Switch from './ui/Switch.svelte'
  import Icon from './ui/Icon.svelte'

  // the lens of the view in use: the free view's, or the camera's the viewport looks through
  const C = $derived(app.lens)
  const cameras = $derived(native.props.filter((p) => p.kind === 'camera'))
  const viewCamera = $derived(native.prop(native.viewCamera))

  // the frame's aspect, as the renderer draws it
  const fov = $derived(fovForFocalLength(C.focalLength, native.size.width > 0 && native.size.height > 0 ? native.size.width / native.size.height : 16 / 9))
  // the orbit distance, from the camera topic, sets how far manual focus reaches
  const targetDistance = $derived.by(() => {
    const cam = native.topics.get('camera') as { position?: number[]; target?: number[] } | undefined
    if (!cam?.position || !cam.target) return 3
    return Math.hypot(cam.position[0] - cam.target[0], cam.position[1] - cam.target[1], cam.position[2] - cam.target[2])
  })
  const focusMax = $derived(Math.max(10, Math.ceil(targetDistance * 3)))

  function lock(on: boolean) {
    if (viewCamera) native.cmd('prop.set', { prop: viewCamera.id, camera: { locked: on } }).catch((e) => app.notify(String((e as Error).message ?? e), 'error'))
  }
</script>

<Section title="Look through" id="view.camera">
  {#snippet actions()}
    <button class="ghost" onclick={addCamera} disabled={!native.base} title="Place a camera where the view is, to come back to it or render from it"><Icon name="plus" size={13} stroke={2.2} />Camera from view</button>
  {/snippet}
  <select
    class="wide"
    value={viewCamera?.id ?? ''}
    onchange={(e) => void lookThrough(e.currentTarget.value || null)}
    title="The free view orbits on its own; looking through a camera, orbiting moves that camera unless it is locked (0 cycles the cameras)"
    aria-label="Look through"
  >
    <option value="">Perspective (free view)</option>
    {#each cameras as c (c.id)}<option value={c.id}>{c.name}{c.camera?.locked ? ' (locked)' : ''}</option>{/each}
  </select>
  {#if viewCamera?.camera}
    <Switch label="Locked" title="Orbiting, panning and zooming while looking through a locked camera don't move it" checked={viewCamera.camera.locked} onchange={lock} />
  {/if}
</Section>

<LensControls id="view" title={viewCamera ? `Lens of ${viewCamera.name}` : 'Lens'} lens={C} set={(patch) => app.setCamera(patch)} {focusMax} {fov} />

<ExposurePanel />

<style>
  .wide {
    width: 100%;
    margin-bottom: 4px;
  }
</style>
