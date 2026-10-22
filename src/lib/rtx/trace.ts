// Latency trace of a live morph edit, from the dial to the RTX view (temporary diagnostics).
//
// The app stamps the first dial input of a batch and the moment the morph is on the meshes; the
// sync adds when its ops were built and sent and passes all of it with the vk_gltf_edit call. The
// renderer adds its own stages and writes one `[trace]` line to rtx.log when the first streamed
// frame showing the edit is encoded. Times are epoch milliseconds on both sides.

export interface EditTrace {
  input: number
  morphed: number | null
}

/** Epoch milliseconds, sub-millisecond, the clock the renderer's system_clock also reads. */
export const traceNow = () => performance.timeOrigin + performance.now()

let input: number | null = null
let morphed: number | null = null

/** A dial moved: the first input since the last edit went out starts the trace. */
export function traceInput() {
  input ??= traceNow()
}

/** The dial's morph is on the meshes. */
export function traceMorphed() {
  if (input !== null) morphed ??= traceNow()
}

/** The trace for the edit being sent, if a dial started one; the next input starts afresh. */
export function takeTrace(): EditTrace | null {
  if (input === null) return null
  const t = { input, morphed }
  input = morphed = null
  return t
}
