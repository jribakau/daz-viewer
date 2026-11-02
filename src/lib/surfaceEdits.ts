// A surface's edits as they go to the renderer, for the Material and Wardrobe tabs: changes within a
// frame are one command, and nothing more goes until its answer is back (frameBatch). A batch is for
// one prop and one list of surfaces: taken when the change is made, so a value can't land on the
// surfaces picked since, and what waits goes first when they change.

import { frameBatch } from './frameBatch'

export interface SurfaceEdits {
  /** Sets `values` on `ids` of `prop`. A value of null goes back to the surface's own. */
  edit(prop: string | undefined, ids: string[], values: Record<string, unknown>): void
  /** Sends what waits now: the panel is going, and it was meant for the surfaces it was made on. */
  flush(): void
  /** Drops what waits: a reset is about to take it off anyway. */
  discard(): void
}

export function surfaceEdits(
  send: (prop: string | undefined, ids: string[], values: Record<string, unknown>) => unknown,
  schedule?: (run: () => void) => number,
  cancel?: (handle: number) => void,
): SurfaceEdits {
  let prop: string | undefined
  let ids: string[] = []
  const batch = frameBatch<unknown>((latest) => send(prop, ids, Object.fromEntries(latest)), schedule, cancel)
  return {
    edit(on, targets, values) {
      if (!targets.length) return
      if (on !== prop || targets.join() !== ids.join()) {
        batch.flush()
        prop = on
        ids = targets
      }
      for (const [k, v] of Object.entries(values)) batch.push(k, v)
    },
    flush: () => batch.flush(),
    discard: () => batch.discard(),
  }
}
