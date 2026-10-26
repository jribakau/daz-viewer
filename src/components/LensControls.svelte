<script lang="ts">
  // A lens: focal length with the common primes, and depth of field (aperture, blades, focus). The
  // View tab edits the lens of the view in use with it, the Scene tab a camera prop's. The focal
  // length and depth of field are separate sections, so each folds on its own.
  import Slider from './Slider.svelte'
  import Section from './ui/Section.svelte'
  import SelectField from './ui/SelectField.svelte'
  import type { CameraLens } from '../lib/native/props'

  interface Props {
    lens: CameraLens
    set: (patch: Partial<CameraLens>) => void
    /** The farthest a fixed focus reaches, metres. */
    focusMax: number
    /** The vertical field of view, degrees, shown beside the presets. */
    fov?: number
    /** The fold ids' prefix ("view", "camera"). */
    id: string
    /** The lens section's heading. */
    title?: string
  }
  let { lens, set, focusMax, fov, id, title = 'Lens' }: Props = $props()

  const LENSES = [24, 35, 50, 85, 135]
  const F_STOPS = [1.2, 1.4, 2, 2.8, 4, 5.6, 8, 11, 16, 22].map((f) => ({ value: f, label: `f/${f}` }))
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
</Section>

<Section title="Depth of field" id="{id}.dof" tip="Rendered in RTX; the real-time view stays sharp" toggle={{ checked: lens.dof, onchange: (on) => set({ dof: on }) }}>
  <SelectField label="Aperture" title="Lower numbers blur more" value={lens.fStop} options={F_STOPS} onchange={(v) => set({ fStop: +v })} />
  <SelectField label="Blades" title="The aperture's shape, which out-of-focus highlights take" value={lens.blades ?? 0} options={BLADES} onchange={(v) => set({ blades: +v })} />
  {#if lens.blades}
    <Slider label="Blade rotation" unit="°" value={lens.bladeRotation} min={0} max={Math.round(360 / lens.blades)} step={1} digits={0} reset={0} oninput={(v) => set({ bladeRotation: v })} />
  {/if}
  <SelectField label="Focus on" value={lens.focusMode} options={FOCUS} onchange={(v) => set({ focusMode: v as CameraLens['focusMode'] })} />
  {#if lens.focusMode === 'manual'}
    <Slider label="Distance (m)" value={lens.focusDistance} min={0.05} max={focusMax} step={0.01} oninput={(v) => set({ focusDistance: v })} />
  {/if}
  <p class="hint">Rendered in RTX; the real-time view stays sharp.</p>
</Section>

<style>
  .presets {
    margin-top: 4px;
  }

  .fov {
    margin-left: auto;
  }
</style>
