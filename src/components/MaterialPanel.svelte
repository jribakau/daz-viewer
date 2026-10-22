<script lang="ts">
  import * as THREE from 'three/webgpu'
  import { app } from '../lib/state/app.svelte'
  import { edits } from '../lib/state/edits'
  import Slider from './Slider.svelte'
  import { isSkin, readSkin, writeSkin, createSkinMaterial, type SkinParams } from '../lib/materials/skin'
  import { materialTextures } from '../lib/viewer/Textures'
  import { shadowKey } from '../lib/viewer/shadows'
  import { surfaceOf } from '../lib/materials/surface'
  import { inspectorValues, recordEdits } from '../lib/materials/edits'

  type PM = THREE.MeshPhysicalMaterial

  let tick = $state(0)
  let pickedUuid = $state<string | null>(null)
  let allSkin = $state(true)

  const materials = $derived.by(() => {
    void app.version
    const set = new Map<string, THREE.Material>()
    app.model?.root.traverse((o) => {
      const mesh = o as THREE.Mesh
      if (!mesh.isMesh) return
      ;(Array.isArray(mesh.material) ? mesh.material : [mesh.material]).forEach((m) => m && set.set(m.uuid, m))
    })
    return [...set.values()].sort((a, b) => a.name.localeCompare(b.name))
  })

  const selectedMats = $derived.by(() => {
    const mesh = app.selected
    if (!mesh) return [] as THREE.Material[]
    return Array.isArray(mesh.material) ? mesh.material : [mesh.material]
  })

  // selecting a mesh in the viewport picks its first material
  $effect(() => {
    const first = selectedMats[0]
    if (first) pickedUuid = first.uuid
  })

  const mat = $derived.by(() => {
    void tick
    return (materials.find((m) => m.uuid === pickedUuid) ?? null) as PM | null
  })

  const skin = $derived.by(() => {
    void tick
    return mat && isSkin(mat) ? readSkin(mat) : null
  })

  function targets(): THREE.Material[] {
    if (!mat) return []
    if (allSkin && isSkin(mat)) return materials.filter(isSkin)
    return [mat]
  }

  // the real-time material is edited directly; a DAZ surface records the change too, so the
  // RTX material and the GLB export (both derived from the surface) follow
  function edit(fn: (m: PM) => void, needsUpdate = false) {
    let shadows = false
    for (const m of targets() as PM[]) {
      const before = surfaceOf(m) ? inspectorValues(m) : null
      const cast = shadowKey(m)
      fn(m)
      if (shadowKey(m) !== cast) shadows = true
      if (before) recordEdits(m, before, inspectorValues(m))
      if (needsUpdate) m.needsUpdate = true
    }
    tick++
    app.viewer?.materialsChanged({ shadows })
    edits.emit({ type: 'material', materials: targets(), shadows })
  }

  function editSkin(p: Partial<SkinParams>) {
    for (const m of targets()) if (isSkin(m)) writeSkin(m, p)
    tick++
    edits.emit({ type: 'material', materials: targets(), shadows: false })
  }

  function replaceMaterial(from: THREE.Material, to: THREE.Material) {
    app.model?.root.traverse((o) => {
      const mesh = o as THREE.Mesh
      if (!mesh.isMesh) return
      if (Array.isArray(mesh.material)) mesh.material = mesh.material.map((m) => (m === from ? to : m))
      else if (mesh.material === from) mesh.material = to
    })
  }

  function makeSkin() {
    if (!mat || isSkin(mat)) return
    const s = createSkinMaterial(mat)
    replaceMaterial(mat, s)
    pickedUuid = s.uuid
    app.bump()
    edits.emit({ type: 'structure' })
    app.viewer?.invalidateGeometry()
  }

  const hex = (c: THREE.Color) => `#${c.getHexString()}`
  const texList = $derived(mat ? materialTextures(mat).map((t) => t.name || (t.image as { src?: string })?.src?.split('/').pop() || 'texture') : [])
</script>

{#if !app.model}
  <div class="empty">No model loaded.</div>
{:else}
  <div class="section">
    <h3>Material</h3>
    <select bind:value={pickedUuid}>
      <option value={null}>Choose a material…</option>
      {#each materials as m (m.uuid)}
        <option value={m.uuid}>{m.name || '(unnamed)'}{isSkin(m) ? ' · skin' : ''}</option>
      {/each}
    </select>
    {#if selectedMats.length > 1}
      <p class="muted small">Selected mesh uses {selectedMats.length} materials.</p>
    {/if}
  </div>

  {#if mat}
    {#key mat.uuid + ':' + tick}
      <div class="section">
        <h3>Surface</h3>
        <label class="field"
          ><span>Base color</span>
          <input type="color" value={hex(mat.color)} oninput={(e) => edit((m) => m.color.set(e.currentTarget.value))} />
          <span></span>
        </label>
        <Slider label="Roughness" value={mat.roughness} oninput={(v) => edit((m) => (m.roughness = v))} />
        <Slider label="Metalness" value={mat.metalness} oninput={(v) => edit((m) => (m.metalness = v))} />
        {#if mat.normalMap}
          <Slider label="Normal strength" value={mat.normalScale.x} max={3} oninput={(v) => edit((m) => m.normalScale.set(v, v))} />
        {/if}
        {#if mat.bumpMap}
          <Slider label="Bump strength" value={mat.bumpScale} max={5} oninput={(v) => edit((m) => (m.bumpScale = v))} />
        {/if}
        <Slider label="Opacity" value={mat.opacity} oninput={(v) => edit((m) => (m.opacity = v))} />
        <label class="field"
          ><span>Alpha mode</span>
          <select
            value={mat.alphaHash ? 'hash' : mat.transparent ? 'blend' : mat.alphaTest > 0 ? 'cutout' : 'opaque'}
            onchange={(e) => {
              const v = e.currentTarget.value
              edit((m) => {
                m.alphaHash = v === 'hash'
                m.transparent = v === 'blend'
                m.alphaTest = v === 'cutout' ? 0.5 : 0
                m.depthWrite = v !== 'blend'
              }, true)
            }}
          >
            <option value="opaque">Opaque</option>
            <option value="cutout">Cutout</option>
            <option value="hash">Hashed (hair)</option>
            <option value="blend">Blend</option>
          </select>
          <span></span>
        </label>
        <label class="field"
          ><span>Double sided</span>
          <input type="checkbox" checked={mat.side === THREE.DoubleSide} onchange={(e) => edit((m) => (m.side = e.currentTarget.checked ? THREE.DoubleSide : THREE.FrontSide), true)} />
          <span></span>
        </label>
      </div>

      {#if mat.isMeshPhysicalMaterial}
        <div class="section">
          <h3>Physical</h3>
          <Slider label="Specular" value={mat.specularIntensity} oninput={(v) => edit((m) => (m.specularIntensity = v))} />
          <Slider label="Clearcoat" value={mat.clearcoat} oninput={(v) => edit((m) => (m.clearcoat = v))} onchange={() => edit(() => {}, true)} />
          {#if mat.clearcoat > 0}
            <Slider label="Coat roughness" value={mat.clearcoatRoughness} oninput={(v) => edit((m) => (m.clearcoatRoughness = v))} />
          {/if}
          <Slider label="Sheen" value={mat.sheen} oninput={(v) => edit((m) => (m.sheen = v))} onchange={() => edit(() => {}, true)} />
          <Slider label="Transmission" value={mat.transmission} oninput={(v) => edit((m) => (m.transmission = v))} onchange={() => edit(() => {}, true)} />
          {#if mat.transmission > 0}
            <Slider label="IOR" value={mat.ior} min={1} max={2.4} oninput={(v) => edit((m) => (m.ior = v))} />
          {/if}
          <label class="field"
            ><span>Emissive</span>
            <input type="color" value={hex(mat.emissive)} oninput={(e) => edit((m) => m.emissive.set(e.currentTarget.value))} />
            <span></span>
          </label>
          <Slider label="Emissive power" value={mat.emissiveIntensity} max={20} step={0.1} digits={1} oninput={(v) => edit((m) => (m.emissiveIntensity = v))} />
        </div>
      {/if}

      {#if skin}
        <div class="section">
          <h3>Subsurface (real-time)</h3>
          <label class="row muted small"><input type="checkbox" bind:checked={allSkin} /> Edit all skin materials together</label>
          <label class="field"
            ><span>Scatter color</span>
            <input type="color" value={skin.sssColor} oninput={(e) => editSkin({ sssColor: e.currentTarget.value })} />
            <span></span>
          </label>
          <Slider label="Strength" value={skin.sssScale} max={12} step={0.1} digits={1} oninput={(v) => editSkin({ sssScale: v })} />
          <Slider label="Falloff power" value={skin.sssPower} min={0.5} max={8} step={0.1} digits={1} oninput={(v) => editSkin({ sssPower: v })} />
          <Slider label="Distortion" value={skin.sssDistortion} max={1} oninput={(v) => editSkin({ sssDistortion: v })} />
          <Slider label="Ambient" value={skin.sssAmbient} max={0.5} oninput={(v) => editSkin({ sssAmbient: v })} />
          <Slider label="Light tint" value={skin.sssAttenuation} max={2} oninput={(v) => editSkin({ sssAttenuation: v })} />
          <p class="muted small">Scattering is a real-time effect. The path tracers render skin from its base values.</p>
        </div>
      {:else if !surfaceOf(mat)}
        <div class="section">
          <button onclick={makeSkin}>Convert to skin material</button>
        </div>
      {/if}

      {#if texList.length}
        <div class="section">
          <h3>Textures</h3>
          <ul class="tex">
            {#each texList as t, i (i)}<li>{t}</li>{/each}
          </ul>
        </div>
      {/if}
    {/key}
  {/if}
{/if}

<style>
  select {
    width: 100%;
  }

  .field select {
    width: auto;
  }

  .small {
    font-size: 11px;
    margin: 6px 0;
  }

  .tex {
    margin: 0;
    padding-left: 16px;
    color: var(--muted);
    font-size: 11px;
    word-break: break-all;
  }
</style>
