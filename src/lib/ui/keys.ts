// Keyboard bindings as the command registry writes them ("Ctrl+Shift+Z", "F", "1", "Numpad5",
// "?", "Esc"), and whether a key press is one. Modifiers must match exactly, so Ctrl+S and
// Ctrl+Shift+S are two bindings, except Shift on a symbol, which is how "?" is typed at all.
// Ctrl also stands for Cmd.

export interface Binding {
  /** A letter (lowercase), a digit, a key name ("Delete", "F1"), a code ("Numpad5") or a symbol ("?"). */
  key: string
  ctrl: boolean
  shift: boolean
  alt: boolean
}

/** What a key press needs to be matched: a KeyboardEvent, or a test's stand-in. */
export interface KeyPress {
  key: string
  code: string
  ctrlKey: boolean
  metaKey: boolean
  shiftKey: boolean
  altKey: boolean
}

const ALIASES: Record<string, string> = { esc: 'Escape', del: 'Delete' }

export function parseBinding(text: string): Binding {
  const parts = text.split('+').map((p) => p.trim())
  // "Ctrl++" would be a plus; no binding uses one
  const key = parts.pop() ?? ''
  const mods = new Set(parts.map((p) => p.toLowerCase()))
  const named = ALIASES[key.toLowerCase()] ?? key
  return {
    key: /^[a-z]$/i.test(named) ? named.toLowerCase() : named,
    ctrl: mods.has('ctrl') || mods.has('cmd'),
    shift: mods.has('shift'),
    alt: mods.has('alt'),
  }
}

/** A letter or a digit, or a key with a name: Shift counts for these. A symbol is typed with it. */
const isSymbol = (key: string) => key.length === 1 && !/^[a-z0-9]$/i.test(key)

/** The digit of a number-row or numpad key, whatever Num Lock and Shift make of `key`. */
const digitOf = (code: string) => /^(?:Digit|Numpad)([0-9])$/.exec(code)?.[1]

export function matches(b: Binding, e: KeyPress): boolean {
  if (b.ctrl !== (e.ctrlKey || e.metaKey) || b.alt !== e.altKey) return false
  if (!isSymbol(b.key) && b.shift !== e.shiftKey) return false
  if (/^[0-9]$/.test(b.key)) return digitOf(e.code) === b.key
  if (/^Numpad[0-9]$/.test(b.key)) return e.code === b.key
  if (/^[a-z]$/.test(b.key)) return e.key.toLowerCase() === b.key
  return e.key === b.key
}

/** How a binding reads in a menu or a list: "Ctrl+Shift+S", "Esc", "Numpad 5". */
export function formatBinding(text: string): string {
  return text.replace(/\bEscape\b/, 'Esc').replace(/\bNumpad([0-9])\b/, 'Numpad $1')
}
