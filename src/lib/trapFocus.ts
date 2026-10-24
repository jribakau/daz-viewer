// A modal surface (the Library, Export, the shortcut list) holds the keyboard while it is open:
// focus goes into it, Tab and Shift+Tab stay inside, and focus goes back to where it was when it
// closes. A Svelte action: `<div use:trapFocus={{ initial: 'input[type=search]' }}>`.

const FOCUSABLE = 'button:not([disabled]), [href], input:not([disabled]), select:not([disabled]), textarea:not([disabled]), [tabindex]:not([tabindex="-1"])'

export interface TrapFocusOptions {
  /** What gets the focus on open (a selector inside the node); else the first focusable. */
  initial?: string
}

/** The node's focusable elements, in tab order, leaving out hidden ones. */
export function focusables(node: ParentNode): HTMLElement[] {
  return [...node.querySelectorAll<HTMLElement>(FOCUSABLE)].filter((el) => el.getClientRects().length > 0)
}

export function trapFocus(node: HTMLElement, opts: TrapFocusOptions = {}) {
  const before = document.activeElement instanceof HTMLElement ? document.activeElement : null
  // once the node's content is in place
  queueMicrotask(() => {
    if (node.contains(document.activeElement)) return
    const target = (opts.initial && node.querySelector<HTMLElement>(opts.initial)) || focusables(node)[0] || node
    target.focus()
  })
  const key = (e: KeyboardEvent) => {
    if (e.key !== 'Tab') return
    const items = focusables(node)
    if (!items.length) {
      e.preventDefault()
      return
    }
    const at = items.indexOf(document.activeElement as HTMLElement)
    if (e.shiftKey && at <= 0) {
      e.preventDefault()
      items[items.length - 1].focus()
    } else if (!e.shiftKey && (at === -1 || at === items.length - 1)) {
      e.preventDefault()
      items[0].focus()
    }
  }
  node.addEventListener('keydown', key)
  return {
    destroy() {
      node.removeEventListener('keydown', key)
      if (before?.isConnected) before.focus()
    },
  }
}
