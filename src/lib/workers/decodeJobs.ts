// Image decodes three does in JavaScript, run in workers: HDR and EXR environments (seconds for an
// 8K one) and TIFF, which browsers can't decode (DAZ ships many normal and bump maps as TIFF). The
// page builds the texture from what comes back (decode.ts).

import type { DataTextureLoaderTexData } from 'three'
import { HDRLoader } from 'three/addons/loaders/HDRLoader.js'
import { EXRLoader } from 'three/addons/loaders/EXRLoader.js'
import { TIFFLoader } from 'three/addons/loaders/TIFFLoader.js'

export type EnvironmentKind = 'hdr' | 'exr'

/** An environment image as three's loader parses it: pixels and texture settings, no texture. */
function environment({ bytes, kind }: { bytes: ArrayBuffer; kind: EnvironmentKind }): DataTextureLoaderTexData {
  return (kind === 'exr' ? new EXRLoader() : new HDRLoader()).parse(bytes)
}

/** A TIFF as an ImageBitmap no larger than `maxSize` on its long edge. */
async function tiff({ bytes, maxSize }: { bytes: ArrayBuffer; maxSize: number }): Promise<ImageBitmap> {
  const { width, height, data } = new TIFFLoader().parse(bytes)
  if (!data || !width || !height) throw new Error('empty TIFF')
  const pixels = new Uint8ClampedArray(data.buffer as ArrayBuffer, data.byteOffset, data.byteLength)
  const s = Math.min(1, maxSize / Math.max(width, height))
  return createImageBitmap(new ImageData(pixels, width, height), {
    premultiplyAlpha: 'none',
    ...(s < 1 ? { resizeWidth: Math.max(1, Math.round(width * s)), resizeHeight: Math.max(1, Math.round(height * s)), resizeQuality: 'high' as const } : {}),
  })
}

export const decodeJobs = { environment, tiff }
export type DecodeJobs = typeof decodeJobs
