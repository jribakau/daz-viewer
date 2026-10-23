// Calls into a Web Worker as async functions. A worker module registers its handlers with
// `serve`; the page calls them through a `WorkerClient`. Typed arrays and image bitmaps in a
// result are transferred, not copied. Without Worker support (unit tests under Node) the handlers run in-process, still
// asynchronously, so callers behave the same.

export type Handlers = Record<string, (args: never) => unknown | Promise<unknown>>

interface Request {
  id: number
  method: string
  args: unknown
}

type Response = { id: number; result: unknown } | { id: number; error: string }

/** Every distinct ArrayBuffer and ImageBitmap under `value`: what a message can transfer instead of copying. */
export function transferables(value: unknown, out = new Set<Transferable>()): Transferable[] {
  if (value instanceof ArrayBuffer || (typeof ImageBitmap !== 'undefined' && value instanceof ImageBitmap)) out.add(value)
  else if (ArrayBuffer.isView(value)) {
    if (value.buffer instanceof ArrayBuffer) out.add(value.buffer)
  } else if (Array.isArray(value)) for (const v of value) transferables(v, out)
  else if (value && typeof value === 'object') for (const v of Object.values(value)) transferables(v, out)
  return [...out]
}

/** Inside a worker: answers requests with `handlers`. */
export function serve(handlers: Handlers) {
  const scope = self as unknown as { onmessage: ((e: MessageEvent<Request>) => void) | null; postMessage(m: Response, t?: Transferable[]): void }
  scope.onmessage = async (e) => {
    const { id, method, args } = e.data
    try {
      const fn = handlers[method]
      if (!fn) throw new Error(`no worker method ${method}`)
      const result = await fn(args as never)
      scope.postMessage({ id, result }, transferables(result))
    } catch (err) {
      scope.postMessage({ id, error: (err as Error)?.stack ?? String(err) })
    }
  }
}

export class WorkerClient<H extends Handlers> {
  private worker: Worker | null = null
  private next = 1
  private pending = new Map<number, { resolve: (v: unknown) => void; reject: (e: Error) => void }>()

  /** `make` starts the worker; `local` is the same handlers, for environments without workers. */
  constructor(
    private make: () => Worker,
    private local: () => Promise<H>,
  ) {}

  private start(): Worker | null {
    if (this.worker) return this.worker
    if (typeof Worker === 'undefined') return null
    this.worker = this.make()
    this.worker.onmessage = (e: MessageEvent<Response>) => {
      const p = this.pending.get(e.data.id)
      if (!p) return
      this.pending.delete(e.data.id)
      if ('error' in e.data) p.reject(new Error(e.data.error))
      else p.resolve(e.data.result)
    }
    this.worker.onerror = (e) => {
      // a worker that failed to start or crashed fails everything waiting on it
      for (const p of this.pending.values()) p.reject(new Error(`worker failed: ${e.message}`))
      this.pending.clear()
      this.worker = null
    }
    return this.worker
  }

  /** Calls sent and not yet answered. */
  get busy() {
    return this.pending.size
  }

  /**
   * Calls `method`. Typed arrays in `args` listed in `transfer` move to the worker and become
   * unusable here; everything else is copied. A `postMessage` that throws rejects this call.
   */
  async call<M extends keyof H & string>(method: M, args: Parameters<H[M]>[0], transfer: Transferable[] = []): Promise<Awaited<ReturnType<H[M]>>> {
    const w = this.start()
    if (!w) {
      const handlers = await this.local()
      const result: unknown = await handlers[method](args as never)
      return result as Awaited<ReturnType<H[M]>>
    }
    const id = this.next++
    return new Promise<Awaited<ReturnType<H[M]>>>((resolve, reject) => {
      this.pending.set(id, { resolve: resolve as (v: unknown) => void, reject })
      try {
        w.postMessage({ id, method, args } satisfies Request, transfer)
      } catch (err) {
        // DataCloneError or a detached buffer: the worker never sees the request. The slot would
        // otherwise stay forever, and a pool would keep avoiding this client.
        this.pending.delete(id)
        reject(err as Error)
      }
    })
  }
}

/** FNV-1a over a string, as an unsigned 32-bit integer. */
function fnv1a(s: string): number {
  let h = 2166136261
  for (let i = 0; i < s.length; i++) h = Math.imul(h ^ s.charCodeAt(i), 16777619)
  return h >>> 0
}

/** `hash(key) % n`, with a negative hash brought back into range. A number is already a hash. */
function pinSlot(key: string | number, n: number): number {
  const h = typeof key === 'number' ? key : fnv1a(key)
  const m = h % n
  return m < 0 ? m + n : m
}

/**
 * Several workers running the same handlers. A call goes to the least busy one, or with `pin` to
 * the worker that key hashes to, so a cache that lives in one worker is found again.
 */
export class WorkerPool<H extends Handlers> {
  private clients: WorkerClient<H>[]

  constructor(size: number, make: () => Worker, local: () => Promise<H>) {
    this.clients = Array.from({ length: Math.max(1, size) }, () => new WorkerClient<H>(make, local))
  }

  call<M extends keyof H & string>(
    method: M,
    args: Parameters<H[M]>[0],
    transfer: Transferable[] = [],
    pin?: string | number,
  ): Promise<Awaited<ReturnType<H[M]>>> {
    if (pin !== undefined) return this.clients[pinSlot(pin, this.clients.length)].call(method, args, transfer)
    let best = this.clients[0]
    for (const c of this.clients) if (c.busy < best.busy) best = c
    return best.call(method, args, transfer)
  }
}

/** Workers for a pool: the cores left after the page's own thread, two to four. */
export const poolSize = () => Math.min(4, Math.max(2, ((typeof navigator !== 'undefined' && navigator.hardwareConcurrency) || 4) - 1))
