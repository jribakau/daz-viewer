// The viewport sizes the renderer's frame in device pixels, so it has to notice when the display
// scale changes: the window moved to a monitor of another scale, or the OS scale was changed. There
// is no event for devicePixelRatio itself; a media query on the current resolution changes when it
// does, and is set up again for the new one.

interface ScaleWindow {
  devicePixelRatio: number
  matchMedia(query: string): Pick<MediaQueryList, 'addEventListener' | 'removeEventListener'>
}

/** Calls `onChange` each time the display scale changes; returns the function that stops it. */
export function watchDisplayScale(onChange: (scale: number) => void, win: ScaleWindow = window): () => void {
  let query: ReturnType<ScaleWindow['matchMedia']> | null = null
  const arm = () => {
    query?.removeEventListener('change', changed)
    query = win.matchMedia(`(resolution: ${win.devicePixelRatio || 1}dppx)`)
    query.addEventListener('change', changed)
  }
  const changed = () => {
    arm()
    onChange(win.devicePixelRatio || 1)
  }
  arm()
  return () => query?.removeEventListener('change', changed)
}
