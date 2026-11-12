import { describe, expect, it, vi } from 'vitest'
import { openCamera } from '../src/lib/state/face.svelte'

const stream = {} as MediaStream
const failure = (name: string, msg = '') => Object.assign(new Error(msg), { name })

describe('openCamera', () => {
  it('asks for the sharp, fast format first', async () => {
    const getUserMedia = vi.fn().mockResolvedValue(stream)
    expect(await openCamera({ getUserMedia })).toBe(stream)
    expect(getUserMedia).toHaveBeenCalledTimes(1)
    expect(getUserMedia.mock.calls[0][0].video.frameRate).toEqual({ ideal: 60 })
  })

  it("takes the camera's own format when a slow camera times out", async () => {
    const getUserMedia = vi
      .fn()
      .mockRejectedValueOnce(failure('AbortError', 'Timeout starting video source'))
      .mockResolvedValueOnce(stream)
    expect(await openCamera({ getUserMedia })).toBe(stream)
    expect(getUserMedia).toHaveBeenCalledTimes(2)
    expect(getUserMedia.mock.calls[1][0]).toEqual({ video: true, audio: false })
  })

  it('does not ask twice when the camera is refused or missing', async () => {
    for (const name of ['NotAllowedError', 'NotFoundError']) {
      const getUserMedia = vi.fn().mockRejectedValue(failure(name))
      await expect(openCamera({ getUserMedia })).rejects.toMatchObject({ name })
      expect(getUserMedia).toHaveBeenCalledTimes(1)
    }
  })

  it("reports the second try's failure", async () => {
    const getUserMedia = vi
      .fn()
      .mockRejectedValueOnce(failure('AbortError', 'Timeout starting video source'))
      .mockRejectedValueOnce(failure('NotReadableError'))
    await expect(openCamera({ getUserMedia })).rejects.toMatchObject({ name: 'NotReadableError' })
  })
})
