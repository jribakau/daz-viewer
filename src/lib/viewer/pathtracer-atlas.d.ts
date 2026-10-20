// The path tracer's texture atlas, imported from the package source (it isn't in the typed entry).
declare module 'three-gpu-pathtracer/src/webgpu/AtlasTexture.js' {
  import type * as THREE from 'three/webgpu'
  export class AtlasTexture {
    readonly width: number
    readonly height: number
    readonly pageCount: number
    setTextures(renderer: THREE.WebGPURenderer, textures: THREE.Texture[]): void
  }
}
