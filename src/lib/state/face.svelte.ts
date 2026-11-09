// Face capture: a photo's face or the camera's, put on a figure's face dials and head (Pose › Face
// capture, docs/face-capture.md). The mapping is faceCapture.ts, the tracker faceTracker.ts. It lives
// here, not in the panel, so a camera keeps driving the face while another tab is open.
//
// What it sends goes as the sliders' edits do (morph.set, pose.set, once a frame, each after the last
// one's answer), under one gesture: a photo, or a camera from start to stop, is one step of the history.

import { app } from './app.svelte'
import { native } from './native.svelte'
import { frameBatch } from '../frameBatch'
import {
  angleOver,
  faceRigOf,
  faceValues,
  headBones,
  headPose,
  mirrorAngles,
  mirrorShapes,
  overNeutral,
  ReachRecorder,
  restingFace,
  Smoother,
  strongest,
  type FaceRig,
  type FaceSettings,
  type HeadAngles,
  type PoseBone,
} from '../faceCapture'
// small: MediaPipe itself loads the first time a face is read
import { readFrame, readImage, startVideo, type FaceReading } from '../faceTracker'

/** The renderer protocol that keeps a gesture of dials and a head turn one step (fv_journal.cpp). */
const GESTURE_PROTOCOL = 54
/** How long Calibrate range watches the person's biggest faces. */
const CALIBRATION_SECONDS = 10

interface Target {
  figure: string
  rig: FaceRig
  bones: Record<string, PoseBone>
}

/** A figure's face: what it can be driven by, or why it can't. */
export function faceOf(figure: string | null): { rig: FaceRig | null; bones: Record<string, PoseBone> } {
  const channels = native.propTopic<{ channels?: Record<string, unknown> }>('morphs/', figure)?.channels
  const bones = native.propTopic<{ bones?: Record<string, PoseBone> }>('pose/', figure)?.bones ?? {}
  return { rig: channels ? faceRigOf(Object.keys(channels)) : null, bones }
}

const message = (e: unknown) => (e instanceof Error ? e.message : String(e))

function cameraError(e: unknown): string {
  const name = (e as { name?: string })?.name
  if (name === 'NotAllowedError') return 'The camera was not allowed: allow it when Windows or the app asks, or in Windows Settings › Privacy › Camera.'
  if (name === 'NotFoundError' || name === 'OverconstrainedError') return 'No camera was found.'
  if (name === 'NotReadableError') return 'The camera is in use by another app.'
  return `The camera did not start: ${message(e)}`
}

class FaceCapture {
  /** The camera drives the face. */
  live = $state(false)
  /** The tracker or the camera is starting, or a photo is being read. */
  busy = $state(false)
  /** What happened last: what a photo read, why it stopped. */
  status = $state('')
  /** A face in the camera's frame just now. */
  seen = $state(false)
  /** The camera's stream, for the panel's preview. */
  stream = $state.raw<MediaStream | null>(null)
  /** The figure the camera drives. */
  figure = $state<string | null>(null)
  /** Seconds left of Calibrate range, 0 when not calibrating. */
  calibrating = $state(0)

  #target: Target | null = null
  #gesture: { id: string; label: string } | null = null
  #video: HTMLVideoElement | null = null
  #frame = 0
  #lastTime = -1
  #lastRaw: FaceReading | null = null
  #reach: ReachRecorder | null = null
  #countdown: ReturnType<typeof setInterval> | undefined
  #shapes = new Smoother(0.5, 3)
  #head = new Smoother(0.5, 0.05)

  #morphs = frameBatch<number>((latest) => {
    const t = this.#target
    if (!t) return
    return native.cmd('morph.set', { figure: t.figure, values: Object.fromEntries(latest), gesture: this.#gesture }).catch((e) => this.#failed(e))
  })
  #pose = frameBatch<number>((latest) => {
    const t = this.#target
    if (!t) return
    return native.cmd('pose.set', { figure: t.figure, values: Object.fromEntries(latest), gesture: this.#gesture }).catch((e) => this.#failed(e))
  })

  get settings(): FaceSettings {
    return app.settings.face
  }

  set(patch: Partial<FaceSettings>) {
    app.updateSettings({ face: { ...app.settings.face, ...patch } })
  }

  /** Why nothing can be captured for this figure now, or null. */
  blocked(figure: string | null): string | null {
    if (!figure) return 'Select a DAZ figure.'
    if (native.protocol !== null && native.protocol < GESTURE_PROTOCOL) return 'The renderer is older than the app: close the app and run pnpm renderer:build.'
    if (!faceOf(figure).rig) return "This figure has no face dials face capture knows: Genesis 3, 8, 8.1 and 9 have them."
    return null
  }

  #targetFor(figure: string | null): Target | null {
    const why = this.blocked(figure)
    if (why) {
      this.status = why
      return null
    }
    const { rig, bones } = faceOf(figure)
    return { figure: figure!, rig: rig!, bones }
  }

  #newGesture(label: string) {
    this.#gesture = { id: `face-${Date.now()}-${Math.random().toString(36).slice(2, 8)}`, label }
  }

  /** The face values for a reading, sent: smoothed and over the neutral face while the camera runs. */
  #apply(r: FaceReading, live: boolean, t: number) {
    const target = this.#target
    if (!target) return
    const s = this.settings
    let shapes = r.shapes
    let head: HeadAngles | null = r.head
    // the person's own face: their resting one and their reach (a photo is someone else's)
    if (live) shapes = overNeutral(shapes, s.neutral?.shapes ?? null, s.reach)
    if (live && head && s.neutral) head = angleOver(head, s.neutral.head)
    if (s.mirror) {
      shapes = mirrorShapes(shapes)
      if (head) head = mirrorAngles(head)
    }
    if (live) {
      this.#shapes.smoothing = this.#head.smoothing = s.smoothing
      shapes = this.#shapes.filter(shapes, t)
      if (head) head = this.#head.filter({ ...head }, t) as unknown as HeadAngles
    }
    for (const [dial, v] of Object.entries(faceValues(target.rig, shapes, { strength: s.strength, gaze: s.gaze }))) this.#morphs.push(dial, v)
    if (s.head && head) for (const [key, v] of Object.entries(headPose(head, target.bones))) this.#pose.push(key, v)
  }

  /** A photo's face onto the figure, as one step of the history. */
  async fromImage(figure: string | null, file: Blob) {
    if (this.live || this.busy) return
    const target = this.#targetFor(figure)
    if (!target) return
    this.busy = true
    this.status = 'Reading the face…'
    try {
      const bitmap = await createImageBitmap(file)
      let r: FaceReading | null
      try {
        r = await readImage(bitmap)
      } finally {
        bitmap.close()
      }
      if (!r) {
        this.status = 'No face was found in that image.'
        return
      }
      this.#target = target
      this.#newGesture('Face from a photo')
      this.#apply(r, false, 0)
      this.#morphs.flush()
      this.#pose.flush()
      const read = strongest(r.shapes)
      this.status = read ? `Read ${read}.` : 'Read a resting face.'
    } catch (e) {
      this.status = `The image could not be read: ${message(e)}`
    } finally {
      this.#target = null
      this.busy = false
    }
  }

  /** The camera drives the figure's face until stop(). */
  async start(figure: string | null) {
    if (this.live || this.busy) return
    const target = this.#targetFor(figure)
    if (!target) return
    this.busy = true
    this.status = 'Starting the camera…'
    let camera = true
    try {
      // the tracker reads the face as a 256-pixel square: a face that fills more of a sharper frame reads
      // finer, and more frames a second catch a brief expression (what the camera can give)
      const stream = await navigator.mediaDevices.getUserMedia({
        video: { width: { ideal: 1280 }, height: { ideal: 720 }, frameRate: { ideal: 60 }, facingMode: 'user' },
        audio: false,
      })
      this.stream = stream
      const video = document.createElement('video')
      video.muted = true
      video.playsInline = true
      video.srcObject = stream
      await video.play()
      this.status = 'Loading the face tracker…'
      camera = false
      await startVideo()
      this.#video = video
      this.#target = target
      this.figure = target.figure
      this.#newGesture('Face capture')
      this.#shapes.reset()
      this.#head.reset()
      this.#lastTime = -1
      this.live = true
      this.status = ''
      this.#frame = requestAnimationFrame(() => this.#tick())
    } catch (e) {
      this.#release()
      this.status = camera ? cameraError(e) : `The face tracker did not load: ${message(e)}`
    } finally {
      this.busy = false
    }
  }

  // each new camera frame, read and sent; the frame batches send once a screen frame
  #tick() {
    if (!this.live || !this.#video) return
    const video = this.#video
    if (video.currentTime !== this.#lastTime && video.readyState >= 2) {
      this.#lastTime = video.currentTime
      try {
        const r = readFrame(video)
        if (this.seen !== !!r) this.seen = !!r
        if (r) {
          this.#lastRaw = r
          this.#reach?.add(r.shapes)
          this.#apply(r, true, performance.now() / 1000)
        }
      } catch (e) {
        this.#failed(e)
        return
      }
    }
    this.#frame = requestAnimationFrame(() => this.#tick())
  }

  /** The camera stops; the face stays as it was last. */
  stop(why = '') {
    if (!this.live && !this.stream) return
    this.#morphs.flush()
    this.#pose.flush()
    this.#release()
    this.status = why
  }

  #release() {
    cancelAnimationFrame(this.#frame)
    this.#endCalibration()
    this.live = false
    this.seen = false
    this.stream?.getTracks().forEach((t) => t.stop())
    this.stream = null
    if (this.#video) this.#video.srcObject = null
    this.#video = null
    this.#target = null
    this.figure = null
    this.#lastRaw = null
  }

  #failed(e: unknown) {
    if (this.live) this.stop(`Face capture stopped: ${message(e)}`)
    else this.status = message(e)
  }

  /** The face the camera sees now is the person's relaxed one: it reads as the figure's resting face. */
  setNeutral() {
    const r = this.#lastRaw
    if (!r) return
    this.set({ neutral: { shapes: { ...r.shapes }, head: r.head ? { ...r.head } : null } })
    this.#shapes.reset()
    this.#head.reset()
  }

  /**
   * For CALIBRATION_SECONDS the person makes their biggest faces; the most each value reaches is kept
   * (`reach`) and each value is stretched over it from then on. The face keeps driving the figure meanwhile.
   */
  calibrateRange() {
    if (!this.live || this.#reach) return
    this.#reach = new ReachRecorder()
    this.calibrating = CALIBRATION_SECONDS
    this.#countdown = setInterval(() => {
      this.calibrating--
      if (this.calibrating > 0) return
      const reach = this.#reach
      this.#endCalibration()
      // a camera that lost the face most of the time measured too little to keep
      if (reach && reach.frames >= 30) {
        this.set({ reach: reach.result() })
        this.#shapes.reset()
        this.status = ''
      } else this.status = 'The range was not kept: the camera saw too little of the face.'
    }, 1000)
  }

  #endCalibration() {
    clearInterval(this.#countdown)
    this.#reach = null
    this.calibrating = 0
  }

  /** The figure's face dials at rest and its head and neck straight, as one step. */
  clear(figure: string | null) {
    if (this.live) return
    const target = this.#targetFor(figure)
    if (!target) return
    const gesture = { id: `face-clear-${Date.now()}`, label: 'Clear the face' }
    native.cmd('morph.set', { figure: target.figure, values: restingFace(target.rig), gesture }).catch((e) => (this.status = message(e)))
    const { head, neck } = headBones(target.bones)
    const values: Record<string, number> = {}
    for (const id of [head, neck]) if (id) for (const axis of ['x', 'y', 'z']) if (target.bones[id].axes[`rotation/${axis}`]) values[`${id}/rotation/${axis}`] = 0
    if (Object.keys(values).length) native.cmd('pose.set', { figure: target.figure, values, gesture }).catch((e) => (this.status = message(e)))
    this.status = ''
  }
}

export const faceCapture = new FaceCapture()
