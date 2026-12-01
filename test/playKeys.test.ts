import { describe, expect, it } from 'vitest'
import { PLAY_KEY, PLAY_KEYS, carSpeedText, heightText, paceText, playHints, playKeys, speedText } from '../src/lib/playKeys'

describe('play keys', () => {
  it('sends the keys held as the renderer reads them (fv::play::Key)', () => {
    expect(playKeys([])).toBe(0)
    expect(playKeys(['KeyW'])).toBe(1)
    expect(playKeys(['KeyW', 'ShiftLeft', 'KeyD'])).toBe(PLAY_KEY.forward | PLAY_KEY.fast | PLAY_KEY.right)
    expect(PLAY_KEY.view).toBe(1 << 10)
    expect(playKeys(['KeyL'])).toBe(1 << 11)
    expect(playKeys(['KeyB'])).toBe(1 << 12)
    expect(playKeys(['KeyX'])).toBe(1 << 13)
    expect(playKeys(['KeyN'])).toBe(1 << 14)
  })

  it('reads either Ctrl or C as down, and the arrows as WASD', () => {
    expect(playKeys(['ControlRight'])).toBe(PLAY_KEY.down)
    expect(playKeys(['KeyC'])).toBe(PLAY_KEY.down)
    expect(playKeys(['ArrowUp', 'ArrowLeft'])).toBe(PLAY_KEY.forward | PLAY_KEY.left)
  })

  it('leaves out keys play does not read', () => {
    expect(playKeys(['KeyZ', 'Digit1', 'Tab'])).toBe(0)
    expect(Object.values(PLAY_KEYS).every((bit) => bit > 0 && (bit & (bit - 1)) === 0)).toBe(true)
  })

  it('tells what to press for what one is doing', () => {
    expect(playHints({ active: true, mode: 'walk', ships: 1 })).toContain('F get in, near a ship')
    expect(playHints({ active: true, mode: 'walk', ships: 0 }).some((h) => h.startsWith('F '))).toBe(false)
    expect(playHints({ active: true, mode: 'fly', view: 'chase' })).toContain('V cockpit')
    expect(playHints({ active: true, mode: 'fly', view: 'cockpit' })).toContain('V chase camera')
    expect(playHints({ active: true, mode: 'enter' })).toEqual([])
    expect(playHints({ active: true, mode: 'walk', torch: false })).toContain('L torch on')
    expect(playHints({ active: true, mode: 'walk', torch: true })).toContain('L torch off')
    expect(playHints({ active: true, mode: 'walk' })).toContain('B ship here')
    expect(playHints({ active: true, mode: 'fly' })).toContain('[ ] time')
    // the eye, on foot and in the ship: on unless the renderer says it is off
    expect(playHints({ active: true, mode: 'walk', eye: true })).toContain('X eye adapt off')
    expect(playHints({ active: true, mode: 'walk', eye: false })).toContain('X eye adapt on')
    expect(playHints({ active: true, mode: 'fly', eye: false })).toContain('X eye adapt on')
    expect(playHints({ active: true, mode: 'walk' })).toContain('X eye adapt off')
  })

  it('tells what to press walking a figure from behind', () => {
    const hints = playHints({ active: true, mode: 'figure', figure: 'Genesis 9' })
    expect(hints).toContain('WASD walk')
    expect(hints).toContain('Shift run')
    expect(hints).toContain('Esc stop')
    // no jump, torch, ship or car of its own
    expect(hints.some((h) => /^(Space|L|B|N|F) /.test(h))).toBe(false)
    expect(paceText(0.01)).toBe('Standing')
    expect(paceText(1.34)).toBe('1.3 m/s')
  })

  it('tells what to press at the wheel, and where a car is to get into', () => {
    const drive = playHints({ active: true, mode: 'drive', view: 'chase' })
    expect(drive).toContain('W drive')
    expect(drive).toContain('S brake, reverse')
    expect(drive).toContain('Space handbrake')
    expect(drive).toContain('V driver’s seat')
    expect(playHints({ active: true, mode: 'drive', view: 'cockpit' })).toContain('V chase camera')
    expect(playHints({ active: true, mode: 'walk' })).toContain('N car here')
    expect(playHints({ active: true, mode: 'walk', cars: 1 })).toContain('F get in, near a car')
    expect(playHints({ active: true, mode: 'walk', ships: 1, cars: 2 })).toContain('F get in, near a ship or car')
  })

  it('shows speed and height in the units that read', () => {
    expect(carSpeedText(27.78)).toBe('100 km/h')
    expect(carSpeedText(-3)).toBe('11 km/h')
    expect(speedText(42.4)).toBe('42 m/s')
    expect(speedText(-12)).toBe('12 m/s')
    expect(speedText(15300)).toBe('15.3 km/s')
    expect(heightText(950)).toBe('950 m')
    expect(heightText(42000)).toBe('42.0 km')
  })
})
