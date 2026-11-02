// The frame: an aspect ratio the view is composed for, what an export at that shape captures. The
// viewport either becomes that shape, with bars around it ("fit"), or keeps its own and shows the
// frame as a rectangle over a view zoomed out enough to hold it ("guide", the renderer's frameAspect
// in view.set). A lens's 35 mm spans the frame's long side, as fovForFocalLength has it.

export type FrameMode = 'fit' | 'guide'

export interface FrameOptions {
  /** Width over height; 0: no frame, the viewport's own shape. */
  aspect: number
  mode: FrameMode
}

export const defaultFrame: FrameOptions = { aspect: 0, mode: 'guide' }

export const FRAME_ASPECTS: { label: string; aspect: number; title: string }[] = [
  { label: '16:9', aspect: 16 / 9, title: 'Widescreen video' },
  { label: '3:2', aspect: 3 / 2, title: 'A 35 mm still, landscape' },
  { label: '4:3', aspect: 4 / 3, title: 'Most compact and phone cameras, landscape' },
  { label: '1:1', aspect: 1, title: 'Square' },
  { label: '4:5', aspect: 4 / 5, title: 'A portrait post' },
  { label: '2:3', aspect: 2 / 3, title: 'A 35 mm still, portrait' },
  { label: '9:16', aspect: 9 / 16, title: 'A phone held upright: stories, reels' },
  { label: '2.39:1', aspect: 2.39, title: 'Cinema scope' },
]

/** The label of an aspect: a listed one's, else the ratio itself. */
export function frameLabel(aspect: number): string {
  return FRAME_ASPECTS.find((a) => Math.abs(a.aspect - aspect) < 1e-3)?.label ?? `${aspect.toFixed(2)}:1`
}

/**
 * How far the guide leaves the frame from the view's edges, as a share of the frame where it is tightest.
 * The renderer's kFrameMargin (native/vk_gltf_renderer/src/fv_view.hpp) is the same number.
 */
export const FRAME_MARGIN = 0.12

export interface Rect {
  x: number
  y: number
  w: number
  h: number
}

/** The largest rectangle of `aspect` centred in `w` by `h`: the fit mode's picture, in the same units. */
export function fitRect(w: number, h: number, aspect: number): Rect {
  if (!(aspect > 0) || w <= 0 || h <= 0) return { x: 0, y: 0, w, h }
  const fw = Math.min(w, h * aspect)
  const fh = fw / aspect
  return { x: (w - fw) / 2, y: (h - fh) / 2, w: fw, h: fh }
}

/** A frame's half extents (tangents at a focal length of 17.5 mm): its long side is 1. */
function halfExtents(aspect: number): { x: number; y: number } {
  return aspect >= 1 ? { x: 1, y: 1 / aspect } : { x: aspect, y: 1 }
}

/**
 * Where the guide's frame lies in a view of `viewAspect`, as fractions of its width and height: what the
 * renderer draws with view.set's frameAspect, which widens the view's field to hold the frame and a margin.
 */
export function guideRect(viewAspect: number, frameAspect: number, margin = FRAME_MARGIN): Rect {
  if (!(frameAspect > 0) || !(viewAspect > 0)) return { x: 0, y: 0, w: 1, h: 1 }
  const f = halfExtents(frameAspect)
  const viewY = Math.max(f.y, f.x / viewAspect) * (1 + margin)
  const viewX = viewY * viewAspect
  const w = f.x / viewX
  const h = f.y / viewY
  return { x: (1 - w) / 2, y: (1 - h) / 2, w, h }
}

/** A size of `aspect` about as large as `size`, its larger side kept: an export of the frame "at the viewport's size". */
export function framedSize(size: { w: number; h: number }, aspect: number): { w: number; h: number } {
  if (!(aspect > 0)) return size
  const r = fitRect(size.w, size.h, aspect)
  // the frame inside the viewport, scaled back up so its larger side is the viewport's larger side
  const s = Math.max(size.w, size.h) / Math.max(r.w, r.h)
  return { w: Math.round(r.w * s), h: Math.round(r.h * s) }
}

/**
 * A size the renderer can make: one past `max` on a side is scaled down whole, so the image keeps its
 * shape (and so its framing), and neither side is below `min`, the renderer's smallest.
 */
export function exportSize(size: { w: number; h: number }, max = 8192, min = 16): { w: number; h: number } {
  const s = Math.min(1, max / Math.max(size.w, size.h, 1))
  return { w: Math.max(min, Math.round(size.w * s)), h: Math.max(min, Math.round(size.h * s)) }
}
