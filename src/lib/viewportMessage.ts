// Which message the viewport shows. A hung renderer comes first: it can't finish the job it holds, so
// that job's spinner would stay up for good with Restart behind it. A view not yet presented into the
// window (`connecting`) comes last.

export type ViewportMessage = 'error' | 'starting' | 'busy' | 'connecting' | null

export function viewportMessage(s: { hung: boolean; starting: boolean; busy: boolean; error: boolean; connecting?: boolean }): ViewportMessage {
  if (s.hung) return 'error'
  if (s.starting) return 'starting'
  if (s.busy) return 'busy'
  if (s.error) return 'error'
  return s.connecting ? 'connecting' : null
}
