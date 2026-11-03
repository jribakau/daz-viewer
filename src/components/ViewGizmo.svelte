<script lang="ts">
  // Axis gizmo: the world axes as the renderer's camera sees them, followed through its camera
  // topic. Plain SVG, so it costs nothing while the view is still. Clicking an axis end looks along it.
  import { native } from '../lib/state/native.svelte'
  import { quatFromLookAt, type ViewName } from '../lib/options'

  interface End {
    id: string
    x: number
    y: number
    z: number
    color: string
    label: string
    positive: boolean
    view: ViewName
    title: string
  }

  const AXES = [
    { label: 'X', dir: [1, 0, 0], color: '#e5616a', pos: 'right', neg: 'left' },
    { label: 'Y', dir: [0, 1, 0], color: '#7cc76b', pos: 'top', neg: 'bottom' },
    { label: 'Z', dir: [0, 0, 1], color: '#4da3ff', pos: 'front', neg: 'back' },
  ] as const

  const R = 0.72
  type V3 = [number, number, number]

  /** v rotated by the inverse of the unit quaternion q (the camera's view of a world direction). */
  function unrotate(v: readonly number[], [qx, qy, qz, qw]: [number, number, number, number]): V3 {
    // the conjugate rotates the other way
    const x = -qx, y = -qy, z = -qz
    const tx = 2 * (y * v[2] - z * v[1]), ty = 2 * (z * v[0] - x * v[2]), tz = 2 * (x * v[1] - y * v[0])
    return [v[0] + qw * tx + y * tz - z * ty, v[1] + qw * ty + z * tx - x * tz, v[2] + qw * tz + x * ty - y * tx]
  }

  /** The axis ends for a camera orientation, far ends first so near ones draw on top. */
  function endsFor(q: [number, number, number, number]): End[] {
    const out: End[] = []
    for (const a of AXES) {
      for (const positive of [true, false]) {
        const s = positive ? 1 : -1
        const [x, y, z] = unrotate([a.dir[0] * s, a.dir[1] * s, a.dir[2] * s], q)
        const view = (positive ? a.pos : a.neg) as ViewName
        out.push({ id: `${a.label}${positive ? '+' : '-'}`, x: x * R, y: -y * R, z, color: a.color, label: a.label, positive, view, title: `${view[0].toUpperCase()}${view.slice(1)} view` })
      }
    }
    return out.sort((p, q) => p.z - q.z)
  }

  const ends = $derived.by(() => {
    const cam = native.topics.get('camera') as { position?: V3; target?: V3; up?: V3 } | undefined
    if (!cam?.position || !cam.target) return [] as End[]
    return endsFor(quatFromLookAt(cam.position, cam.target, cam.up ?? [0, 1, 0]))
  })

  function look(view: ViewName) {
    native.cmd('camera.view', { name: view }).catch(() => {})
  }
</script>

<!-- the native viewport forwards its pointer events to the renderer; clicks here are the widget's -->
<svg class="gizmo" viewBox="-1 -1 2 2" role="group" aria-label="View axes" onpointerdown={(e) => e.stopPropagation()} ondblclick={(e) => e.stopPropagation()}>
  <circle class="bg" r="0.98" />
  {#each ends as e (e.id)}
    {#if e.positive}
      <line x1="0" y1="0" x2={e.x} y2={e.y} stroke={e.color} stroke-width="0.06" opacity={e.z < -0.2 ? 0.55 : 1} />
    {/if}
    <g class="end" role="button" tabindex="-1" aria-label={e.title} onclick={() => look(e.view)} onkeydown={() => {}}>
      <title>{e.title}</title>
      <circle
        cx={e.x}
        cy={e.y}
        r={e.positive ? 0.2 : 0.14}
        fill={e.positive ? e.color : 'rgb(20 20 20 / 0.8)'}
        stroke={e.color}
        stroke-width={e.positive ? 0 : 0.05}
        opacity={e.z < -0.2 ? 0.6 : 1}
      />
      {#if e.positive}<text x={e.x} y={e.y} dy="0.08">{e.label}</text>{/if}
    </g>
  {/each}
</svg>

<style>
  /* top right: the camera menu and the move, rotate and scale buttons have the top left */
  .gizmo {
    position: absolute;
    top: 10px;
    right: 10px;
    width: 84px;
    height: 84px;
    overflow: visible;
    user-select: none;
  }

  .bg {
    fill: rgb(20 20 20 / 0.35);
    transition: fill 0.15s;
  }

  .gizmo:hover .bg {
    fill: rgb(20 20 20 / 0.7);
  }

  .end {
    cursor: pointer;
    outline: none;
  }

  .end:hover circle {
    stroke: white;
    stroke-width: 0.05;
  }

  text {
    font-size: 0.22px;
    font-weight: 700;
    fill: #0d0d0d;
    text-anchor: middle;
    pointer-events: none;
  }
</style>
