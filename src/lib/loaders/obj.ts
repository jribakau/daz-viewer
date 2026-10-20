import { OBJLoader } from 'three/addons/loaders/OBJLoader.js'
import { MTLLoader } from 'three/addons/loaders/MTLLoader.js'
import type { LoadRequest, RawLoad } from './index'
import { baseUrlFor } from './index'
import type { LoadContext } from '../viewer/Textures'

export async function loadObj(req: LoadRequest, ctx: LoadContext): Promise<RawLoad> {
  const res = await fetch(req.source.url(req.rel))
  if (!res.ok) throw new Error(`Could not read ${req.rel} (${res.status})`)
  const text = await res.text()
  const base = baseUrlFor(req.source, req.rel)

  // first pass only to learn the material library names
  const libs = [...text.matchAll(/^mtllib\s+(.+)$/gm)].map((m) => m[1].trim())
  const loader = new OBJLoader(ctx.manager)
  for (const lib of libs) {
    try {
      const mtl = new MTLLoader(ctx.manager)
      mtl.setResourcePath(base)
      const creator = await mtl.loadAsync(base + lib.split('/').map(encodeURIComponent).join('/'))
      creator.preload()
      loader.setMaterials(creator)
      break
    } catch {
      ctx.warnings.push(`Missing material library: ${lib}`)
    }
  }
  const root = loader.parse(text)
  return { root, animations: [] }
}
