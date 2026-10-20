<script lang="ts">
  import * as THREE from 'three/webgpu'
  import { app } from '../lib/state/app.svelte'
  import { edits } from '../lib/state/edits'

  interface Row {
    obj: THREE.Object3D
    depth: number
    kind: string
    label: string
  }

  let showBones = $state(false)
  let filter = $state('')

  const rows = $derived.by(() => {
    void app.version
    const model = app.model
    if (!model) return [] as Row[]
    const out: Row[] = []
    const f = filter.trim().toLowerCase()
    const walk = (o: THREE.Object3D, depth: number) => {
      const bone = (o as THREE.Bone).isBone
      if (bone && !showBones) return
      const mesh = o as THREE.Mesh
      const kind = (o as THREE.SkinnedMesh).isSkinnedMesh ? 'skinned' : mesh.isMesh ? 'mesh' : bone ? 'bone' : 'group'
      const label = o.name || o.type
      if (!f || label.toLowerCase().includes(f)) out.push({ obj: o, depth, kind, label })
      o.children.forEach((c) => walk(c, depth + 1))
    }
    walk(model.root, 0)
    return out
  })

  function toggleVisible(o: THREE.Object3D) {
    o.visible = !o.visible
    app.viewer?.invalidateGeometry()
    app.bump()
    edits.emit({ type: 'visibility', objects: [o] })
  }

  // the node whose transform the fields below edit: any row, or the mesh picked in the viewport
  let picked = $state.raw<THREE.Object3D | null>(null)
  const target = $derived(picked ?? app.selected)
  let tick = $state(0)

  function select(o: THREE.Object3D) {
    picked = o
    const mesh = o as THREE.Mesh
    if (mesh.isMesh) app.select(mesh)
  }

  $effect(() => {
    // a model change or a viewport pick replaces the row pick
    void app.model
    if (app.selected) picked = null
  })

  const trs = $derived.by(() => {
    void tick
    const o = target
    if (!o) return null
    const e = new THREE.Euler().setFromQuaternion(o.quaternion, 'XYZ')
    const deg = THREE.MathUtils.radToDeg
    return {
      p: [o.position.x, o.position.y, o.position.z],
      r: [deg(e.x), deg(e.y), deg(e.z)],
      s: [o.scale.x, o.scale.y, o.scale.z],
    }
  })

  function setTrs(kind: 'p' | 'r' | 's', axis: number, v: number) {
    const o = target
    if (!o || !Number.isFinite(v)) return
    if (kind === 'p') o.position.setComponent(axis, v)
    else if (kind === 's') o.scale.setComponent(axis, v)
    else {
      const e = new THREE.Euler().setFromQuaternion(o.quaternion, 'XYZ')
      const a = THREE.MathUtils.degToRad(v)
      if (axis === 0) e.x = a
      else if (axis === 1) e.y = a
      else e.z = a
      o.quaternion.setFromEuler(e)
    }
    o.updateMatrixWorld(true)
    tick++
    app.viewer?.invalidateGeometry()
    edits.emit({ type: 'transform', objects: [o] })
  }

  // load-time transforms, so "Reset" can put a node back
  const initial = new WeakMap<THREE.Object3D, { p: THREE.Vector3; q: THREE.Quaternion; s: THREE.Vector3 }>()
  $effect(() => {
    const o = target
    if (o && !initial.has(o)) initial.set(o, { p: o.position.clone(), q: o.quaternion.clone(), s: o.scale.clone() })
  })

  function resetTrs() {
    const o = target
    const i = o && initial.get(o)
    if (!o || !i) return
    o.position.copy(i.p)
    o.quaternion.copy(i.q)
    o.scale.copy(i.s)
    o.updateMatrixWorld(true)
    tick++
    app.viewer?.invalidateGeometry()
    edits.emit({ type: 'transform', objects: [o] })
  }

  const AXES = ['X', 'Y', 'Z']
  const ROWS = [
    { kind: 'p' as const, label: 'Position', step: 0.01 },
    { kind: 'r' as const, label: 'Rotation °', step: 1 },
    { kind: 's' as const, label: 'Scale', step: 0.01 },
  ]

  const icons: Record<string, string> = { skinned: '◆', mesh: '▲', bone: '·', group: '▸' }
</script>

{#if app.model}
  {@const s = app.model.stats}
  <div class="section">
    <h3>Model</h3>
    <div class="info">
      <span>Format</span><b>{app.model.format.toUpperCase()}{app.model.isDazFigure ? ' · DAZ figure' : ''}</b>
      <span>Meshes</span><b>{s.meshes}</b>
      <span>Triangles</span><b>{s.triangles.toLocaleString()}</b>
      <span>Materials</span><b>{s.materials}</b>
      <span>Textures</span><b>{s.textures}</b>
      <span>Bones</span><b>{s.bones}</b>
      <span>Morphs</span><b>{app.model.morphs.size}</b>
      <span>Animations</span><b>{app.model.animations.length}</b>
    </div>
  </div>
  <div class="section">
    <div class="row head">
      <h3>Hierarchy</h3>
      <label class="row muted"><input type="checkbox" bind:checked={showBones} /> bones</label>
    </div>
    <input type="search" placeholder="Filter" bind:value={filter} />
    <ul>
      {#each rows as r (r.obj.uuid)}
        <li class:sel={target === r.obj} class:hidden={!r.obj.visible} style:padding-left="{r.depth * 12 + 4}px">
          <button class="ghost name" onclick={() => select(r.obj)} title={r.label}>
            <span class="icon {r.kind}">{icons[r.kind]}</span>{r.label}
          </button>
          {#if r.kind !== 'bone'}
            <button class="ghost eye" onclick={() => toggleVisible(r.obj)} title="Toggle visibility">{r.obj.visible ? '●' : '○'}</button>
          {/if}
        </li>
      {/each}
    </ul>
  </div>
  {#if target && trs}
    <div class="section transform">
      <div class="row head">
        <h3 title={target.name}>Transform · {target.name || target.type}</h3>
        <button class="ghost" onclick={resetTrs} title="Back to the transform it was loaded with">Reset</button>
      </div>
      {#each ROWS as row (row.kind)}
        <div class="trs">
          <span class="muted">{row.label}</span>
          {#each AXES as axis, i (axis)}
            <input
              type="number"
              step={row.step}
              title={axis}
              value={+trs[row.kind][i].toFixed(row.kind === 'r' ? 1 : 4)}
              oninput={(e) => setTrs(row.kind, i, (e.currentTarget as HTMLInputElement).valueAsNumber)}
            />
          {/each}
        </div>
      {/each}
    </div>
  {/if}
{:else}
  <div class="empty">No model loaded.<br />Open a file or drop one on the viewport.</div>
{/if}

<style>
  .info {
    display: grid;
    grid-template-columns: 1fr auto;
    gap: 3px 12px;
  }

  .info span {
    color: var(--muted);
  }

  .info b {
    font-weight: 500;
    text-align: right;
  }

  .head {
    justify-content: space-between;
  }

  input[type='search'] {
    width: 100%;
    margin-bottom: 6px;
  }

  ul {
    list-style: none;
    margin: 0;
    padding: 0;
  }

  li {
    display: flex;
    align-items: center;
    border-radius: 4px;
  }

  li.sel {
    background: rgb(77 163 255 / 0.15);
  }

  li.hidden .name {
    opacity: 0.45;
  }

  .name {
    flex: 1;
    text-align: left;
    overflow: hidden;
    text-overflow: ellipsis;
    padding: 3px 4px;
  }

  .eye {
    padding: 2px 6px;
    color: var(--muted);
  }

  .icon {
    display: inline-block;
    width: 16px;
    color: var(--muted);
  }

  .icon.skinned {
    color: #c58cff;
  }

  .icon.mesh {
    color: var(--accent);
  }

  .trs {
    display: grid;
    grid-template-columns: 72px repeat(3, minmax(0, 1fr));
    gap: 4px;
    align-items: center;
    margin-bottom: 4px;
  }

  .trs input {
    width: 100%;
    min-width: 0;
    font-variant-numeric: tabular-nums;
  }

  .transform h3 {
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }
</style>
