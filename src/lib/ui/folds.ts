// Which panel sections are open. Settings keep only the exceptions (`folded`): the id of a section
// folded shut, or "+id" for one that starts shut and was opened. A section new to a settings file
// starts as it is drawn by default, and the list stays short.

const key = (id: string, startsOpen: boolean) => (startsOpen ? id : `+${id}`)

/** Whether the section `id` is open; `startsOpen` is how it is drawn when nobody chose. */
export function isOpen(folded: readonly string[], id: string, startsOpen = true): boolean {
  return folded.includes(key(id, startsOpen)) !== startsOpen
}

/** The list with the section `id` open or shut, unchanged when it already is. */
export function setOpen(folded: readonly string[], id: string, open: boolean, startsOpen = true): string[] {
  const k = key(id, startsOpen)
  const listed = open !== startsOpen
  const rest = folded.filter((f) => f !== k)
  return listed ? [...rest, k] : rest
}
