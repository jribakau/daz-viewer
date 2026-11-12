<script lang="ts">
  // View › Image: the grade past the basic sliders, in groups that open (options.ts Grade). A look
  // (View › Look) sets these with contrast, saturation and vignette; each is the renderer's own tool
  // (fv_lighting.cpp grade, nvpro_core2 tonemap_functions.h.slang). A group with something on is
  // marked in its heading, and its Reset puts it back to none.
  import { app } from '../lib/state/app.svelte'
  import { identityGrade, type Grade } from '../lib/options'
  import { sameGrade } from '../lib/imageLooks'
  import type { Rgb } from '../lib/color'
  import Slider from './Slider.svelte'

  const G = $derived(app.raster.grade)
  const set = (patch: Partial<Grade>) => app.setRaster({ grade: { ...app.raster.grade, ...patch } })
  const setChannel = (key: RgbKey, i: number, v: number) => {
    const rgb = [...app.raster.grade[key]] as Rgb
    rgb[i] = v
    set({ [key]: rgb })
  }

  type RgbKey = 'lift' | 'gamma' | 'gain' | 'shadowTint' | 'highlightTint' | 'monoMix'
  type NumKey = Exclude<keyof Grade, RgbKey>

  interface Num {
    key: NumKey
    label: string
    title: string
    min: number
    max: number
    step: number
    digits?: number
    unit?: string
  }
  interface Trio {
    key: RgbKey
    label: string
    title: string
    min: number
    max: number
    step: number
    digits?: number
  }
  interface Group {
    id: string
    name: string
    title: string
    rows: (Num | Trio)[]
  }

  const isTrio = (r: Num | Trio): r is Trio => Array.isArray(identityGrade[r.key])

  const GROUPS: Group[] = [
    {
      id: 'tone',
      name: 'Tone',
      title: 'Brighten or darken the dark, middle and bright parts of the picture',
      rows: [
        { key: 'shadows', label: 'Shadows', title: 'Brightens (+) or darkens (−) the dark parts', min: -1, max: 1, step: 0.01 },
        { key: 'midtones', label: 'Midtones', title: 'Brightens (+) or darkens (−) the middle tones', min: -1, max: 1, step: 0.01 },
        { key: 'highlights', label: 'Highlights', title: 'Brightens (+) or darkens (−) the bright parts', min: -1, max: 1, step: 0.01 },
      ],
    },
    {
      id: 'balance',
      name: 'Colour balance',
      title: "A colourist's lift, gamma and gain, a channel each: colour pushed into the shadows, the midtones or the highlights",
      rows: [
        { key: 'lift', label: 'Lift', title: 'Added to the shadows, fading out toward white: above 0 milky, coloured blacks; below 0 deeper ones', min: -0.2, max: 0.2, step: 0.005, digits: 3 },
        { key: 'gamma', label: 'Gamma', title: 'The midtones: above 1 lighter, below 1 darker; black and white stay', min: 0.5, max: 2, step: 0.01 },
        { key: 'gain', label: 'Gain', title: 'Scales everything, the highlights most: above 1 brighter, below 1 dimmer', min: 0.5, max: 1.5, step: 0.01 },
      ],
    },
    {
      id: 'split',
      name: 'Split toning',
      title: 'One colour over the shadows and another over the highlights, as teal and orange',
      rows: [
        { key: 'shadowTint', label: 'Shadows', title: "The shadows' colour, a multiplier a channel: 1 leaves it", min: 0.5, max: 1.5, step: 0.01 },
        { key: 'highlightTint', label: 'Highlights', title: "The highlights' colour, a multiplier a channel: 1 leaves it", min: 0.5, max: 1.5, step: 0.01 },
        { key: 'splitBalance', label: 'Balance', title: 'Where the two meet: below 0 the highlights take more of the picture, above 0 the shadows', min: -0.5, max: 0.5, step: 0.01 },
      ],
    },
    {
      id: 'mono',
      name: 'Black & white',
      title: 'The picture in black and white, through a colour filter',
      rows: [
        { key: 'mono', label: 'Amount', title: '0 colour, 1 black and white', min: 0, max: 1, step: 0.01 },
        { key: 'monoMix', label: 'Filter', title: "How much each colour channel gives the grey, as a lens filter's: a red filter (red high, blue low) makes skin glow and a blue sky dark. Channels summing to more than 1 brighten it", min: -1, max: 1.5, step: 0.01 },
      ],
    },
    {
      id: 'texture',
      name: 'Texture',
      title: 'Film grain and flat colour steps',
      rows: [
        { key: 'grain', label: 'Grain', title: "Film grain: 0 none, 1 heavy. It moves from frame to frame, as film's does", min: 0, max: 1, step: 0.01 },
        { key: 'posterize', label: 'Posterize', title: 'Levels a channel, as a print in a few flat colours: under 2 none', min: 0, max: 32, step: 1, digits: 0 },
        { key: 'posterizeMix', label: 'Posterize mix', title: 'How much of the posterised picture, over the smooth one', min: 0, max: 1, step: 0.01 },
      ],
    },
    {
      id: 'camera',
      name: 'Cheap camera',
      title: "A cheap camera's lens and sensor, as the Footage looks have them: they hide what gives a render away",
      rows: [
        { key: 'bend', label: 'Lens bend', title: "Barrel distortion: the middle larger and straight lines bowed, as a wide action camera's; 1 a fisheye. Not drawn while the selection's outline, the grid or the gizmo is", min: 0, max: 1, step: 0.01 },
        { key: 'fringe', label: 'Colour fringe', title: 'Red and blue split either side of green toward the corners', min: 0, max: 1, step: 0.01 },
        { key: 'clip', label: 'Clipped highlights', title: 'Highlights that clip a channel at a time, as a small sensor\'s, in place of the tone curve\'s roll-off; mid grey stays', min: 0, max: 1, step: 0.01 },
        { key: 'noise', label: 'Sensor noise', title: 'Coloured noise, strongest in the shadows', min: 0, max: 1, step: 0.01 },
      ],
    },
  ]

  const CHANNELS = ['R', 'G', 'B'] as const

  /** Whether a group moves the picture; posterize's mix alone doesn't. */
  function isOn(g: Group): boolean {
    const keys = g.rows.map((r) => r.key).filter((k) => k !== 'posterizeMix' || G.posterize >= 2)
    return !sameGrade({ ...identityGrade, ...Object.fromEntries(keys.map((k) => [k, G[k]])) }, identityGrade)
  }

  function resetGroup(g: Group) {
    set(Object.fromEntries(g.rows.map((r) => [r.key, identityGrade[r.key]])) as Partial<Grade>)
  }
</script>

{#each GROUPS as g (g.id)}
  {@const on = isOn(g)}
  <details class="group">
    <summary class="muted small" title={g.title}>
      <span>{g.name}</span>
      {#if on}<span class="dot" aria-label="on"></span>{/if}
      {#if on}<button class="ghost reset" title="{g.name} back to none" onclick={(e) => (e.preventDefault(), resetGroup(g))}>Reset</button>{/if}
    </summary>
    {#each g.rows as r (r.key)}
      {#if isTrio(r)}
        {@const value = G[r.key]}
        {@const identity = identityGrade[r.key]}
        <div class="trio">
          <span class="trio-name small" title={r.title}>{r.label}</span>
          {#each CHANNELS as c, i (c)}
            <Slider label={c} title="{r.title}. The {c === 'R' ? 'red' : c === 'G' ? 'green' : 'blue'} channel" value={value[i]} min={r.min} max={r.max} step={r.step} digits={r.digits ?? 2} reset={identity[i]} oninput={(v) => setChannel(r.key, i, v)} />
          {/each}
        </div>
      {:else if r.key !== 'posterizeMix' || G.posterize >= 2}
        <Slider label={r.label} title={r.title} value={G[r.key]} min={r.min} max={r.max} step={r.step} digits={r.digits ?? 2} unit={r.unit ?? ''} reset={identityGrade[r.key]} oninput={(v) => set({ [r.key]: v })} />
      {/if}
    {/each}
  </details>
{/each}

<style>
  .group {
    margin: 2px 0;
  }

  .group summary {
    cursor: pointer;
    padding: 4px 0;
  }

  .dot {
    display: inline-block;
    margin-left: 6px;
    vertical-align: middle;
    width: 6px;
    height: 6px;
    border-radius: 50%;
    background: var(--accent);
  }

  .reset {
    float: right;
    min-height: 0;
    padding: 0 6px;
    font-size: 11px;
  }

  .trio {
    margin: 4px 0 6px;
  }

  .trio-name {
    display: block;
    color: var(--faint);
    margin-bottom: 2px;
  }
</style>
