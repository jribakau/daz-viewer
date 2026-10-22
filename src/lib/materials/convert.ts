// Every material ends up as MeshStandardMaterial / MeshPhysicalMaterial (or a node material
// subclass of them): that's what the path tracer reads, and what the inspector edits.

import * as THREE from 'three/webgpu'

type LegacyMaterial = THREE.MeshPhongMaterial & THREE.MeshLambertMaterial & THREE.MeshBasicMaterial

const COPY_TEXTURES = ['map', 'normalMap', 'bumpMap', 'emissiveMap', 'alphaMap', 'aoMap', 'lightMap', 'displacementMap'] as const

export function isPbr(m: THREE.Material): m is THREE.MeshStandardMaterial {
  return (m as THREE.MeshStandardMaterial).isMeshStandardMaterial === true || 'roughness' in m
}

/** Converts Phong / Lambert / Basic / Toon materials to MeshPhysicalMaterial. PBR materials pass through. */
export function toPhysical(src: THREE.Material): THREE.MeshStandardMaterial {
  if (isPbr(src)) return src as THREE.MeshStandardMaterial
  const s = src as LegacyMaterial
  const m = new THREE.MeshPhysicalMaterial()
  m.name = s.name
  m.userData = { ...s.userData, convertedFrom: s.type }
  if (s.color) m.color.copy(s.color)
  if (s.emissive) m.emissive.copy(s.emissive)
  if (s.emissiveIntensity !== undefined) m.emissiveIntensity = s.emissiveIntensity
  for (const key of COPY_TEXTURES) {
    const t = (s as unknown as Record<string, THREE.Texture | null>)[key]
    if (t) (m as unknown as Record<string, THREE.Texture | null>)[key] = t
  }
  if (s.normalScale) m.normalScale.copy(s.normalScale)
  if (s.bumpScale !== undefined) m.bumpScale = s.bumpScale
  m.opacity = s.opacity
  m.transparent = s.transparent
  m.alphaTest = s.alphaTest
  m.side = s.side
  m.vertexColors = s.vertexColors
  m.flatShading = !!s.flatShading
  m.depthWrite = s.depthWrite

  // Phong shininess (0..~100+) to roughness. Exporters rarely fill it meaningfully, so clamp
  // to a believable dielectric range and let presets / the inspector do the rest.
  const shininess = s.shininess ?? 30
  m.roughness = THREE.MathUtils.clamp(1 - Math.sqrt(Math.min(shininess, 100) / 100), 0.25, 0.9)
  m.metalness = 0
  if (s.specularMap) m.roughnessMap = null
  // pure black emissive with a map that was really a diffuse fallback is common in FBX; leave as is
  return m
}

/** Replaces non-PBR materials across a hierarchy, sharing conversions between meshes. */
export function convertMaterials(root: THREE.Object3D) {
  const cache = new Map<THREE.Material, THREE.MeshStandardMaterial>()
  const conv = (m: THREE.Material) => {
    let out = cache.get(m)
    if (!out) {
      out = toPhysical(m)
      cache.set(m, out)
      if (out !== m) m.dispose()
    }
    return out
  }
  root.traverse((o) => {
    const mesh = o as THREE.Mesh
    if (!mesh.isMesh || !mesh.material) return
    mesh.material = Array.isArray(mesh.material) ? mesh.material.map(conv) : conv(mesh.material)
  })
}

/** Colour textures must be sRGB; data textures linear. FBX/OBJ loaders don't always tag them. */
export function fixColorSpaces(root: THREE.Object3D) {
  root.traverse((o) => {
    const mesh = o as THREE.Mesh
    if (!mesh.isMesh) return
    const mats = Array.isArray(mesh.material) ? mesh.material : [mesh.material]
    for (const m of mats as THREE.MeshPhysicalMaterial[]) {
      if (!m) continue
      for (const key of ['map', 'emissiveMap', 'sheenColorMap', 'specularColorMap'] as const) {
        const t = m[key]
        if (t && t.colorSpace !== THREE.SRGBColorSpace) {
          t.colorSpace = THREE.SRGBColorSpace
          // one still loading is uploaded with it when its image arrives; marked now, three
          // would try to upload the image it doesn't have yet
          if (t.image) t.needsUpdate = true
        }
      }
      for (const key of ['normalMap', 'bumpMap', 'roughnessMap', 'metalnessMap', 'alphaMap', 'aoMap'] as const) {
        const t = m[key]
        if (t && t.colorSpace === THREE.SRGBColorSpace) {
          t.colorSpace = THREE.NoColorSpace
          if (t.image) t.needsUpdate = true
        }
      }
      for (const t of [m.map, m.normalMap, m.roughnessMap, m.bumpMap, m.alphaMap]) if (t) t.anisotropy = 8
    }
  })
}
