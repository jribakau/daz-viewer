// Commands the user made with one click, as one step of the renderer's history (fv_journal.hpp, a
// group): undo takes them all back. A group has no nesting, so a second click waits for the first's end.

export type Command = [cmd: string, args: Record<string, unknown>]

let last: Promise<unknown> = Promise.resolve()

/**
 * Sends `commands` in order under `label`; one that fails goes to `fail` and the rest still go. A
 * group that can't begin (a scene file opening has it) sends none: the click is one step or nothing.
 */
export function oneStep(send: (cmd: string, args: Record<string, unknown>) => Promise<unknown>, label: string, commands: Command[], fail: (e: unknown) => void): Promise<unknown> {
  if (commands.length < 2) return Promise.all(commands.map(([cmd, args]) => send(cmd, args).catch(fail)))
  last = last.then(async () => {
    const began = await send('history.begin', { label }).then(
      () => true,
      (e) => (fail(e), false),
    )
    if (!began) return
    try {
      for (const [cmd, args] of commands) await send(cmd, args).catch(fail)
    } finally {
      await send('history.end', {}).catch(fail)
    }
  })
  return last
}
