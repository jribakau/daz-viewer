// A postMessage that throws must not leave the call in `pending`, or that worker looks busy forever.
// A pinned pool call always picks the same client for a mesh key; an unpinned call still picks the
// least busy one. Node has no Worker, so these construct the real client and pool around stubs.

import { afterEach, describe, expect, it } from 'vitest'
import { WorkerClient, WorkerPool } from '../../src/lib/workers/rpc'

type Jobs = { echo: (args: { n: number }) => { n: number } }

const localJobs = async (): Promise<Jobs> => ({ echo: (args) => args })

interface Sent {
  id: number
  method: string
  args: unknown
  transfer?: Transferable[]
}

class StubWorker {
  onmessage: ((e: MessageEvent) => void) | null = null
  onerror: ((e: { message: string }) => void) | null = null
  messages: Sent[] = []
  /** Thrown from postMessage after the message is recorded, so the test can still see its id. */
  fail: Error | null = null

  postMessage(message: { id: number; method: string; args: unknown }, transfer?: Transferable[]) {
    this.messages.push({ ...message, transfer })
    if (this.fail) throw this.fail
  }

  reply(index: number, result: unknown) {
    this.onmessage?.({ data: { id: this.messages[index].id, result } } as MessageEvent)
  }
}

const SIZE = 4
const priorWorker = globalThis.Worker

afterEach(() => {
  if (priorWorker === undefined) delete (globalThis as { Worker?: unknown }).Worker
  else (globalThis as { Worker: typeof Worker }).Worker = priorWorker
})

/** `start()` bails out when `typeof Worker` is undefined, which is Node. A stub has to exist first. */
function allowWorkers() {
  ;(globalThis as unknown as { Worker: unknown }).Worker = class {}
}

function makePool() {
  const made: StubWorker[] = []
  const pool = new WorkerPool<Jobs>(
    SIZE,
    () => {
      const w = new StubWorker()
      made.push(w)
      return w as unknown as Worker
    },
    localJobs,
  )
  return { pool, made }
}

/**
 * Starts every client. From all-idle, least-busy takes clients[0], then [1], and so on, because
 * `call` counts the slot before it returns. `made[i]` is that client.
 */
async function warm(pool: WorkerPool<Jobs>, made: StubWorker[]) {
  const calls = []
  for (let i = 0; i < SIZE; i++) calls.push(pool.call('echo', { n: i }))
  expect(made).toHaveLength(SIZE)
  for (let i = 0; i < SIZE; i++) {
    expect(made[i].messages).toHaveLength(1)
    made[i].reply(0, { n: i })
  }
  await Promise.all(calls)
}

describe('WorkerClient postMessage', () => {
  it('drops the pending slot when postMessage throws, and a late reply stays ignored', async () => {
    allowWorkers()
    const boom = new DOMException('The object could not be cloned.', 'DataCloneError')
    const worker = new StubWorker()
    worker.fail = boom
    const client = new WorkerClient<Jobs>(() => worker as unknown as Worker, localJobs)

    const pending = client.call('echo', { n: 1 }, [new ArrayBuffer(4)])
    await expect(pending).rejects.toBe(boom)
    expect(client.busy).toBe(0)

    worker.onmessage?.({ data: { id: worker.messages[0].id, result: { n: 1 } } } as MessageEvent)
    expect(client.busy).toBe(0)

    worker.fail = null
    const again = client.call('echo', { n: 2 })
    expect(client.busy).toBe(1)
    worker.reply(worker.messages.length - 1, { n: 2 })
    await expect(again).resolves.toEqual({ n: 2 })
    expect(client.busy).toBe(0)
  })

  it('ignores a reply whose id is not pending', async () => {
    allowWorkers()
    const worker = new StubWorker()
    const client = new WorkerClient<Jobs>(() => worker as unknown as Worker, localJobs)
    const pending = client.call('echo', { n: 1 })
    expect(client.busy).toBe(1)
    worker.onmessage?.({ data: { id: 999, result: { n: 0 } } } as MessageEvent)
    worker.onmessage?.({ data: { id: 999, error: 'nope' } } as MessageEvent)
    expect(client.busy).toBe(1)
    worker.reply(0, { n: 1 })
    await expect(pending).resolves.toEqual({ n: 1 })
    expect(client.busy).toBe(0)
  })
})

describe('WorkerPool pin', () => {
  it('runs a pinned call in process when there is no Worker', async () => {
    delete (globalThis as { Worker?: unknown }).Worker
    const pool = new WorkerPool<Jobs>(3, () => {
      throw new Error('make should not run')
    }, localJobs)
    await expect(pool.call('echo', { n: 7 }, [], 'mesh-a')).resolves.toEqual({ n: 7 })
    await expect(pool.call('echo', { n: 8 })).resolves.toEqual({ n: 8 })
  })

  it('sends an unpinned call to the least busy client', async () => {
    allowWorkers()
    const { pool, made } = makePool()
    const first = pool.call('echo', { n: 1 })
    const second = pool.call('echo', { n: 2 })
    const third = pool.call('echo', { n: 3 })
    // the fourth client has not been started; make() runs on first use
    expect(made.map((w) => w.messages.length)).toEqual([1, 1, 1])
    made[1].reply(0, { n: 2 })
    await second
    // busy is 1, 0, 1, and the not-yet-started client is 0 too. The first minimum is clients[1].
    const fourth = pool.call('echo', { n: 4 })
    expect(made).toHaveLength(3)
    expect(made.map((w) => w.messages.length)).toEqual([1, 2, 1])
    made[0].reply(0, { n: 1 })
    made[1].reply(1, { n: 4 })
    made[2].reply(0, { n: 3 })
    await Promise.all([first, third, fourth])
  })

  it('keeps a mesh key on one client while that client is busier than the others', async () => {
    allowWorkers()
    const { pool, made } = makePool()
    await warm(pool, made)
    const key = '8b3c1a2e-4f60-mesh'
    const base = made.map((w) => w.messages.length)
    const added = () => made.map((w, i) => w.messages.length - base[i])

    pool.call('echo', { n: 1 }, [], key)
    pool.call('echo', { n: 2 }, [], key)
    pool.call('echo', { n: 3 }, [], key)
    const hit = added().findIndex((n) => n > 0)
    expect(hit).toBeGreaterThanOrEqual(0)
    expect(added()).toEqual(made.map((_, i) => (i === hit ? 3 : 0)))

    const buf = new ArrayBuffer(4)
    pool.call('echo', { n: 4 }, [buf])
    const idle = hit === 0 ? 1 : 0
    expect(added()[hit]).toBe(3)
    expect(added()[idle]).toBe(1)
    expect(made[idle].messages.at(-1)?.transfer).toEqual([buf])

    pool.call('echo', { n: 5 }, [buf], key)
    expect(added()[hit]).toBe(4)
    expect(made[hit].messages.at(-1)).toMatchObject({ args: { n: 5 }, transfer: [buf] })
  })

  it('sends different mesh keys to more than one client, and the same key to one', async () => {
    allowWorkers()
    const { pool, made } = makePool()
    await warm(pool, made)
    const keys = ['body', 'eyes', 'lashes', 'hair', 'shirt', 'pants', 'shoes', 'props']
    for (const key of keys) pool.call('echo', { n: 0 }, [], key)
    const used = made.filter((w) => w.messages.length > 1)
    expect(used.length).toBeGreaterThan(1)

    const before = made.map((w) => w.messages.length)
    pool.call('echo', { n: 1 }, [], 'body')
    pool.call('echo', { n: 2 }, [], 'body')
    const grew = made.map((w, i) => w.messages.length - before[i])
    expect(grew.filter((n) => n === 2)).toHaveLength(1)
    expect(grew.reduce((a, b) => a + b, 0)).toBe(2)
  })

  it('takes a numeric pin as the hash, including 0 and negatives', async () => {
    allowWorkers()
    const { pool, made } = makePool()
    await warm(pool, made)
    // From idle, least-busy would take 0, then 1, then 2. These pins do not.
    pool.call('echo', { n: 1 }, [], 2)
    pool.call('echo', { n: 2 }, [], 2)
    pool.call('echo', { n: 3 }, [], 0)
    expect(made.map((w) => w.messages.length)).toEqual([2, 1, 3, 1])
    pool.call('echo', { n: 4 }, [], -1)
    pool.call('echo', { n: 5 }, [], SIZE)
    expect(made[3].messages.length).toBe(2)
    expect(made[0].messages.length).toBe(3)
  })

  it('treats pin 0 as a chosen client, not as an absent pin', () => {
    allowWorkers()
    const { pool, made } = makePool()
    pool.call('echo', { n: 1 })
    pool.call('echo', { n: 2 }, [], 0)
    expect(made).toHaveLength(1)
    expect(made[0].messages).toHaveLength(2)
  })
})
