<script lang="ts">
  // The Light tab: what lights the scene. Presets (the built-in set-ups and the person's own), the
  // environment, the sun and its shadows, and what is seen behind and under the figures. How the
  // camera takes the light (exposure, white balance, the tone curve) is the Camera tab's, and the
  // land round the scene the World tab's.
  import { app } from '../lib/state/app.svelte'
  import Slider from './Slider.svelte'
  import ColorPicker from './ColorPicker.svelte'
  import SunDial from './SunDial.svelte'
  import { openHdriDialog, loadHdri, useBuiltinEnvironment } from '../lib/actions'
  import { native } from '../lib/state/native.svelte'
  import {
    CLOUD_TYPE_THICKNESS,
    defaultLighting as D,
    defaultRaster as R,
    type CloudType,
    type EnvSource,
    type RasterOptions,
    type Season,
  } from '../lib/options'
  import { LIGHT_SWATCHES } from '../lib/color'
  import { RAIN_HARDEST, RAIN_LIGHTEST, RAIN_STOPS, rainText } from '../lib/rain'
  import { HAZE_EVEN_TRACK, HAZE_FARTHEST, HAZE_LOWEST, HAZE_NEAREST, SKY_CLEAREST, SKY_HAZIEST, SKY_OWN_VISIBILITY, skyVisibilityShown, hdrSunAngles, heightText, heightTrack, sizeTrack, sunWidth, trackHeight, trackSoftness, visibilityText, widthSoftness } from '../lib/native/lighting'
  import { LIGHTING_PRESETS, PRESET_GROUPS, activePreset, applyLightingPreset, deleteLightingPreset, presetName, saveLightingPreset } from '../lib/lightingPresets'
  import { CLOCK_RANGE, MOON_PHASES, SEASONS, TIME_STOPS, clock, moonPhaseName, moonPlace, parseClock, stopHour, sunPatch } from '../lib/sunPath'
  import { dayArc, dayStops, viewAzimuth } from '../lib/sunDial'
  import { MIX_HINTS, MIX_LABELS, MIX_STOPS, NEUTRAL_LEVEL, mixNeutral, neutralMix, shownGroups, stopsText, withLevel, type MixGroup, type MixLevel } from '../lib/lightMix'
  import Section from './ui/Section.svelte'
  import SelectField from './ui/SelectField.svelte'
  import Switch from './ui/Switch.svelte'
  import Icon from './ui/Icon.svelte'

  const L = $derived(app.lighting)

  // ---- the light mix: the fixed groups, and a lamp group once a light is in it
  const mixGroups = $derived(shownGroups(L.mix, native.props.filter((p) => p.light).map((p) => p.light!.group ?? 0)))
  const setLevel = (group: MixGroup, patch: Partial<MixLevel>) => app.setLighting({ mix: withLevel(L.mix, group, patch) })

  // ---- presets
  const active = $derived(activePreset(L, app.settings.hdri, app.settings.lightPresets))
  // the preset put on last, once the panel has moved off it: offered back
  const left = $derived(app.lightingPreset && app.lightingPreset !== active ? presetName(app.lightingPreset) : null)
  // a name being typed for the panel as it is; null while not saving
  let naming = $state<string | null>(null)
  const replaces = $derived(naming !== null && app.settings.lightPresets.some((p) => p.name.trim().toLowerCase() === naming!.trim().toLowerCase()))
  // a saved preset's delete waits for a second click
  let deleting = $state<string | null>(null)

  // the name offered: a saved preset's own, to save over it; after a built-in, the person's version of it
  function startSave() {
    const mine = app.settings.lightPresets.find((p) => p.id === (active ?? app.lightingPreset))
    const name = active ? presetName(active) : left
    naming = mine ? mine.name : name ? `My ${name.charAt(0).toLowerCase()}${name.slice(1)}` : `Light ${app.settings.lightPresets.length + 1}`
  }

  function save() {
    if (naming?.trim()) saveLightingPreset(naming)
    naming = null
  }

  function focusSelect(el: HTMLInputElement) {
    el.focus()
    el.select()
  }

  // ---- environment
  const SOURCES: { id: EnvSource; label: string; title: string }[] = [
    { id: 'studio', label: 'Studio', title: 'The built-in studio: soft, even light from all round' },
    { id: 'sky', label: 'Sky', title: 'The physical sky: its light and colour follow the sun, by the time of day under Sun' },
    { id: 'hdr', label: 'HDRI', title: 'A photographed environment: the light of a real place' },
    { id: 'plain', label: 'Colour', title: 'One colour from every side' },
  ]
  // the HDRI the picker shows: a library one by path, or one that came from elsewhere under its own name
  const hdriPick = $derived(app.hdris.find((h) => h.path === app.settings.hdri)?.path ?? '__other')
  const otherName = $derived(app.settings.hdri ? app.settings.hdri.replace(/\\/g, '/').split('/').pop() : L.envName)

  function setSource(id: EnvSource) {
    if (id === L.envSource) return
    if (id === 'studio') useBuiltinEnvironment()
    else if (id !== 'hdr') app.setLighting({ envSource: id })
    else if (app.settings.hdri) loadHdri(app.settings.hdri)
    else if (app.hdris.length) loadHdri(app.hdris[0].path)
    else openHdriDialog()
  }

  // ---- sun
  // the physical sky defines its own sun's colour and size (the renderer's applySkySunLight); its
  // direction and strength (skySunScale) are still the panel's
  const sky = $derived(L.envSource === 'sky')
  const SKY_SETS = 'The sky sets this: its sun is the one the atmosphere gives'
  const SKY_SUN = 'At 2.2 the sun is the one the atmosphere gives, in step with the sky; other values make it stronger or weaker than the sky would'
  // the HDR's own sun, when the renderer found one in the image
  const hdrSun = $derived(L.envSource === 'hdr' ? hdrSunAngles(native.topics.get('lighting')) : null)
  // where the view looks from, for the dial and the light's description
  const view = $derived.by(() => {
    const cam = native.topics.get('camera') as { position?: number[]; target?: number[] } | undefined
    return viewAzimuth(cam?.position, cam?.target)
  })
  // the physical sky's clock: the whole day, its night too
  const day = CLOCK_RANGE
  // the moon where the clock puts it, and what the panel says of it
  const moon = $derived(moonPlace(L))
  const moonText = $derived.by(() => {
    if (!moon) return ''
    if (moon.elevation <= 0) return `Under the horizon, ${Math.round(-moon.elevation)}° down`
    const up = `${Math.round(moon.elevation)}° up`
    return moon.light ? `${up}, lighting the scene` : `${up}; the ${L.sunElevation > 0 ? 'sun' : "twilight"} outshines it`
  })
  const atPhase = (v: number) => Math.abs(L.moonPhase - v) < 0.005
  const atStop = (s: (typeof TIME_STOPS)[number]) => L.sunTime !== null && Math.abs(stopHour(s, L.sunSeason) - L.sunTime) < 1 / 60
  // the sun's width, as the size slider says it
  const width = (t: number) => {
    const w = sunWidth(trackSoftness(t))
    return `${w.toFixed(w < 10 ? 2 : 1)}°`
  }
  const typedWidth = (text: string) => {
    const w = Number(text.replace(/°$/, '').trim())
    return Number.isFinite(w) ? sizeTrack(widthSoftness(w)) : NaN
  }

  // ---- background and ground
  const BACKGROUNDS = [
    { id: 'environment', label: 'Environment', title: 'The environment itself, sharp' },
    { id: 'blurred', label: 'Blurred', title: 'The environment out of focus, as behind a portrait' },
    { id: 'color', label: 'Colour', title: 'One colour; the light still comes from the environment' },
  ] as const
  const CLOUD_TYPES: { id: CloudType; label: string; title: string }[] = [
    { id: 'cumulus', label: 'Cumulus', title: 'Heaped clouds with flat bases and billowing tops: fair weather' },
    { id: 'stratocumulus', label: 'Stratocumulus', title: 'A low deck of lumps and rolls, grey underneath, with blue between them where it breaks' },
    { id: 'stratus', label: 'Stratus', title: 'A low, flat, grey sheet with no shape to it: overcast at full cover, a breaking deck at less' },
  ]
  const GROUNDS: { id: RasterOptions['ground']; label: string; title: string }[] = [
    { id: 'floor', label: 'Floor', title: 'A grey floor (20%, as average ground) that fades out round the figures, and bounces light up' },
    { id: 'water', label: 'Water', title: 'The floor under clear water, as deep as Depth, out to the horizon: the figures stand in it, and the waves move what is seen through it' },
    { id: 'catcher', label: 'Shadows only', title: 'Only the shadows on the background, as a photo composite has them' },
    { id: 'off', label: 'None', title: 'Nothing under the figures' },
  ]
  // a backdrop that stands (the World tab) has its own ground, and this one isn't drawn under it
  const land = $derived(native.backdrop.state === 'ready' ? app.backdrop.kind : null)
</script>

<Section title="Presets" id="light.presets">
  {#snippet actions()}
    <button class="ghost" onclick={startSave} title="Keep the Light tab as it is, as a preset of your own"><Icon name="plus" size={13} stroke={2.2} />Save</button>
  {/snippet}
  {#if naming !== null}
    <form
      class="row naming"
      onsubmit={(e) => {
        e.preventDefault()
        save()
      }}
    >
      <input class="grow" bind:value={naming} aria-label="Preset name" use:focusSelect onkeydown={(e) => e.key === 'Escape' && (naming = null)} />
      <button type="submit" class="primary" disabled={!naming.trim()} title={replaces ? 'A preset of that name is replaced' : undefined}>{replaces ? 'Replace' : 'Save'}</button>
      <button type="button" class="ghost" onclick={() => (naming = null)}>Cancel</button>
    </form>
  {/if}
  {#each PRESET_GROUPS as g (g)}
    <div class="group">
      <span class="group-name">{g}</span>
      <div class="chips">
        {#each LIGHTING_PRESETS.filter((p) => p.group === g) as p (p.id)}
          <button class:on={active === p.id} aria-pressed={active === p.id} title={p.title} onclick={() => applyLightingPreset(p.id)}>{p.label}</button>
        {/each}
      </div>
    </div>
  {/each}
  {#if app.settings.lightPresets.length}
    <div class="group">
      <span class="group-name">Yours</span>
      <div class="chips" role="group" onpointerleave={() => (deleting = null)}>
        {#each app.settings.lightPresets as p (p.id)}
          <span class="mine" class:on={active === p.id}>
            <button class="chip" class:on={active === p.id} aria-pressed={active === p.id} title="Put on {p.name}, a preset of yours" onclick={() => applyLightingPreset(p.id)}>{p.name}</button>
            <button
              class="drop"
              class:confirm={deleting === p.id}
              aria-label="Delete {p.name}"
              title={deleting === p.id ? 'Click again to delete it' : `Delete ${p.name}`}
              onclick={() => (deleting === p.id ? (deleteLightingPreset(p.id), (deleting = null)) : (deleting = p.id))}
              onblur={() => deleting === p.id && (deleting = null)}><Icon name={deleting === p.id ? 'trash' : 'close'} size={10} stroke={2.4} /></button
            >
          </span>
        {/each}
      </div>
    </div>
  {/if}
  {#if left}
    <p class="hint">Changed since {left}. <button class="link" onclick={() => app.lightingPreset && applyLightingPreset(app.lightingPreset)}>Put it back</button></p>
  {/if}
</Section>

<Section title="Environment" id="light.env">
  {#snippet actions()}
    <button class="ghost" onclick={openHdriDialog} title="Load an HDR or EXR environment from a file"><Icon name="folder" size={13} />Load HDRI…</button>
  {/snippet}
  <div class="seg source" role="group" aria-label="Environment">
    {#each SOURCES as s (s.id)}
      <button class:on={L.envSource === s.id} aria-pressed={L.envSource === s.id} title={s.title} onclick={() => setSource(s.id)}>{s.label}</button>
    {/each}
  </div>
  {#if L.envSource === 'hdr'}
    <label class="field">
      <span>Image</span>
      <select
        class="wide"
        value={hdriPick}
        onchange={(e) => {
          const v = e.currentTarget.value
          if (v !== '__other') loadHdri(v)
        }}
      >
        {#if hdriPick === '__other'}<option value="__other">{otherName}</option>{/if}
        {#each app.hdris as h (h.path)}<option value={h.path}>{h.name}</option>{/each}
      </select>
    </label>
  {:else if L.envSource === 'plain'}
    <ColorPicker label="Colour" value={L.plainColor} reset={D.plainColor} oninput={(c) => app.setLighting({ plainColor: c })} />
  {:else if sky}
    <p class="hint">The sky's light follows the sun: set the time of day, or drag the sun, under Sun.</p>
    <!-- on a logarithmic track: a fog's 1 km and a mountain day's 150 on one slider -->
    <Slider
      label="Air"
      title="How far you see through the sky's air: about 50 km on a clear day, 10 to 20 in a summer haze, under 5 a mist, 1 a fog. Hazier air turns the sky milky and the horizon white, spreads the glow round the sun and dims it, and fades the far land and clouds into the sky, all together. Unlike the Haze section, it is the sky's own air, kilometres of it"
      value={Math.log10(skyVisibilityShown(L.skyVisibility))}
      min={Math.log10(SKY_HAZIEST)}
      max={Math.log10(SKY_CLEAREST)}
      step={0.005}
      unit=" km"
      format={(v) => visibilityText(10 ** v)}
      parse={(t) => Math.log10(Number(t))}
      reset={Math.log10(skyVisibilityShown(D.skyVisibility))}
      oninput={(v) => {
        const km = Number(visibilityText(10 ** v))
        // back at the atmosphere's own: its own air, not a number near it
        app.setLighting({ skyVisibility: km === SKY_OWN_VISIBILITY ? 0 : km })
      }}
    />
    {#if land === 'planet'}<p class="hint">A planet has no clouds yet: these show again over land, or with no backdrop.</p>{/if}
    <!-- three tiers over one another, as cloud cover is reported: each its own cover -->
    <Slider
      label="Low clouds"
      title="Clouds up to a kilometre or two, from a clear sky to overcast: the share of the ground they shade. A cloud over the sun dims it and softens the shadows; the clouds take the sunset's colours"
      value={L.cloudCoverage * 100}
      min={0}
      max={100}
      step={1}
      digits={0}
      unit="%"
      reset={D.cloudCoverage * 100}
      oninput={(v) => app.setLighting({ cloudCoverage: v / 100 })}
    />
    {#if L.cloudCoverage > 0}
      <label class="field" title={CLOUD_TYPES.find((c) => c.id === L.cloudType)?.title}>
        <span>Type</span>
        <!-- each kind comes at its own depth: a cumulus's 1.45 km would be a stratus ten times too deep -->
        <select
          class="wide"
          value={L.cloudType}
          onchange={(e) => {
            const t = e.currentTarget.value as CloudType
            app.setLighting({ cloudType: t, cloudThickness: CLOUD_TYPE_THICKNESS[t] })
          }}
        >
          {#each CLOUD_TYPES as c (c.id)}<option value={c.id} title={c.title}>{c.label}</option>{/each}
        </select>
      </label>
      <Slider
        label="Thickness"
        title="How deep the low clouds are, base to tops. Shallow cumulus stay white and let the sun through as a glow, deep ones tower and go dark underneath; a deck of stratus or stratocumulus goes greyer as it thickens"
        value={L.cloudThickness}
        min={0.2}
        max={4}
        step={0.1}
        digits={1}
        unit=" km"
        reset={CLOUD_TYPE_THICKNESS[L.cloudType]}
        oninput={(v) => app.setLighting({ cloudThickness: v })}
      />
    {/if}
    <Slider
      label="Altocumulus"
      title="Mid clouds, 3 km up: fields of small rounded cloudlets with sky between, a mackerel sky. The share of the ground they shade, over the low clouds and under the cirrus"
      value={L.cloudMidCoverage * 100}
      min={0}
      max={100}
      step={1}
      digits={0}
      unit="%"
      reset={D.cloudMidCoverage * 100}
      oninput={(v) => app.setLighting({ cloudMidCoverage: v / 100 })}
    />
    <Slider
      label="Cirrus"
      title="High clouds, 7.5 km up: white strands of ice. The share of the sky they veil; a veil the sun shines through, so they shade less of the ground than the clouds below"
      value={L.cloudHighCoverage * 100}
      min={0}
      max={100}
      step={1}
      digits={0}
      unit="%"
      reset={D.cloudHighCoverage * 100}
      oninput={(v) => app.setLighting({ cloudHighCoverage: v / 100 })}
    />
    {#if L.cloudCoverage + L.cloudMidCoverage + L.cloudHighCoverage > 0}
      <div class="field">
        <span>Arrangement</span>
        <button class="ghost shuffle" title="Other clouds over the same share of the sky" onclick={() => app.setLighting({ cloudSeed: L.cloudSeed + 1 })}>Shuffle</button>
      </div>
      <Slider
        label="Drift"
        title="The wind at the clouds' height carries them over the land, and their shadows sweep across it. 20-40 km/h is a breezy day; faster reads as a time-lapse"
        value={L.cloudDrift}
        min={0}
        max={200}
        step={1}
        digits={0}
        unit=" km/h"
        reset={D.cloudDrift}
        oninput={(v) => app.setLighting({ cloudDrift: v })}
      />
      {#if L.cloudDrift > 0}
        <Slider
          label="Wind from"
          title="Where the wind blows the clouds from, as the sun's azimuth: at the sun's azimuth they come from behind the sun"
          value={L.cloudDriftFrom}
          min={-180}
          max={180}
          step={1}
          digits={0}
          unit="°"
          reset={D.cloudDriftFrom}
          oninput={(v) => app.setLighting({ cloudDriftFrom: v })}
        />
        <p class="hint">While the clouds drift the view stays live and the still doesn't refine. Set Drift to 0 for a refined still: they stop where they are.</p>
      {/if}
    {/if}
  {/if}
  {#if native.envLoading}<p class="hint row"><span class="spinner"></span>Loading the environment…</p>{/if}
  <Slider label="Intensity" value={L.envIntensity} max={4} reset={D.envIntensity} oninput={(v) => app.setLighting({ envIntensity: v })} />
  <!-- the sky turns with its sun: a rotation of it changes nothing -->
  {#if !sky}
    <Slider label="Rotation" unit="°" value={L.envRotation} min={-180} max={180} step={1} digits={0} reset={D.envRotation} oninput={(v) => app.setLighting({ envRotation: v })} />
  {/if}
</Section>

<Section title="Sun" id="light.sun">
  {#snippet actions()}
    {#if hdrSun && L.sunEnabled}
      <button class="ghost" onclick={() => hdrSun && app.setLighting(hdrSun)} title="Point the sun where the HDR's own sun is, at the environment's current rotation, so the shadows fall the way the picture's do"
        ><Icon name="sun" size={13} />Aim at the HDR's sun</button
      >
    {/if}
  {/snippet}
  <Switch label="Sunlight" title="The sun's direct light and its shadows. Off, the environment alone lights the scene" checked={L.sunEnabled} onchange={(on) => app.setLighting({ sunEnabled: on })} />
  <!-- off, the sun's place still sets the sky's light -->
  {#if L.sunEnabled || sky}
    <SunDial
      azimuth={L.sunAzimuth}
      elevation={L.sunElevation}
      {view}
      arc={sky ? dayArc(L) : null}
      stops={sky ? dayStops(L) : []}
      hdrSun={L.sunEnabled ? hdrSun : null}
      off={!L.sunEnabled}
      onmove={(to) => app.setLighting(to)}
      onstop={(hour) => app.setLighting(sunPatch(L, hour))}
      onaim={() => hdrSun && app.setLighting(hdrSun)}
    />
    {#if sky}
      <Slider
        label="Time of day"
        title="Sun time, noon at the sun's highest, at 45° north: the sun's height and its place along its arc. Azimuth turns the arc around the figure"
        value={L.sunTime ?? 12}
        min={day[0]}
        max={day[1]}
        step={5 / 60}
        format={(v) => (L.sunTime === null ? '—' : clock(v))}
        parse={parseClock}
        oninput={(v) => app.setLighting(sunPatch(L, v))}
      />
      <div class="chips stops">
        {#each TIME_STOPS as s (s.id)}
          <button class:on={atStop(s)} aria-pressed={atStop(s)} title={s.title} onclick={() => app.setLighting(sunPatch(L, stopHour(s, L.sunSeason)))}>{s.label}</button>
        {/each}
      </div>
      <SelectField
        label="Season"
        title="How high the sun's arc goes: noon at 68° in summer, 45° in spring and autumn, 22° in winter"
        value={L.sunSeason}
        options={SEASONS}
        onchange={(v) => app.setLighting(L.sunTime === null ? { sunSeason: v as Season } : sunPatch(L, L.sunTime, v as Season))}
      />
      {#if L.sunTime === null}<p class="hint">The sun is {L.sunElevation < 0 ? 'lower' : 'higher'} than it gets in this season: pick a time to put it on its arc.</p>{/if}
      <Switch
        label="Moon"
        title="The moon, where the clock and its phase put it: drawn with its phase, and at night, once its light beats the twilight's, the light of the scene"
        checked={L.moonEnabled}
        onchange={(on) => app.setLighting({ moonEnabled: on })}
      />
      {#if L.moonEnabled}
        <Slider
          label="Phase"
          title="How far round from the sun the moon stands: new beside it, full opposite it (rising at sunset), quarters in between. A full moon gives about ten times a quarter's light"
          value={L.moonPhase}
          min={0}
          max={1}
          step={0.01}
          format={(v) => moonPhaseName(v)}
          oninput={(v) => app.setLighting({ moonPhase: v })}
        />
        <div class="chips stops">
          {#each MOON_PHASES as p (p.value)}
            <button class:on={atPhase(p.value)} aria-pressed={atPhase(p.value)} onclick={() => app.setLighting({ moonPhase: p.value })}>{p.label}</button>
          {/each}
        </div>
        {#if moonText}<p class="hint">Moon: {moonText}</p>{/if}
      {/if}
      <Switch
        label="Night sky"
        title="The stars where they stand at this hour (the Yale Bright Star Catalogue, to what the eye sees on a dark night), the Milky Way, and the air's own faint glow, which lights a night without a moon"
        checked={L.nightSky}
        onchange={(on) => app.setLighting({ nightSky: on })}
      />
    {/if}
    <Slider label="Azimuth" unit="°" title="Round the figure: 0 in front of it, 90 on its left (the picture's right from the front)" value={L.sunAzimuth} min={-180} max={180} step={1} digits={0} reset={D.sunAzimuth} oninput={(v) => app.setLighting({ sunAzimuth: v })} />
    <Slider label="Elevation" unit="°" title="Above the horizon; below it, only the sky's twilight is left, then the night" value={L.sunElevation} min={sky ? -70 : -10} max={90} step={1} digits={0} reset={D.sunElevation} oninput={(v) => app.setLighting({ sunElevation: v })} />
  {/if}
  {#if L.sunEnabled}
    <Slider
      label="Intensity"
      value={L.sunIntensity}
      max={10}
      step={0.05}
      reset={D.sunIntensity}
      title={sky ? SKY_SUN : undefined}
      edited={sky && L.sunIntensity !== D.sunIntensity}
      oninput={(v) => app.setLighting({ sunIntensity: v })}
    />
    <ColorPicker
      label="Colour"
      value={L.sunColor}
      reset={D.sunColor}
      swatches={LIGHT_SWATCHES}
      swatchesLabel="Colour temperature"
      disabled={sky}
      title={sky ? SKY_SETS : undefined}
      oninput={(c) => app.setLighting({ sunColor: c })}
    />
    <Slider
      label="Size"
      value={sizeTrack(L.sunShadowSoftness)}
      min={0}
      max={1}
      step={0.005}
      format={width}
      parse={typedWidth}
      reset={sizeTrack(D.sunShadowSoftness)}
      disabled={sky}
      title={sky ? SKY_SETS : "How wide the light is, seen from the figure, which sets how soft its shadows are: the real sun is 0.53°, a softbox at arm's length 20–30°"}
      oninput={(t) => app.setLighting({ sunShadowSoftness: trackSoftness(t) })}
    />
    {#if sky}<p class="hint">The sky sets the sun's colour and size: the atmosphere's, warmer and dimmer as it sets.</p>{/if}
    {#if hdrSun}<p class="hint">The HDR has a sun of its own, so this one is a second. Off, the light is the picture's alone; on, aim it at the HDR's (the dashed ring) where the picture's sun is clipped.</p>{/if}
  {:else if sky}
    <p class="hint">The sun's light is off, as in a shade; where it stands still sets the sky's.</p>
  {/if}
</Section>

<Section title="Background and ground" id="light.background">
  <div class="field">
    <span>Background</span>
    <div class="seg wide" role="group" aria-label="Background">
      {#each BACKGROUNDS as b (b.id)}
        <button class:on={L.background === b.id} aria-pressed={L.background === b.id} title={b.title} onclick={() => app.setLighting({ background: b.id })}>{b.label}</button>
      {/each}
    </div>
  </div>
  {#if L.background === 'blurred'}
    <Slider label="Blur" value={L.backgroundBlur} max={1} reset={D.backgroundBlur} oninput={(v) => app.setLighting({ backgroundBlur: v })} />
    {#if land === 'planet' && L.envSource === 'sky'}<p class="hint">A planet's sky is drawn as it is from where the camera stands, not blurred.</p>{/if}
  {:else if L.background === 'color'}
    <ColorPicker label="Colour" value={L.backgroundColor} reset={D.backgroundColor} oninput={(c) => app.setLighting({ backgroundColor: c })} />
  {/if}
  <div class="field">
    <span>Ground</span>
    <div class="seg wide" role="group" aria-label="Ground">
      {#each GROUNDS as g (g.id)}
        <button
          class:on={app.raster.ground === g.id}
          aria-pressed={app.raster.ground === g.id}
          disabled={!!land}
          title={land ? `The ${land}'s own ground stands in its place` : g.title}
          onclick={() => app.setRaster({ ground: g.id })}>{g.label}</button
        >
      {/each}
    </div>
  </div>
  {#if land}
    <!-- nothing of the ground's plane shows: its own settings wait for it to come back -->
  {:else if app.raster.ground === 'floor'}
    <Slider
      label="Wet"
      title="Water on the floor: damp patches at first, all of it damp by the middle, puddles from a third of the way that join until the floor is under a sheet of water. Wet ground is darker and glossier; the puddles reflect. For water the figures stand in, Ground's Water"
      value={app.raster.groundWater}
      reset={R.groundWater}
      oninput={(v) => app.setRaster({ groundWater: v })}
    />
    {#if app.raster.groundWater > 0.3}
      <Slider label="Ripples" title="A breeze on the water: 0 is still, a mirror" value={app.raster.groundRipples} reset={R.groundRipples} oninput={(v) => app.setRaster({ groundRipples: v })} />
    {/if}
  {:else if app.raster.ground === 'water'}
    <Slider
      label="Depth"
      title="How deep the water stands over the floor. Clear water takes the red first: the deeper, the bluer the floor and what stands in it"
      value={app.raster.groundDepth * 100}
      min={5}
      max={300}
      step={1}
      digits={0}
      unit=" cm"
      reset={R.groundDepth * 100}
      oninput={(v) => app.setRaster({ groundDepth: v / 100 })}
    />
    <Slider label="Waves" title="A gentle swell, a few centimetres from trough to crest at most: 0 is still water" value={app.raster.groundWaves} reset={R.groundWaves} oninput={(v) => app.setRaster({ groundWaves: v })} />
    <Slider label="Ripples" title="A breeze on the water: 0 is still, a mirror" value={app.raster.groundRipples} reset={R.groundRipples} oninput={(v) => app.setRaster({ groundRipples: v })} />
  {/if}
</Section>

<Section title="Light mix" id="light.mix">
  <p class="hint">Each group of lights as a whole: off, brighter or dimmer by stops, or tinted. One stop doubles the light.</p>
  {#each mixGroups as g (g)}
    {@const level = L.mix[g]}
    <Switch label={MIX_LABELS[g]} title={MIX_HINTS[g]} checked={level.on} onchange={(on) => setLevel(g, { on })} />
    {#if level.on}
      <Slider
        label="Strength"
        title="How many stops brighter or dimmer this group's light is than as it was lit: +1 is twice, -1 half"
        value={level.stops}
        min={-MIX_STOPS}
        max={MIX_STOPS}
        step={0.1}
        unit=" stops"
        format={stopsText}
        reset={NEUTRAL_LEVEL.stops}
        oninput={(v) => setLevel(g, { stops: v })}
      />
      <ColorPicker label="Tint" value={level.tint} reset={NEUTRAL_LEVEL.tint} swatches={LIGHT_SWATCHES} swatchesLabel="Colour temperature" oninput={(c) => setLevel(g, { tint: c })} />
    {/if}
  {/each}
  <Switch
    label="Re-mix finished stills"
    title="A still keeps each group's light apart, so a change here shows on a finished still at once, with nothing rendered again. A still takes about a twentieth longer and more memory on the graphics card (64 bytes a pixel: about 530 MB at 4K), and what a change alters is noisier than a fresh render until the still has many samples. Off, a change starts the still again."
    checked={L.mixKeep}
    onchange={(on) => app.setLighting({ mixKeep: on })}
  />
  {#if !mixNeutral(L.mix)}
    <button class="link" onclick={() => app.setLighting({ mix: neutralMix() })}>Reset the mix</button>
  {/if}
</Section>

<Section title="Haze" id="light.haze">
  {#if land === 'planet'}<p class="hint">A planet has no haze of this kind yet: it shows again over land, or with no backdrop.</p>{/if}
  <Switch
    label="Haze in the air"
    title="A thin haze lit by every light in the scene, whatever the environment: beams from spotlights, halos round lamps and signs, a far wall veiled. It is between the eye and what it sees: what a mirror or a window shows isn't hazed again, and light on its way to a surface isn't dimmed by it. A preset leaves it as it is"
    checked={L.hazeEnabled}
    onchange={(on) => app.setLighting({ hazeEnabled: on })}
  />
  {#if L.hazeEnabled}
    <!-- on a logarithmic track: a smoky room's 10 m and a city's evening 1 km on one slider -->
    <Slider
      label="Visibility"
      title="How far you see through it: at this distance a dark object keeps 2% of its contrast. Around 20 m is a smoky club, 100 m beams in a room with its far wall veiled, a few hundred metres a city's evening haze"
      value={Math.log10(L.hazeVisibility)}
      min={Math.log10(HAZE_NEAREST)}
      max={Math.log10(HAZE_FARTHEST)}
      step={0.005}
      unit=" m"
      format={(v) => visibilityText(10 ** v)}
      parse={(t) => Math.log10(Number(t))}
      reset={Math.log10(D.hazeVisibility)}
      oninput={(v) => app.setLighting({ hazeVisibility: Number(visibilityText(10 ** v)) })}
    />
    <Slider
      label="Glow"
      title="How much the haze sends light on rather than aside: the halo round a light you look toward, and how faint a beam is seen from its side. 0 scatters every way alike"
      value={L.hazeGlow}
      max={0.9}
      reset={D.hazeGlow}
      oninput={(v) => app.setLighting({ hazeGlow: v })}
    />
    <!-- on a logarithmic track from a stage's low fog to a valley's mist; its far end is even -->
    <Slider
      label="Height"
      title="How high it reaches: thickest at the floor, thinning to a third over this height above it, so beams and halos are strongest low down. Visibility is then the floor's. At the far end of the track the haze is even through the height"
      value={heightTrack(L.hazeHeight)}
      min={Math.log10(HAZE_LOWEST)}
      max={HAZE_EVEN_TRACK}
      step={0.005}
      format={(v) => heightText(trackHeight(v))}
      parse={(t) => (t.trim().toLowerCase().startsWith('even') ? HAZE_EVEN_TRACK : heightTrack(Number(t.replace(/m$/i, '').trim())))}
      reset={heightTrack(D.hazeHeight)}
      oninput={(v) => app.setLighting({ hazeHeight: trackHeight(v) })}
    />
    <Slider
      label="Patches"
      title="How uneven it is: soft clumps of thicker and thinner haze, from none to twice the density, so a beam shows the air it crosses. They stay where they are"
      value={L.hazePatches}
      reset={D.hazePatches}
      oninput={(v) => app.setLighting({ hazePatches: v })}
    />
  {/if}
</Section>

<Section title="Rain" id="light.rain">
  {#if land === 'planet'}<p class="hint">It doesn't rain on a planet yet: it does again over land, or with no backdrop.</p>{/if}
  <Switch
    label="Rain in the air"
    title="Drops falling round the camera, as many and as big as the rate gives and as fast as their size, each drawn as the streak its fall makes while the shutter is open (Camera › Exposure: a fast shutter freezes them into beads, a slow one draws long streaks). They show the world round them and glow with the sun behind them, and none falls under a roof or a tree. What they reach gets wet: darker and glossier, flat ground and roofs puddled, the harder it rains; under a roof stays dry. A preset leaves it as it is"
    checked={L.rainEnabled}
    onchange={(on) => app.setLighting({ rainEnabled: on })}
  />
  {#if L.rainEnabled}
    <!-- on a logarithmic track: a drizzle's millimetre and a downpour's fifty on one slider -->
    <Slider
      label="Rate"
      title="How hard it rains, millimetres an hour: about 1 a drizzle, 2.5 light rain, 7.5 heavy, 50 a downpour. Harder rain has more drops and bigger ones, and leaves more puddles: none in a drizzle, all the flat ground can hold from 10"
      value={Math.log10(L.rainRate)}
      min={Math.log10(RAIN_LIGHTEST)}
      max={Math.log10(RAIN_HARDEST)}
      step={0.005}
      unit=" mm/h"
      format={(v) => rainText(10 ** v)}
      parse={(t) => Math.log10(Number(t))}
      reset={Math.log10(D.rainRate)}
      oninput={(v) => app.setLighting({ rainRate: Number(rainText(10 ** v)) })}
    />
    <div class="chips stops">
      {#each RAIN_STOPS as s (s.rate)}
        <button class:on={Math.abs(L.rainRate - s.rate) < 1e-6} aria-pressed={Math.abs(L.rainRate - s.rate) < 1e-6} onclick={() => app.setLighting({ rainRate: s.rate })}>{s.label}</button>
      {/each}
    </div>
    <Slider
      label="Wind"
      title="The wind at the ground, metres a second, which slants the drops: it blows from where the clouds' wind does (Clouds › Wind from)"
      value={L.rainWind}
      max={20}
      step={0.5}
      unit=" m/s"
      reset={D.rainWind}
      oninput={(v) => app.setLighting({ rainWind: v })}
    />
    <Switch
      label="Falling"
      title="The drops fall in the view; off, they hold where they are, as in a photograph"
      checked={L.rainFalling}
      onchange={(on) => app.setLighting({ rainFalling: on })}
    />
  {/if}
</Section>

<style>
  .group {
    display: grid;
    grid-template-columns: 58px minmax(0, 1fr);
    align-items: start;
    gap: 8px;
    margin-bottom: 6px;
  }

  .group-name {
    padding-top: 4px;
    font-size: 11px;
    color: var(--faint);
  }

  .naming {
    margin-bottom: 8px;
  }

  .naming input {
    min-width: 0;
  }

  /* a saved preset: its chip and, joined to it, the button that deletes it */
  .mine {
    display: inline-flex;
    align-items: stretch;
  }

  .mine .chip {
    border-top-right-radius: 0;
    border-bottom-right-radius: 0;
    padding-right: 6px;
  }

  .drop {
    min-height: 22px;
    padding: 0 6px 0 4px;
    border-left: none;
    border-top-left-radius: 0;
    border-bottom-left-radius: 0;
    border-top-right-radius: 11px;
    border-bottom-right-radius: 11px;
    color: var(--faint);
  }

  .mine.on .drop {
    background: var(--raised);
    border-color: transparent;
  }

  .drop:hover:not(:disabled) {
    color: var(--text);
  }

  .drop.confirm {
    color: var(--error);
  }

  .source {
    margin-bottom: 8px;
  }

  .wide {
    grid-column: 2 / 4;
    width: 100%;
  }

  .seg.wide > button {
    padding: 2px 4px;
  }

  .stops {
    margin: 2px 0 6px;
  }

  .shuffle {
    justify-self: start;
  }

</style>
