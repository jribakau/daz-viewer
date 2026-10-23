<script lang="ts">
  // Axis gizmo: the world axes as the camera sees them. Clicking an axis end looks along it.
  // Plain SVG updated on camera change events, so it costs nothing while the view is still and
  // keeps working over the RTX frame, which shares the camera. Over the native scene the camera
  // is the renderer's, followed through its camera topic.
  import * as THREE from 'three/webgpu'
  import { app } from '../lib/state/app.svelte'
  import { native } from '../lib/state/native.svelte'
  import { quatFromLookAt, type ViewName } from '../lib/viewer/view'

  let { onNative = false }: { onNative?: boolean } = $props()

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
  let ends = $state<End[]>([])

  /** The axis ends for a camera orientation. */
  function endsFor(camera: THREE.Quaternion): End[] {
    const inv = camera.clone().invert()
    const v = new THREE.Vector3()
    const out: End[] = []
    for (const a of AXES) {
      for (const positive of [true, false]) {
        v.set(a.dir[0], a.dir[1], a.dir[2]).multiplyScalar(positive ? 1 : -1).applyQuaternion(inv)
        const view = (positive ? a.pos : a.neg) as ViewName
        out.push({ id: `${a.label}${positive ? '+' : '-'}`, x: v.x * R, y: -v.y * R, z: v.z, color: a.color, label: a.label, positive, view, title: `${view[0].toUpperCase()}${view.slice(1)} view` })
      }
    }
    // far ends first so near ones draw on top
    return out.sort((p, q) => p.z - q.z)
  }

  $effect(() => {
    const viewer = app.viewer
    if (onNative || !viewer) return
    const update = () => (ends = endsFor(viewer.camera.quaternion))
    update()
    viewer.controls.addEventListener('change', update)
    return () => viewer.controls.removeEventListener('change', update)
  })

  type V3 = [number, number, number]
  $effect(() => {
    if (!onNative) return
    const cam = native.topics.camera as { position?: V3; target?: V3; up?: V3 } | undefined
    if (!cam?.position || !cam.target) return
    const [x, y, z, w] = quatFromLookAt(cam.position, cam.target, cam.up ?? [0, 1, 0])
    ends = endsFor(new THREE.Quaternion(x, y, z, w))
  })

  function look(view: ViewName) {
    if (onNative) native.cmd('camera.view', { name: view }).catch(() => {})
    else app.viewer?.viewFrom(view)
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
        fill={e.positive ? e.color : 'rgb(20 22 26 / 0.8)'}
        stroke={e.color}
        stroke-width={e.positive ? 0 : 0.05}
        opacity={e.z < -0.2 ? 0.6 : 1}
      />
      {#if e.positive}<text x={e.x} y={e.y} dy="0.08">{e.label}</text>{/if}
    </g>
  {/each}
</svg>

<style>
  .gizmo {
    position: absolute;
    top: 10px;
    left: 10px;
    width: 84px;
    height: 84px;
    overflow: visible;
    user-select: none;
  }

  .bg {
    fill: rgb(20 22 26 / 0.35);
    transition: fill 0.15s;
  }

  .gizmo:hover .bg {
    fill: rgb(20 22 26 / 0.7);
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
    fill: #0b0d0f;
    text-anchor: middle;
    pointer-events: none;
  }
</style>
