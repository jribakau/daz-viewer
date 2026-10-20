// FBX, mostly for DAZ Studio exports. Texture paths in those files are absolute paths on the
// machine that exported them; the load context's URL modifier finds them by name instead.

import * as THREE from 'three/webgpu'
import { FBXLoader } from 'three/addons/loaders/FBXLoader.js'
import type { LoadRequest, RawLoad } from './index'
import { baseUrlFor } from './index'
import type { LoadContext } from '../viewer/Textures'

export async function loadFbx(req: LoadRequest, ctx: LoadContext): Promise<RawLoad> {
  const url = req.source.url(req.rel)
  const res = await fetch(url)
  if (!res.ok) throw new Error(`Could not read ${req.rel} (${res.status})`)
  const buffer = await res.arrayBuffer()
  req.onProgress?.('Parsing FBX')
  // let the progress message paint before the synchronous parse blocks the thread
  await new Promise((r) => setTimeout(r, 30))
  const loader = new FBXLoader(ctx.manager)
  const root = loader.parse(buffer, baseUrlFor(req.source, req.rel)) as THREE.Group
  const animations = (root.animations ?? []).filter((c) => c.tracks.length > 0 && c.duration > 0)

  // FBXLoader names the take "Take 001" and DAZ adds an empty default take; drop zero-length ones.
  root.animations = []

  // DAZ exports put opacity cutouts in `alphaMap` but keep `transparent` false; the presets
  // handle the known surfaces, this catches the rest (props, clothing).
  root.traverse((o) => {
    const mesh = o as THREE.Mesh
    if (!mesh.isMesh) return
    for (const m of (Array.isArray(mesh.material) ? mesh.material : [mesh.material]) as THREE.MeshPhongMaterial[]) {
      if (m?.alphaMap && !m.transparent && m.alphaTest === 0) m.alphaTest = 0.35
    }
  })
  return { root, animations }
}
