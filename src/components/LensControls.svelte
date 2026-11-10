<script lang="ts">
  // A lens: focal length with the common primes and the aperture, and depth of field (blades,
  // focus). The Camera tab edits the lens of the view in use with it: the free view's, or the
  // camera's looked through. The aperture is the lens's, not depth of field's: it sets the blur
  // there and the light a physical camera takes (Camera › Exposure). The two are separate sections,
  // so each folds on its own.
  import Slider from './Slider.svelte'
  import Section from './ui/Section.svelte'
  import SelectField from './ui/SelectField.svelte'
  import type { CameraLens } from '../lib/native/props'
  import { APERTURES } from '../lib/camera'

  interface Props {
    lens: CameraLens
    set: (patch: Partial<CameraLens>) => void
    /** The farthest a fixed focus reaches, metres. */
    focusMax: number
    /** The vertical field of view, degrees, shown beside the presets. */
    fov?: number
    /** The fold ids' prefix ("view"). */
    id: string
    /** The lens section's heading. */
    title?: string
  }
  let { lens, set, focusMax, fov, id, title = 'Lens' }: Props = $props()

  const LENSES = [24, 35, 50, 85, 135]
  const F_STOPS = APERTURES.map((f) => ({ value: f, label: `f/${f}` }))
  const BLADES = [0, 5, 6, 7, 8, 9].map((n) => ({ value: n, label: n ? `${n} blades` : 'Round' }))
  const FOCUS = [
    { value: 'target', label: 'Orbit target' },
    { value: 'manual', label: 'Fixed distance' },
  ]
</script>

<Section title={title} id="{id}.lens">
  <Slider label="Focal length" title="Lens focal length in mm (35 mm film)" unit=" mm" value={lens.focalLength} min={14} max={200} step={1} digits={0} reset={40} oninput={(v) => set({ focalLength: v })} />
  <div class="chips presets">
    {#each LENSES as mm (mm)}
      <button class:on={Math.round(lens.focalLength) === mm} aria-pressed={Math.round(lens.focalLength) === mm} onclick={() => set({ focalLength: mm })}>{mm}</button>
    {/each}
    {#if fov !== undefined}<span class="muted small fov">{fov.toFixed(1)}° vertical</span>{/if}
  </div>
  <SelectField
    label="Aperture"
    title="The f-number: each stop lower (wider) lets twice the light into a physical camera (Camera › Exposure) and blurs more where depth of field is on"
    value={lens.fStop}
    options={F_STOPS}
    onchange={(v) => set({ fStop: +v })}
  />
  <Slider
    label="Flash"
    title="A flash on the camera: a hard white light from just above the lens, which goes where the camera goes. 0 is off; 20 lights a figure 2.5 m away about as the studio does. For a night shot, lower the exposure until the background sits where you want it"
    value={lens.flash ?? 0}
    min={0}
    max={200}
    step={1}
    digits={0}
    reset={0}
    oninput={(v) => set({ flash: v })}
  />
</Section>

<Section title="Depth of field" id="{id}.dof" tip="Out of focus in front of and behind the focus distance, as the lens's aperture has it" toggle={{ checked: lens.dof, onchange: (on) => set({ dof: on }) }}>
  <SelectField label="Blades" title="The aperture's shape, which out-of-focus highlights take" value={lens.blades ?? 0} options={BLADES} onchange={(v) => set({ blades: +v })} />
  {#if lens.blades}
    <Slider label="Blade rotation" unit="°" value={lens.bladeRotation} min={0} max={Math.round(360 / lens.blades)} step={1} digits={0} reset={0} oninput={(v) => set({ bladeRotation: v })} />
  {/if}
  <SelectField label="Focus on" value={lens.focusMode} options={FOCUS} onchange={(v) => set({ focusMode: v as CameraLens['focusMode'] })} />
  {#if lens.focusMode === 'manual'}
    <Slider label="Distance (m)" value={lens.focusDistance} min={0.05} max={focusMax} step={0.01} oninput={(v) => set({ focusDistance: v })} />
  {/if}
</Section>

<style>
  .presets {
    margin: 4px 0 4px;
  }

  .fov {
    margin-left: auto;
  }
</style>
