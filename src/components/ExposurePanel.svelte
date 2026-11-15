<script lang="ts">
  // How the camera takes the light (Camera tab): its exposure, simple or a physical camera's (camera.ts),
  // with a meter as a camera's viewfinder has one, and the picture's colour and tone curve. Exposure
  // follows the physical sky's light by the measured tables (sunPath.ts skyMeter), and its clouds by
  // what the renderer measures of them at each bake (lighting.ts followsClouds).
  import { app } from '../lib/state/app.svelte'
  import { native } from '../lib/state/native.svelte'
  import Slider from './Slider.svelte'
  import Section from './ui/Section.svelte'
  import SelectField from './ui/SelectField.svelte'
  import Switch from './ui/Switch.svelte'
  import LookSection from './LookSection.svelte'
  import GradeGroups from './GradeGroups.svelte'
  import { defaultRaster as R, type ExposureMode } from '../lib/options'
  import { TINT_MAX, WHITE_BALANCE_MAX, WHITE_BALANCE_MIN, autoWhiteBalance, cameraReading, cloudLightOf, followsClouds, type WhiteBalanceReading } from '../lib/native/lighting'
  import { CD_PER_UNIT, ISOS, SHUTTERS, ev100, nearestStop, parseShutter, shutterFor, shutterLabel } from '../lib/camera'
  import { skyMeter } from '../lib/sunPath'
  import { isIdentityGrade } from '../lib/imageLooks'

  const MODES: { id: ExposureMode; label: string; title: string }[] = [
    { id: 'simple', label: 'Simple', title: 'One exposure slider, in stops' },
    { id: 'auto', label: 'Auto', title: "A physical camera that picks its shutter for the light, as aperture priority does: you set the aperture (Lens) and the ISO" },
    { id: 'manual', label: 'Manual', title: "A physical camera as you set it: aperture (Lens), shutter and ISO; the meter says how far over or under the light that is" },
  ]
  const TONE_MAPS = [
    { value: 'aces', label: 'ACES Filmic' },
    { value: 'agx', label: 'AgX' },
    { value: 'neutral', label: 'Khronos Neutral' },
    { value: 'filmic', label: 'Cineon' },
    { value: 'shaped', label: 'Shaped' },
  ]

  const L = $derived(app.lighting)
  const mode = $derived(app.raster.exposureMode)
  const aperture = $derived(app.lens.fStop)
  // what the clouds leave of the light, as the renderer's last bake of the sky measured them: in stops,
  // what the exposure opens up for them where it follows them
  const cloudLight = $derived(L.envSource === 'sky' ? cloudLightOf(native.topics.get('lighting')) : 1)
  const cloudStops = $derived(-Math.log2(cloudLight))
  const following = $derived(followsClouds(L, app.raster))
  const reading = $derived(cameraReading(L, app.raster, aperture, cloudLight))
  // what the sky's exposure adds for the light, and whether it holds back for a bright sky behind
  const meter = $derived(skyMeter(mode === 'simple' ? L : { ...L, exposureFollowsSun: true }))
  const meterStops = $derived(Math.log2(meter.k))
  const held = $derived(meter.k < meter.figure * 0.97)
  const signed = (v: number) => `${v >= 0 ? '+' : '−'}${Math.abs(v).toFixed(1)}`
  // the simple camera's line under the switch: what it adds for the sun, and for the clouds
  const skyHint = $derived.by(() => {
    const parts: string[] = []
    if (meterStops > 0.05)
      parts.push(`${signed(meterStops)} stops for the ${L.sunEnabled ? "sun's height" : 'shade'}${held ? `, ${Math.log2(meter.figure / meter.k).toFixed(1)} held back for the bright sky behind` : ''}`)
    if (following && Math.abs(cloudStops) >= 0.05) parts.push(`${signed(cloudStops)}${parts.length ? '' : ' stops'} for the clouds`)
    return parts.length ? `${parts.join('; ')}.` : ''
  })
  // the meter's own reading, before any compensation, and how far the exposure taken is from it, in
  // stops: in auto the compensation, and past the shutter's range what it can't make up
  const metered = $derived(reading.metered / app.raster.exposure)
  const off = $derived(Math.log2(reading.exposure / metered))
  // the light as the EV at ISO 100 a camera would show for it
  const lightEv = $derived(Math.log2(CD_PER_UNIT / (1.2 * metered)))
  const shutter = $derived(reading.shutter ?? app.raster.shutter)
  // how far auto's shutter is from the exposure it wanted: nothing until the dial runs out
  const clipped = $derived(mode === 'auto' ? Math.log2(reading.exposure / reading.metered) : 0)

  const shutterStop = (i: number) => SHUTTERS[Math.max(0, Math.min(SHUTTERS.length - 1, Math.round(i)))]
  const isoStop = (i: number) => ISOS[Math.max(0, Math.min(ISOS.length - 1, Math.round(i)))]
  const seconds = (t: number) => `${shutterLabel(t)}${t < 0.3 ? ' s' : ''}`

  function setMode(v: ExposureMode) {
    // into manual on the shutter auto would take, so the picture does not jump
    const t = v === 'manual' ? shutterStop(nearestStop(SHUTTERS, reading.shutter ?? shutterFor(reading.metered, aperture, app.raster.iso))) : app.raster.shutter
    app.setRaster({ exposureMode: v, shutter: t })
  }

  // manual: the shutter stop nearest the meter's reading
  const matchMeter = () => app.setRaster({ shutter: shutterStop(nearestStop(SHUTTERS, shutterFor(metered, aperture, app.raster.iso))) })

  // the meter's scale, ±3 stops in thirds
  const SPAN = 3
  const TICKS = Array.from({ length: SPAN * 6 + 1 }, (_, i) => i / 3 - SPAN)
  const at = (v: number) => `${((Math.max(-SPAN, Math.min(SPAN, v)) + SPAN) / (2 * SPAN)) * 100}%`

  // White balance › Auto: the renderer reads the light off the next frame, and the sliders take what makes it grey
  let readingLight = $state(false)
  async function autoWhite() {
    if (readingLight) return
    readingLight = true
    try {
      const found = autoWhiteBalance(await native.cmd<WhiteBalanceReading>('render.whiteBalance'))
      if (!found) app.notify('No light to read in this frame: nothing in it is lit.', 'warn', 6000)
      else {
        app.setRaster(found.patch)
        if (found.clamped) app.notify(`The light is past the white balance's range; set to its nearest edge (${Math.round(found.patch.whiteBalance)} K).`, 'warn', 6000)
      }
    } catch (e) {
      app.notify(`Could not read the frame's light: ${(e as Error).message ?? e}`, 'error', 8000)
    } finally {
      readingLight = false
    }
  }

  const neutral = $derived(
    app.raster.whiteBalance === R.whiteBalance && app.raster.tint === R.tint && app.raster.contrast === R.contrast && app.raster.saturation === R.saturation && app.raster.vignette === R.vignette && isIdentityGrade(app.raster.grade),
  )
</script>

<Section title="Exposure" id="view.exposure">
  {#snippet actions()}
    {#if mode === 'manual' && Math.abs(off) >= 0.17}
      <button class="ghost" onclick={matchMeter} title="Set the shutter to the stop nearest what the meter reads">Match the meter</button>
    {/if}
  {/snippet}
  <div class="seg modes" role="group" aria-label="Camera">
    {#each MODES as m (m.id)}
      <button class:on={mode === m.id} aria-pressed={mode === m.id} title={m.title} onclick={() => setMode(m.id)}>{m.label}</button>
    {/each}
  </div>
  {#if mode !== 'manual'}
    <Switch
      label="Adapt to the view"
      title="The exposure opens up when you look into the dark and closes down when you look into the light, over a second or so, as your eyes do stepping into a barn on a sunny day. A dark room still reads dark: it makes up most of the difference, not all. Metered from the middle of the frame"
      checked={app.raster.adaptExposure}
      onchange={(on) => app.setRaster({ adaptExposure: on })}
    />
  {/if}
  {#if mode === 'simple'}
    <!-- in stops, as a camera's: the multiplier the settings keep is 2 to the power of it -->
    <Slider
      label="Exposure"
      value={Math.log2(app.raster.exposure)}
      min={-5}
      max={5}
      step={0.1}
      digits={1}
      unit=" EV"
      reset={0}
      title={meterStops > 0 ? "In stops, set on top of what the sky's exposure adds for the light there is" : 'In stops: +1 lets in twice the light, −1 half'}
      oninput={(v) => app.setRaster({ exposure: 2 ** v })}
    />
    {#if L.envSource === 'sky'}
      <Switch
        label="Follow the sky's light"
        title="Under the physical sky, exposure opens up as the light goes, as a camera's would: the sun going down, off as in a shade, or behind clouds (measured as the sky settles). Dusk keeps a little of its dark, and with the sun behind the figure it holds back so the glow behind keeps its colour (a camera in front of the figure is taken)"
        checked={L.exposureFollowsSun}
        onchange={(on) => app.setLighting({ exposureFollowsSun: on })}
      />
      {#if skyHint}
        <p class="hint">{skyHint}</p>
      {/if}
    {/if}
  {:else}
    <Slider
      label="Shutter"
      title={mode === 'auto' ? 'Picked by the camera for the light the meter reads' : 'How long the shutter is open: each stop longer lets in twice the light'}
      value={nearestStop(SHUTTERS, shutter)}
      min={0}
      max={SHUTTERS.length - 1}
      step={1}
      disabled={mode === 'auto'}
      format={(i) => seconds(mode === 'auto' && reading.shutter !== null && Math.round(i) === nearestStop(SHUTTERS, reading.shutter) ? reading.shutter : shutterStop(i))}
      parse={(text) => nearestStop(SHUTTERS, parseShutter(text))}
      oninput={(i) => app.setRaster({ shutter: shutterStop(i) })}
    />
    <Slider
      label="ISO"
      title="The sensor's sensitivity: each stop higher takes twice the light from what comes in"
      value={nearestStop(ISOS, app.raster.iso)}
      min={0}
      max={ISOS.length - 1}
      step={1}
      format={(i) => `${isoStop(i)}`}
      parse={(text) => nearestStop(ISOS, Number(text))}
      oninput={(i) => app.setRaster({ iso: isoStop(i) })}
    />
    {#if mode === 'auto'}
      <Slider
        label="Compensation"
        title="In stops, on top of what the meter asks for: +1 twice the light"
        value={Math.log2(app.raster.exposure)}
        min={-5}
        max={5}
        step={0.1}
        digits={1}
        unit=" EV"
        reset={0}
        oninput={(v) => app.setRaster({ exposure: 2 ** v })}
      />
    {/if}
    <!-- the viewfinder's line: the settings, and the meter's needle against its reading -->
    <div class="finder" title="The camera's settings and the exposure value they make; the meter reads the light (EV at ISO 100{held ? ', held back for the bright sky behind' : ''})">
      <span>f/{aperture}</span><span>{seconds(shutter)}</span><span>ISO {app.raster.iso}</span>
      <span class="ev">EV {ev100(aperture, shutter, app.raster.iso).toFixed(1)}</span>
    </div>
    <div class="meter" role="meter" aria-label="Exposure against the meter, in stops" aria-valuenow={+off.toFixed(1)} aria-valuemin={-SPAN} aria-valuemax={SPAN}>
      {#each TICKS as t (t)}<span class="tick" class:major={Number.isInteger(t)} style:left={at(t)}></span>{/each}
      {#each [-3, -2, -1, 0, 1, 2, 3] as n (n)}<span class="num" style:left={at(n)}>{n > 0 ? `+${n}` : n === 0 ? '0' : `−${-n}`}</span>{/each}
      <span class="needle" class:out={Math.abs(off) > SPAN} class:over={off > 0.17} class:under={off < -0.17} style:left={at(off)}></span>
    </div>
    <p class="hint">
      The meter reads EV {lightEv.toFixed(1)}{held ? ', held back for the bright sky behind' : ''}{Math.abs(cloudStops) >= 0.05
        ? `, the clouds ${cloudStops > 0 ? 'taking' : 'adding'} ${Math.abs(cloudStops).toFixed(1)} stops of light`
        : ''}.
      {#if mode === 'manual'}
        {Math.abs(off) < 0.17 ? 'On its mark.' : `${off > 0 ? '+' : '−'}${Math.abs(off).toFixed(1)} stops ${off > 0 ? 'over' : 'under'} it.`}
      {:else if clipped > 0.1}
        <span class="warn">At 1/8000 s, the fastest, still {clipped.toFixed(1)} stops over: stop down or lower the ISO.</span>
      {:else if clipped < -0.1}
        <span class="warn">At 30", the slowest, still {(-clipped).toFixed(1)} stops under: open up or raise the ISO.</span>
      {/if}
      {#if !app.lens.dof}The aperture is the lens's (above); with depth of field off it sets the light but not the blur.{/if}
    </p>
  {/if}
</Section>

<LookSection />

<Section title="Image" id="view.image">
  {#snippet actions()}
    <button
      class="ghost"
      disabled={readingLight}
      onclick={autoWhite}
      title="Auto white balance: sets White balance and Tint so the light this frame is lit by comes out white, as a camera's auto white balance does. Grey-looking surfaces count; lamps, neon and strongly coloured surfaces barely do. A look's warmth stays on top"
      >{readingLight ? 'Reading…' : 'Auto white'}</button
    >
    {#if !neutral}
      <button class="ghost" onclick={() => app.setRaster({ whiteBalance: R.whiteBalance, tint: R.tint, contrast: R.contrast, saturation: R.saturation, vignette: R.vignette, grade: R.grade })} title="White balance, tint, contrast, saturation, vignette, warmth, vibrance and the groups below back to neutral; the tone curve, local exposure and bloom stay">Neutral</button>
    {/if}
  {/snippet}
  <SelectField label="Tone curve" title="How the light's range is fitted to the screen's: ACES and AgX roll highlights off like film, Neutral keeps colours truest, Shaped is a film curve whose toe and shoulder you set" value={app.raster.toneMap} options={TONE_MAPS} onchange={(v) => app.setRaster({ toneMap: v as typeof app.raster.toneMap })} />
  {#if app.raster.toneMap === 'shaped'}
    <Slider
      label="Toe"
      title="How deep the shadows go: 0 keeps them open, 1 crushes them toward black. Only what is under mid grey moves; mid grey stays where Neutral puts it"
      value={app.raster.toe}
      min={0}
      max={1}
      step={0.05}
      reset={R.toe}
      oninput={(v) => app.setRaster({ toe: v })}
    />
    <Slider
      label="Shoulder"
      title="How the highlights roll off into white: 0 keeps them bright and rolls off late, about as Neutral does; 1 starts early and goes gently, holding more of a bright sky or a lamp. Only what is over mid grey moves"
      value={app.raster.shoulder}
      min={0}
      max={1}
      step={0.05}
      reset={R.shoulder}
      oninput={(v) => app.setRaster({ shoulder: v })}
    />
  {/if}
  {#if app.raster.toneMap === 'neutral' || app.raster.toneMap === 'shaped'}
    <Slider
      label="Highlights to white"
      title="How fast a bright colour goes white as the curve compresses it: 0 keeps a lamp's, a neon tube's or a lit red curtain's colour right to the top; 0.5 is Khronos Neutral's own; 1 burns bright lights out white with a coloured edge, as a camera's sensor does. Only what the curve compresses moves"
      value={app.raster.highlightsToWhite}
      min={0}
      max={1}
      step={0.05}
      reset={R.highlightsToWhite}
      oninput={(v) => app.setRaster({ highlightsToWhite: v })}
    />
  {/if}
  <Slider
    label="White balance"
    title="The colour of light the camera takes for white: below the light's own the picture goes cooler, above it warmer. 6500 K leaves it as it is; about 4000 K takes some of a sunset's orange out, and about 2000 K a sodium street lamp's. Auto white (above) picks it, with the tint, from the frame"
    value={app.raster.whiteBalance}
    min={WHITE_BALANCE_MIN}
    max={WHITE_BALANCE_MAX}
    step={50}
    digits={0}
    unit=" K"
    reset={R.whiteBalance}
    oninput={(v) => app.setRaster({ whiteBalance: v })}
  />
  <Slider
    label="Tint"
    title="Green (−) to magenta (+), across the white balance"
    value={app.raster.tint}
    min={-TINT_MAX}
    max={TINT_MAX}
    step={0.0006}
    format={(v) => `${v > 0 ? '+' : ''}${Math.round((v / TINT_MAX) * 100)}`}
    parse={(text) => (Number(text) / 100) * TINT_MAX}
    reset={R.tint}
    oninput={(v) => app.setRaster({ tint: v })}
  />
  <Slider
    label="Warmth"
    title="A creative warm (+) or cool (−) shift of the whole picture, on top of the white balance: a look's, which Auto white leaves as it is. In mireds, as a photographer's colour filter: +20 a light warming filter, +50 a strong one"
    value={app.raster.grade.warmth}
    min={-100}
    max={100}
    step={1}
    digits={0}
    reset={0}
    oninput={(v) => app.setRaster({ grade: { ...app.raster.grade, warmth: v } })}
  />
  <Slider label="Contrast" title="Around mid-grey, after the tone curve" value={app.raster.contrast} min={0.5} max={1.5} step={0.01} reset={R.contrast} oninput={(v) => app.setRaster({ contrast: v })} />
  <Slider
    label="Lift shadows"
    title="Local exposure: dark regions of the frame brought up toward mid grey, each as a whole, as a photographer dodges a print, so a figure in a dark room reads without the lamp beside her blowing out. A region ends where the light jumps, so no halo forms round an edge; its texture keeps its contrast. Mid-tones stay. Lifted shadows show their noise more. 0 is off"
    value={app.raster.localShadows}
    min={0}
    max={1}
    step={0.05}
    reset={R.localShadows}
    oninput={(v) => app.setRaster({ localShadows: v })}
  />
  <Slider
    label="Hold highlights"
    title="Local exposure: bright regions of the frame brought down toward mid grey, each as a whole, as a photographer burns in a print: a lit wall, a window, a lamp's shade. Mid-tones stay. 0 is off"
    value={app.raster.localHighlights}
    min={0}
    max={1}
    step={0.05}
    reset={R.localHighlights}
    oninput={(v) => app.setRaster({ localHighlights: v })}
  />
  <Slider label="Saturation" title="0 is black and white" value={app.raster.saturation} min={0} max={2} step={0.01} reset={R.saturation} oninput={(v) => app.setRaster({ saturation: v })} />
  <Slider label="Vibrance" title="Saturates muted colours more than ones already strong, so skin doesn't go orange: + more colour, − less" value={app.raster.grade.vibrance} min={-1} max={1} step={0.01} reset={0} oninput={(v) => app.setRaster({ grade: { ...app.raster.grade, vibrance: v } })} />
  <Slider label="Vignette" title="How much the corners darken, as an old lens's do" value={app.raster.vignette} min={0} max={0.5} step={0.01} reset={R.vignette} oninput={(v) => app.setRaster({ vignette: v })} />
  <Slider
    label="Bloom"
    title="A glow round bright light, as a lens's glass scatters it: the share of the frame's light it moves into the glow, so a lamp seen head-on glows strongly and the rest of the frame barely changes. 0 is off; an .exr export is saved without it"
    value={app.raster.bloom}
    min={0}
    max={0.25}
    step={0.005}
    digits={3}
    reset={R.bloom}
    oninput={(v) => app.setRaster({ bloom: v })}
  />
  {#if app.raster.bloom > 0}
    <Slider
      label="Star"
      title="Of the glow, the share drawn as spikes across the aperture's blades (Camera › Aperture blades): as many spikes as blades when even, twice as many when odd. None with a round aperture"
      value={app.raster.star}
      min={0}
      max={1}
      step={0.05}
      reset={R.star}
      oninput={(v) => app.setRaster({ star: v })}
    />
  {/if}
  <GradeGroups />
</Section>

<style>
  .modes {
    margin-bottom: 8px;
  }

  .finder {
    display: flex;
    gap: 12px;
    margin: 8px 0 4px;
    padding: 5px 8px;
    font-family: var(--mono);
    font-size: 11.5px;
    color: var(--text);
    background: var(--bg);
    border-radius: var(--radius-sm);
  }

  .finder .ev {
    margin-left: auto;
    color: var(--muted);
  }

  /* the scale, its numbers under it and the needle over it; inset so the end numbers fit */
  .meter {
    position: relative;
    height: 26px;
    margin: 6px 10px 0;
  }

  .tick {
    position: absolute;
    top: 6px;
    width: 1px;
    height: 4px;
    background: var(--faint);
    transform: translateX(-50%);
  }

  .tick.major {
    top: 4px;
    height: 7px;
    background: var(--muted);
  }

  .num {
    position: absolute;
    top: 13px;
    font-size: 10px;
    color: var(--faint);
    font-variant-numeric: tabular-nums;
    transform: translateX(-50%);
  }

  .needle {
    position: absolute;
    top: -3px;
    width: 0;
    height: 0;
    border-left: 5px solid transparent;
    border-right: 5px solid transparent;
    border-top: 7px solid var(--ok);
    transform: translateX(-50%);
    transition: left 0.12s var(--ease);
  }

  .needle.over,
  .needle.under {
    border-top-color: var(--text);
  }

  .needle.out {
    border-top-color: var(--warn);
  }
</style>
