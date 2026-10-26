<script lang="ts">
  import { app } from '../lib/state/app.svelte'
  import Slider from './Slider.svelte'
  import ColorPicker from './ColorPicker.svelte'
  import { openHdriDialog, loadHdri, useBuiltinEnvironment } from '../lib/actions'
  import { native } from '../lib/state/native.svelte'
  import { defaultLighting as D } from '../lib/options'
  import { LIGHT_SWATCHES } from '../lib/color'
  import { hdrSunAngles } from '../lib/native/lighting'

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

<div class="section">
  <h3>Environment</h3>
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
    <button onclick={openHdriDialog} title="Load an HDR or EXR environment from a file">Load…</button>
  </div>
  {#if native.envLoading}<p class="muted small loading">Loading the environment…</p>{/if}
  {#if L.envSource === 'sky'}
    <p class="muted small">The sky follows the sun's direction and lights the scene with it.</p>
  {:else if L.envSource === 'plain'}
    <ColorPicker label="Colour" value={L.plainColor} reset={D.plainColor} oninput={(c) => app.setLighting({ plainColor: c })} />
  {/if}
  <Slider label="Intensity" value={L.envIntensity} max={4} reset={D.envIntensity} oninput={(v) => app.setLighting({ envIntensity: v })} />
  <Slider label="Rotation" value={L.envRotation} min={-180} max={180} step={1} digits={0} reset={D.envRotation} oninput={(v) => app.setLighting({ envRotation: v })} />
  <label class="field">
    <span>Background</span>
    <select value={L.background} onchange={(e) => app.setLighting({ background: e.currentTarget.value as typeof L.background })}>
      <option value="environment">Environment</option>
      <option value="blurred">Blurred</option>
      <option value="color">Solid color</option>
    </select>
    <span></span>
  </label>
  {#if L.background === 'blurred'}
    <Slider label="Blur" value={L.backgroundBlur} max={1} reset={D.backgroundBlur} oninput={(v) => app.setLighting({ backgroundBlur: v })} />
  {:else if L.background === 'color'}
    <ColorPicker label="Color" value={L.backgroundColor} reset={D.backgroundColor} oninput={(c) => app.setLighting({ backgroundColor: c })} />
  {/if}
</div>

<div class="section">
  <div class="row between">
    <h3>Sun</h3>
    <input type="checkbox" checked={L.sunEnabled} onchange={(e) => app.setLighting({ sunEnabled: e.currentTarget.checked })} />
  </div>
  {#if L.sunEnabled}
    <Slider label="Intensity" value={L.sunIntensity} max={10} step={0.05} reset={D.sunIntensity} oninput={(v) => app.setLighting({ sunIntensity: v })} />
    <Slider label="Azimuth" value={L.sunAzimuth} min={-180} max={180} step={1} digits={0} reset={D.sunAzimuth} oninput={(v) => app.setLighting({ sunAzimuth: v })} />
    <Slider label="Elevation" value={L.sunElevation} min={-10} max={90} step={1} digits={0} reset={D.sunElevation} oninput={(v) => app.setLighting({ sunElevation: v })} />
    {#if hdrSun}
      <div class="row">
        <button onclick={() => hdrSun && app.setLighting(hdrSun)} title="Point the sun where the HDR's own sun is, at the environment's current rotation, so the shadows fall the way the picture's do"
          >Aim at the HDR's sun</button
        >
      </div>
    {/if}
    <ColorPicker
      label="Color"
      value={L.sunColor}
      reset={D.sunColor}
      swatches={LIGHT_SWATCHES}
      swatchesLabel="Colour temperature"
      disabled={skySun}
      title={skySun ? SKY_SETS : undefined}
      oninput={(c) => app.setLighting({ sunColor: c })}
    />
    <label class="field"
      ><span>Cast shadows</span><input type="checkbox" checked={app.raster.shadows} onchange={(e) => app.setRaster({ shadows: e.currentTarget.checked })} /><span></span></label
    >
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
    {#if skySun}<p class="muted small">The sky sets the sun's colour and size: the atmosphere's, warmer and dimmer as it sets.</p>{/if}
  {/if}
</div>

<div class="section">
  <h3>Exposure</h3>
  <Slider label="Exposure" value={app.raster.exposure} min={0.1} max={4} reset={1} oninput={(v) => app.setRaster({ exposure: v })} />
  <label class="field">
    <span>Tone mapping</span>
    <select value={app.raster.toneMap} onchange={(e) => app.setRaster({ toneMap: e.currentTarget.value as typeof app.raster.toneMap })}>
      <option value="aces">ACES Filmic</option>
      <option value="agx">AgX</option>
      <option value="neutral">Khronos Neutral</option>
      <option value="filmic">Cineon</option>
    </select>
    <span></span>
  </label>
</div>

<style>
  .env {
    margin-bottom: 6px;
  }

  .loading {
    margin: 0 0 6px;
  }

  .env select {
    flex: 1;
    margin: 0;
  }

  select {
    width: 100%;
    margin-bottom: 4px;
  }

  .field select {
    margin: 0;
  }

  .between {
    justify-content: space-between;
  }

  .between h3 {
    margin: 0;
  }
</style>
