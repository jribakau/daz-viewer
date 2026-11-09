# Command journal: plan (2026-10-28)

**Status 2026-10-28: done, C0 through C6.** The renderer keeps the history; the app, scripts and
the crash copy go through it. Open: the by-eye checks each phase lists, the owner's.

Item 6 of [foundations-roadmap.md](foundations-roadmap.md). Builds on the retained scene
([retained-scene-plan.md](retained-scene-plan.md)), whose hooks table names what this item needs:
one typed, app-thread path for every mutation, with an observer; deterministic ops; handles never on
the wire. Decisions are marked **J1–J8**. **Signed off 2026-10-28:** J1–J8 as recommended.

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
  *Changed in C5 (owner, 2026-10-28):* a step's ops can't all be replayed by a renderer started
  afresh (a look step names a look kept in memory), so the renderer keeps a snapshot of records
  instead; see C5.
- **What is not journaled:** the free view's camera navigation, selection, animation playback,
  render mode and quality settings (`render.*`, `params.*`), and `settings.apply`.

## Every mutation path (C0)

Read from `fv_host.cpp`, `fv_view.cpp` and the `fv_host_*.cpp` files they call. "Journaled" follows
J3; the inverse is what the handler reads from the host's own objects before it applies. The phase is
where it joins the journal.

**Commands, panel edits (C1).** Each applies on the app thread and changes one thing it can read
first.

| Path | Journaled | Inverse captured from |
| --- | --- | --- |
| `prop.set` | Yes | The prop's transform, name, visibility, parent, and its light or camera fields |
| `morph.set` | Yes | The dials' values before the frame's `setMany` (the pending map applies in `onUpdate`, so the capture is there, per frame) |
| `morph.reset` | Yes | Every dial not at its default |
| `pose.set` | Yes | The named bones' axes |
| `pose.reset` | Yes | Every bone axis not at rest |
| `pose.eyes` | Yes | The eye bones' axes |
| `material.set`, `material.reset` | Yes | The surface's edit record in `FvMaterials` (what `scene.state` writes for it) |
| `wardrobe.visible`, `wardrobe.collision`, `wardrobe.cloth` | Yes | The item's flag or cloth settings |
| `dforce.enable`, `dforce.mode` | Yes | The figure's dForce state |
| `lighting.set` | Yes | The lighting fields the args name (`fv_host_lighting.cpp`'s state) |
| `scene.order` | Yes | The props' order |
| `view.use` | Yes | The view in use: a camera prop's id or the free view |
| `camera.set` | Looking through a camera prop; the free view's lens goes with navigation | The camera prop's lens |

**Commands, structural (C3).** Each reloads through the worker or composes, and its inverse is a
recorded state replayed under the same ids (J5).

| Path | Journaled | Inverse captured from |
| --- | --- | --- |
| `load` (figure, library prop, glTF/OBJ model) | Yes, one step with what it settles into: a figure's add-ons going on, and the presets queued behind them (`afterAddons`) | `prop.remove` of the new id |
| `load` (pose, shape, property preset) | Yes | The figure's `scene.state` part the preset touches: the dials and bones it names, the surfaces it changes, the items it shows or hides |
| `load` (material preset), `material.skin`, `material.makeup`, `material.eyes`, `wardrobe.color` (each a job that reads a preset) | Yes | The surfaces' edit records and the figure's looks (`materialPresets`, the chosen skin, makeup and eyes) |
| `load` (environment preset) | Yes | The lighting before its `lightingSet` (today a side effect no undo sees) |
| `load` or `wear` of a wearable | Yes | `wardrobe.remove` of the new item |
| `wardrobe.remove` | Yes | The item's record, restored under its `i:N` (`wardrobe.restore`) |
| `prop.remove` | Yes | The prop's record (`scene.state` plus placement), restored under its `p:N` (`prop.restore`) |
| `prop.duplicate`, `prop.add` (camera, light) | Yes | `prop.remove` of the new prop; redone under the same id |
| `scene.restore` | Yes | The figure's `scene.state` before |
| `scene.clear` | Yes | Every prop's record, the lighting and the view in use |

**Paths that skip `/cmd` (C2).** Each becomes an op through `applyOp`.

| Path | Journaled | Inverse captured from |
| --- | --- | --- |
| Gizmo prop move (`GizmoHooks::edit` → `movedProps`) | Yes, press to release | The prop's transform at the press |
| Gizmo bone drag (`applyGizmoEdit`) | Yes, press to release | The bone's local transform at the press |
| Navigation looking through an unlocked camera prop (`cameraFromView`) | Yes, press to release; wheel steps by key and 800 ms | The camera prop's transform and target distance at the press |
| Free-view navigation (`applyInput`), the first-load fit (`frameIn`) | No (J3) | — |

**Not journaled (J3), or reads.** `select`, `camera.view`, `camera.frame`, `camera.goto` (its
`focalLength` journals as `camera.set`), `view.set` (display, grid, gizmo, pick), `anim.*`,
`dforce.resimulate` (recomputes from journaled settings), `render.mode`, `params.set`,
`settings.apply`; and the reads `hello`, `camera.get`, `scene.state`, `render.status`,
`render.budget`, `params.get`, `export.glb`, `app.timing`, `session.shutdown`.

**Derived state, never journaled.** What a composition, the collider's correction, dForce's drape or
a render mode's material lowering computes from the state above: replaying the ops recomputes it.

## Decisions for the owner

| # | Decision | Recommendation |
| --- | --- | --- |
| **J1** | Where history lives: the app (today) or the renderer | The renderer: it applies the edits in order and holds the state the inverses need |
| **J2** | Inverses: read from the topic mirror before sending (today), or captured by each handler as it applies | Captured by the handler, on the app thread |
| **J3** | What is undoable | Scene content (props, figures, materials, wardrobe, dForce settings), lighting, camera lenses, `view.use`, scene order. Not navigation, selection, playback or render settings |
| **J4** | Gesture boundaries | Renderer-bounded for viewport drags (press to release); explicit gesture ids from sliders; key and 800 ms as the fallback |
| **J5** | Ids after undoing a remove or a take-off | Restored under the same `p:N` / `i:N`; the app's alias table goes |
| **J6** | Recovery | An append-only journal written by the renderer beside the autosave; replayed after a renderer crash, and offered at the next start after an app crash. *Changed in C5:* a snapshot of records the renderer rewrites, not an op journal |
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
- **Done** (renderer f6c624d, f3d9214, 2572c53): `HostRenderer` (`src/host_renderer.hpp`), the
  fake (`tests/common/fake_host_renderer.hpp`), and `tests/test_fv_host.cpp`: load, dial, place,
  pose, material, wear and take off (the test library's new Box Shirt), and remove. The table is
  [Every mutation path](#every-mutation-path-c0) above.

### C1: the journal core (M *est.*)

- **Work:** `fv::Journal` (steps, merge, limit, the undo and redo cursors); `applyOp` for the panel
  edits (`prop.set`, `morph.*`, `pose.*`, `material.set`/`reset`, `wardrobe.visible`/`collision`/`cloth`,
  `dforce.enable`/`mode`, `lighting.set`, `scene.order`, `view.use`, `camera.set` on a camera
  prop), each capturing its inverse. `history.undo`/`redo` and the `history` topic. The app keeps its
  own undo until C4; the renderer's history runs beside it, unused by the UI.
- **Tests:** a round-trip oracle. Apply a sequence, undo all, and the whole scene's `scene.state`,
  lighting and placement equal the start; redo all, and they equal the end. A fuzz over random
  sequences of these ops, as `RetainedFuzz` does for the store.
- **Exit:** the oracle clean over the fuzz; protocol 10 lists the new commands and topic.
- **Done** (renderer 8a3309f):
  - `fv::Journal` (`src/fv_journal.hpp`) keeps the steps. `src/fv_host_journal.cpp` names what
    each edit touches (its scope) and reads that scope as ops before and after it applies. The two
    reads are the step's undo and redo, so a redo puts back the state the edit left, not the command
    as sent. An edit that changes nothing records nothing; one that throws after changing something
    still records what it changed.
  - The pending dials are read where they land, once a frame, in `applyPendingMorphs`.
  - `wardrobe.color` and `prop.add` moved to C3: the first is a job that reads a preset, and the
    second can only be redone under the same id.
  - `scene.clear` empties the history until C3 journals removals.
  - The app stays on protocol 9 and its own undo until C4.
  - Tests: `FvJournal.*` covers the steps; `FvHost.UndoingEveryEditPutsTheSceneBackAndRedoingThemBringsItForward`
    is the oracle, over three seeds of 120 edits, undos and redos on the box figure, its shirt, a
    camera and a spot light. It fails when one edit's scope is left out.

### C2: gestures (M *est.*)

- **Work:** viewport prop moves and bone drags as ops through `applyOp`, one step from press to
  release; `gesture` on `morph.set`, `material.set` and `pose.set` from sliders; the merge rules in
  the journal.
- **Tests:** a simulated press, drag and release through `/input` gives one step whose undo restores
  the start; two drags give two; a slider gesture of 50 steps gives one.
- **By eye:** drag a figure, a bone, a dial; undo each; each undoes as one. Only once the app
  undoes through the renderer (C4).
- **Done** (renderer caa267f):
  - A step can be a gesture. Its steps share a key with the gesture's id, merge whatever the time
    between, and its end closes it.
  - The gizmo's prop moves and the view's drags looking through an unlocked camera prop are
    journaled where they apply. Both use a gesture counted up at each release; the wheel's steps
    merge by key, as before.
  - Bone drags are journaled where the rig takes them, once a frame (`pose.drag`: all the bone's
    channels).
  - `morph.set`, `pose.set` and `material.set` take `gesture: {id, end?}`, protocol 11. The app's
    sliders send it in C4.
  - Tests: `FvJournal.AGestureIsOneStepWhateverTheTimeUntilItsEnd`, and four host tests: a prop
    drag, a bone drag, a drag of the view through a camera, and a slider gesture of 50 messages.
    Each pauses longer than the merge window mid-gesture and stays one step. The view's drag goes
    through `/input` (`FvProtocol::input`); the gizmo's through its hook, as the renderer calls it.
  - *2026-11-09, protocol 54:* a gesture is one step whatever commands it sends. A face capture
    (docs/face-capture.md) sends `morph.set` and `pose.set` every frame under one id; before, each
    command broke the other's merge and a capture filled the history. A step of the same id merges
    into the gesture's: a redo op replaces the one before it on the same things (the same command,
    the same names in its args), an undo op is kept only for what the gesture hadn't touched, so the
    step stays one op per thing. `gesture.label` names the step. Tests:
    `FvJournal.AGestureAcrossCommandsIsOneStepOfItsNewestOps`, `AGesturesIdKeepsItsStepsApartFromAnothers`.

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
- **Part 1 done** (renderer 4159782), the props:
  - Loads, `prop.add`, `prop.duplicate`, `prop.remove` and `scene.clear` are steps.
  - A removed prop's objects are kept (`kParked`, 4, the oldest dropped first), so its undo puts the
    same figure back under its id and a composition feeds it again. This is in place of measuring a
    reload first: keeping the objects costs nothing to restore.
  - Past the kept ones, `prop.restore` loads the prop again from its record: its scene-file part
    plus its place, under its id. The undo is then a job, and `history.busy` holds the next one
    until it is in.
  - Undo and redo read each op's way back as they apply it, so a load's redo is what its undo took
    away.
  - Worn items keep their `i:N` through a reload: `scene.state` lists each one's `id`, and
    `Figure::commitWear` takes the ids back.
  - Prop ids are never reused; `scene.clear` no longer restarts them.
  - Tests: the oracle now also adds, loads, duplicates and removes props and clears the scene,
    then undoes to the setup, to empty, and redoes everything. Over its three seeds, 40 restores
    come from kept props and 33 load figures again. `FvHost.ARemovedFigureComesBackUnderItsIdAsItWas`
    covers both ways.
- **Part 2 done** (renderer 6f54b8c), the wardrobe:
  - A wear the user starts (`wear`, or `load` of a wearable) is a step once it is committed. Its
    undo takes the new items off and puts back what it replaced (the same garment worn again).
  - `wardrobe.remove` is a step. Its undo is `wardrobe.restore`: the item's file worn again, its
    other items left off, the item under its `i:N` with its visibility, cloth, colour and its
    surfaces' edits. The undo is a job, as a reloaded prop's is.
  - Found on the way: `scene.state` counted a taken-off item's surfaces in its edit keys
    ("Shirt#2"), so a file written after a take-off and a re-wear named the wrong surface, and kept
    the dead one's edits. The keys now count only the surfaces in use.
  - Tests: `FvHost.AnItemTakenOffComesBackUnderItsIdAsItWas`, and the oracle wears and takes off
    the box shirt among its edits.
- **Part 3 done** (renderer b508673), presets and looks:
  - A pose, shape, property or material preset, `material.skin`/`eyes`/`makeup` and
    `wardrobe.color` are steps, journaled where they apply (after their file is read, after the
    add-ons). They rewrite surfaces, which no command puts back, so their step keeps the figure's
    whole look: its materials (surfaces and edits), the looks chosen, its dials, pose and which
    items show. `figure.look` puts a kept one back. A kept look goes once no step names it.
  - Whether one changed anything is read from the figure's `scene.state`.
  - An environment preset is a `lighting.set` step.
  - Not a step: `scene.restore`. It is how a scene file opens, which C4 makes one step with the
    loads around it.
  - Tests: `FvHost.APresetOrALookChoiceUndoesToTheLookBefore` (the surfaces as the Material tab
    shows them, undone and redone), and the oracle applies presets, skins, makeup and item colours
    among its edits. Three test presets were added to the test library.
- **Measured 2026-10-28** (fv.py, headless, the harness's Mirel with the SITB outfit and the bob
  hair): a removed figure comes back from its kept objects in 0.09 s (its composition 41 ms), where
  loading her took 2.40 s. A taken-off item is worn again from its file, so its undo takes as long
  as wearing it: 2.0 s for the hair, 5.5 s for the outfit's full load.

### C4: the app on the renderer's history (M *est.*)

- **Work:** the Edit menu, Ctrl+Z and Ctrl+Y call `history.undo`/`redo`, and the labels come from
  the topic. The sliders send `gesture` with their edits (protocol 11). `src/lib/undo`'s inverses and aliases go, and so do the viewport settle and the
  `beforeEdit` hook. The dirty flag follows the journal's revision. Behind a setting
  (`rendererUndo`) for one round of by-eye checking, then the default.
- **Tests:** vitest for the UI wiring; the C1–C3 oracles stand for the rest.
- **By eye:** a session of edits across every tab, then undo back to the start and redo forward.
- **Part 1 done** (renderer 95fb26e, protocol 12), the app on the renderer's history:
  - The Edit menu, the toolbar, Ctrl+Z and Ctrl+Y send `history.undo`/`redo`, and the labels are
    the `history` topic's. A step that loads waits for its job; problems are a notice. Behind the
    `rendererUndo` setting, on by default (Render › Undo). Off, the app's own, which starts again
    since it saw none of the edits made meanwhile.
  - The app looks at nothing before an edit and reads no viewport drags while the renderer keeps
    the history.
  - Sliders: a press anywhere in the window starts a gesture, and the release ends it a frame later
    (`src/lib/native/gesture.ts`), so the value a slider batched for that frame goes with it. Every
    `morph.set`, `pose.set` and `material.set` sent meanwhile carries its id. Arrow keys and typed
    values fall back to the 800 ms merge.
  - A scene file opening is one step: `history.begin {label}` and `history.end` around it. The
    journal adds up the steps between (a group: redo ops in order, undo ops the other way round),
    since a gesture's merge keeps one scope's last state. `scene.restore` needs no step of its own:
    it acts on props the same group added, whose undo reads them whole. The file's lighting is
    waited for (`NativeClient.lightingSent`) before the end. Undo is refused and `busy` is set
    while a group is open.
  - `history.clear`: after the renderer starts and takes the app's settings (their lighting is not
    a step), and after a crash's copy opens.
  - The unsaved mark: an undo or a redo counts as an edit. Following the journal's revision (back to
    the saved step is saved again) is left for later.
  - Tests: `FvJournal.AGroupIsOneStepOfEverythingRecordedInIt`, `FvHost.ASceneFileOpeningIsOneStep`
    (a clear, a load, its restore, places and lighting; undone to the scene before and redone to the
    scene opened), vitest `gesture.test.ts`, `rendererHistory.test.ts`, and two in `scene.test.ts`.
- **Part 2 done** (after the owner's by-eye check, 2026-10-28): the app's own history went:
  `src/lib/undo/stack.ts`, the inverses, aliases and viewport settle in `history.svelte.ts` (now the
  two commands and the topic's labels), `NativeClient.beforeEdit`, its `history` flag, the history
  reset and remap hooks, `record: false`, `restoreProp`, and the `rendererUndo` setting. After a
  crash the recovered copy starts the history again (the question no longer says undo carries on);
  C5 brings the edits after the copy back.

### C5: recovery (M *est.*)

- **Work:** the renderer appends each committed step to `journal.jsonl` and truncates it at each
  autosave. After a renderer crash the app reopens the autosave, then sends the journal's tail as
  ops. At startup, a journal newer than the last save is offered back (today an app crash offers
  nothing).
- **Tests:** a host test kills nothing but replays: snapshot plus journal tail equals the scene
  before; a torn last line is ignored.
- **By eye:** end the renderer's process in Task Manager mid-session; the scene comes back with the
  last edit.
- **Done** (renderer 80259f2, protocol 13), with the mechanism changed (owner, 2026-10-28):
  - Why: replaying a step's ops needs what the renderer held in memory. A preset's or a look's step
    names a look kept there (`figure.look`), and a removed prop's undo the objects kept there; a
    renderer started afresh has neither.
  - The renderer keeps the scene itself (`recovery.file {path}`): the ops that put every prop back
    under its id, as `scene.clear`'s undo has them (each prop's record, then what rides on what),
    then the order, the lighting, the view in use and the free view. It is rewritten a second after
    the changes pause (a step recorded, undone or redone, a job ended), captured on the application
    thread and written on a worker, whole, then renamed into place.
  - `scene.recover {path}` runs those ops as an undo runs its own, the props loading again under
    their ids; `recovery.peek` says how many props a copy holds and when it was kept.
  - The app: each time a renderer runs, the copy the last one kept is offered back ("the renderer
    stopped", or at the start "the app closed without its scene being closed"), then the renderer
    keeps this scene there. Closing the window as meant takes the copy away. The app's 60 s
    `autosave.fvscene` is gone. A scene brought back counts as unsaved.
  - Tests: `FvHost.AKeptSceneComesBackInAnotherRendererAsItWas` (a dressed, posed, edited figure, a
    camera riding on it and looked through, a light, the order and the lighting, kept and put back in
    a fresh host as it was; a look chosen after it kept too; a torn copy refused; closing takes it
    away), vitest `sceneGuard.test.ts` (4).
  - **Measured 2026-10-28** (the same dressed Mirel, four copies after dial edits): the capture
    never reached the 5 ms it logs at; the copy is 3 KB.

### C6: scripting (S–M *est.*)

- **Work:** `scripts/fv.py`, a small client that starts a headless renderer (as the harness does)
  and offers the ops as functions (`load`, `set_dial`, `pose`, `wear`, `undo`, `save`). The harness
  moves onto it.
- **Exit:** the harness runs on the client unchanged in what it measures.
- **Done** (app only; no renderer change):
  - `scripts/fv.py`: `Session` starts texserve and a copy of the built renderer headless, applies
    the library settings, and stops both on close (`with fv.Session() as s:`). The ops: `load` (the
    prop's id), `wear`, `set_dial`, `pose`, `state`, `undo` and `redo` (the step's label), `group`
    (a `history.begin`/`end` step), `save` (an .fvscene the app opens: the props as `nativeScene`
    records them, the view, the render mode; the lighting and Render options stay the app's). An op
    that starts a job waits for it and for the jobs it set off; `cmd` sends any other command.
  - The harness imports the protocol (`Renderer`: commands, topics, jobs, stream, MCP timers) and
    starts through `Session`; its steps, timers and output are as before, its exe copy still
    `vk_gltf_renderer_baseline.exe`.
  - Tests: `scripts/test_fv.py` (8, a fake host: jobs waited on, failures raised, a group closed on
    error, the saved file's shape), and a smoke run on a real headless renderer (Mirel loaded, a
    dial and a bend as one step, undone and redone, saved).
  - Exit met: `--quick` on the same build, the harness before the client (`20261028-191935-c6-old`)
    and on it (`20261028-192308-c6-client2`): `baseline-gate.py`, no regression beyond the noise
    in 15 measures. The client's first run (`-c6-client`, before the old one) read the add-ons'
    files cold (3.46 s against 1.63 s); run second, 1.62 s.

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
