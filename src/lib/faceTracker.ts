// The face tracker: MediaPipe's Face Landmarker, run in the app's own page (WebAssembly, on the GPU
// through WebGL where it can). Only the numbers it reads go anywhere; the camera's frames and the
// photo stay in the page. Loaded the first time a face is asked for: the module, its 13 MB of
// WebAssembly and the 3.7 MB model (public/models/face_landmarker.task, float16 v1) are not read before.

import type { FaceLandmarker, FaceLandmarkerResult } from '@mediapipe/tasks-vision'
import wasmLoaderUrl from '@mediapipe/tasks-vision/vision_wasm_internal.js?url'
import wasmBinaryUrl from '@mediapipe/tasks-vision/vision_wasm_internal.wasm?url'
import { headAngles, shapesOf, type HeadAngles, type Shapes } from './faceCapture'

/** A face as the tracker read it: its expression values and its head's turn (null when the matrix is missing). */
export interface FaceReading {
  shapes: Shapes
  head: HeadAngles | null
}

let made: Promise<FaceLandmarker> | null = null
// the landmarker once made: a video frame's callback reads with it and can't wait
let ready: FaceLandmarker | null = null
let mode: 'IMAGE' | 'VIDEO' = 'VIDEO'
let lastAt = 0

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

async function inMode(want: 'IMAGE' | 'VIDEO'): Promise<FaceLandmarker> {
  const lm = await landmarker()
  if (mode !== want) {
    await lm.setOptions({ runningMode: want })
    mode = want
  }
  return lm
}

function readingOf(r: FaceLandmarkerResult): FaceReading | null {
  const categories = r.faceBlendshapes?.[0]?.categories
  if (!categories?.length) return null
  const m = r.facialTransformationMatrixes?.[0]?.data
  return { shapes: shapesOf(categories), head: m ? headAngles(m) : null }
}

/** The face in a still image, or null when it finds none. */
export async function readImage(image: ImageBitmap | HTMLImageElement): Promise<FaceReading | null> {
  return readingOf((await inMode('IMAGE')).detect(image))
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
  return readingOf(ready.detectForVideo(video, at))
}
