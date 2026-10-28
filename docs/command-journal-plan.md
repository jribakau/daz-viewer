# Command journal: plan (2026-10-28)

Item 6 of [foundations-roadmap.md](foundations-roadmap.md). Builds on the retained scene
([retained-scene-plan.md](retained-scene-plan.md)), whose hooks table names what this item needs:
one typed, app-thread path for every mutation, with an observer; deterministic ops; handles never on
the wire. Decisions are marked **J1–J8**, each with a recommendation; none are signed off yet.

## The plan in one page

Today undo lives in the app. It reads "before" values from its mirror of the renderer's topics just
before a command goes out, and replays commands to undo. That covers most panel edits, but it guesses
gesture boundaries with timers, can read a topic before an earlier command's patch has arrived, and
loses the history on a crash. The Light, View and Render tabs, lighting a preset changes, and
`scene.order` are not covered.

The plan moves the record into the renderer. Every scene edit becomes a typed op. The renderer
captures its inverse from its own state as it applies the op, on the app thread, in order. Undo and
redo become two commands and a `history` topic, and the app's panels stay as they are. The same
record, appended to a file, makes crash recovery lose nothing. Scripts get the same ops, undoable
like any other edit.

| Phase | What | Size *(est.)* |
| --- | --- | --- |
| **C0** | The host testable without a GPU; every mutation path listed | M |
| **C1** | The journal core: ops, inverses, `history.undo`/`redo`, for the panel edits | M |
| **C2** | Gestures: viewport drags and slider drags as one op each, with exact boundaries | M |
| **C3** | Structural ops: load, wear, remove, take-off, duplicate, presets; restored under the same ids | L |
| **C4** | The app switches to the renderer's history; `src/lib/undo`'s inverse code goes | M |
| **C5** | Recovery: the journal on disk, replayed after a renderer or an app crash | M |
| **C6** | Scripting: a Python client over the same ops | S–M |

**What the user sees.** Undo covers lighting, the camera, scene order and presets too. A drag
undoes as exactly the drag. Undoing a removed figure or a taken-off item brings it back as it was,
and quickly once parking lands. A crash loses no edits, and closing the app without saving offers
the scene back at the next start.

## What the code does today

Read from the code (`src/lib/undo`, `src/lib/state/native.svelte.ts`, `src/lib/scene`,
`native/vk_gltf_renderer/src/fv_host*.cpp`, `fv_protocol.cpp`, `fv_events.cpp`):

- **The app's undo.** `UndoStack` (`stack.ts`) holds steps of `{label, key, undo(), redo()}`, 200 at
  most. A step merges into the one before it when the key matches, within 800 ms, from the same
  renderer generation. `installHistory` (`history.svelte.ts`) hooks `NativeClient.cmd`: before an
  edit goes out, `beforeEdit` reads the old values from `native.topics` and returns a callback that
  pushes the step when the answer arrives.
  - **Covered:** `prop.set`, `prop.add` (cameras and lights), `prop.duplicate`, `prop.remove`
    (through the scene-file record), `morph.*`, `pose.*`, `material.*`, `wardrobe.*`,
    `dforce.enable`/`mode`, `load`/`wear` (a topic snapshot before, and the changes after the job
    plus a 400 ms settle).
  - **Viewport drags** send no command. The app compares transforms and the pose across press and
    release, after a 300 ms settle.
  - **Ids:** a removed figure comes back under a new `p:N`, so the stack keeps aliases; worn items
    are found again by file and label.
  - **Not covered:** `lighting.set`, `scene.order`, `view.use`, `camera.set`, `anim.*`,
    `dforce.resimulate`, `render.mode`, `params.set`, and the lighting a preset changes.
  - **Tests:** unit-tested only (`test/undo/*.test.ts`); improvements.md marks it not verified in
    the app.
- **The protocol.** Loopback HTTP: `POST /cmd` answers `{ok, rev, result}`, and `GET /events` sends
  topic snapshots, then merge patches, each with a global `rev`. `CommandRegistry::dispatch` is the
  one entry point for about 54 commands. Most handlers hop onto the app thread (`Impl::onApp`), and
  structural changes batch into one `compose()` a frame.
  - **Paths that skip `/cmd`:** viewport input (`/input` → `applyInput`; gizmo prop moves through
    `movedProps`; bone drags through `applyGizmoEdit`), `morph.set`'s pending map (applied in
    `onUpdate`), and the lighting a preset sets in `applyPreset`.
  - **Versions:** protocol 9 on both sides.
- **Scene files** are the app's. `.fvscene` (version 2, JSON) holds each prop's source and placement,
  a figure's part from the renderer (`scene.state`: worn items, dials, pose, materials, looks,
  dForce), and the app's view, lighting and render mode. Opening one replays commands.
- **Recovery.** Autosave writes `autosave.fvscene` every 60 s when the scene changed and nothing is
  loading. After a renderer crash the app restarts the renderer once, offers the copy, and remaps
  undo's ids. Up to a minute of edits is lost; after an app crash nothing offers the copy at the next
  start.
- **Scripting.** Only `scripts/pipeline-baseline.py` edits a scene, through `/cmd` on its own
  headless renderer, bypassing undo. The MCP server's live edit tools were removed (decision D3);
  what remains is timing.
- **Tests of the host.** None: `FvHost::Impl` holds a `GltfRenderer*` and calls 28 of its methods
  (`hostScene`, `feedsHostScene`, `getCameraManipulator`, `renderSize`, the clip and gizmo hooks,
  and others). The feeds below it are tested over `RetainedScene` and the fake GPU backend.

## Target design

- **An op** is `{name, args}`: a protocol command as the wire has it, so a script, the app and the
  journal speak one language. The journal keeps, per committed step:

  | Field | What it holds |
  | --- | --- |
  | `ops` | The ops applied, in order |
  | `inverse` | The ops that undo them, in reverse order, captured from the renderer's state as each op applied |
  | `label` | What the history topic shows |
  | `key`, gesture | For merging |
  | `rev` | The topic revision it ended at |

- **Inverses from the renderer's state.** Each journaled handler runs on the app thread. It
  reads what it is about to change (a prop's transform, a dial's value, a material's fields, a
  wardrobe item's state) from the host's own objects, then applies the change. No topic mirror and no
  race with patches in flight. A handler that changes nothing records nothing.
- **One choke point.** A `Journal` sits on the app-thread side of `dispatch`. The paths that skip
  `/cmd` go through it too: input-driven edits (gizmo, bone drag), the morph pending map, preset
  side effects. Each of those becomes an op applied through the same function a command uses
  (`applyOp`), so the record and the effect can't drift apart.
- **Compound steps.** A preset, a load, or a scene-file open is one step holding several ops, with
  the inverses in reverse order.
- **Gestures.** The renderer sees press and release on `/input`, so a viewport drag is one step
  from press to release, with no timers. A slider sends `gesture: {id, end}` with its `morph.set`
  or `material.set`, and every op of one gesture merges into one step. A key-and-800-ms merge stays
  as the fallback for clients that send no gesture.
- **Structural inverses.** Removing a prop records its full record (the same as `scene.state` plus
  placement), and its inverse re-adds it under the **same `p:N`**. The renderer owns ids, and an id
  is never live twice. Taking off an item restores it under the same `i:N` (`wardrobe.restore`,
  the retained plan's hook). Both reload through the worker as a load does today; content-keyed
  parking of meshes and materials (the retained plan's D9 hook) makes them quick, measured first.
- **History.** Two commands, `history.undo` and `history.redo` (each a job when the step is
  structural), and a topic `history: {undo: [labels], redo: [labels], busy}`. Limits: 200 steps,
  as today, plus a byte bound for parked assets.
- **The journal on disk.** An append-only `journal.jsonl` beside the autosave, one line per
  committed step: its ops, not its inverse. Replayed over the last snapshot, it gives the scene back
  exactly. The snapshot is today's autosave, written by the app, and it truncates the journal.
- **What is not journaled:** the free view's camera navigation, selection, animation playback,
  render mode and quality settings (`render.*`, `params.*`), and `settings.apply`.

## Decisions for the owner

| # | Decision | Recommendation |
| --- | --- | --- |
| **J1** | Where history lives: the app (today) or the renderer | The renderer: it applies the edits in order and holds the state the inverses need |
| **J2** | Inverses: read from the topic mirror before sending (today), or captured by each handler as it applies | Captured by the handler, on the app thread |
| **J3** | What is undoable | Scene content (props, figures, materials, wardrobe, dForce settings), lighting, camera lenses, `view.use`, scene order. Not navigation, selection, playback or render settings |
| **J4** | Gesture boundaries | Renderer-bounded for viewport drags (press to release); explicit gesture ids from sliders; key and 800 ms as the fallback |
| **J5** | Ids after undoing a remove or a take-off | Restored under the same `p:N` / `i:N`; the app's alias table goes |
| **J6** | Recovery | An append-only journal written by the renderer beside the autosave; replayed after a renderer crash, and offered at the next start after an app crash |
| **J7** | Whether history persists in the scene file | No: a scene file is a state, not a history (the journal file only bridges a crash) |
| **J8** | Scripting surface | A Python client over `/cmd`, on its own headless renderer first; attaching to the app's renderer later if asked. MCP edit tools stay out (D3) |

## The phases

### C0: the host testable without a GPU (M *est.*)

- **Work:**
  - A `HostRenderer` interface for the 28 calls the host makes, which `GltfRenderer` implements.
  - A fake for tests over `RetainedScene` and `FakeGpuBackend`, so `FvHost::Impl` runs commands in
    gtest: load the test library's box figure, dial, pose, set a material, wear, remove, and read
    the topics back.
  - In this plan, a table of every mutation path: each command, each input-driven edit, and each
    side effect (a preset's lighting, a load's settle). Each row says whether it is journaled (J3)
    and how its inverse is captured.
- **Tests:** the first host tests over the fake (a command applied, its topic patch, `scene.state`).
- **Exit:** a host test drives the box figure through each command family with no GPU.

### C1: the journal core (M *est.*)

- **Work:** `fv::Journal` (steps, merge, limit, the undo and redo cursors); `applyOp` for the panel
  edits (`prop.set`, `morph.*`, `pose.*`, `material.*`, `wardrobe.color`/`visible`/`collision`/`cloth`,
  `dforce.enable`/`mode`, `lighting.set`, `scene.order`, `view.use`, `camera.set` on a camera
  prop), each capturing its inverse. `history.undo`/`redo` and the `history` topic. The app keeps its
  own undo until C4; the renderer's history runs beside it, unused by the UI.
- **Tests:** a round-trip oracle. Apply a sequence, undo all, and the whole scene's `scene.state`,
  lighting and placement equal the start; redo all, and they equal the end. A fuzz over random
  sequences of these ops, as `RetainedFuzz` does for the store.
- **Exit:** the oracle clean over the fuzz; protocol 10 lists the new commands and topic.

### C2: gestures (M *est.*)

- **Work:** viewport prop moves and bone drags as ops through `applyOp`, one step from press to
  release; `gesture` on `morph.set`, `material.set` and `pose.set` from sliders; the merge rules in
  the journal.
- **Tests:** a simulated press, drag and release through `/input` gives one step whose undo restores
  the start; two drags give two; a slider gesture of 50 steps gives one.
- **By eye:** drag a figure, a bone, a dial; undo each; each undoes as one.

### C3: structural ops (L *est.*)

- **Work:** `load`, `wear`, `prop.remove`, `wardrobe.remove`, `prop.duplicate`, presets as compound
  steps; a removed prop and a taken-off item restored under their ids (`prop.restore`,
  `wardrobe.restore` from the recorded state); undo and redo of these as jobs.
- **Measure:** undo of a removed dressed figure and of a taken-off item: time to the restored frame,
  before and after content-keyed parking. Parking goes in only if the restore takes more than a
  second.
- **Tests:** the oracle over sequences that include structural ops (the box figure and the test
  library's items).
- **Exit:** a removed figure comes back under its id, with its look, pose and wardrobe; the oracle
  clean.

### C4: the app on the renderer's history (M *est.*)

- **Work:** the Edit menu, Ctrl+Z and Ctrl+Y call `history.undo`/`redo`, and the labels come from
  the topic. `src/lib/undo`'s inverses and aliases go, and so do the viewport settle and the
  `beforeEdit` hook. The dirty flag follows the journal's revision. Behind a setting
  (`rendererUndo`) for one round of by-eye checking, then the default.
- **Tests:** vitest for the UI wiring; the C1–C3 oracles stand for the rest.
- **By eye:** a session of edits across every tab, then undo back to the start and redo forward.

### C5: recovery (M *est.*)

- **Work:** the renderer appends each committed step to `journal.jsonl` and truncates it at each
  autosave. After a renderer crash the app reopens the autosave, then sends the journal's tail as
  ops. At startup, a journal newer than the last save is offered back (today an app crash offers
  nothing).
- **Tests:** a host test kills nothing but replays: snapshot plus journal tail equals the scene
  before; a torn last line is ignored.
- **By eye:** end the renderer's process in Task Manager mid-session; the scene comes back with the
  last edit.

### C6: scripting (S–M *est.*)

- **Work:** `scripts/fv.py`, a small client that starts a headless renderer (as the harness does)
  and offers the ops as functions (`load`, `set_dial`, `pose`, `wear`, `undo`, `save`). The harness
  moves onto it.
- **Exit:** the harness runs on the client unchanged in what it measures.

## Risks

- **Effects without a command.** Something that changes the scene outside `applyOp` breaks the
  oracle's round trip. C0's table and the fuzz are the guard; a debug check compares the topics'
  revision with the journal's after each frame.
- **Jobs mid-history.** An undo of a load while the load's textures still stream, or a redo while a
  wear runs. History commands queue behind running jobs (`busy` in the topic) rather than
  interleave.
- **dForce.** A simulated drape is a result, not an op. Undo restores the settings (enable, mode),
  and the drape recomputes. Undo past a resimulation doesn't bring the old drape back.
- **Memory.** A removed figure's record is small JSON; parked meshes are not, so they are bounded in
  bytes and the oldest are dropped first, after which the undo reloads from disk.

## Where this comes from

- **Read from the code:** everything under "What the code does today", by file and symbol.
- **From the retained-scene plan:** the hooks table (item 6's row), the identity tiers, and decision
  D9 (parking).
- **Estimated:** every size; nothing was built or measured for this plan.
