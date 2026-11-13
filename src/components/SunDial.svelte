<script lang="ts">
  // The sun's direction, drawn from above and dragged (sunDial.ts): the horizon is the rim, the
  // zenith the centre, the figure's front at the bottom. The camera stands on the rim where the view
  // looks from, so where the sun is against it reads as the picture's light. Under the physical sky
  // the day's arc is drawn through the sun, its time stops on it to click; an HDR's own sun is marked
  // to aim at. Shift keeps the height while dragging round; the arrow keys step it, Shift ten times.
  import { dialAngles, dialPoint, lightFromView, wrapAzimuth, DIAL_MIN_ELEVATION } from '../lib/sunDial'

  interface Props {
    azimuth: number
    elevation: number
    /** Where the view's camera looks from (viewAzimuth); null for none. */
    view: number | null
    /** The physical sky's day (dayArc), and its stops (dayStops). */
    arc?: { azimuth: number; elevation: number }[] | null
    stops?: { stop: { id: string; label: string; title: string }; hour: number; azimuth: number; elevation: number }[]
    /** The HDR's own sun, to aim at. */
    hdrSun?: { sunAzimuth: number; sunElevation: number } | null
    /** The sun is off: drawn hollow (its place still sets the sky). */
    off?: boolean
    onmove: (to: { sunAzimuth: number; sunElevation: number }) => void
    onstop?: (hour: number) => void
    onaim?: () => void
  }
  let { azimuth, elevation, view, arc = null, stops = [], hdrSun = null, off = false, onmove, onstop, onaim }: Props = $props()

  let svg: SVGSVGElement
  let dragging = $state(false)
  // where a drag with Shift held keeps the sun's height
  let height = 0

  // a sun down in the night stays on the dial's twilight band, where it went down
  const sun = $derived(dialPoint(azimuth, Math.max(elevation, DIAL_MIN_ELEVATION)))
  const said = $derived(lightFromView(azimuth, elevation, view))
  const path = $derived(arc ? arc.map((p, i) => `${i ? 'L' : 'M'}${dialPoint(p.azimuth, p.elevation).x.toFixed(4)},${dialPoint(p.azimuth, p.elevation).y.toFixed(4)}`).join('') : '')
  const camera = $derived(view === null ? null : dialPoint(view, -20))
  const aim = $derived(hdrSun ? dialPoint(hdrSun.sunAzimuth, hdrSun.sunElevation) : null)
  // the rim's twilight band: down to the lowest the dial takes the sun
  const LOW = (90 - DIAL_MIN_ELEVATION) / 90

  function move(e: PointerEvent) {
    const m = svg.getScreenCTM()
    if (!m) return
    const p = new DOMPoint(e.clientX, e.clientY).matrixTransform(m.inverse())
    const to = dialAngles(p.x, p.y, azimuth)
    onmove({ sunAzimuth: Math.round(to.azimuth * 10) / 10, sunElevation: e.shiftKey ? height : Math.round(to.elevation * 10) / 10 })
  }

  function onpointerdown(e: PointerEvent) {
    if (e.button !== 0) return
    // a stop or the HDR's sun takes its own click
    if ((e.target as Element).closest('[data-pick]')) return
    e.preventDefault()
    svg.focus()
    svg.setPointerCapture(e.pointerId)
    dragging = true
    height = elevation
    move(e)
  }

  const pressed = (e: KeyboardEvent) => e.key === 'Enter' || e.key === ' '

  function onkeydown(e: KeyboardEvent) {
    const by = e.shiftKey ? 10 : 1
    const step: Record<string, [number, number]> = { ArrowLeft: [-by, 0], ArrowRight: [by, 0], ArrowUp: [0, by], ArrowDown: [0, -by] }
    const s = step[e.key]
    if (!s) return
    e.preventDefault()
    onmove({ sunAzimuth: wrapAzimuth(Math.round(azimuth) + s[0]), sunElevation: Math.min(90, Math.max(DIAL_MIN_ELEVATION, Math.round(elevation) + s[1])) })
  }
</script>

<div class="dial">
  <svg
    bind:this={svg}
    viewBox="-1.32 -1.32 2.64 2.64"
    class:dragging
    role="slider"
    tabindex="0"
    aria-label="Sun direction"
    aria-valuenow={Math.round(azimuth)}
    aria-valuemin={-180}
    aria-valuemax={180}
    aria-valuetext={said}
    {onpointerdown}
    onpointermove={(e) => dragging && move(e)}
    onpointerup={() => (dragging = false)}
    onpointercancel={() => (dragging = false)}
    {onkeydown}
  >
    <title>Drag the sun to place it; Shift keeps its height. The camera is where the view looks from</title>
    <circle class="below" r={LOW} />
    <circle class="sky" r="1" />
    <circle class="ring" r={2 / 3} />
    <circle class="ring" r={1 / 3} />
    <line class="axis" x1="-1" y1="0" x2="1" y2="0" />
    <line class="axis" x1="0" y1="-1" x2="0" y2="1" />
    <text class="label" x="0" y="0.9">Front</text>
    <text class="label" x="0" y="-0.9">Back</text>
    <text class="label small" x={2 / 3 + 0.02} y="-0.03">30°</text>
    <text class="label small" x={1 / 3 + 0.02} y="-0.03">60°</text>

    <!-- the figure, facing the front -->
    <circle class="figure" r="0.045" />
    <path class="figure" d="M-0.05,0.07 L0,0.13 L0.05,0.07" />

    {#if path}<path class="arc" d={path} />{/if}
    {#each stops as s (s.stop.id)}
      {@const p = dialPoint(s.azimuth, s.elevation)}
      <circle class="stop" data-pick cx={p.x} cy={p.y} r="0.045" role="button" tabindex="-1" aria-label={s.stop.label} onclick={() => onstop?.(s.hour)} onkeydown={(e) => pressed(e) && onstop?.(s.hour)}>
        <title>{s.stop.label}: {s.stop.title}</title>
      </circle>
    {/each}

    {#if camera}
      <g class="camera" transform="translate({camera.x} {camera.y}) rotate({-(view ?? 0)})">
        <title>The camera: the view looks from here</title>
        <rect x="-0.07" y="-0.045" width="0.14" height="0.09" rx="0.015" />
        <path d="M-0.035,-0.045 L0,-0.09 L0.035,-0.045 Z" />
      </g>
    {/if}

    {#if aim}
      <circle class="aim" data-pick cx={aim.x} cy={aim.y} r="0.08" role="button" tabindex="-1" aria-label="Aim at the HDR's sun" onclick={() => onaim?.()} onkeydown={(e) => pressed(e) && onaim?.()}>
        <title>The HDR's own sun: click to aim the sun at it</title>
      </circle>
    {/if}

    <line class="ray" x1={sun.x} y1={sun.y} x2="0" y2="0" />
    <circle class="sun" class:off cx={sun.x} cy={sun.y} r="0.085" />
  </svg>
  <p class="said">{said}</p>
</div>

<style>
  .dial {
    display: flex;
    flex-direction: column;
    align-items: center;
    margin: 2px 0 6px;
  }

  svg {
    width: 100%;
    max-width: 210px;
    aspect-ratio: 1;
    cursor: crosshair;
    touch-action: none;
    border-radius: 50%;
    outline: none;
  }

  svg:focus-visible {
    box-shadow: 0 0 0 2px var(--accent-line);
  }

  svg.dragging {
    cursor: grabbing;
  }

  .below {
    fill: var(--bg);
    stroke: var(--line-2);
    stroke-width: 0.01;
  }

  .sky {
    fill: var(--panel-3);
    stroke: var(--faint);
    stroke-width: 0.012;
  }

  .ring {
    fill: none;
    stroke: var(--line-hover);
    stroke-width: 0.008;
    stroke-dasharray: 0.03 0.03;
  }

  .axis {
    stroke: var(--line-2);
    stroke-width: 0.006;
  }

  .label {
    fill: var(--faint);
    font-size: 0.11px;
    text-anchor: middle;
    dominant-baseline: middle;
    pointer-events: none;
    user-select: none;
  }

  .label.small {
    font-size: 0.08px;
    text-anchor: start;
  }

  .figure {
    fill: var(--muted);
    stroke: var(--muted);
    stroke-width: 0.02;
    stroke-linejoin: round;
    stroke-linecap: round;
  }

  path.figure {
    fill: none;
  }

  .arc {
    fill: none;
    stroke: var(--warn);
    stroke-opacity: 0.45;
    stroke-width: 0.014;
  }

  .stop {
    fill: var(--panel-2);
    stroke: var(--warn);
    stroke-width: 0.014;
    cursor: pointer;
  }

  .stop:hover {
    fill: var(--warn);
  }

  .camera {
    fill: var(--text);
    pointer-events: auto;
  }

  .aim {
    fill: none;
    stroke: var(--text);
    stroke-width: 0.014;
    stroke-dasharray: 0.04 0.03;
    cursor: pointer;
  }

  .aim:hover {
    stroke: var(--warn);
  }

  .ray {
    stroke: var(--warn);
    stroke-opacity: 0.6;
    stroke-width: 0.012;
    pointer-events: none;
  }

  .sun {
    fill: var(--warn);
    stroke: var(--panel);
    stroke-width: 0.02;
    filter: drop-shadow(0 0 0.06px var(--warn));
    pointer-events: none;
  }

  .sun.off {
    fill: var(--panel-2);
    stroke: var(--warn);
    filter: none;
  }

  .said {
    margin: 4px 0 0;
    font-size: 11px;
    color: var(--muted);
    text-align: center;
  }
</style>
