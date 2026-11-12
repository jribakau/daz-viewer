import { describe, expect, it, vi } from 'vitest'

vi.mock('../../src/lib/state/native.svelte', () => ({ native: { applySettings: vi.fn(async () => {}) } }))
const ipc = vi.hoisted(() => ({
  backdropKitStatus: vi.fn(async () => ({ ready: false, dir: 'kit' })),
  downloadBackdropKit: vi.fn(),
  cancelBackdropKit: vi.fn(async () => {}),
}))
vi.mock('../../src/lib/ipc', () => ipc)

import { checkKit, downloadKit, kit, progressText } from '../../src/lib/native/backdropKit.svelte'
import { native } from '../../src/lib/state/native.svelte'

describe("the backdrop's plants", () => {
  it('says how far the download is', () => {
    expect(progressText(0, 0, '')).toBe('Starting')
    expect(progressText(0, 0, 'Asking Poly Haven')).toBe('Asking Poly Haven')
    expect(progressText(34 << 20, 127 << 20, 'fir.bin')).toBe('34 of 127 MB')
    expect(progressText(127 << 20, 127 << 20, 'Preparing the plants')).toBe('Preparing the plants')
  })

  it('has the renderer read the folder again once they are there', async () => {
    await checkKit()
    expect(kit.ready).toBe(false)
    ipc.downloadBackdropKit.mockImplementation(async (onProgress: (p: { done: number; total: number; step: string }) => void) => {
      onProgress({ done: 5, total: 10, step: 'grass.bin' })
      expect(kit).toMatchObject({ downloading: true, done: 5, total: 10, step: 'grass.bin' })
      return { ready: true, dir: 'kit' }
    })
    await downloadKit()
    expect(kit).toMatchObject({ ready: true, downloading: false, error: '' })
    expect(native.applySettings).toHaveBeenCalledWith({ backdropKitChanged: true })
  })

  it("knows an older build's plants from none", async () => {
    ipc.backdropKitStatus.mockResolvedValueOnce({ ready: false, stale: true, dir: 'kit' } as never)
    await checkKit()
    expect(kit).toMatchObject({ ready: false, stale: true, checked: true })
    await checkKit()
    expect(kit.stale).toBe(false)
  })

  it('says why a download stopped, and nothing of one that was cancelled', async () => {
    kit.ready = false
    ipc.downloadBackdropKit.mockRejectedValueOnce('No connection to Poly Haven (timed out)')
    await downloadKit()
    expect(kit).toMatchObject({ ready: false, downloading: false, error: 'No connection to Poly Haven (timed out)' })
    ipc.downloadBackdropKit.mockRejectedValueOnce('Cancelled')
    await downloadKit()
    expect(kit.error).toBe('')
  })
})
