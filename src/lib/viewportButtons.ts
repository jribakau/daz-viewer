// The viewport's mouse buttons as the renderer is told them. A press on the toolbar or the axis gizmo
// stays theirs, as it never gives the viewport the pointer's capture: its moves and its release carry
// `buttons` too, and read alone they would be a press at the pixel under the toolbar.

/** The buttons held on the viewport: none without the pointer's capture. */
export function heldButtons(buttons: number, captured: boolean): number {
  return captured ? buttons : 0
}

const BUTTON_OF_BIT = [0, 2, 1] // bit 1 left, bit 2 right, bit 4 middle, in PointerEvent.button's numbering

/** What changed between two `buttons`, in PointerEvent.button's numbering. */
export function buttonChanges(was: number, now: number): { t: 'down' | 'up'; b: number }[] {
  const out: { t: 'down' | 'up'; b: number }[] = []
  for (let bit = 0; bit < 3; bit++) {
    const m = 1 << bit
    if (now & m && !(was & m)) out.push({ t: 'down', b: BUTTON_OF_BIT[bit] })
    else if (!(now & m) && was & m) out.push({ t: 'up', b: BUTTON_OF_BIT[bit] })
  }
  return out
}
