<script lang="ts">
  import { app } from '../lib/state/app.svelte'
  import Slider from './Slider.svelte'
  import ColorPicker from './ColorPicker.svelte'
  import { openHdriDialog, loadHdri, useBuiltinEnvironment } from '../lib/actions'
  import { native } from '../lib/state/native.svelte'
  import { defaultLighting as D } from '../lib/options'
  import { LIGHT_SWATCHES } from '../lib/color'
  import { hdrSunAngles } from '../lib/native/lighting'
  import { LIGHTING_PRESETS, applyLightingPreset } from '../lib/lightingPresets'
  import Section from './ui/Section.svelte'
  import SelectField from './ui/SelectField.svelte'
  import Switch from './ui/Switch.svelte'
  import Icon from './ui/Icon.svelte'

  const BACKGROUNDS = [
    { value: 'environment', label: 'Environment' },
    { value: 'blurred', label: 'Blurred' },
    { value: 'color', label: 'Solid colour' },
  ]
  const TONE_MAPS = [
    { value: 'aces', label: 'ACES Filmic' },
    { value: 'agx', label: 'AgX' },
    { value: 'neutral', label: 'Khronos Neutral' },
    { value: 'filmic', label: 'Cineon' },
  ]

  const L = $derived(app.lighting)
  const BUILTIN = 'Studio (built-in)'
  // the loaded environment as the picker shows it: the built-in studio, the physical sky, a plain
  // colour, a library HDRI by path, or one that came from elsewhere (a drop, a lighting preset)
  // under its own name
  const current = $derived.by(() => {
    if (L.envSource === 'sky') return '__sky'
    if (L.envSource === 'plain') return '__plain'
    if (L.envSource === 'studio') return '__builtin'
    return app.hdris.find((h) => h.path === app.settings.hdri)?.path ?? '__other'
  })
  const otherName = $derived(L.envSource === 'hdr' && app.settings.hdri ? app.settings.hdri.replace(/\\/g, '/').split('/').pop() : L.envName)
  // the physical sky defines its own sun's colour and size (the renderer's applySkySunLight); its
  // direction and strength (skySunScale) are still the panel's
  const skySun = $derived(L.envSource === 'sky')
  const SKY_SETS = 'The sky sets this: its sun is the one the atmosphere gives'
  // the HDR's own sun, when the renderer found one in the image
  const hdrSun = $derived(L.envSource === 'hdr' ? hdrSunAngles(native.topics.lighting) : null)
</script>

<Section title="Environment" id="light.env">
  <div class="row env">
    <!-- a set-up, not a state: the menu goes back to its prompt once one is applied -->
    <select
      value=""
      aria-label="Lighting preset"
      title="Replace the environment, background and sun with a set-up for looking at materials"
      onchange={(e) => {
        applyLightingPreset(e.currentTarget.value)
        e.currentTarget.value = ''
      }}
    >
      <option value="" disabled>Preset…</option>
      {#each LIGHTING_PRESETS as p (p.id)}<option value={p.id} title={p.title}>{p.label}</option>{/each}
    </select>
  </div>
  <div class="row env">
    <select
      value={current}
      aria-label="Environment"
      onchange={(e) => {
        const v = e.currentTarget.value
        if (v === '__builtin') useBuiltinEnvironment()
        else if (v === '__sky') app.setLighting({ envSource: 'sky' })
        else if (v === '__plain') app.setLighting({ envSource: 'plain' })
        else if (v !== '__other') loadHdri(v)
      }}
    >
      <option value="__builtin">{BUILTIN}</option>
      <option value="__sky">Physical sky</option>
      <option value="__plain">Plain colour</option>
      {#if current === '__other'}<option value="__other">{otherName}</option>{/if}
      {#each app.hdris as h (h.path)}<option value={h.path}>{h.name}</option>{/each}
    </select>
    <button onclick={openHdriDialog} title="Load an HDR or EXR environment from a file"><Icon name="folder" size={14} />Load…</button>
  </div>
  {#if native.envLoading}<p class="hint row"><span class="spinner"></span>Loading the environment…</p>{/if}
  {#if L.envSource === 'sky'}
    <p class="hint">The sky follows the sun's direction and lights the scene with it.</p>
  {:else if L.envSource === 'plain'}
    <ColorPicker label="Colour" value={L.plainColor} reset={D.plainColor} oninput={(c) => app.setLighting({ plainColor: c })} />
  {/if}
  <Slider label="Intensity" value={L.envIntensity} max={4} reset={D.envIntensity} oninput={(v) => app.setLighting({ envIntensity: v })} />
  <Slider label="Rotation" unit="°" value={L.envRotation} min={-180} max={180} step={1} digits={0} reset={D.envRotation} oninput={(v) => app.setLighting({ envRotation: v })} />
  <SelectField label="Background" value={L.background} options={BACKGROUNDS} onchange={(v) => app.setLighting({ background: v as typeof L.background })} />
  {#if L.background === 'blurred'}
    <Slider label="Blur" value={L.backgroundBlur} max={1} reset={D.backgroundBlur} oninput={(v) => app.setLighting({ backgroundBlur: v })} />
  {:else if L.background === 'color'}
    <ColorPicker label="Colour" value={L.backgroundColor} reset={D.backgroundColor} oninput={(c) => app.setLighting({ backgroundColor: c })} />
  {/if}
</Section>

<Section title="Sun" id="light.sun" toggle={{ checked: L.sunEnabled, onchange: (on) => app.setLighting({ sunEnabled: on }), label: 'Sun on' }}>
  {#snippet actions()}
    {#if hdrSun && L.sunEnabled}
      <button class="ghost" onclick={() => hdrSun && app.setLighting(hdrSun)} title="Point the sun where the HDR's own sun is, at the environment's current rotation, so the shadows fall the way the picture's do"
        ><Icon name="sun" size={13} />Aim at the HDR's sun</button
      >
    {/if}
  {/snippet}
  <Slider label="Intensity" value={L.sunIntensity} max={10} step={0.05} reset={D.sunIntensity} oninput={(v) => app.setLighting({ sunIntensity: v })} />
  <Slider label="Azimuth" unit="°" value={L.sunAzimuth} min={-180} max={180} step={1} digits={0} reset={D.sunAzimuth} oninput={(v) => app.setLighting({ sunAzimuth: v })} />
  <Slider label="Elevation" unit="°" value={L.sunElevation} min={-10} max={90} step={1} digits={0} reset={D.sunElevation} oninput={(v) => app.setLighting({ sunElevation: v })} />
  <ColorPicker
    label="Colour"
    value={L.sunColor}
    reset={D.sunColor}
    swatches={LIGHT_SWATCHES}
    swatchesLabel="Colour temperature"
    disabled={skySun}
    title={skySun ? SKY_SETS : undefined}
    oninput={(c) => app.setLighting({ sunColor: c })}
  />
  <Switch label="Cast shadows" checked={app.raster.shadows} onchange={(on) => app.setRaster({ shadows: on })} />
  <Slider
    label="Shadow softness"
    value={L.sunShadowSoftness}
    min={0}
    max={12}
    step={0.5}
    digits={1}
    reset={D.sunShadowSoftness}
    disabled={skySun}
    title={skySun ? SKY_SETS : undefined}
    oninput={(v) => app.setLighting({ sunShadowSoftness: v })}
  />
  {#if skySun}<p class="hint">The sky sets the sun's colour and size: the atmosphere's, warmer and dimmer as it sets.</p>{/if}
</Section>

<Section title="Exposure" id="light.exposure">
  <Slider label="Exposure" value={app.raster.exposure} min={0.1} max={4} reset={1} oninput={(v) => app.setRaster({ exposure: v })} />
  <SelectField label="Tone mapping" value={app.raster.toneMap} options={TONE_MAPS} onchange={(v) => app.setRaster({ toneMap: v as typeof app.raster.toneMap })} />
</Section>

<style>
  .env select {
    flex: 1;
  }

  .env {
    margin-bottom: 4px;
  }
</style>
