// Which message the viewport shows. A hung renderer comes first: it can't finish the job it holds, so
// that job's spinner would stay up for good with Restart behind it.

export type ViewportMessage = 'error' | 'starting' | 'busy' | null

export function viewportMessage(s: { hung: boolean; starting: boolean; busy: boolean; error: boolean }): ViewportMessage {
  if (s.hung) return 'error'
  if (s.starting) return 'starting'
  if (s.busy) return 'busy'
  return s.error ? 'error' : null
}
