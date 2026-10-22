// Collects what arrives in a burst and hands it over once, when the burst has been quiet for
// `quietMs`. For notices: a broken morph pack fails a hundred files in a second, and a toast each
// covers the screen.

export function batched<T>(quietMs: number, flush: (items: T[]) => void): (item: T) => void {
  let items: T[] = []
  let timer: ReturnType<typeof setTimeout> | null = null
  return (item) => {
    items.push(item)
    if (timer) clearTimeout(timer)
    timer = setTimeout(() => {
      timer = null
      const batch = items
      items = []
      flush(batch)
    }, quietMs)
  }
}
