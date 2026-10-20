import { GLTFLoader } from 'three/addons/loaders/GLTFLoader.js'
import { DRACOLoader } from 'three/addons/loaders/DRACOLoader.js'
import { KTX2Loader } from 'three/addons/loaders/KTX2Loader.js'
import { MeshoptDecoder } from 'three/addons/libs/meshopt_decoder.module.js'
import type { LoadRequest, RawLoad } from './index'
import type { LoadContext } from '../viewer/Textures'

let draco: DRACOLoader | null = null
let ktx2: KTX2Loader | null = null

export async function loadGltf(req: LoadRequest, ctx: LoadContext): Promise<RawLoad> {
  const base = document.baseURI
  draco ??= new DRACOLoader().setDecoderPath(new URL('vendor/draco/', base).href)
  if (!ktx2) {
    ktx2 = new KTX2Loader().setTranscoderPath(new URL('vendor/basis/', base).href)
    ktx2.detectSupport(req.renderer)
  }
  const loader = new GLTFLoader(ctx.manager).setDRACOLoader(draco).setKTX2Loader(ktx2).setMeshoptDecoder(MeshoptDecoder)
  const gltf = await loader.loadAsync(req.source.url(req.rel))
  const root = gltf.scene ?? gltf.scenes[0]
  return { root, animations: gltf.animations ?? [] }
}
