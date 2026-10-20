<script lang="ts">
  import { app } from '../lib/state/app.svelte'
  import Slider from './Slider.svelte'
  import { openHdriDialog, loadHdri, useBuiltinEnvironment } from '../lib/actions'
  import { inTauri } from '../lib/ipc'

  const L = $derived(app.lighting)
</script>

<div class="section">
  <h3>Environment</h3>
  <div class="row env">
    <span class="name" title={L.envName}>{L.envName}</span>
    {#if inTauri}<button onclick={openHdriDialog}>Load HDRI…</button>{/if}
  </div>
  {#if app.hdris.length || L.envName !== 'Studio (built-in)'}
    <select
      value=""
      onchange={(e) => {
        const v = e.currentTarget.value
        if (v === '__builtin') useBuiltinEnvironment()
        else if (v) loadHdri(v)
        e.currentTarget.value = ''
      }}
    >
      <option value="">Switch environment…</option>
      <option value="__builtin">Studio (built-in)</option>
      {#each app.hdris as h (h.path)}<option value={h.path}>{h.name}</option>{/each}
    </select>
  {/if}
  <Slider label="Intensity" value={L.envIntensity} max={4} oninput={(v) => app.setLighting({ envIntensity: v })} />
  <Slider label="Rotation" value={L.envRotation} min={-180} max={180} step={1} digits={0} oninput={(v) => app.setLighting({ envRotation: v })} />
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
    <Slider label="Blur" value={L.backgroundBlur} max={1} oninput={(v) => app.setLighting({ backgroundBlur: v })} />
  {:else if L.background === 'color'}
    <label class="field"
      ><span>Color</span><input type="color" value={L.backgroundColor} oninput={(e) => app.setLighting({ backgroundColor: e.currentTarget.value })} /><span></span></label
    >
  {/if}
</div>

<div class="section">
  <div class="row between">
    <h3>Sun</h3>
    <input type="checkbox" checked={L.sunEnabled} onchange={(e) => app.setLighting({ sunEnabled: e.currentTarget.checked })} />
  </div>
  {#if L.sunEnabled}
    <Slider label="Intensity" value={L.sunIntensity} max={10} step={0.05} oninput={(v) => app.setLighting({ sunIntensity: v })} />
    <Slider label="Azimuth" value={L.sunAzimuth} min={-180} max={180} step={1} digits={0} oninput={(v) => app.setLighting({ sunAzimuth: v })} />
    <Slider label="Elevation" value={L.sunElevation} min={-10} max={90} step={1} digits={0} oninput={(v) => app.setLighting({ sunElevation: v })} />
    <label class="field"
      ><span>Color</span><input type="color" value={L.sunColor} oninput={(e) => app.setLighting({ sunColor: e.currentTarget.value })} /><span></span></label
    >
    <Slider label="Shadow softness" value={L.sunShadowSoftness} min={0} max={12} step={0.5} digits={1} oninput={(v) => app.setLighting({ sunShadowSoftness: v })} />
  {/if}
</div>

<div class="section">
  <h3>Camera</h3>
  <Slider label="Exposure" value={app.raster.exposure} min={0.1} max={4} oninput={(v) => app.setRaster({ exposure: v })} />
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
    justify-content: space-between;
    margin-bottom: 6px;
  }

  .name {
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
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
