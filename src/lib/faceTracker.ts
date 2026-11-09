// The face tracker: MediaPipe's Face Landmarker, run in the app's own page (WebAssembly, on the GPU
// through WebGL where it can). Only the numbers it reads go anywhere; the camera's frames and the
// photo stay in the page. Loaded the first time a face is asked for: the module, its 13 MB of
// WebAssembly and the 3.7 MB model (public/models/face_landmarker.task, float16 v1) are not read before,
// nor the figure's measured units the points are fitted with (public/models/face_units.json, faceFit.ts).

import type { FaceLandmarker, FaceLandmarkerResult } from '@mediapipe/tasks-vision'
import wasmLoaderUrl from '@mediapipe/tasks-vision/vision_wasm_internal.js?url'
import wasmBinaryUrl from '@mediapipe/tasks-vision/vision_wasm_internal.wasm?url'
import { headAngles, shapesOf, type HeadAngles, type Shapes } from './faceCapture'
import { mouthDarkShare, type FaceUnits, type TrackedPoint } from './faceFit'

/**
 * A face as the tracker read it: its network's expression values, its head's turn (null when the
 * matrix is missing), its 478 points over the image's size, and how much of the gap between its lips
 * is the mouth's dark inside (null when the image couldn't be sampled).
 */
export interface FaceReading {
  shapes: Shapes
  head: HeadAngles | null
  points: TrackedPoint[]
  width: number
  height: number
  darkShare: number | null
}

let made: Promise<FaceLandmarker> | null = null
// the landmarker once made: a video frame's callback reads with it and can't wait
let ready: FaceLandmarker | null = null
let mode: 'IMAGE' | 'VIDEO' = 'VIDEO'
let lastAt = 0
let units: Promise<FaceUnits | null> | null = null

const absolute = (url: string) => new URL(url, location.href).href

function landmarker(): Promise<FaceLandmarker> {
  made ??= (async () => {
    const { FaceLandmarker } = await import('@mediapipe/tasks-vision')
    const fileset = { wasmLoaderPath: absolute(wasmLoaderUrl), wasmBinaryPath: absolute(wasmBinaryUrl) }
    const options = (delegate: 'GPU' | 'CPU') => ({
      baseOptions: { modelAssetPath: absolute(`${import.meta.env.BASE_URL}models/face_landmarker.task`), delegate },
      runningMode: mode,
      numFaces: 1,
      outputFaceBlendshapes: true,
      outputFacialTransformationMatrixes: true,
    })
    let lm: FaceLandmarker
    try {
      lm = await FaceLandmarker.createFromOptions(fileset, options('GPU'))
    } catch {
      // no WebGL 2 for it: the CPU is slower, but reads the same
      lm = await FaceLandmarker.createFromOptions(fileset, options('CPU'))
    }
    ready = lm
    return lm
  })()
  made.catch(() => (made = null))
  return made
}

/** The figure's units as the points see them, or null when the file can't be read (the network's values alone then). */
export function faceUnits(): Promise<FaceUnits | null> {
  units ??= fetch(absolute(`${import.meta.env.BASE_URL}models/face_units.json`))
    .then((r) => (r.ok ? (r.json() as Promise<FaceUnits>) : null))
    .then((u) => (u?.version === 1 ? u : null))
    .catch(() => null)
  return units
}

async function inMode(want: 'IMAGE' | 'VIDEO'): Promise<FaceLandmarker> {
  const lm = await landmarker()
  if (mode !== want) {
    await lm.setOptions({ runningMode: want })
    mode = want
  }
  return lm
}

// the mouth, drawn small to read its brightness
let mouth: OffscreenCanvas | null = null
const MOUTH_POINTS = [0, 17, 61, 291, 13, 14, 37, 267, 84, 314]
const MOUTH_WIDTH = 96

/** How much of the lips' gap is the mouth's dark inside: the mouth's box drawn small, sampled along it. */
function darkShareOf(image: CanvasImageSource, points: TrackedPoint[], width: number, height: number): number | null {
  try {
    let [x0, y0, x1, y1] = [Infinity, Infinity, -Infinity, -Infinity]
    for (const i of MOUTH_POINTS) {
      x0 = Math.min(x0, points[i].x * width)
      x1 = Math.max(x1, points[i].x * width)
      y0 = Math.min(y0, points[i].y * height)
      y1 = Math.max(y1, points[i].y * height)
    }
    const pad = 0.15 * (x1 - x0)
    x0 = Math.max(0, Math.floor(x0 - pad))
    y0 = Math.max(0, Math.floor(y0 - pad))
    x1 = Math.min(width, Math.ceil(x1 + pad))
    y1 = Math.min(height, Math.ceil(y1 + pad))
    if (x1 - x0 < 4 || y1 - y0 < 4) return null
    const scale = Math.min(1, MOUTH_WIDTH / (x1 - x0))
    const w = Math.max(1, Math.round((x1 - x0) * scale))
    const h = Math.max(1, Math.round((y1 - y0) * scale))
    mouth ??= new OffscreenCanvas(w, h)
    if (mouth.width !== w || mouth.height !== h) {
      mouth.width = w
      mouth.height = h
    }
    const ctx = mouth.getContext('2d', { willReadFrequently: true })
    if (!ctx) return null
    ctx.drawImage(image, x0, y0, x1 - x0, y1 - y0, 0, 0, w, h)
    const data = ctx.getImageData(0, 0, w, h).data
    const lum = (x: number, y: number) => {
      const px = Math.min(w - 1, Math.max(0, Math.floor((x - x0) * scale)))
      const py = Math.min(h - 1, Math.max(0, Math.floor((y - y0) * scale)))
      const k = (py * w + px) * 4
      return (0.2126 * data[k] + 0.7152 * data[k + 1] + 0.0722 * data[k + 2]) / 255
    }
    return mouthDarkShare(points, width, height, lum)
  } catch {
    return null
  }
}

function readingOf(r: FaceLandmarkerResult, image: CanvasImageSource, width: number, height: number): FaceReading | null {
  const categories = r.faceBlendshapes?.[0]?.categories
  const points = r.faceLandmarks?.[0]
  if (!categories?.length || !points?.length) return null
  const m = r.facialTransformationMatrixes?.[0]?.data
  return { shapes: shapesOf(categories), head: m ? headAngles(m) : null, points, width, height, darkShare: darkShareOf(image, points, width, height) }
}

/** The face in a still image, or null when it finds none. */
export async function readImage(image: ImageBitmap): Promise<FaceReading | null> {
  return readingOf((await inMode('IMAGE')).detect(image), image, image.width, image.height)
}

/** Readies the tracker for a video's frames: loads it the first time. */
export async function startVideo(): Promise<void> {
  await inMode('VIDEO')
}

/** The face in the video's current frame, or null. After startVideo(), once a new frame shows. */
export function readFrame(video: HTMLVideoElement): FaceReading | null {
  if (!ready || mode !== 'VIDEO') return null
  // the tracker wants each frame's time later than the last one's
  const at = Math.max(performance.now(), lastAt + 1)
  lastAt = at
  return readingOf(ready.detectForVideo(video, at), video, video.videoWidth, video.videoHeight)
}
