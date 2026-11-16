<script lang="ts">
  // The Render tab: how well the renderer draws, and what that costs. RTX's quality, the detail a
  // model loads at, and the GPU memory the scene holds. Where the library and the caches are is in
  // Preferences.
  import { app } from '../lib/state/app.svelte'
  import { native } from '../lib/state/native.svelte'
  import Slider from './Slider.svelte'
  import { defaultSettings, type Settings } from '../lib/ipc'
  import Section from './ui/Section.svelte'
  import SelectField from './ui/SelectField.svelte'
  import Switch from './ui/Switch.svelte'
  import { gpuMemoryBar } from '../lib/native/quality'
  import { advancedChanged, advancedDefaults, NOISE_THRESHOLD_RANGE } from '../lib/native/rtx'
  import Icon from './ui/Icon.svelte'

  const S = $derived(app.settings)
  const memory = $derived(gpuMemoryBar(native.topics))

  /** A setting the renderer loads with: it takes it for the next load. */
  function loadSetting(patch: Partial<Settings>) {
    app.updateSettings(patch)
    native.applySettings().catch((e) => app.notify(`Render settings: ${(e as Error).message ?? e}`, 'error'))
  }

  function rtxSet(patch: Partial<Settings>) {
    app.updateSettings(patch)
    native.rtx.applySettings()
    // the skin model and solid glass change materials: the renderer lowers them again
    if ((patch.rtxSkinMode !== undefined || patch.rtxSolidGlass !== undefined) && native.base) native.setSkin().catch(() => {})
  }

  // choices rather than sliders: a long linear slider is too easy to drop to its minimum
  // 32: Ray reconstruction over the final image may need fewer samples than the denoisers before it (the user judging it, 11-07)
  const REFINE_FRAMES = [32, 64, 128, 256, 500, 1000, 2000, 4000].map((n) => ({ value: n, label: String(n) }))
  // DLSS's modes, by the share of the view's width and height traced (Dlss::Quality)
  const DLSS_QUALITY = [
    { value: 1, label: 'DLAA (100%)' },
    { value: 2, label: 'Quality (67%)' },
    { value: 3, label: 'Balanced (58%)' },
    { value: 4, label: 'Performance (50%)' },
    { value: 5, label: 'Ultra Performance (33%)' },
  ]
  const DLSS_PRESET = [
    { value: 3, label: 'F (RR2, newest)' },
    { value: 2, label: 'E (transformer)' },
    { value: 1, label: 'D (transformer)' },
    { value: 0, label: 'Default' },
  ]
  const MOVING_BOUNCES = [
    { value: 0, label: 'Same as Max bounces' },
    { value: 8, label: '8' },
    { value: 6, label: '6' },
    { value: 4, label: '4' },
    { value: 3, label: '3 (fastest)' },
  ]
  const GLASS = [
    { value: 16, label: '8 panes' },
    { value: 8, label: '4 panes' },
    { value: 4, label: '2 panes' },
    { value: 2, label: '1 pane' },
    { value: 0, label: 'None (fastest)' },
  ]
  const FAST_OR_FULL = [
    { value: 'fast', label: 'Fast' },
    { value: 'full', label: 'Full' },
  ]
  const STILL_QUALITY = [
    { value: 'balanced', label: 'Balanced' },
    { value: 'fast', label: 'Fast' },
    { value: 'exact', label: 'Exact' },
    { value: 'custom', label: 'Custom' },
  ]
  const TIME_LIMIT = [
    { value: 0, label: 'None' },
    { value: 10, label: '10 s' },
    { value: 30, label: '30 s' },
    { value: 60, label: '1 min' },
    { value: 120, label: '2 min' },
    { value: 300, label: '5 min' },
    { value: 600, label: '10 min' },
    { value: 1800, label: '30 min' },
  ]
  const MIN_SAMPLES = [16, 32, 64, 128, 256, 512, 1024].map((n) => ({ value: n, label: String(n) }))
  // the still's clamp on bounced light, as a multiple of the level the exposure sets
  const STILL_CLAMP = [
    { value: 0.25, label: 'Tight (a quarter)' },
    { value: 1, label: 'Normal' },
    { value: 4, label: 'Loose (4 times)' },
    { value: 16, label: 'Looser (16 times)' },
    { value: 0, label: 'Off' },
  ]
  const GLOSSY_FILTER = [
    { value: 'moving', label: 'Moving view' },
    { value: 'always', label: 'Always' },
    { value: 'never', label: 'Never' },
  ]
  const LIGHT_CANDIDATES = [
    { value: 1, label: '1 (off)' },
    { value: 2, label: '2' },
    { value: 4, label: '4' },
    { value: 8, label: '8' },
  ]
  const PATTERN = [
    { value: 'sobol', label: 'Sobol' },
    { value: 'random', label: 'Random' },
  ]
  const advancedEdited = $derived(advancedChanged(S, defaultSettings))
  const SKIN = [
    { value: 'measured', label: 'Measured' },
    { value: 'volume', label: 'Volume (Iray)' },
    { value: 'thin', label: 'Surface' },
  ]
  const SUBDIVISION = [
    { value: 0, label: 'Off (base mesh)' },
    { value: 1, label: 'Level 1' },
    { value: 2, label: 'Level 2 (as DAZ renders)' },
  ]
  const TEXTURE_SIZES = [
    { value: 1024, label: '1024' },
    { value: 2048, label: '2048' },
    { value: 4096, label: '4096' },
    { value: 8192, label: '8192 (full)' },
  ]
  const MAX_PIXELS = [
    { value: 1, label: '1 MP' },
    { value: 2.3, label: '2.3 MP (1080p)' },
    { value: 3.7, label: '3.7 MP (1440p)' },
    { value: 8.3, label: '8.3 MP (4K)' },
    { value: 0, label: 'Full (device pixels)' },
  ]
</script>

<Section title="RTX" id="render.rtx" tip="Applies live. While you orbit or edit, DLSS builds each frame from one sample per pixel; once the view is still, refining converges it.">
  <Slider
    label="Max bounces"
    title="Bounces the still takes, and the moving view when Moving bounces is Same. A white room keeps about 6 tenths of its light at 8 bounces and almost all at 32. Most paths end long before the limit, so more bounces cost time only where light keeps bouncing, as in a bright room. Hair and clear glass have their own"
    value={S.rtxMaxBounces}
    min={1}
    max={64}
    step={1}
    digits={0}
    oninput={(v) => rtxSet({ rtxMaxBounces: v })}
  />
  <SelectField
    label="Moving bounces"
    title="Bounces while the view moves. Fewer is faster and loses a little of the light that bounces around a room or under the hair; the still always takes Max bounces. Clear glass has its own allowance (Clear glass), so a wall of panes stays see-through"
    value={S.rtxMovingBounces}
    options={MOVING_BOUNCES}
    onchange={(v) => rtxSet({ rtxMovingBounces: +v })}
  />
  <SelectField
    label="Clear glass"
    title="Panes of clear glass a path sees through before their surfaces count as bounces, in the moving view and the still; a pane has two surfaces. With too few, a pane behind another goes dark while the view moves. It costs only where glass is on screen, for drawing what is behind it: a glass-walled office at 3 moving bounces took 13 ms a frame with None, 18 with 1 pane, 21.5 with 2 and 22.6 with 4"
    value={S.rtxGlassBounces}
    options={GLASS}
    onchange={(v) => rtxSet({ rtxGlassBounces: +v })}
  />
  <SelectField
    label="Moving hair"
    title="Hair while the view moves. Fast ends each path at its fourth hair fibre and stands in for the rest of the lock's light: about 1 ms a frame faster where long hair fills the view, its shadowed lengths a little darker. Full traces on through the lock. The still always traces the full hair"
    value={S.rtxMovingHair}
    options={FAST_OR_FULL}
    onchange={(v) => rtxSet({ rtxMovingHair: v as 'fast' | 'full' })}
  />
  <SelectField
    label="Moving foliage"
    title="Leaves, grass and other cut-out surfaces (lace, hair cards) while the view moves. Fast lets a path off one end at the leaf the camera sees, the paths that go on carrying the light of those that stopped: a wood or a meadow draws about a third faster, the shade under and among the plants a little darker while moving. Full goes one bounce further before any path may end. The still always traces in full"
    value={S.rtxMovingFoliage}
    options={FAST_OR_FULL}
    onchange={(v) => rtxSet({ rtxMovingFoliage: v as 'fast' | 'full' })}
  />
  <Switch
    label="Steady far leaves"
    title="Leaves and grass smaller than a pixel, in DLSS's frames: each ray reads the leaf's cut-out a cell of its texels about a pixel wide at a time, so the frame-to-frame jitter doesn't flick them in and out (the shimmer of far foliage). As much of each plant stays solid, its finest detail at a distance coarser. Off, each ray reads the texel it lands on. The still is untouched"
    checked={S.rtxSteadyLeaves !== false}
    onchange={(on) => rtxSet({ rtxSteadyLeaves: on })}
  />
  <Switch
    label="Bounce cache"
    title="While the view moves, a path stops at the first surface it reaches after a rough bounce and takes that surface's light from a cache kept in the scene: a quarter to a third off a moving frame inside a room (an apartment close-up 19 to 14.5 ms, a night club 23 to 16), nothing under an open sky. What you see directly, in mirrors and through glass is still traced, and the still never uses it. An approximation: bounced light is a few centimetres coarse and follows a changed light over some frames. The first time it is switched on the renderer builds its shader for about a minute, drawing without it meanwhile"
    checked={S.rtxBounceCache}
    onchange={(on) => rtxSet({ rtxBounceCache: on })}
  />
  <Switch
    label="Keep drawing"
    title="While the view stands, the renderer goes on drawing moving frames as if it moved, instead of refining a still and then idling: the frame rate (the stats overlay's fps) stays readable standing, to compare settings by their speed. No still while it is on, and the GPU stays busy"
    checked={S.rtxLiveWhenStill}
    onchange={(on) => rtxSet({ rtxLiveWhenStill: on })}
  />
  <Switch
    label="Refine when still"
    title="Once the view stops, accumulate samples into a converged image: with the denoiser the renderer takes over from DLSS the next frame and blends the denoised image in as the samples come; otherwise it leaves DLSS half a second later"
    checked={S.rtxRefine}
    onchange={(on) => rtxSet({ rtxRefine: on })}
  />
  {#if S.rtxRefine}
    <SelectField label="Refine samples" title="Samples per pixel accumulated while refining, one a frame" value={S.rtxMaxFrames} options={REFINE_FRAMES} onchange={(v) => rtxSet({ rtxMaxFrames: +v })} />
    <SelectField
      label="Still quality"
      title="When a pixel of the still stops sampling. Balanced: after at least 128 samples, once its noise is small for its brightness; at 256 refine samples about 40% sooner than Exact on a lit portrait and 15% in a dim room lit by small lamps, with the skin's pores kept. Fast: after at least 64, sooner again (about 60% and 25%), but the denoiser then smooths away fine detail such as pores, and a dim room's shadows can come out a little patchy. Exact: every pixel takes every sample. Custom: by the noise threshold and the minimum samples you set below"
      value={S.rtxStillQuality}
      options={STILL_QUALITY}
      onchange={(v) => rtxSet({ rtxStillQuality: v as 'fast' | 'balanced' | 'exact' | 'custom' })}
    />
    {#if S.rtxStillQuality === 'custom'}
      <Slider
        label="Noise threshold"
        title="The noise a pixel of the still may be left with: it stops sampling once its noise, for its brightness as displayed, is under this. Lower is cleaner and takes longer; Balanced is 0.09 and Fast 0.13. The denoiser smooths away what is left, and above about 0.1 fine detail such as pores can go with it"
        value={S.rtxNoiseThreshold}
        min={NOISE_THRESHOLD_RANGE.min}
        max={NOISE_THRESHOLD_RANGE.max}
        step={0.01}
        digits={2}
        reset={defaultSettings.rtxNoiseThreshold}
        oninput={(v) => rtxSet({ rtxNoiseThreshold: v })}
      />
      <SelectField
        label="Min samples"
        title="Samples every pixel of the still takes before it may stop. A dark pixel lit by small lamps that its first samples miss looks finished and stops too dark, in patches: a bar lit by candles came out 2.5% dark in its shadows at 32, within 1.5% at 64 and within 1% at 128 (Balanced's). At or above Refine samples no pixel stops early"
        value={S.rtxMinSamples}
        options={MIN_SAMPLES}
        onchange={(v) => rtxSet({ rtxMinSamples: +v })}
      />
    {/if}
    <SelectField
      label="Time limit"
      title="The still ends after this long, with whatever samples it has by then, and is denoised as it is: a still that takes the same time on any scene, at whatever quality that buys. Refine samples and Still quality end it sooner when they are reached first. The time counted is the time spent tracing"
      value={S.rtxTimeLimit}
      options={TIME_LIMIT}
      onchange={(v) => rtxSet({ rtxTimeLimit: +v })}
    />
    <Switch
      label="Denoise"
      title="DLSS Ray Reconstruction over the refined image, every 8 samples per pixel and at the end, taking over from DLSS the frame after the view stops; skin and fine texture keep their detail"
      checked={S.rtxDenoise}
      onchange={(on) => rtxSet({ rtxDenoise: on })}
    />
    {#if S.rtxDenoise}
      <Slider
        label="Keep detail"
        title="Where the samples have settled, the still shows them as they are instead of the denoiser's image: pores, hair and grass stay crisp, and noisy areas stay smooth. Higher keeps more pixels as sampled, crisper but grainier in shadows and on fine texture still settling; 0 is fully denoised. The default kept the most true detail in our tests"
        value={S.rtxKeepDetail}
        min={0}
        max={1}
        step={0.05}
        digits={2}
        reset={defaultSettings.rtxKeepDetail}
        oninput={(v) => rtxSet({ rtxKeepDetail: v })}
      />
    {/if}
  {/if}
  <SelectField label="DLSS mode" title="DLSS Ray Reconstruction's mode while the view moves: the share of the view's resolution it traces before upscaling" value={S.rtxDlssQuality} options={DLSS_QUALITY} onchange={(v) => rtxSet({ rtxDlssQuality: +v })} />
  <SelectField label="DLSS preset" title="Ray Reconstruction network. F is DLSS 4.5's model, the newest and the SDK's own default; E and D are the older transformer models, lighter on the GPU" value={S.rtxDlssPreset} options={DLSS_PRESET} onchange={(v) => rtxSet({ rtxDlssPreset: +v })} />
  <SelectField
    label="Skin"
    title="Measured: once the view is still, light random-walks under the skin as it does in measured human skin, coloured by the skin map, so pores soften and shadow edges, ears and fingers glow red (the moving view uses the surface model; the Material tab's Scatter distance tunes it). Volume: the same walk with the figure's own Iray scattering and absorption, much denser. Surface: the translucent share scattered at the surface, in both views"
    value={S.rtxSkinMode}
    options={SKIN}
    onchange={(v) => rtxSet({ rtxSkinMode: v as 'thin' | 'volume' | 'measured' })}
  />
  {#if S.rtxSkinMode === 'measured'}
    <Switch
      label="Skin at its map"
      title="Measured skin lit from the front comes back at its skin map's colour, as the moving view shows it. Off, the map is the skin's colour averaged over every direction light comes from, so face-on the still is 6-15% darker than the map, most in blue. On, seen at a slant it reads a few percent above the map instead"
      checked={S.rtxSkinFaceOn}
      onchange={(on) => rtxSet({ rtxSkinFaceOn: on })}
    />
  {/if}
  <Switch
    label="Eye caustic"
    title="A lamp's or the sun's light on an iris is bent through the eye's tear film, as the cornea does: it gathers on the far side of the iris from a light at the side, the bright crescent of a real eye, and the rim nearest the light falls in shadow. Off: the light goes straight through, as before. The environment's own light is not bent yet."
    checked={S.rtxEyeCaustic}
    onchange={(on) => rtxSet({ rtxEyeCaustic: on })}
  />
  <Switch
    label="Solid glass"
    title="Glasses, bottles and liquids whose Iray material has Thin Walled off refract as closed solids, bending what is behind them, as Iray renders them. Off: all glass is a thin film that light passes straight through. Open or doubled meshes may look wrong as solids"
    checked={S.rtxSolidGlass}
    onchange={(on) => rtxSet({ rtxSolidGlass: on })}
  />
  <SelectField label="Max resolution" title="Largest frame the renderer streams; larger frames cost GPU time and frame rate" value={S.rtxMaxPixels} options={MAX_PIXELS} onchange={(v) => rtxSet({ rtxMaxPixels: +v })} />
</Section>

<Section
  title="Advanced"
  id="render.advanced"
  closed
  tip="How the path tracer samples a still. Each starts where our measurements put it; they are here to try, and Reset puts them back. A change starts the still again."
>
  {#snippet actions()}
    {#if advancedEdited}<button class="ghost" onclick={() => rtxSet(advancedDefaults(defaultSettings))} title="The Advanced settings as they start"><Icon name="reset" size={13} />Reset</button>{/if}
  {/snippet}
  {#if !S.rtxRefine}<p class="hint">Refine when still is off, so there is no still: only Glossy filter and Light tree show, in the moving view. The rest act on a still.</p>{/if}
  <SelectField
    label="Bounce clamp"
    title="The still cuts any one bounce's light that is far brighter than white on screen, so a rare very bright path does not leave a speck (a firefly) that the samples take long to average away. The cut loses a little real light where such paths carry it: a caustic, the sun in a rough reflection. Looser keeps more of that light and more specks; Off keeps all of it. Tight is the moving view's level. Light that arrives directly, catchlights included, is never cut"
    value={S.rtxStillClamp}
    options={STILL_CLAMP}
    onchange={(v) => rtxSet({ rtxStillClamp: +v })}
  />
  <SelectField
    label="Glossy filter"
    title="After a rough bounce, the surfaces a path meets next are drawn at least as rough as that bounce: fewer fireflies from sharp reflections of bright things seen by way of a matt surface, for a little blur in them. Moving view: only while the view moves, where each frame has one sample. Always: the still too, which blurred smooth objects reflected in glossy floors and the light through the eyes' corneas when we tried it. Never: not while the view moves either, for true reflections and more sparkle in motion"
    value={S.rtxGlossyFilter}
    options={GLOSSY_FILTER}
    onchange={(v) => rtxSet({ rtxGlossyFilter: v as 'moving' | 'always' | 'never' })}
  />
  <Switch
    label="Light tree"
    title="Glowing surfaces are picked for a point's light by how near and how bright they are to it, so a room of many lamps and screens is lit mostly by the ones that reach each spot. Off: by brightness alone, wherever they are, which is noisier with many of them. No difference with one or two"
    checked={S.rtxLightTree}
    onchange={(on) => rtxSet({ rtxLightTree: on })}
  />
  <SelectField
    label="Light candidates"
    title="Light samples each point of the still draws, to trace the one it would gain most from. More can lower the noise where many lights compete, at more time a sample; on a street of neon at night we measured no gain. The first time it is above 1 the renderer builds a shader for about a minute, drawing as before meanwhile"
    value={S.rtxLightCandidates}
    options={LIGHT_CANDIDATES}
    onchange={(v) => rtxSet({ rtxLightCandidates: +v })}
  />
  <SelectField
    label="Pattern"
    title="The still's sample points. Sobol spreads each pixel's samples evenly, so the still settles sooner; Random draws them independently, the plain noise to compare against. The moving view is always Random"
    value={S.rtxPattern}
    options={PATTERN}
    onchange={(v) => rtxSet({ rtxPattern: v as 'sobol' | 'random' })}
  />
  <Slider
    label="Seed"
    title="Which noise the still has. Another number gives another pattern of the same quality: to see whether a speck is noise or the scene, or for two stills to average"
    value={S.rtxSeed}
    min={0}
    max={100}
    step={1}
    digits={0}
    reset={defaultSettings.rtxSeed}
    oninput={(v) => rtxSet({ rtxSeed: v })}
  />
</Section>

<Section title="Detail" id="render.detail">
  <SelectField
    label="Subdivision"
    title="Catmull-Clark subdivision of DAZ SubD meshes (figures and most clothing), as DAZ Studio applies it. Each level has four times the polygons of the one before"
    value={app.subdivision}
    options={SUBDIVISION}
    onchange={(v) => ((app.sceneSubdivision = null), loadSetting({ subdivision: +v }))}
  />
  <SelectField
    label="Max texture size"
    title="Largest texture loaded. DAZ skin maps are 4K or 8K; 8K keeps their pores at full detail and takes four times the texture memory, and 4096 keeps an 8K figure within a few GB of GPU memory. When GPU memory runs short, the largest textures are lowered to fit and a notice says so"
    value={S.maxTextureSize}
    options={TEXTURE_SIZES}
    onchange={(v) => loadSetting({ maxTextureSize: +v })}
  />
  <Switch
    label="Original textures"
    title="Load DAZ textures from their source images instead of the BC7-compressed cache. Full resolution and no compression artefacts, at about four times the texture memory or more; .tif and similar formats are still converted. Max texture size doesn't apply to them"
    checked={S.originalTextures}
    onchange={(on) => loadSetting({ originalTextures: on })}
  />
  <p class="hint">Applies to the next model you load.</p>
</Section>

{#if memory}
  <Section title="GPU memory" id="render.memory">
    <div class="memory-bar" class:over={memory.over} title="What the scene holds on the GPU. Past the budget nothing fails: what doesn't fit goes to system memory and frames get slower, and what gives way comes back by itself when there is room.">
      <span class="geometry" style:width="{memory.geometry * 100}%"></span>
      <span class="textures" style:width="{memory.textures * 100}%"></span>
      <span class="rest" style:width="{memory.rest * 100}%"></span>
    </div>
    <p class="memory-sum"><b>{memory.usedGb}</b> of {memory.budgetGb} GB <span class="key geometry">Geometry</span> <span class="key textures">Textures</span> <span class="key rest">Frame and driver</span></p>
    {#each memory.lines as line (line)}<p class="hint">{line}</p>{/each}
    {#if memory.next}<p class="hint">Next to give way: {memory.next}</p>{/if}
  </Section>
{/if}

<style>
  .memory-bar {
    display: flex;
    height: 8px;
    border-radius: 4px;
    overflow: hidden;
    background: var(--panel-2, rgba(127, 127, 127, 0.2));
    margin-bottom: 6px;
  }
  .memory-bar.over {
    outline: 1px solid var(--warn, #d9822b);
  }
  .memory-bar span {
    display: block;
    height: 100%;
  }
  .memory-sum {
    margin: 0 0 4px;
    font-size: 12px;
  }
  .memory-sum .key {
    margin-left: 8px;
    white-space: nowrap;
  }
  .memory-sum .key::before {
    content: '';
    display: inline-block;
    width: 8px;
    height: 8px;
    border-radius: 2px;
    margin-right: 4px;
    background: currentColor;
  }
  .memory-bar .geometry,
  .memory-sum .key.geometry {
    background: #5b8def;
    color: #5b8def;
  }
  .memory-bar .textures,
  .memory-sum .key.textures {
    background: #47b39d;
    color: #47b39d;
  }
  .memory-bar .rest,
  .memory-sum .key.rest {
    background: #8a8f98;
    color: #8a8f98;
  }
  .memory-sum .key.geometry,
  .memory-sum .key.textures,
  .memory-sum .key.rest {
    background: none;
  }
</style>
