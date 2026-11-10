# Figure Viewer: vertical inspection, 2026-10-30

From reading code only; nothing was run. Severities are the verifiers', after merging duplicates.

Worked through since, each finding marked where it stands, with a tag in its heading: fixed on 2026-10-30, H1, H2, H3, H5, H6, H7, H8, H9, H13, H14, H16, H17, H18, M11, M46 and L29; on 2026-10-31, H4, H10, H11, H15, H12, M1, M2, M9, M13, M14, M15, M18, M19, M20, M21, M26, M27, M28, M30, M31, M32, M33, M35, M37, M38, M39, M40, M41, M42, M43, M44, M48, M62 and M64; partly fixed, M29 and M51. By unit tests unless a finding says otherwise; none has been looked at in the app yet. Every other finding is as first written.

## Verdict

The core of Figure Viewer is better built than its size suggests: the journal, the retained residency layer, the lifecycle lock, the path tracer's estimators, the BSDF lobes and the texture cooker all held up when traced, and no route was found from a web page to IPC or loopback. The damage sits at the seams between those parts. A saved scene is a recipe (reload, then apply a diff), keyed by session-dependent ids and tied to a file path the renderer knows nothing about, so reopening, undoing or recovering can silently produce a different scene, and a normal save can then overwrite the good file. Completion is claimed on acceptance rather than on result, and most failures end in native.log or the console rather than in front of the user. File content is trusted at the load boundary in several places, which gives heap writes and a UNC escape from a hostile or damaged file, and any uncaught exception or failed GPU allocation ends the process. Some everyday controls are also broken outright: shortcuts die after using a slider, the selection outline never draws, and environment controls corrupt a still. Everything here comes from reading the code. Nothing was run, so visual magnitudes and costs are estimates unless a finding says otherwise. No finding is rated critical, because verifiers lowered those to high for needing a missing asset, an unusual sequence or a crafted file. Tests are strong inside each layer, but nothing runs them automatically and the layers holding saving, process lifecycle, HTTP and presentation have almost none.

## Themes

### A saved scene replays a load and applies a diff, instead of recording the state

The file stores non-zero dials, currently worn items with a rel, and five fixed look slots. Opening reloads the source and layers those on top. Anything the user removed, zeroed, hid or stacked in another order has no representation, so it comes back or goes wrong on reopen, duplicate, recovery and reload-undo. Undo uses a second representation (material snapshots), so the file and undo disagree.

Findings: seams-2, scene-4, figure-9, scene-5, seams-4, presets-and-looks-2, presets-and-looks-4, presets-and-looks-5, presets-and-looks-9, materials-8, scene-14, seams-7, figure-2, scene-3

### Items and surfaces have no stable identity across sessions

Worn items are keyed by a wear counter that only rises, restored ids are assigned by position, material keys are a running count over live surfaces, and looks are snapshots by material index. Any removal or reload shifts them, so values miss or land on the wrong garment. Single-piece test fixtures hide this.

Findings: figure-2, scene-3, scene-5, figure-9, presets-and-looks-8, materials-8

### Which file this scene belongs to, and whether it is saved, is held only in the page

app.scenePath and the edited flag are not tied to the renderer's history or session. Undo, restart, reload and partial opens all change what the scene is without touching them, so Save writes to the wrong file or a partial open counts as clean. The one guard exists only in checkAlive.

Findings: scene-1, lifecycle-4, frontend-4, denoisers-gpu-failure-1, figure-3, scene-2, frontend-1, lifecycle-7, frontend-9

### One fixed recovery file is overwritten as soon as a session arms it

recovery.file is sent in a finally block and marks the copy dirty at once, whatever the restore did. Only the first instance's process owns the path by accident, and the write path has unchecked flush and rename steps, so the safety copy is weakest exactly when it is needed.

Findings: lifecycle-2, scene-6, denoisers-gpu-failure-2, lifecycle-8, lifecycle-9, lifecycle-12

### Success is reported when a command is accepted, not when its result exists

Image saves, exports, sequences, wears and installs answer as soon as they are queued or partly done. The result (a written file, the requested size, a converged still, a complete package) is never checked, even though render.capture shows the right pattern.

Findings: scene-8, seams-5, frontend-5, frame-2, scene-9, frontend-6, rtx-3, rtx-4, library-14, library-3

### Failures stop at native.log or the console, because no channel carries them to the user

Texture probes, refused frame sizes, denoiser and DLSS state, GPU solver faults and most discarded command rejections have no route to a notice. Crash reasons are then destroyed by the next start. The user sees a flat surface, a soft viewport or a generic stop message and has to guess why.

Findings: materials-5, frame-3, rtx-10, denoisers-gpu-failure-5, frame-5, denoisers-gpu-failure-7, denoisers-gpu-failure-9, rtx-2, rtx-4, frontend-12, live-11, engineering-2, denoisers-gpu-failure-3, lifecycle-13, lifecycle-10, seams-9, presets-and-looks-11, materials-13

### File content is trusted at the load boundary

Polygon rows, glTF indices, DSON urls, nesting depth, bone parents, slot counts and scene-file values go straight into heap writes, path joins, recursion and GPU reads. Neighbouring code validates the same kinds of input, so the checks exist but are not at one choke point.

Findings: figure-1, bsdf-and-hair-2, retained-1, retained-10, presets-and-looks-1, presets-and-looks-10, figure-14, figure-feed-gpu-4, library-1, library-6, library-14, figure-15, scene-12, scene-15, lifecycle-1, seams-1

### An exception that leaves a guarded block ends the process

httplib's providers, worker threads, the per-figure frame loop and the cook server's workers have no catch-all, and strict JSON dumps throw on any bad byte. A recoverable failure in one pass or one event therefore becomes std::terminate, a dead worker or a job that never ends.

Findings: lifecycle-1, seams-1, presets-and-looks-10, figure-7, live-8, figure-feed-gpu-2, presets-and-looks-12, materials-3, materials-13, library-7, scene-15

### Any failed GPU allocation exits, and the budget is asked on only one path

NVVK_CHECK calls exit, and refuseFrameSize is consulted only on /size, priced by the mode being drawn. Mode switches, wears, shadow sizes and denoiser targets allocate unasked, and the exit itself runs static destructors under live threads.

Findings: frame-4, denoisers-gpu-failure-4, retained-6, figure-feed-gpu-5, realtime-renderer-9, denoisers-gpu-failure-6, denoisers-gpu-failure-10, denoisers-gpu-failure-12, denoisers-gpu-failure-8, materials-1, seams-3

### Writes to user files do not use the atomic helper that already exists

settings_file::write_atomic exists one module away, but scene saves, GLB output, install records and the cooker write in place or without a flush. Its fixed temporary name and missing serialisation also undercut settings and overrides.

Findings: lifecycle-5, figure-4, scene-7, seams-6, frontend-3, engineering-1, lifecycle-9, lifecycle-11, library-2, library-15, materials-12, figure-15

### Kind and role are guessed from substrings of names and paths

Unanchored regexes over surface names, file paths and item names decide flesh versus cloth, hair versus clothing, makeup versus preset and which generation an item fits. Author naming therefore changes shading, collision, list placement and replay.

Findings: presets-and-looks-3, presets-and-looks-7, library-4, library-5, figure-13, presets-and-looks-5

### Restarting the still is decided per call site, not by what changed

Reset-on-change is opt-in per renderer parameter, selection always resets, whole parameter batches fire callbacks regardless of change, and refined meshes report catch-ups as writes. Some changes corrupt or ignore a still while others throw away samples for nothing.

Findings: rtx-1, rtx-5, rtx-9, retained-3, figure-feed-gpu-6

### Each pass and ray kind has its own visibility rule

Shadow rays, path rays, the prepass, the shadow map and the occlusion pass each decide separately what blocks light and what a cutout or transmissive surface is. Their comments assume the others agree, and they do not.

Findings: bsdf-and-hair-1, bsdf-and-hair-6, rtx-8, realtime-renderer-1, realtime-renderer-2, realtime-renderer-3, realtime-renderer-4

### Ordered commands block on the application thread, with no merging or bound

Ordered client commands wait one at a time for one queue swap per frame, each with a 30 s drop and sometimes an unbounded wait. Drags fall behind, slow frames silently drop settings, and closing the window waits on all of it.

Findings: live-2, live-4, lifecycle-3, lifecycle-6, frontend-8, scene-11, lifecycle-12

### Paths pass through narrow strings and hand-rolled URIs

path::string() converts to the system code page, and uriOfPath, decodePathFromUri and decodeUri do not agree on encoding. Names with non-ASCII characters, spaces or plus signs therefore fail, lose prefetch or corrupt logs, in ways the development machine never shows.

Findings: figure-6, scene-10, materials-9, materials-10, lifecycle-1, seams-1

### Shared renderer code still gates on legacy scene state

The windowed editor's objects remain, and shared code reads them in host sessions. This produced the missing selection outline and the prefetch leak, and render tests still exercise the legacy path rather than the one the app runs.

Findings: retained-2, retained-4, retained-7, realtime-renderer-10, retained-11

### native.size is one field doing three jobs

It means the viewport's size, the last size asked for and the size applied. A refusal or an export leaves it wrong, and readers such as the export dialog, the field of view and restart take it as true.

Findings: frame-2, frame-3, rtx-10, denoisers-gpu-failure-5

### Everything is sent and rebuilt whole on the UI or application thread

The library index, morph topics and figure copies move as whole objects through IPC and deep proxies and are rebuilt per change. Costs scale with what is installed rather than with what is used.

Findings: library-9, library-10, frontend-14, figure-12, live-6, frontend-11, figure-5

### Nothing identifies the renderer build the app is talking to

The only check is a hand-bumped protocol integer, and it misses most contract changes. Unknown-parameter handling depends on matching message text, so a stale exe produces symptoms rather than a message.

Findings: engineering-6, seams-10, engineering-4, rtx-2

### Tests stop at layer boundaries and nothing runs them

There is no CI or single verify command, the Rust suite is on no script, and native.svelte.ts, actions.ts, the HTTP gate and presentation are mocked or unlinked. Tests call solvers directly with unscaled roots and single-piece fixtures, so seam bugs pass.

Findings: engineering-5, engineering-8, engineering-13, live-1, scene-3, seams-8, retained-7

### Documentation is kept by hand and has drifted from the code

The README, the Done table, header comments and shader notes repeat constants and symbols by hand, and no check ties them to the tree. They now describe deleted tools, old numbers and fixed limitations, and one Done row cites a test that does not check its claim.

Findings: engineering-9, retained-11, figure-feed-gpu-10, engineering-10, rtx-11, seams-12, engineering-11, bsdf-and-hair-13, denoisers-gpu-failure-13, engineering-14, engineering-15

## High

### H1. [Done] Fit dials on worn items are saved under a session-dependent key, so reopening loses them or moves them to another garment

- Kind: bug. Status: fixed 2026-10-30 (renderer c0daa35). Effort: M. Ids: figure-2
- Where: native/vk_gltf_renderer/figure/figure_wardrobe.cpp:350 commitWear; src/fv_host_scene.cpp:391-393 sceneState, :471-476 sceneRestore
- Checked by hand: read: key and channel naming hold

Each wear gets a key 'w' + a counter that only rises, and adjustment channels are named id@key. On reopen the items are worn fresh with no gaps, so after any earlier take-off, replace or re-wear the keys no longer line up. Trigger: try something on, remove it, set Loosen Neck on another item, save, reopen. The user gets a vague 'N morph dials not found', or the value lands on a different garment with the same modifier, and the next save drops it for good. Undo of a take-off also loses the dials, because itemRecord carries none.

**Fix:** Save an item's dials with the item as {modifier id: value} and map them to the current key on restore (or derive the key from rel plus piece). Add them to itemRecord so undo keeps them. For existing files, fall back by modifier id when exactly one worn item has that dial.

**Result:** An item keeps its key across a save and a take-off's undo, instead of the file holding {modifier: value} per item: the dial names stay right, and so do history steps that name them. A take-off carries the item's dials. An older file goes to the one worn item with that dial; among several, its old key is all there is to go by, so it can still land on the wrong garment. Found on the way: a wear's new fit dial stayed out of the morphs topic until something else changed the list (addLazy didn't bump the list version).

### H2. [Done] A morph dial set to zero comes back at the character's value on reopen, duplicate, recovery and reload-undo

- Kind: bug. Status: fixed 2026-10-30 (renderer c0daa35). Effort: M. Ids: seams-2, scene-4
- Where: native/vk_gltf_renderer/src/fv_host_scene.cpp:391-393 sceneState, :467-477 sceneRestore shape
- Checked by hand: read: holds

sceneState saves only dials whose value is non-zero, a character load sets its preset's dials, and restore sets only the dials listed in the file. Trigger: load a character .duf that sets dials, turn one to 0 or press Reset morphs, then save and reopen or Duplicate. The dial returns at the preset's value, and after Reset morphs the whole character shape returns. The figure silently has a different body or face and the file looks fine. Pose avoids this by comparing against the loaded value.

**Fix:** Record each channel's value as loaded and save every channel that differs from it, zeros included, as pose does. An absent dial keeps meaning 'as loaded', so old files stay valid. Add a host test that zeroes a preset dial and round-trips it.

**Result:** As proposed: each channel records its loaded value and the file holds what differs, zeros included. Reset morphs round-trips.

### H3. [Done] Ctrl+Z and every other shortcut stop working after using a slider, switch, checkbox or select

- Kind: bug. Status: fixed 2026-10-30 (app a8d5479). Effort: S. Ids: frontend-2
- Where: src/lib/commands.svelte.ts:137 isField, :149-150 handleKey
- Checked by hand: read: holds

The 'typing' check looks at the tag name only, so an input of type range or checkbox counts as a text field, and focus stays on it after the click (standard browser behaviour, not observed here). Trigger: drag a morph, pose, light or material slider, tick a switch, or pick from a select, then press Ctrl+Z, Delete, F, R, G or W/E/S. Nothing happens and no error appears, though panel tooltips say Ctrl+Z brings it back. Only clicking elsewhere or the toolbar's undo button helps. A unit test pins this behaviour.

**Fix:** Treat only text entry as typing: textarea, contenteditable, and input types other than range, checkbox, radio, color or button. For a focused select, exempt only its own keys and let Ctrl bindings through. Extend the test to input types.

**Result:** Sliders, switches and checkboxes no longer count as typing; a select does unless Ctrl or Meta is held.

### H4. [Done] A full sync lowers without the tone reference, so toned skin loses its base map after a wardrobe change and a restored scene tones wrongly

- Kind: bug. Status: fixed 2026-10-31 (renderer 46cde20). Effort: M. Ids: figure-feed-gpu-1
- Where: native/vk_gltf_renderer/figure/gltf/gltf_build.cpp:230 requestOptions; src/fv_materials.cpp:625-631 refresh, :167-182 extend
- Checked by hand: traced in full, and held by `FigureFeedTone.*`. Geometry fallbacks still lower materials (an emitter's strength follows its area); with the key agreed they change nothing else

Only FvMaterials::refresh sets toneReference, while the feed's full sync lowers without it, which changes the texture key for every skin surface whose map is not the reference. The key misses, the slot is erased, and extend then records that state, so nothing repairs it. Trigger: set a skin tone, then wear an item, take off or show a geograft, or make an edit that forces a full sync. The torso keeps its toned map while face and limbs go flat, and the panel still shows the tone. A restored scene finds its maps but tones each surface against its own mean, giving seams. A bake in flight also loses its map until it lands.

**Fix:** Compute toneReference in build::lowering and requestOptions so feed, FvMaterials and pre-cook agree on the key. Stop a full sync dropping a map on a miss by keeping the current payload or marking it waiting. Geometry fallbacks should not re-lower materials. Add a test: tone, wear, assert each skin surface keeps its base texture.

### H5. [Done] Undoing a take-off from a multi-piece file strips the file's other pieces, and undo then redo of its wear leaves one piece

- Kind: bug. Status: fixed 2026-10-30 (renderer c0daa35). Effort: M. Ids: scene-3
- Where: native/vk_gltf_renderer/figure/figure_wardrobe.cpp:355-366 commitWear; src/fv_host_wardrobe.cpp:352-362 only branch, :596-599 wardrobeRestore
- Checked by hand: read: holds

wardrobeRestore re-wears the whole file with only=true. commitWear first removes every worn item sharing a source with that file, including the sibling pieces, and the only branch then removes the new copies except the requested one. Nothing puts the siblings back. Trigger: wear an outfit or a hair with several pieces, take one off and press Ctrl+Z, or press Ctrl+Z on the wear and then Ctrl+Y. Clothing silently disappears with its surface edits, colours and cloth settings, and redo keeps only the last piece. The test uses a single-piece shirt, so it passes. Related, unitemised: wornItemFor (src/lib/actions.ts:156) takes off only the first piece of a multi-piece file, so a hair worn as cap, base and curls needs three clicks.

**Fix:** Skip the replace step for an only wear, or limit it to items whose sources overlap the kept pieces. Add a two-piece item to the test library and the oracle.

**Result:** A piece coming back replaces only its own garment. A piece taken off also stays off when the scene is reopened. The related click count is still open: wornItemFor takes off only the first piece of a multi-piece file, so a hair of three pieces needs three clicks.

### H6. [Done] A partial Library preset erases the chosen skin or eyes from the saved scene

- Kind: bug. Status: fixed 2026-10-30 (renderer 8447095). Effort: M. Ids: presets-and-looks-2
- Where: native/vk_gltf_renderer/src/fv_host_looks.cpp:406-412 presetChangedEyes, :608 applySkin; src/fv_host_scene.cpp:404-413
- Checked by hand: read: holds

Choosing a skin removes it from materialPresets and stores it in f.skin. Then any ordinary preset that touches one skin surface (lash colour, nail polish, tattoo) resets f.skin and records itself as the skin, so the chosen skin is recorded nowhere. The live view stays right. After save and reopen, or recovery, the figure has the character's own skin plus the small preset, with no problem reported. Until then the Skin section names the lash or nail preset as the current skin. Eyes behave the same for a mixed preset that touches eyes and something else; an iris-only preset is a clean swap and is not affected.

**Fix:** Keep f.skin and f.eyes set when a preset is laid over them, add the preset to materialPresets as a later layer, and replay it after the choice. Name a preset as the skin only when it covers the skin, not one surface.

**Result:** A preset over more than half of the skin or eyes is them, as before; over less it lies over the choice and goes in the file as materialPresetsOver, replayed after it. The half is a judgement, not a measurement, so a preset over most of a figure's skin surfaces still takes the name. Eyes share the skin's code, but the test figure has no eye surfaces, so only the skin path is tested.

### H7. [Done] In the app the selection outline is never drawn and Frame selected does nothing

- Kind: bug. Status: fixed 2026-10-30 (renderer 27672ce). Effort: S. Ids: retained-2
- Where: native/vk_gltf_renderer/src/renderer.cpp:3505-3510 silhouette, :4456-4482 selectEntity
- Checked by hand: read: holds

Host sessions select through m_selectedEntity, but silhouette() still gates on the legacy m_sceneSelection, which nothing sets in the app. Each frame it clears selectedRenderNodes and skips the outline pass. Trigger: click a prop or pick in the outliner, then press Shift+F or a Selected button. The gizmo shows but there is no outline, mesh-pick's surface outline is gone too, and framing silently fits an empty box and does nothing. This has been so since P4 (2026-10-28). The fake renderer in tests stubs selection, so no test sees it.

**Fix:** Gate the silhouette on selectedRenderNodes in host sessions and do not clear the set there. Audit the remaining m_sceneSelection reads against the plan's legacy gates. Once fixed, re-check the disputed sheer-pass selection finding.

**Result:** Costs something: a selection on a moving DLSS frame now pays the selection ray, about 8% of a moving trace by the earlier measurement in the code (30.2 vs 27.9 ms), not measured again. It was absent while the outline was broken.

### H8. [Done] Environment Intensity, Background, Blur and background colour don't restart the still, so they mix into it or do nothing

- Kind: bug. Status: fixed 2026-10-30 (renderer 27672ce). Effort: S. Ids: rtx-1
- Where: native/vk_gltf_renderer/src/renderer.cpp:245, 259, 268-269 parameter registration; src/fv_host_lighting.cpp applyLighting
- Checked by hand: read: holds; only changed params are sent and no change detection covers these

These four parameters have no reset callback, unlike the ground, shadow and rotation ones, and the host has no reset to call. Trigger: move them in the Light tab while a still accumulates or after it converged. On a Refined still the slider appears dead until the view moves, and the static Real-time view behaves the same. On a refining still the result is a blend: raising Intensity from 1 to 4 at sample 100 of 128 converges near 1.66 and is badged Refined and exported as final. A background switch leaves a ghost of both. The comment in rtx.ts assumes the opposite.

**Fix:** Add callbackSuccess = resetFrame to the four parameters. To remove the class, compare the SceneFrameInfo built each frame with the last one drawn and treat a difference as changed, keeping tonemap parameters out.

**Result:** The still restarts on each of the four changes; checked in the harness by the sample count falling back.

### H9. [Done] Any surface whose name contains 'ear', 'arm', 'leg', 'lip', 'neck' or 'brow' is classed as skin or hair, whatever item it is on

- Kind: bug. Status: fixed 2026-10-30 (renderer 41f1457). Effort: M. Ids: presets-and-looks-3
- Where: native/vk_gltf_renderer/figure/materials/surface.cpp:18,24 classify; figure/materials/lobes.cpp:107-122 skinRole; figure/materials/lower.cpp:651-678
- Checked by hand: read: holds; Measured is the app default

classify runs unanchored regexes over the surface name alone, and lowering trusts the result with no item context. Surfaces called Underwear, Pearl, Armor, Leggings, Necklace, Clip, Handbag, Body, Garment or Surface become skin, and Brown Leather becomes hair. In the app's default Measured skin mode such a surface takes the skin walk regardless of its translucency weight, so under RTX a pearl necklace or leather armour renders as translucent flesh. A 3Delight item also loses its own specular for skin's. The result silently depends on how the product's author named the surface. How bad it looks needs a look in the app; the wrong lowering does not.

**Fix:** Pass context to the role: flesh only for the figure's own mesh or an Anatomy item, not clothing. Use word boundaries in the regexes. Add tests for these names.

**Result:** Names match by whole words, split at capitals, digits and punctuation, and a surface reads its name knowing what its mesh belongs to: a body, a hair item, or anything else. Only a body has flesh, except a surface that says "skin" ("Skin_Mat" on an outfit that shows skin). Across the library 1,712 of 19,833 surfaces moved, and all 560 on the Genesis 8 Female and Genesis 9 base figures and characters kept their kind and lowered row. Clothing read as skin fell from 514 surfaces to 18 and props and environments still read as flesh on 14, such as "Skin" and "WAll_Back". What stays: a rigged prop that is its file's main figure and isn't marked wearable or prop still reads as a body. A 3Delight item's specular changes with its kind, so older clothing can look different. Not looked at in the app.

### H10. [Done] Shadow rays hit back faces that path rays cull, and every opaque DAZ surface is single-sided, so light leaks under clothing

- Kind: bug. Status: fixed 2026-10-31 (renderer 4c13971). Effort: M. Ids: bsdf-and-hair-1
- Where: native/vk_gltf_renderer/shaders/raytracer_interface.h.slang:63, :90, :203; figure/materials/lower.cpp:352
- Checked by hand: measured: 55% too bright under a single-sided quad, 0 after (tests/render/single_sided.py). The garment scenario had already gone with renderer 62d9868, the same day. Fixed the other way than offered below: bounces see both faces and the camera culls, since shadow rays culling too would stop a roof facing the sun shading anything; so a figure stays one-sided

An opaque garment with no opacity map is single-sided. Path rays cull its inner face and pass through, while shadow rays hit that face and report occlusion, so the two estimators disagree about the same geometry. Trigger: a dressed figure in the path tracer wearing a one-layer garment with no opacity map. Skin under it gets environment light through the cloth at the BSDF's MIS share, contact darkening at necklines and hems is lost, and the inner sides of skirts and sleeves are see-through to the camera, which Iray never does. Garments with a modelled inner layer or an opacity map are unaffected. The size of the leak needs a render; the panel's doubleSided edit is a workaround.

**Fix:** Make the two ray kinds agree in one place. For DAZ content, lower every surface as double-sided. For single-sided glTF, have shadow rays cull too or document that they don't. Add a test that a BSDF ray and a shadow ray see the same occluder on a single-sided quad.

### H11. [Done] Dragging Base color on a surface whose colour is baked starts a texture cook per frame

- Kind: bug. Status: fixed 2026-10-31 (renderer 95ae66f, app panel). Effort: M. Ids: materials-2
- Where: src/components/SurfaceValues.svelte:50; native/vk_gltf_renderer/figure/materials/texture_request.cpp:66; src/fv_materials.cpp:635-649, :685-702
- Checked by hand: traced: the factor is in the key under makeup, a hair's translucency and a flat cutout; each refresh spawned a thread. All three of the fix done, but one runner per figure rather than per material; a flat cutout no longer bakes its colour, the other two apply on release

The picker sends a value each frame, and on these surfaces the colour is part of the bake's key, so every step is a new cook with an uncapped, uncancellable worker thread. Trigger: drag Base color on a hair card with a translucency map, a PBRSkin surface with Makeup Weight above 0, or a cutout with no base map, worse in 'All N surfaces' scope. The colour lags by seconds and the CPU stays pegged long after release. Each frame can add a cache entry of about 8-20 MB plus a full decoded chain in RAM. Up to 16 server workers are held, so a load started then can reach the 30 s probe timeout. Eyes, tone and makeup colours use onchange for this reason; base colour was missed.

**Fix:** Publish that a colour edit bakes, as eye.baked does, and use onchange there. Better, keep the factor out of the bake where the maths allows. bake() should keep one worker per material with a newer request replacing a queued one, and unused bakes should not be prefetched.

### H12. [Done] Alpha cutout (MASK) surfaces lose their holes in the Real-time view

- Kind: bug. Status: fixed 2026-10-31 (renderer 5d276c5). Effort: M. Ids: realtime-renderer-1
- Where: native/vk_gltf_renderer/shaders/gltf_raster.slang:559, :761-763; src/scene_material_bits.hpp:52-54; src/renderer_rasterizer.cpp:1327,1330
- Checked by hand: read: holds

MASK materials go only in the blend list, so the prepass that tests the cutoff never draws them, and the blend pass skips its own test because prepassDepth says the prepass already did it. A fully clear texel is shaded and written opaque. Trigger: any glTF with alphaMode MASK (foliage, fences), or Material tab > Alpha mode > Cutout, viewed in Real-time. Holes show as solid surface in the texture's colour in the default preview, while shadows and RTX still have the holes, so the views disagree with no explanation. Stock DAZ cutouts go out as BLEND and are unaffected. The README says cutouts are tested in the prepass, which is false.

**Fix:** Either test the cutoff in fragmentMain whenever the draw comes from the blend list, or put MASK in the opaque buckets so the prepass tests it, which also gives occlusion. The second needs the legacy buckets and rayVisibility checked. Add a unit test on list membership against prepass contents and correct the docs.

**Result:** MASK now goes in the solid lists, the second fix offered: the prepass tests the cutoff, the main pass's EQUAL depth keeps only those texels, and it gets the occlusion and shadows of its own depth rather than what's behind it. A cutout that also transmits stays in the blend list and is tested there, solid draw only. Unit tests only; nobody has looked at a cutout in Real-time.

### H13. [Done] A scene opened with missing content is marked saved and keeps its path, so the next save erases what failed to load

- Kind: bug. Status: fixed 2026-10-30 (renderer 41b1e09, app fbc6365). Effort: M. Ids: figure-3, scene-2, frontend-1
- Where: src/lib/actions.ts:350-354 loadScene, :313 saveScene; src/lib/native/scene.ts:210-212, :223, :285
- Checked by hand: read: holds

openScene collects failures and only shows notices, then loadScene adopts the file and marks it saved as on full success. Trigger: open a .fvscene while the library drive is unmounted or a product is uninstalled, then press Ctrl+Shift+S. Saving writes only what is live, so figures, garments, dials and presets that failed are permanently gone from the file with no question. Closing raises no prompt either. Children of a missing parent also jump, because they go to the root and keep a parent-relative transform. Notices do appear (errors stay, others expire after 9 s), but none says a save makes the loss permanent. If every prop fails the save is refused, unless a camera or light survived.

**Fix:** Have openScene return its problems. When any exist, keep the scene unsaved, clear scenePath so Save asks where, and say 'Loaded with N problems' in a notice that stays. Better, carry unresolved props and worn records through the file so a later save loses nothing. Resolve model and HDRI paths relative to the scene file first.

**Result:** As proposed, with the restore job reporting its problems.

### H14. [Done] Ctrl+Shift+S overwrites the wrong file after undoing an Open, or after a renderer restart

- Kind: bug. Status: fixed 2026-10-30 (renderer 41b1e09, app fbc6365). Effort: M. Ids: scene-1, lifecycle-4, frontend-4, denoisers-gpu-failure-1
- Where: src/lib/actions.ts:313, :351; src/lib/state/native.svelte.ts:285-299 stop, :467-471 restart, :557 checkAlive; src/components/RenderPanel.svelte:55-68 clearShaders; src/lib/undo/history.svelte.ts:32
- Checked by hand: read: holds for undoing an Open; restart flow not traced

app.scenePath is not tied to what the renderer holds. Flow one: with a.fvscene open, open b.fvscene, press Ctrl+Z, then Ctrl+Shift+S, and scene A's content goes over b.fvscene. Flow two: with a file open, use Render > Clear shader cache (or Restart on a hung renderer), answer 'Leave it' or get a partial recovery, add anything and save, and the old file is replaced by an unrelated or partial scene. No prompt or backup, and the toolbar still shows the old name. checkAlive's comment states the rule 'Ctrl+Shift+S must not write over it', but only that one path applies it. A fully successful recovery saved to the same file is legitimate.

**Fix:** Tie the file to the scene: carry an opaque sceneFile token in the group step and history topic so undo and redo move it, or clear scenePath on undo or redo crossing an Open. Put the 'scene went with the process' rule in stop(), restoring the path only after a full recovery. Ask before Clear shader cache when the scene has props.

**Result:** An undo or redo over an Open, or a renderer stop, lets go of the file; a full recovery takes it back.

### H15. [Done] Live dForce gives the solver matrices in the wrong space, so a pose change can collapse the body and pinned cloth to 1/100 size

- Kind: bug. Status: fixed 2026-10-31 (renderer e13a7a1). Effort: S. Ids: live-1
- Where: native/vk_gltf_renderer/figure/dforce/dforce.cpp:382 currentBones, :505 pumpLive; src/fv_host_figure.cpp:139-140
- Checked by hand: measured. The mismatch reaches the solver on a real figure (scale 0.01000). The collapse shows in a unit rig (y = 3 to 0.03); on Mirel in SITB no garment shrank and the drape simply didn't follow (0.00 cm against 0.69), so the stall and device loss estimated below were not seen. Old code not run on the GPU

The host scales the figure root to metres after binding, and attachSkin cancels that scale, but currentBones returns raw bone matrices still carrying 0.01. Trigger: dForce Live or Live (GPU), then a bone change that moves no mesh that frame, such as a root or hip move with no corrective, a bone without one, or any bone before lazy corrective files land. Bones that move a corrective take the correct rebuild path instead, so that drag debounces to a full settle rather than following. When it fires, kinematic vertices sweep to 0.01x position in one frame, the garment should collapse, and by estimate the collision grid reaches tens of millions of entries, meaning a long stall and on the GPU a risk of device loss. Tests use an unscaled root and never move a bone, and the Done row says it wasn't seen in the app.

**Fix:** Return skinMatrices(currentSkin(...)) from currentBones. Add a driver-level gtest with a 0.01-scaled root that moves a bone in Live mode, and add a bone change after build to dforce-compare.

### H16. [Done] Polygon rows are used unchecked: a malformed DSF writes outside heap buffers

- Kind: bug. Status: fixed 2026-10-30 (renderer 3e4cc83). Effort: S. Ids: figure-1, bsdf-and-hair-2
- Where: native/vk_gltf_renderer/figure/dson/figure_loader.cpp:241, :251-252 meshInput; figure/dson/shell.cpp:124, :140; figure/mesh/mesh_build.cpp:673-689; figure/subdiv/catmark.cpp:71
- Checked by hand: read: holds

Polygon rows are the one bulk table with no validation. An empty row makes polyStart go negative, so later rows write before the buffer with file-chosen offset and values, and vertex indices (which can wrap negative) are used unchecked in mesh build, subdivision and shellInput's normal accumulation. Trigger: a hostile or damaged .dsf or .duf reached by clicking a library item. All of this runs on pool threads, where try/catch cannot help. At best the renderer crashes mid-load and the user falls back on the recovery copy. No exploit was built, but this is a write primitive from content. A huge material index only fails the load. Real DAZ files do not have this shape.

**Fix:** Validate once in meshInput: throw on a row shorter than 2 and on any corner outside the vertex range, with a sane bound on material index and UV overrides. The existing per-node catch then gives 'Skipped <node>', and every later consumer gets valid input.

**Result:** The whole library sweeps with no surface moved (2707 items, the same 60 failures).

### H17. [Done] A glTF's index values reach a heap write in computeTangents, and BLAS builds and shaders, unchecked

- Kind: bug. Status: fixed 2026-10-30 (renderer 3e4cc83). Effort: S. Ids: retained-1
- Where: native/vk_gltf_renderer/src/tinygltf_utils.cpp:1352, :1366-1381 computeTangents, :1154-1189 primitiveGeometryError; src/scene_import_gltf.cpp:436-438, :493-496
- Checked by hand: read: the unchecked writes hold; the importer check not traced

The importer checks accessor types and counts but never index values. Trigger: opening a glTF or GLB whose indices exceed its POSITION count, with a normal map or anisotropy and no TANGENT attribute. computeTangents then writes float data at a file-chosen offset past a heap vector, though most far indices fault on the read first. Without tangents, the same indices are uploaded verbatim and are invalid BLAS input, and shaders read through unbounded addresses. Short NORMAL or TEXCOORD accessors are read past their end. The certain outcome is a crash or device loss; no exploit was shown. Side claims about skins with no joints and micromap data were not verified.

**Fix:** Validate where content enters the store, in importGltf and MeshRecord construction: every index below the position count, every attribute count equal or absent, otherwise skip the primitive with a notice. Make computeTangents skip out-of-range faces.

**Result:** A primitive with mismatched counts or indices past its vertices is left out with a notice.

### H18. [Done] A DSON url with a UNC path escapes the content library and opens an SMB connection

- Kind: bug. Status: fixed 2026-10-30 (renderer 3e4cc83). Effort: S. Ids: presets-and-looks-1
- Where: native/vk_gltf_renderer/figure/dson/store.cpp:238 parseRef, :269 Library::find
- Checked by hand: read: holds

parseRef only rejects letters followed by a colon, and Library::find does root / relPath, which replaces the root when the right side is absolute. Trigger: a hostile preset or product whose url is a UNC path (two leading backslashes, also percent-encoded), clicked or worn. Windows contacts that server, which can leak the user's NTLMv2 hash where outbound SMB is reachable. The renderer parses whatever comes back, and an unreachable host stalls the application thread for the SMB timeout. Forms such as /C:/x.dsf and .. segments also reach local files outside the library, though those are only parsed as DSON. Not run; it follows from the code and the path-append rule.

**Fix:** Confine Library::find: refuse a relPath with a root name, root directory or .. segment after normalisation, and check the joined path stays under the root. That one choke point covers presets, wears, loads and images.

**Result:** Library::find refuses a root name, a root directory or a path climbing out with "..".

## Medium

### M1. [Done] Clicks on the viewport's own toolbar and axis gizmo leak through as a scene pick

- Kind: bug. Status: fixed 2026-10-31 (app). Effort: S. Ids: frame-1
- Where: src/components/Viewport.svelte:330, :226-235 syncButtons, :287-293; src/components/ViewGizmo.svelte:62; native/vk_gltf_renderer/src/fv_view.cpp:288-332

Overlays stop only pointerdown, so pointermove and pointerup still reach the viewport, which infers a press from e.buttons with no capture check. Trigger: press on Frame, Move/Rotate/Scale or a gizmo axis with at least 1 px of movement before release. The renderer treats it as a click at the pixel under the toolbar, so the selection and its gizmo drop or whatever is behind gets selected, and a converged still restarts. It depends on hand tremor, so it looks random. Uncaptured presses dragged in from outside also orbit, and a stale right-press bit can make W A S D E Q get swallowed, even in text fields, until the next hover.

**Fix:** Treat a change in buttons as a press or release only while the host holds capture for this pointer, with down() the only place a drag starts. Clear buttonsDown when capture is not held.

**Result:** A button counts only while the viewport holds the pointer's capture (`src/lib/viewportButtons.ts`), which only `down` takes, so a press on the toolbar or the axis gizmo is no longer a click on the scene, a press dragged in from outside doesn't orbit, and a stale right press lets go. Unit tests on the rule; the pointer events themselves weren't driven.

### M2. [Done] Any click restarts the still, even one that changes nothing

- Kind: bug. Status: fixed 2026-10-31 (renderer d959e90). Effort: S. Ids: retained-3
- Where: native/vk_gltf_renderer/src/renderer.cpp:4456-4461 selectEntity; src/renderer_selection.cpp:68-69; src/fv_view.cpp:81-97

selectEntity calls resetFrame unconditionally, with no comparison to the current selection. Trigger: a plain click in the viewport on empty background with nothing selected, or on the prop already selected, while a still refines or has converged. All accumulated samples are thrown away with no visible change. README line 37 promises a click selects without resetting a converged still.

**Fix:** Return early from selectEntity when the entity is unchanged. Better, re-run only the post-frame silhouette and tonemap on a selection change rather than restarting accumulation.

**Result:** selectEntity keeps the still's samples when the selection doesn't change: a click on nothing with nothing selected. A click that does change it still restarts the still, so the better fix offered, re-running only the post-frame silhouette, is not done. A click on the prop already selected still lets it go in a mesh pick, so that does restart. No unit test: `GltfRenderer` doesn't run without a device.

### M3. What was taken off or hidden on a figure is not saved and returns on reopen, sometimes moving edits to the wrong surface

- Kind: bug. Status: confirmed. Effort: L. Ids: figure-9, scene-5, seams-4
- Where: native/vk_gltf_renderer/src/fv_host_scene.cpp:378-389 sceneState, :682-698 restore; src/fv_host_figure.cpp:348-364 install; src/fv_materials.cpp:467-487 materialKeys; src/components/PropInspector.svelte:94-95

The UI offers Hide and Take off on every worn entry, but the file lists only items with a file path, and removals are represented nowhere. Trigger: hide, recolour or take off an item that came in the figure's own .duf, take off a Genesis 9 add-on such as lashes, or take off one piece of a multi-piece file, then save and reopen, duplicate or recover. Removed clothing reappears and hidden own items show. Because material keys count only live surfaces, an edit saved as Fabric on the pants can land on the jacket when the jacket comes back, if both pieces share that surface name. A hidden add-on does persist correctly.

**Fix:** Save an item's identity (rel or own key, plus piece index) with visible, colour and cloth, and add a removed list. On restore, use the only behaviour and apply removals before keys are computed. Key material edits by item and surface rather than a running count.

### M4. An item's single colour slot wipes stacked presets, a chosen skin and chosen eyes when a scene reopens

- Kind: bug. Status: confirmed. Effort: M. Ids: presets-and-looks-4
- Where: native/vk_gltf_renderer/src/fv_host_looks.cpp:394-403 presetChangedEyes, :229-234 applyEyes; src/fv_host_scene.cpp:542-608; figure/dson/material_preset.cpp:574-580

Only the last preset per item is recorded, and restore ends with that item's colour through a call that first resets all its surfaces to baseline. Flows: another product's colour then a shine clicked as its own item (swatches of a worn piece are a clean swap and are fine); a mixed preset reaching a Genesis 9 add-on, then eyes or a skin chosen; a colour on a brow or lash item, then a skin choice. After reopen, hair loses its colour, an auto-Iray item returns as 3Delight plus the option, or chosen eyes revert while the panel still names them. No problem is reported.

**Fix:** In applyEyes and applySkin, drop colour entries whose surfaces the choice just reset. Record a preset over an existing colour as a layer rather than a replacement. The durable fix is the design finding on saved looks.

### M5. A plain @selection preset and a product-prefix fallback reach same-named surfaces on other items, and replay hits items worn later

- Kind: bug. Status: confirmed. Effort: M. Ids: presets-and-looks-5
- Where: native/vk_gltf_renderer/figure/dson/material_preset.cpp:90-103 nodeChain, :144-155 presetTargets; src/fv_host_looks.cpp:174

An empty chain means every surface of that name, on any item. Trigger: a non-swap preset (tattoo, nails, character MAT) naming Legs on a figure wearing something with a Legs surface, so the garment takes skin's maps. Replay runs after wears, so a preset clicked before the trousers went on reaches them only on reopen. A preset opened for an unworn piece can also strip the first word of a surface name ('Dress Body' becomes 'Body'), so the dress fabric lands on the figure. The notice only says 'Applied ... to N surfaces'. Skin, eye and makeup swaps are scoped and do not hit clothing.

**Fix:** Treat an empty chain as the figure's own surfaces and its Anatomy items, excluding worn clothing, unless no such surface matches (this infers DAZ's semantics). Save each preset's item scope. Limit the bare-name fallback to matching owner chains or real product prefixes.

### M6. Worn-item kind comes from a substring of the file path, so 'Brown Boots' is Hair and 'Tear Drop Necklace' is Anatomy

- Kind: bug. Status: confirmed. Effort: M. Ids: presets-and-looks-7
- Where: native/vk_gltf_renderer/figure/figure_wardrobe.cpp:44-56 kindOf, :116; src/fv_host_looks.cpp:551-570 wornSurfaces

kindOf searches the whole path and label for fragments such as brow, lash, tear, mouth and teeth, including folder and vendor names. A mislabelled item gets the wrong behaviour: picking a skin resets a conforming 'Tear Drop Necklace' colour, because Anatomy counts as the character's skin. 'Brown Boots' lose default collision smoothing, so they can sit inside the feet, get no dForce collision, and are offered hair controls. A part with its own smoothing modifier keeps it, and an item with rigid objects returns Prop first.

**Fix:** Use the DSON asset type and content-type metadata first. Fall back to folder names only, on word boundaries, and never match the file stem alone.

### M7. The auto-Iray chooser ignores colour values and map removal, so it can put a different colour on a 3Delight item

- Kind: bug. Status: confirmed. Effort: M. Ids: presets-and-looks-6
- Where: native/vk_gltf_renderer/figure/dson/material_preset.cpp:515-527 keepsLook, :532 score; src/lib/wornSurfaces.ts:94

The check compares only non-empty base and normal maps, so a different diffuse value or a removed map still counts as keeping the look. Trigger: wear a 3Delight item from the Library with autoIrayPresets on (the default), where a whole Iray preset among the item's or product's colours sets another tint or removes the map. The item silently comes back tinted or solid, and the notice says it took its installed Iray material. Choosing the item's own colour undoes it. Candidates must be whole presets of at least 40 channels, so the trigger is narrow.

**Fix:** Reject a candidate that removes a base or normal map the surface has, and compare bump and opacity maps where both set them. A value check needs a loose rule, because the test deliberately accepts values-only conversions and Iray conversions legitimately change diffuse values. Require a chain match for candidates outside the item's own variants.

### M8. Undo of a look restores materials by index, which misses re-worn items and shifts after a reload

- Kind: bug. Status: confirmed. Effort: M. Ids: presets-and-looks-8
- Where: native/vk_gltf_renderer/src/fv_host_journal.cpp:888-892 applyLook, :849; figure/figure_wardrobe.cpp:369, :384-390

A look is a positional copy of the whole material list. Trigger one: click a preset that reaches an item, take the item off, undo the take-off, undo the preset. The re-worn item's materials sit past the snapshot, so it stays in the preset while the wardrobe says its own colour, and undo looks like it did nothing. Trigger two (rare, read but not fully traced): older look steps after a figure reloads because the parked copy aged out, where indices shift and a surface takes another item's whole material with no error.

**Fix:** Key a look by stable identity (owning item id plus surface name, or the materialKeys restoreEdits uses) and map to current indices on apply. Store eyesOwned, skinOwned and colors the same way.

### M9. [Done] The Opacity slider does nothing on an opaque surface, for figures and models

- Kind: bug. Status: fixed 2026-10-31 (renderer 6c7de17). Effort: S. Ids: materials-6
- Where: native/vk_gltf_renderer/figure/materials/lower.cpp:331-333; src/fv_model_material.cpp:32-39, :50-57; shaders/surface_opacity.h.slang:19-20

Lowering decides the alpha mode from the surface alone and never looks at the edit, so the mode stays OPAQUE and opacity is ignored. Trigger: drag Opacity in the Material or Clothes tab on a surface that loaded opaque, without changing Alpha mode. The slider moves and shows the value, and nothing changes in either renderer. Nothing tells the user that Alpha mode must change first. Only the Glass look works, because it sets the mode too.

**Fix:** When opacity is below 1, no alphaMode edit is set and the mode would be OPAQUE, go to BLEND in both lower() and editedMaterial, and treat it as hashed for doubleSided. Check the renderer's blend and shadow-pass choices against the change.

**Result:** An Opacity edit below 1 on a surface that loaded opaque now blends, in both lower() and editedMaterial, and takes both sides as a hashed surface does; an Alpha mode edit has the last word. Unit tests; not looked at. Dragging it across 1 moves the surface between draw lists, which wasn't timed.

### M10. A failed texture probe is final and silent: a missing file or a timeout leaves the surface untextured

- Kind: bug. Status: confirmed. Effort: M. Ids: materials-5
- Where: native/vk_gltf_renderer/src/fv_host_support.cpp:219-226, :240, :267-269 cookedTexture; src/fv_figure_feed.cpp:223-228

Only a 202 counts as 'not cooked yet'. Any other answer, including no answer at all, returns nothing with a log line, nothing retries, and the feed drops the slot. Trigger: a surface names an image that isn't installed, or a secondary source is missing (which fails the whole request), or rarely the server is busy past the 30 s probe. A corrupt source gets a 202 and then a silent background cook failure, leaving the fallback. The user sees a flat, wrongly coloured surface with no message, while a missing morph or geometry file does get a notice. A partial DAZ library is exactly where this shows.

**Fix:** Return a reason from cookedTexture (uncooked, missing, unreadable, unreachable). Treat unreachable as uncooked. Collect missing and unreadable names per load into one notice. Make the probe independent of cook workers.

### M11. [Done] The Max texture size setting has no effect: the only path the renderer uses ignores it

- Kind: bug. Status: fixed 2026-10-30 (renderer 027475a, app 6ad029e). Effort: M. Ids: materials-1, seams-3
- Where: native/vk_gltf_renderer/src/fv_host_support.cpp:168, :214; src-tauri/src/texserve.rs:62-75; src-tauri/src/protocol.rs:232-247

The renderer always sends max= together with path=1, and that route returns the cached file without reading max. Trigger: choose 1024, 2048 or 4096 under Render > Textures, or just the default 4096 with 8K maps installed. An 8K skin map loads at 8K (four times the memory), and a low-memory GPU user cannot lower it, though any failed allocation ends the process. The picture stays correct, so the harm falls only on users who need the cap. The tooltip and docs/foundations-roadmap.md claim a cap, and harness numbers are full size too.

**Fix:** Apply the cap in the renderer's KTX2 load by skipping top levels and put it in the reuse key, then delete serve, read_levels and cached_texture. Until then, remove the control. Decide separately what the cap means for Original textures.

**Result:** The renderer reads only the levels under the limit: 1,026 MB less from 4096 to 2048.

### M12. Edits are saved as what the panel displays, so a scatter distance is erased when saved or undone in Real-time

- Kind: bug. Status: confirmed. Effort: M. Ids: materials-8
- Where: native/vk_gltf_renderer/src/fv_materials.cpp:505-514 editsOf, :806-808; figure/materials/edits_json.cpp:152-156

editsOf reads each edited key from the published panel values, and scatterScale is published only in measured skin mode, so elsewhere it reads as null, and null on restore means drop. Trigger: set Scatter distance under RTX with measured skin, switch to Real-time (or Volume or Thin), then save, duplicate, take the item off, or undo another edit on that surface. Opening a scene in Real-time and re-saving loses it too. The skin adjustment silently disappears. Emissive intensity and coat roughness edited with no emitter or coat save the default instead of the edit.

**Fix:** Serialise the Edits themselves with an inverse of applyValue beside kColors, kMaps and kNumbers, instead of deriving them from item().

### M13. [Done] A layered cutout, bump or makeup map loses the whole texture, not just that layer

- Kind: bug. Status: fixed 2026-10-31 (renderer 6c7de17). Effort: S. Ids: materials-7
- Where: native/vk_gltf_renderer/figure/materials/lower.cpp:138, :148, :150, :317, :431; figure/dson/materials.cpp:150-158

Image layers are joined as 'a|b'. Only the main source is split later, so secondary sources keep the separator, the cooker looks for a file with that name, and the whole request fails with 404. Trigger: an image_library entry with two or more active layers used by Cutout Opacity, Bump, Makeup Base Color or Weight, a hair's translucency map, or a base map used as the tone reference. The surface loses its base colour or normal map too, and nothing says so. Frequency on these slots is not measured.

**Fix:** Take mapLayers(x).front() for every secondary source in one place in Builder::info, or teach the cooker layered secondaries. Add a test that no request field contains the separator.

**Result:** Builder::info reduces every secondary source to its bottom layer, in one place: cutout, metal, bump, weights, makeup and the tone reference. The surface keeps its base colour and normal map where the request used to fail whole. A secondary map's upper layers are still dropped, as the cooker doesn't lay them; how often that shows isn't measured.

### M14. [Done] A '+' in a path is turned into a space, so the texture does not open

- Kind: bug. Status: fixed 2026-10-31 (renderer 12b7311). Effort: S. Ids: materials-10
- Where: native/vk_gltf_renderer/src/fv_host_support.cpp:120-136 uriOfPath; src/fv_figure_feed.cpp:116

uriOfPath does not encode '+', and the feed decodes with a function that maps '+' to a space, so residency looks for a file that doesn't exist. Trigger: a '+' in the cache folder or library root (D:/3D+Art/...), or in a DAZ file name when the source image is used. With '+' in the cache path, every cooked texture on every figure fails. In a source path, that texture is missing during a cold load and permanently under Original textures. Logs show a missing file with a space that isn't there. The trigger is uncommon, but the failure is total when hit.

**Fix:** Add '+' to uriOfPath, or better pass paths as paths from cookedTexture to textureRecord. Add a '+' folder to the 'fv feed textures' test.

**Result:** uriOfPath encodes '+', and the test now uses the host's own function over a folder with a '+' in it.

### M15. [Done] Corneas, eye moisture and glass cast a full shadow in the sun's shadow map

- Kind: bug. Status: fixed 2026-10-31 (renderer a008951). Effort: S. Ids: realtime-renderer-2
- Where: native/vk_gltf_renderer/shaders/gltf_raster.slang:865-866 fragmentShadowMain, :883; figure/materials/lower.cpp:329-337

Refractive surfaces lower as OPAQUE with a transmission factor, and the shadow fragment shader returns immediately for OPAQUE, writing full depth. The coverage test is reached only by BLEND. Trigger: any figure's eye or a glass prop under the default sun with shadows on. A glass prop throws a solid black sun shadow where RTX lets light through, which is certain. The iris probably loses direct sun in Real-time, keeping environment light and highlights, but the size is unmeasured and depends on the cornea-to-iris gap against about 1 mm of bias. The comment in raster_rays.h.slang claims the opposite.

**Fix:** Leave the OPAQUE early-out only when transmissionFactor is 0, and hash the rest on opacity * (1 - transmission), the rule rayOpacity uses. Evaluate the transmission map there and in rayOpacity if mapped refraction should shadow correctly.

**Result:** fragmentShadowMain leaves early only for what neither cuts out nor transmits, and hashes the rest on opacity times (1 - transmission), ignoring alpha on an OPAQUE surface as rays do. Glass and corneas now cast what they let through. The iris gets more direct sun in Real-time, which can show in the eyes. A shader: no unit test, and not looked at. rayOpacity still doesn't read a transmission map.

### M16. The Shadows switch does not stop the sun casting shadows in Real-time

- Kind: bug. Status: confirmed. Effort: M. Ids: realtime-renderer-3
- Where: native/vk_gltf_renderer/src/fv_lighting.cpp:622; src/renderer.cpp:3001, :3027-3028; shaders/gltf_raster.slang:240-246; shaders/raster_occlusion.slang:124-125

The switch only turns off the shadow map. The sun then stops being 'the shadow-mapped light', so the occlusion pass traces it instead. Trigger: Render tab > Shadows off, or Lighting > Cast shadows off, at default settings. Figures and floor keep the sun's shadow, now half resolution, while the catcher ground goes blank, and the panel hides the quality rows as if shadows were gone. Nothing else reads sun.shadows, so Cast shadows also does nothing in RTX. There is no UI workaround.

**Fix:** Decide what the switch means. If it means no sun shadow, pass a 'casts no shadow' marker separate from 'shadow-mapped light' and skip that light in traceMain and lightShadow. Have the catcher read the traced term for other lights, as the floor does.

### M17. Blended surfaces take the shadows and occlusion of whatever is behind them

- Kind: bug. Status: confirmed. Effort: M. Ids: realtime-renderer-4
- Where: native/vk_gltf_renderer/shaders/gltf_raster.slang:214-228 rasterOcclusion, :582-587, :244-245, :654-656

Blended surfaces aren't in the prepass G-buffer, and rasterOcclusion's fallback returns the nearest non-empty texel however far off it is. Trigger: a hair card or sheer sleeve lit by a non-sun light, or a non-hair blended surface under any environment, in front of a farther surface. It takes that surface's shadow and occlusion, so it goes dark over a shadowed wall and lights up over a lit one, and its lighting changes as the camera orbits. The sun is unaffected, and hair skips AO, so with the default rig the visible part is AO on non-hair blended surfaces. The doc line about blended surfaces tracing their own rays hides that they almost never get there.

**Fix:** Pass the alpha mode into rasterOcclusion and disable the unbounded fallback for blended draws. Then choose what a card gets otherwise, such as unshadowed or a stochastic low-resolution trace, because per-fragment rays are expensive.

### M18. [Done] Switching environment kind overwrites the host's firefly clamp, crushing the moving view's bounces under dark Plain presets

- Kind: bug. Status: fixed 2026-10-31 (renderer d67d32d). Effort: S. Ids: rtx-6
- Where: native/vk_gltf_renderer/src/renderer.cpp:2918, :3292, :3353 calibrateFireflyClamp; src/fv_host_lighting.cpp:117-123

An environment-kind change makes the renderer recalibrate its clamp from the environment's integral, and the host forgets to resend its own value on these paths. Trigger: pick Physical sky, Plain colour, Key light, Backlit, White furnace or Golden hour with no exposure change, or return to a loaded HDR or the studio. With Key light the clamp is about 0.065 rather than 16 divided by exposure, so bounce light nearly vanishes while orbiting and returns when the still takes over, a visible pop at every hand-off. It lasts until an exposure change or a fresh HDR or studio load; a later recomposition does not repair it. This contradicts the README and fv_lighting.cpp's comment.

**Fix:** Have the renderer not calibrate when a host owns the clamp (m_resources.hostFed), which removes the erase-and-resend logic. Failing that, erase ptFireflyClamp from appliedParams on the frame after any envSystem change, minding the deferred refresh's order.

**Result:** calibrateFireflyClamp no longer writes the clamp once a host feeds the scene, so changing environment kind keeps the host's value. The host's erase-and-resend stays, as an environment set before the first figure can still calibrate. No test: it needs a device. Not looked at.

### M19. [Done] Keep detail scales with the sample cap, not the final image, so an adaptive stop denoises harder the higher Refine samples is

- Kind: bug. Status: fixed 2026-10-31 (renderer f21023f). Effort: S. Ids: rtx-7
- Where: native/vk_gltf_renderer/src/optix_denoiser.cpp:495-496, :909-921 denoiseFinal

The blend is blendMax times samples divided by the cap, including on the final denoise. Trigger: still quality Balanced or Fast with Refine samples above where the adaptive stop lands (default cap 500, Balanced minimum 128). With Keep detail 0.4 and a stop at 200 samples the blend is 0.16 at cap 500 and 0.08 at cap 1000. Raising Refine samples makes pores smoother on the same converged image, the opposite of what the user expects and of the tooltip. A saved cap of 128 hides it.

**Fix:** Use blendMax in full for the final denoise, and ramp interim denoises against adaptiveMin or the cap, whichever comes first. Watch for a visible step at the final denoise.

**Result:** The final denoise uses Keep detail in full, so raising Refine samples no longer smooths the same converged image. Interim denoises still ramp against the cap rather than against the adaptive minimum as offered, since the denoiser can't see that setting, so where an adaptive stop lands before the cap the final image steps up in detail. Not looked at.

### M20. [Done] The shadow catcher's shadow ray ignores the light sample's distance, so emissive meshes shadow themselves

- Kind: bug. Status: fixed 2026-10-31 (renderer a008951). Effort: S. Ids: rtx-8
- Where: native/vk_gltf_renderer/shaders/pathtrace_functions.h.slang:1239 handleShadowCatcher, :858-866

The catcher traces with an infinite ray, while every other light sample stops at the light's distance. An emissive pick therefore hits its own emitter and counts as shadow. Trigger: Ground = Shadow catcher in a scene with an emissive mesh, or a point or spot light with geometry beyond it. The whole ground plane darkens by about the emitters' pick share, with no shadow to explain it. Not the default ground mode. The audit lists only the catcher's estimator, not this.

**Fix:** Set TMax = directLight.distance with the same aim handling as surface NEE. Consider it together with the audit's Σ(V·c)/Σc change.

**Result:** The catcher's shadow ray stops at the light sample's distance, as the volume's does. The audit's change to the catcher's estimator isn't part of this. A shader: no unit test, not looked at.

### M21. [Done] The unknown-parameter fallback never fires: its regex doesn't match the renderer's message, and the test feeds it the wrong string

- Kind: bug. Status: fixed 2026-10-31 (app). Effort: S. Ids: rtx-2
- Where: src/lib/native/rtx.ts:236-237 RtxQuality.set; native/nvpro_core2/nvmcp/parameter_tools.cpp:56, :431; test/native/rtx.test.ts:158

The code looks for 'unknown parameter', but the path in use throws 'unknown exposed parameter: X', so the retry never runs. Trigger: a renderer built before a parameter was added, a build without OIDN or OptiX, or a saved rtx setting out of range. The whole batch is lost, the renderer stays on defaults, and there is only a devtools console line, not a notice. This is the wrong-look-with-no-message symptom the fallback was added to end, recorded in the user's notes. The unit test passes because it rejects with a string the real code never sends. Mostly reachable with a stale dev renderer.

**Fix:** Match 'unknown (exposed )?parameter' and take the test's string from the real one. Better, have params.set return structured {unknown, outOfRange} and apply the rest, reporting through warn. Clamp rtx fields in withDefaults.

**Result:** The regex matches the message the renderer really sends, and the test now rejects with it. Out-of-range values still lose the batch: the structured answer and the clamp offered aren't done.

### M22. With OptiX unavailable the still never starts, the badge sticks on Refining, and export saves the DLSS preview as converged

- Kind: bug. Status: confirmed. Effort: M. Ids: rtx-4
- Where: src/lib/native/rtx.ts:48-50 handsOff, :74-76, :143 stillDone; native/vk_gltf_renderer/src/optix_denoiser.hpp:182; src/denoiser_handoff.cpp:177

handsOff assumes the denoiser works and sends OIDN off, and nothing tells the app otherwise. Trigger: CUDA runtime missing, optixInit failing on a driver mismatch, or a failed buffer allocation at a large frame, which stays unavailable for the session. RTX renders 1 sample with DLSS and thin skin forever, the badge shows 'Refining 500 / 500', and export returns converged:true and saves the preview. If OptiX is available but its invoke fails, the DLSS image stays on screen as the Refined result. Rare on the target hardware.

**Fix:** Report availability in render.status and session.features with a reason. When OptiX is unavailable, enable OIDN or drive the no-denoiser path, and notify once. In the renderer, make a denoiser failure end the hand-off and show the accumulation, and retry availability after a resize.

### M23. Image export and Save image say 'Saved' before the file is written, and never report a failed write

- Kind: bug. Status: confirmed. Effort: M. Ids: scene-8, seams-5, frontend-5
- Where: src/lib/actions.ts:413-414, :438-439, :497-499; src/lib/sequence.ts:105-106; native/vk_gltf_renderer/src/renderer.cpp:764-769, :1388-1393

params.set {screenshot} only stores a pending name and answers at once. The save happens later in onPostRender, and its VkResult is discarded, so a failure reaches only the log. Trigger: Ctrl+S, Export or a sequence aimed at a full disk, a read-only folder or a locked file. The app says 'Saved <path> (w × h)' and closes the dialog with no file, possibly after ten minutes of refining, and a turntable reports N frames saved with none on disk. The save dialog may catch some protected folders in the single-file case; a sequence's folder picker and a full disk reach it regardless. render.capture shows the right pattern.

**Fix:** Add a render.save {path} command shaped like render.capture: wait for the pending save, return the result as an error, and confirm the file exists. Move the three callers to it, and let a failure stop a sequence.

### M24. Resizing the window during an image export saves the wrong size while reporting the requested one

- Kind: bug. Status: confirmed. Effort: M. Ids: frame-2, scene-9, frontend-6
- Where: src/components/Viewport.svelte:146-174 measure/send; src/lib/native/rtx.ts:168-185 waitForStill; src/lib/actions.ts:433-442; src/components/ExportDialog.svelte:153

Nothing suppresses viewport resizes during an export, and waitForStill checks the size only in its first loop. Trigger: during an RTX export of up to 10 minutes, snap with Win+arrow, drag the window edge, move to a monitor of another scale, or change the OS scale. The dialog's backdrop covers the page's caption buttons, so these OS routes are what remain. The still converges at viewport size and is saved in a file named '-7680x4320-', with a notice giving the requested numbers. A resize during the size phase, or between sequence frames, throws after 15 s and ends a long turntable. Mainly RTX stills are exposed.

**Fix:** Add an export lease in NativeClient: while held, send() records the viewport's size and applies it when the lease ends, while the layer can still follow. Check s.width and s.height in waitForStill's second loop and just before saving.

### M25. A size the renderer refuses is only logged: the picture stretches and native.size holds the refused size

- Kind: bug. Status: confirmed. Effort: M. Ids: frame-3, rtx-10, denoisers-gpu-failure-5
- Where: src/components/Viewport.svelte:155-158; src/lib/state/native.svelte.ts:459-464; native/vk_gltf_renderer/src/frame_present_win32.cpp:412; src/frame_stream.cpp:894-900

native.resize sets size before the fetch and throws on a 507, and the viewport only calls console.warn. Trigger: low GPU memory or a heavy scene under RTX, then a larger window, a narrower sidebar, a higher-scale monitor, or Max resolution set to Full or 8.3 MP. The renderer keeps its old frame and the swapchain stretches it, so the figure can be silently stretched sideways or simply soft. The renderer's well-worded reason is seen by nobody, and the field of view, the Export dialog's Viewport size and restart all read the refused size. Nothing retries until the next resize. Pointer mapping stays correct.

**Fix:** Split native.size into wanted and accepted. On a 507, notify once with the reason (one per refused size), try the largest pixel count that fits at the viewport's aspect, and retry on the next resize or memory change. Show the effective frame size beside Max resolution.

### M26. [Done] F5, Ctrl+R or the panels' right-click Refresh keeps the scene but forgets it is unsaved, wipes undo, and the next close deletes the crash copy

- Kind: bug. Status: fixed 2026-10-31 (app). Effort: S. Ids: lifecycle-7, frontend-9
- Where: src/lib/commands.svelte.ts:150-152; src/components/Viewport.svelte:316; src/lib/state/native.svelte.ts:65, :262-270; src-tauri/src/native.rs:116-118; src/lib/sceneGuard.ts:29, :50, :55

wry leaves browser accelerators and the default context menu on, and only bound keys are prevented, so Ctrl+R (one modifier from R) reloads. The renderer stays alive and the page starts fresh: edited is false, scenePath is null, and history.clear empties undo. The scene looks intact but is no longer protected. If the user then closes with no further edit, nothing asks and recovery.file null deletes the copy, so unsaved work is gone with no prompt. Any further edit restores the prompt, but undo loss is unconditional and Save asks for a path again. Read from config, not observed running.

**Fix:** Disable reload at the webview, or preventDefault on F5, Ctrl+R, Ctrl+Shift+R and contextmenu on the shell. Keep edited in the renderer through the history topic, and skip history.clear and the lighting push when native_start found a running renderer.

**Result:** F5, Ctrl+R, Ctrl+Shift+R and the browser refresh key are stopped, and the webview's own right-click menu with Refresh in it is off, outside fields being typed in. A reload can still come from elsewhere, and if it does the page still forgets the scene is unsaved: keeping edited in the renderer through the history topic isn't done. Unit test on the keys; the menu wasn't driven.

### M27. [Done] Saving a scene or GLB truncates the destination in place, so a failed save destroys the previous good file

- Kind: bug. Status: fixed 2026-10-31 (app, renderer a5a61f2). Effort: S. Ids: lifecycle-5, figure-4, scene-7, seams-6, frontend-3, engineering-1
- Where: src-tauri/src/lib.rs:179-185 write_file; src/lib/actions.ts:298-299, :321; native/vk_gltf_renderer/figure/gltf/export_glb.cpp:425

write_file is fs::write, which truncates and then writes, while settings and overrides use settings_file::write_atomic one module away. Trigger: a full disk, a crash or power loss during Ctrl+Shift+S over the scene's own file, or a GLB overwrite. The old file is left empty or partial, and parseScene later refuses it. Limits: a lock at open fails before truncation and loses nothing, the JSON is small so the window is short, and truncation frees space. After a failed save the scene stays live and unsaved, so the user can Save As unless they quit. No test covers it, and the comment about an autosave is stale.

**Fix:** Use settings_file::write_atomic in write_file (a unique temporary name only if saves can overlap), and optionally keep a .bak. Do the same for GLB output. Add a cargo test where the write fails over an existing file.

**Result:** write_file goes through write_atomic, whose temporary now has a name of its own so two saves don't share one, and a GLB is written beside its file and renamed over it. A .bak isn't kept. The GLB's path isn't covered by a test of a failure.

### M28. [Done] A failed or partial crash recovery overwrites the only copy of the scene

- Kind: bug. Status: fixed 2026-10-31 (app, renderer a5a61f2). Effort: S. Ids: lifecycle-2, scene-6, denoisers-gpu-failure-2
- Where: src/lib/sceneGuard.ts:37-42 recover; native/vk_gltf_renderer/src/fv_host_journal.cpp:760-763, :711-731

recover() sends recovery.file in a finally block on every exit, and that marks the copy dirty so the next frame writes the current scene over it. Trigger: after a crash, the library drive isn't mounted or a product is gone and 'Bring it back' restores only part, or peek or scene.recover throws. The user sees 'Some of the scene could not come back', remounts and restarts, and is offered nothing or the partial scene, though the old copy held the full unsaved work. A renderer that dies during the restore does not overwrite it. 'Leave it' overwriting is deliberate.

**Fix:** Arm the new copy over the old one only after a full restore or an explicit 'Leave it'. Otherwise rename the kept file to recovery.prev.json or a timestamped name and offer it again. A peek that errored should leave the file alone.

**Result:** A copy that came back only in part, threw, or can't be read goes to recovery.prev.json before anything is written over it, and is offered again at the next start when nothing newer is kept; it goes once it's back whole or declined. Unit tests on both sides; nobody has run a real partial recovery.

### M29. [Partly done] The crash notice can never name its log, and the automatic restart then truncates that log

- Kind: bug. Status: partly fixed 2026-10-30 (app 6875967). Effort: M. Ids: engineering-2, denoisers-gpu-failure-3
- Where: src-tauri/src/native.rs:79, :128, :187-191; src/lib/state/native.svelte.ts:552, :559-563; native/nvpro_core2/nvvk/check_error.cpp:35-41

native_status clears the session when the child is dead, and status_of builds the log path from that same session, so the path is null exactly when running is false. The exit code is thrown away. Trigger: any renderer death more than 60 s after start. The user sees 'The renderer stopped unexpectedly.' with no reason, whether it was a driver reset, out of memory or a code crash. The automatic restart then truncates native.log, and the logger's own file is reopened with ios::out, so the evidence is gone within seconds. No crash handler or minidump exists.

**Fix:** Keep the session's log path and exit code when the child is found dead, and rotate native.log to native.prev.log at start. Have the renderer write a one-line fatal record from the CheckError callback, so the app can say what happened and offer the log. A small test on status_of would pin it.

**Result:** Open: a restart still overwrites native.log. The reason for the stop is kept and shown.

### M30. [Done] The window can't be closed while the renderer is hung: the close handler awaits it with no time limit

- Kind: bug. Status: fixed 2026-10-31 (app). Effort: S. Ids: lifecycle-6, frontend-8
- Where: src/lib/sceneGuard.ts:55-57; src/lib/state/native.svelte.ts:388-397; native/vk_gltf_renderer/src/fv_host_impl.hpp:612-617

onCloseRequested awaits the handler before destroying the window, and the handler awaits recovery.file on the ordered chain. Each queued command takes up to 30 s to fail, and one already running on a stuck thread waits without limit. Trigger: click close while the application thread is stuck or held for a long time. The X appears dead for 30 s or more, possibly forever, with no feedback, and pending settings aren't flushed because that step comes after. The window has no system title bar. Pressing Restart kills the process, the chain drains and the window then closes, but Restart appears only after about 30 s.

**Fix:** Flush settings first, then race recovery.file against 1-2 s outside the chain, or have the shell delete recovery.json itself. A copy left behind is only offered back next time, which is safe. Consider a timeout on send() generally.

**Result:** Closing saves the settings first, then gives the renderer 1.5 s to drop the copy. A copy left behind is only offered back next time. A timeout on send() generally isn't added.

### M31. [Done] The Restart button is hidden while a job or a start is under way, which is when the renderer has most likely hung

- Kind: bug. Status: fixed 2026-10-31 (app). Effort: S. Ids: frontend-7
- Where: src/components/Viewport.svelte:386-395, :118; src/lib/state/native.svelte.ts:512-514

The viewport's message block tests starting, then loading or busy, and only then the error with Restart. A hung renderer can't finish its job, so the jobs topic stays running and the error branch is never reached. Trigger: the application thread hangs during a load, wear or duplicate, during a scene open, or during start-up. The user sees a spinner saying 'Loading X' forever plus a notice saying 'Restart it to go on', with no Restart anywhere. native.restart has no other caller, not the palette and not a menu.

**Fix:** Test native.hung first and show the error with Restart above the job spinner. Register a 'Restart the renderer' command too.

**Result:** A hung renderer's error and Restart now come before any job's spinner (`viewportMessage`), and the palette has Restart the renderer. Unit test on the order; not seen in the app.

### M32. [Done] RTX settings are silently dropped when a pipeline build holds the application thread past 30 s

- Kind: bug. Status: fixed 2026-10-31 (app, renderer a5a61f2). Effort: S. Ids: lifecycle-3
- Where: native/vk_gltf_renderer/src/fv_host_impl.hpp:612-618 onApp; src/lib/native/rtx.ts:253-254 start; src/renderer_pathtracer.cpp:1089-1095

params.set waits on the application thread, is dropped after 30 s, and rtx.start() swallows the error with console.warn, and nothing resends until the Render tab changes. Trigger: the first frame at start-up (the renderer starts in RTX and builds inline when headless), or a from-source variant, taking over 30 s. RTX then runs on renderer defaults while the Render tab shows the user's values, for example the wrong bounce limit or sample count. Renderer commit bd69d8b puts the default cold build at 19 s on the 4080, so on this machine it needs a slower CPU or driver. 'Can take minutes' is only a code comment. The watchdog change stops the false 'hung' message but not this.

**Fix:** Don't drop a queued command on time alone while pipelineBuildsRunning() is above zero, since the client already orders commands and has a watchdog. At minimum, retry the batch once render.status answers and report failures with host.warn.

**Result:** A queued command isn't dropped on time alone while a pipeline builds, and if the start's settings are still refused the user is told, rather than a console line. Nothing resends them automatically. The wait has no unit test: it needs a real build.

### M33. [Done] One non-UTF-8 string in a topic kills the renderer from the /events thread

- Kind: bug. Status: fixed 2026-10-31 (renderer a5a61f2). Effort: S. Ids: lifecycle-1, seams-1, presets-and-looks-10
- Where: native/vk_gltf_renderer/src/fv_events.cpp:200-202 EventHub::sse; src/fv_protocol.cpp:94-100; src/tinygltf_converter.cpp:231,256,307; src/fv_host_figure.cpp:176-179

EventHub stores strings unchecked, and the strict body.dump() throws inside the chunked provider, which httplib runs outside its try with no catch on the worker, so std::terminate. Triggers: an OBJ with Latin-1, CP1251 or GBK material or group names; a malformed or binary .duf or .dsf, because the parse error text carries raw bytes; an unreadable file or failed GLB export with a non-ASCII path on a non-UTF-8 code page; or a character's add-on preset naming a percent-encoded non-UTF-8 surface. The whole renderer dies instead of showing a load error, and if it started under 60 s earlier the app doesn't restart it. The recovery copy waits 1 s of quiet, so it normally predates the bad file and there is no crash loop. glTF names are safe because the parser rejects bad bytes. /cmd only gives a 500.

**Fix:** Dump all outgoing JSON with error_handler_t::replace (sse, /cmd answer, writeRecovery) and wrap the /events and /stream providers in try/catch. Fix sources too: use utf8Of instead of path.string() and filter OBJ names and parse-error text.

**Result:** sse, /cmd's answer and the recovery copy replace what isn't UTF-8 with U+FFFD. The /events and /stream providers aren't wrapped in a catch, and the sources (OBJ names, parse errors) aren't filtered, so a wrong name shows with a replacement character.

### M34. Exceptions reach std::terminate or leave a job running forever

- Kind: bug. Status: confirmed. Effort: M. Ids: figure-7, live-8, figure-feed-gpu-2, presets-and-looks-12
- Where: native/vk_gltf_renderer/src/fv_host_wardrobe.cpp:448; src/fv_workers.hpp:49-56; src/fv_host.cpp:538-601; figure/wardrobe/collider.cpp:243; src/fv_host_looks.cpp:173,193; src/fv_host_props.cpp:801-805; src/fv_figure_feed.cpp:608-609,746-749

Several paths have no catch, while their neighbours do. An onApp outside any try at startWear line 448 terminates if the 30 s timeout or shutdown hits while a wear finishes with unmatched preset surfaces. The per-figure frame loop (morph flush, pumps, applies) has no guard, Collider::pump's m_job.get() rethrows a worker's exception, and neither main nor nvapp catches. A throw in applyPreset, isEyePreset or a deferred waiter skips the end of the job, so it stays running and a client waits 20 minutes, and compose's finish skips the remaining callbacks. A caught failure in syncMeshes leaks old records. The result is a process death under a slow or low-memory condition, or a load that appears hung. The traced throw sources are mostly bad_alloc and shutdown timing, so this is rare; part (3), other thread bodies, wasn't confirmed to throw.

**Fix:** Catch in FvWorkers::spawn with a log and notice. Wrap each figure's frame section in try/catch with a re-feed. Move line 448 into a try and end applyPreset's job with a guard object as failed. Run each deferred waiter and after-callback in its own try, and give the removed-figure case its own message. Use a scope guard for old records in syncMeshes.

### M35. [Done] Parsed-file and listing caches are never invalidated: the library's 'changed' calls have no callers

- Kind: bug. Status: fixed 2026-10-31 (app, renderer a5a61f2). Effort: S. Ids: figure-10
- Where: native/vk_gltf_renderer/figure/dson/store.cpp:351-355, :478 clearShared; figure/dson/listing.cpp:15, :43-44, :78; src/fv_host.cpp:47-60

Store::clearShared has no caller at all and clearListings is called only from a test, while the app's contentChanged only replaces the root list. Trigger: install or reinstall a product while the renderer runs, then load within the same session, or within 2 minutes for listings. A character loaded right after installing its morph pack is missing panel dials and formula-driven morphs, silently. An updated product shows its old content until LRU eviction or a restart, which the user cannot guess. A character's own dial values are unaffected, and a reinstall of the same files changes nothing.

**Fix:** Call both from settings.apply when libraryRoots came with it (the app already sends it), or add a library.changed command. Add a size and mtime check to the shared hit, as the parsed cache has.

**Result:** An install, an uninstall or a new library root now sends contentChanged, which clears the parsed-file and listing caches; other settings changes don't. The size and mtime check on a shared hit isn't added, so a file changed by hand outside the app still shows its old content.

### M36. [Done] Generation logic is loose: a cross-generation geograft punches wrong holes, and a bare '8_1' in a path means Genesis 8.1

- Kind: bug. Status: confirmed. Effort: M. Ids: figure-13
- Where: native/vk_gltf_renderer/figure/figure_wardrobe.cpp:289-290, :601-606; figure/wardrobe/fit/generation.cpp:50, :99-106

commitWear adds a graft's hidden polygons without checking whether the item was refitted, and those numbers belong to the graft's own base. Trigger one: a Genesis 8 geograft worn on Genesis 9, which hides unrelated body polygons, shown with a note saying the item was 'refitted'; the seam goes wrong as body morphs move vertices. Trigger two: a G9 item named like 'Foo Top 08_1.duf', because the path is trusted before bones and the bare 8_1 matches first, so the garment is bent toward a G8 shape with the note 'Genesis 8.1 outfit on Genesis 9'. Both are visibly wrong with a message that reads as success, on unusual content.

**Fix:** When an item is fitted, drop the graft's hidden polygons and seam pairs and add a note, or refuse the graft. Anchor the bare form to the folder ('female 8_1', 'male 8_1') and let unambiguous bone names decide when path and bones disagree.

*Done 2026-11-08 by [wardrobe-plan.md](wardrobe-plan.md)'s fixes 0a (renderer 4cdcf70: bones only one generation has decide, then the item's preferred base, then the path; '8_1' anchored) and 0h (renderer 3a90940: a graft whose vertex and polygon counts aren't the body's hides nothing and joins no seam, with a note).*

### M37. [Done] Narrow path conversions fail every figure load or wear when a folder name is outside the system code page

- Kind: bug. Status: fixed 2026-10-31 (renderer bf38ca3). Effort: S. Ids: figure-6
- Where: native/vk_gltf_renderer/figure/dson/listing.cpp:38; figure/wardrobe/bind_cache.cpp:213, :256; figure/dson/parsed_cache.cpp:113

Commit 7d7486d fixed this for the relative path and explains why in a comment, but root.generic_string() on line 38 remains, and writeBinding builds a temporary name from file.string(). Trigger: a content folder such as D:/3D/ライブラリ on a non-Japanese system, or a cache under a profile name outside the code page. Every figure load fails with 'No mapping for the Unicode character...', or every conforming wear on a bind miss fails with 'Nothing was put on', although the cache is optional. The parsed cache is silently never written. Total for that user and rare otherwise.

**Fix:** Use generic_u8string or wstring in those keys and path operations for temporaries. Wrap writeBinding in try/catch so a cache failure never fails the work. A grep rule or a test with a non-ACP root keeps it fixed.

**Result:** The listing's key, the bind cache's and the parsed cache's temporaries no longer go through the code page, and a failure to keep a binding no longer fails the wear. Tested with a Japanese folder on this machine's code page. A grep rule isn't added, so a new narrow conversion wouldn't be caught.

### M38. [Done] Exporting a figure to a GLB path with a non-ASCII character writes a mangled file or fails

- Kind: bug. Status: fixed 2026-10-31 (renderer bf38ca3). Effort: S. Ids: scene-10
- Where: native/vk_gltf_renderer/figure/gltf/export_glb.cpp:425 finishGlb, :37-38 decode

finishGlb passes out.string(), which is the ANSI code page, to tinygltf, which reads the name as UTF-8, so non-ASCII bytes become replacement characters. Trigger: Export GLB for a figure to a name like Šeima.glb, common for this user's language. The file lands under a garbled name while the notice names the right one, and a non-ASCII folder makes the export fail. The model and scene paths use utf8Of correctly, so only the figure path is affected. decode() has a similar flaw, so texture paths outside the code page become neutral images. The error text can also feed the UTF-8 crash finding. A machine with the UTF-8 system locale is exempt.

**Fix:** Use nvutils::utf8FromPath(out) in finishGlb. In decode, read bytes through a wide-path stream and use stbi_load_from_memory.

**Result:** finishGlb gives tinygltf a UTF-8 name, and images are read through a wide path. Tested with a figure exported under Šeima and Japanese characters in a Japanese folder.

### M39. [Done] Morphs 'Reset all' zeroes hidden dForce channels, and no later settle can bring the drape back

- Kind: bug. Status: fixed 2026-10-31 (renderer dfded8b). Effort: S. Ids: live-3
- Where: native/vk_gltf_renderer/figure/morph/morph_set.cpp:693-700 resetAll, :238-240 replaceCpuTarget; figure/dforce/dforce.cpp:559-562

resetAll zeroes every non-zero channel including the hidden 'dforce:<mesh>' at 1.0, and replaceCpuTarget only activates a target whose weight is non-zero. Trigger: a figure with dForce on and a drape applied, then Reset all on the Morphs tab (the button needs some visible dial set). The cloth snaps back to the conforming shape and stays there while the panel still shows draped, and every later settle runs for seconds and writes a target at weight 0. Only toggling dForce or Undo restores it. Hidden corrective copies of items are zeroed too.

**Fix:** Skip hidden channels in resetAll, as keepLook and sceneState do. Also set the channel back to 1 in Dforce::apply, as the collider does.

**Result:** Reset all skips hidden channels, and a settle sets its channel back to 1 before writing its target.

### M40. [Done] Any clip playing blocks dForce settles, and nothing catches up after playback stops

- Kind: bug. Status: fixed 2026-10-31 (renderer dfded8b). Effort: S. Ids: live-10
- Where: native/vk_gltf_renderer/figure/dforce/dforce.cpp:119-120 poke; src/fv_host_figure.cpp:280; figure/dforce/dforce.hpp:64

poke returns early in settle mode while the global play flag is on, recording nothing. Trigger: a glTF prop's clip plays while a DAZ figure with dForce is posed, dialled, worn on, or has dForce turned on, then playback stops. The drape stays computed for the earlier pose until the next edit, silently, and the panel shows it on. The header's 'until playback stops' implies a resume that doesn't exist. Resimulate is the one-click workaround. Figure-only scenes are safe.

**Fix:** Record a skipped poke and schedule the settle in pump() when playing falls to false. Narrow the check to a clip that moves this figure, or drop it if none can.

**Result:** An edit that arrives while a clip plays is remembered and settles once it stops. Any clip still blocks, not just one that moves this figure.

### M41. [Done] Decoded image prefetches that residency doesn't take stay in CPU memory for the session

- Kind: bug. Status: fixed 2026-10-31 (renderer 1bb34e1). Effort: S. Ids: retained-4
- Where: native/vk_gltf_renderer/src/renderer.cpp:4430 dropPrefetched; src/scene_residency.cpp:843-851 acquireTexture; src/gltf_scene_vk.hpp:165

Load and wear workers decode every texture ahead of time into a pool. The contract says what isn't taken is dropped, but a retained session never reaches the code that drops it, and a texture already resident is never taken. Trigger: Duplicate a dressed figure, load a second figure sharing textures, or cancel a load after decoding. RAM grows by the full decoded mip chains, up to gigabytes of BC7 by the finder's estimate, and stays until exit, not visible in GPU stats. The pool is keyed per file, so it is bounded by distinct textures seen, and a later true miss can take a stale entry.

**Fix:** Have acquireTexture drop the prefetch on a decoded hit, skip the prefetch when the file is resident, or evict at a job's end with a byte cap. Correct the header and host_renderer.hpp comments.

**Result:** A texture found already decoded lets go of what a worker decoded for it. A cancelled load's prefetches still stay until exit: no byte cap or eviction is added, and the memory wasn't measured. **Since 2026-11-01** (scene-memory-plan.md step 4): a 1 GiB budget, and what nobody takes for two minutes goes, or at once on a cancelled load or with system memory short.

### M42. [Done] refreshEntitySelection dereferences a null entity between a compose and the next sync

- Kind: bug. Status: fixed 2026-10-31 (renderer 1bb34e1). Effort: S. Ids: retained-5
- Where: native/vk_gltf_renderer/src/renderer.cpp:4474-4476; src/fv_host.cpp:509-530; src/fv_host_props.cpp:842, :1040

Compose destroys entities, then runs after-callbacks and input, and the sync that refreshes residency instances runs later in onRender. In that gap, instances name a destroyed entity, store.entity returns null and ->parent faults. Trigger: a live selection plus a destruction in the same frame, such as an async load's or duplicate's selectProp landing in a compose that also removed a prop, a marker click after such a compose, or a pick on a surviving prop that frame. The renderer crashes with an access violation and only the recovery copy remains. Rare, timing-dependent, and it will look random.

**Fix:** Walk with a null check, and mark the selection dirty and resolve it after the sync, since stale or new instances make the set wrong anyway.

**Result:** The selection walk uses `RetainedScene::isWithin`, which is false for an id already gone. The selection isn't re-resolved after the sync, so it can be stale for the frame. No test reaches `refreshEntitySelection` itself: it needs a device.

### M43. [Done] A bone scaled to zero gives NaN normals to every vertex weighted to it

- Kind: bug. Status: fixed 2026-10-31 (renderer 1bb34e1). Effort: S. Ids: figure-feed-gpu-3
- Where: native/vk_gltf_renderer/src/scene_residency.cpp:1511; shaders/skinning.comp.slang:73, :87, :135; src/components/PosePanel.svelte:142

The joint's matrix goes singular, and glm::inverse then gives NaN normal matrices, which the skin shader adds for any non-zero weight and normalizes. The dual-quaternion path is also affected, because NaN times zero is NaN. Trigger: drag a bone's scale slider to its left end on a channel whose minimum allows 0, a common DAZ trick for hiding a body part. Children inherit it down the limb. A ring of broken shading where the limb meets the body is expected in Real-time and RTX; the exact look and what DLSS does with it need a run. The optional DAZ-order path is unaffected.

**Fix:** Build the normal matrix from cofactors, which stays finite for a singular matrix, as the DQ branch's other code does. In the shader, fall back to the base normal on a zero-length result. Add a gtest for a zero-scale joint.

**Result:** The normal matrix comes from cofactors, the same direction and finite for a singular joint, and the skin shader leaves a normal or tangent of no length as it was made. The legacy path's `gltf_scene_animation` still inverts, as it isn't what a figure runs on. The limb's look at the join wasn't seen.

### M44. [Done] A glTF whose morph targets have no POSITION makes the morph pass read through a null device address

- Kind: bug. Status: fixed 2026-10-31 (renderer 1bb34e1). Effort: S. Ids: figure-feed-gpu-4
- Where: native/vk_gltf_renderer/shaders/morph.comp.slang:50; src/scene_residency.cpp:1242, :1287-1298; src/scene_residency_vk.cpp:262-264

Normal-only morph targets are legal, but pack() then makes no position buffer, the address becomes 0, and the shader guards the normal and tangent streams but not positions. Trigger: such a glTF or GLB with a non-zero default, node or animated weight, or a file crafted to do it. Reading the null address is certain, and device loss is the usual outcome (driver-dependent, needs a run), so the renderer dies when the model loads, and recovery may bring it back. Figures can't reach this. Content can only cause a read.

**Fix:** Guard it in the shader as the other two streams are, or have pack() always produce zero position deltas when a mesh has targets.

**Result:** morph.comp guards the position stream as it does the other two. A shader: no test, and no such file was loaded.

### M45. Overlay geometry shells (makeup, lip gloss, marks) that name the selected figure as source are never drawn

- Kind: bug. Status: confirmed. Effort: L. Ids: bsdf-and-hair-3
- Where: native/vk_gltf_renderer/figure/dson/shell.cpp:63-65, :71 parseShell; figure/dson/figure_loader.cpp:1135-1143, :1397-1398

parseShell keeps a source only after a '#', and the library's name://@selection: form has none, so the shell's own empty geometry is built. Trigger: open a wearable preset whose Shell Node names the selection: 16 of the 35 .duf files with a shell in the local library by the finder's count, including TX Svetlana GeoMU, CGI Kiss Me Lip Gloss Shell and Whip Marks. Nothing appears except a warning that the node 'has no polygons or strands', which reads as a broken product. Shells with a same-file source work. improvements.md asks the user to look at TX Svetlana's makeup, which can't draw this way.

**Fix:** Recognise name://@selection as the figure it is worn on. Take that figure's cage, UV set, skin and rig from options.attach, register the shell on its MeshRef::shells so morphs follow, and keep its materials and push. Add a test using the library's form of the file.

### M46. [Done] Coat darkening treats a scattering walk as clear glass, so coated skin is undarkened in the still and darkened in the preview

- Kind: bug. Status: fixed 2026-10-30 (nvpro c1af468, renderer b384f9c). Effort: S. Ids: bsdf-and-hair-4
- Where: native/nvpro_core2/nvshaders/bsdf_functions.h.slang:411, :449-450; native/vk_gltf_renderer/figure/materials/lower.cpp:658; shaders/thin_scatter.h.slang:51

The darkening formula counts transmission as light that leaves. Measured skin has transmission 1 in the still, so the factor is 1, while the thin preview moves it all to diffuse, so the factor applies. Trigger: skin with a real top coat enabled, in Measured or Volume mode, such as Iray Uber skin with a Top Coat Weight, PBRSkin with the switch on, or gloss on lips. Moving view and refined still differ by up to 30-45% under a full coat (factor about 0.68, 0.58, 0.54) and about 10% at weight 0.25, with the preview warmer. Polina 9 no longer triggers it, since her coat is off after M0. Tests pin only clear glass.

**Fix:** Count only clear transmission as leaving: pass 0 when the material has a scattering medium. Note that with ptDiffuseEntry on the walk uses a colour that ignores tint, so check that path too. Add a test that the volume material and its thin preview get the same factor.

**Result:** Only clear transmission counts as leaving. Diffuse entry needed the factor too, since its lobe doesn't read the tint. Unit tests only; not looked at in the app.

### M47. [Done] The sheen weight ignores sheen colour, so a dim sheen removes about half the base at ordinary views

- Kind: bug. Status: fixed 2026-11-06. Effort: M. Ids: bsdf-and-hair-5
- Where: native/nvpro_core2/nvshaders/bsdf_functions.h.slang:494-498, :526-527 computeLobeWeights

The base is reduced by a weight that depends on view and roughness only, with the colour term commented out. At NoV 0.7 and roughness 0.5 the share is 0.52 whatever the colour, while the lobe returns at most sheenColor of it. Trigger: glTF sheen assets, the Clothes tab's Sheen colour, or the Velvet look. A near-black sheen (picked by hand; the picker starts at white) leaves about 48% of the base, and at white or Velvet the cost is a too-strong rim rather than lost energy. Lower roughness takes more, the opposite of a real fuzz layer. The raster composites differently, so path tracer and raster disagree. The audit lists this as KHR-only, which the panel disproves.

**Fix:** Charge the base by what the lobe returns: 1 - max(sheenColor) * E_sheen(NoV, roughness), from a small baked table, with pick probability a separate choice. Add a lower bound to the furnace test.

**Result:** The base loses max(sheenColor) times the lobe's albedo, from a table baked from our own v-cavity lobe (`utils/sheen_albedo_table.py`), and the lobe is divided by it. Lobes are picked by the light they return (`bsdfLobePick`), apart from their weights. White sheen over white gives back 1 +- 0.01 at every view, and a 0.05 sheen moves the base under 5% (nvpro_core2 d5807ff, renderer 1f3bf05). Unit tests only; not looked at in the app.

### M48. [Done] Any archive with an installed package's GlobalID replaces that product, with no check that it is the same product

- Kind: bug. Status: fixed 2026-10-31 (app). Effort: S. Ids: library-1
- Where: src-tauri/src/installer.rs:449 install_dim, :503-505, :544-548 Run::commit; :938-949 same_loose

commit finds the existing package by id alone, and any difference in files counts as an update, so old-only files are deleted. Trigger: a DIM archive with a copied manifest template, a repack, or a hostile file whose GlobalID matches an installed package but which lists different files. The other product's files silently disappear, the banner names only the new one, and it can only come back from its source archive. In the real records 286 of 287 ids are plain GUIDs and no collision is evidenced, so a copied or forged GUID is needed. The sanitised-id collision is effectively unreachable.

**Fix:** Treat a same-id package as an update only when it shares a meaningful share of files or the same SKU or name, as same_loose does. Otherwise fail naming both products or use a derived id. Name the replaced product in Summary.updated and hash the id into the record file name.

**Result:** A DIM package under an installed id replaces it only with the same name or SKU, or sharing half the installed files. Otherwise the install fails, naming both products, and the installed one keeps its files. A legitimate update with a new name, a new SKU and mostly new files is refused too. Summary.updated still doesn't name what was replaced, and the id isn't hashed into the record's file name.

### M49. [Done] The memory check is asked only on /size and priced by the drawn mode, so switching to RTX or resizing in Real-time after RTX can still end the process

- Kind: weak_spot. Status: confirmed. Effort: M. Ids: frame-4, denoisers-gpu-failure-4
- Where: native/vk_gltf_renderer/src/renderer.cpp:1165, :1586-1587, :1663, :1677; src/fv_host.cpp:218-232 render.mode; src/optix_denoiser.cpp:336; src/dlss.cpp:1300

refuseFrameSize is called only from GET /size with bytes per pixel from the current mode (48 raster, 300 path tracer). render.mode has no check, and a raster resize still reallocates DLSS and OptiX targets, because leaving RTX turns nothing off. Triggers: on a low-memory GPU or heavy scene, click RTX at a large frame; or visit RTX, return to Real-time, then enlarge or export; or raise the DLSS input. The allocation goes through NVVK_CHECK, so the process exits with a generic notice rather than a refusal. The undercount in Real-time is about 3-4x, since some OptiX buffers rebuild later. Whether an over-budget allocation actually fails depends on the driver and needs a run. The README's 'asked first' holds only at /size.

**Fix:** Compute bytes per pixel from what is actually allocated rather than the mode. Run the check in render.mode and on DLSS input changes and answer an error the UI shows. Have denoiser targets return a VkResult that disables the denoiser with a notice, or free them when leaving RTX.

**Result:** Measured 2026-11-01 (scripts/memory-limit-check.py, RTX 4080): an over-budget allocation doesn't fail, it falls to system memory, so a switch or resize past the budget runs slower and doesn't end the process. Bytes per pixel are now measured per mode (RTX with DLSS 352, without 209, raster 236; the rasterizer keeps the tracer's targets sized). An allocation fails only with system memory's heap full too, and a frame target still exits then.

### M50. pose.set is served at most once per renderer frame through a strict chain, so a slider drag builds a backlog that keeps playing after release

- Kind: weak_spot. Status: confirmed. Effort: M. Ids: live-2
- Where: src/lib/state/native.svelte.ts:389-391; src/components/PosePanel.svelte:86-91; native/vk_gltf_renderer/src/fv_host.cpp:159, :483-486

PosePanel sends one pose.set per display frame, the client waits for each answer, and the renderer answers one per its own frame, with no merging on either side. Trigger: dragging a Pose slider while the renderer runs slower than the display, such as RTX moving frames at 34-69 ms. By estimate a 3 s continuous drag at 69 ms leaves about 9 s of queued steps (about 3 s at 34 ms), so the figure keeps moving after release, and undo and other ordered commands wait behind. The final value is right. material.set, prop.set and anim.seek use the same route. The rejected improvements entry measured formula cost, not the queue, so its reason doesn't cover this.

**Fix:** Add latest-wins with one in flight on the client, as lighting does, for pose.set, material.set, anim.seek and scrubbers. Alternatively accept pose.set off-thread as morph.set does. Reopen the rejected entry with this reason.

### M51. [Partly done] A failed GPU allocation during a load or wear ends the process, with no check before the scene grows

- Kind: weak_spot. Status: partly fixed 2026-10-30 (renderer 027475a, 9325690, app 6875967). Effort: L. Ids: retained-6, figure-feed-gpu-5
- Where: native/nvpro_core2/nvvk/check_error.cpp:41; native/vk_gltf_renderer/src/scene_residency_vk.cpp:365, :664, :926, :978; src/gltf_scene_vk.cpp:2124; src/fv_figure_feed.cpp:58-65, :685

Scene buffers, BLASes and images all use NVVK_CHECK, which calls exit mid-frame, and no feed path reads the memory budget. createSampledImage already has a graceful false path but doesn't take it for allocation failure, and it doesn't check device limits, so an embedded image wider than maxImageDimension2D also dies. Trigger: wear a heavy item or load on a GPU where every memory type fails. The dialog says only 'The renderer stopped' and offers the same scene back. VMA tries other memory types first, so a tight GPU may page and slow down before it exits; the exit at '8 GB at 4K' is not established and needs a run. A refined mesh also keeps copies of stencil tables that geo.refinement owns.

**Fix:** Have the image path return false on failure or limit breach, so a texture degrades with a notice. Estimate a wear's or load's bytes against the budget and refuse with a notice, as /size does. Send a last-error reason to the app. Let RefineTables alias stencils through shared_ptr.

**Result:** Textures degrade and a load or wear that can't fit is refused with a notice. Open: a geometry allocation that fails anyway still ends the process, and the mode switch, shadow quality and denoiser allocate unguarded.

**Result 2026-11-01:** Nothing is refused now: what can come in smaller does, and the rest comes and falls to system memory, with a notice and a viewport badge. A mesh's buffers, BLAS, build scratch and compaction no longer exit: a mesh that finds no memory anywhere is parked (Residency::setParked), named, and tried again. Open: the scene's own tables, the TLAS and the frame's targets still exit, which takes both the device and system memory's heap being full.

### M52. DLSS and OIDN failures never cross the protocol, and Dlss::evaluate ignores NGX's result

- Kind: weak_spot. Status: confirmed. Effort: M. Ids: denoisers-gpu-failure-7
- Where: native/vk_gltf_renderer/src/dlss.cpp:377, :904, :1285; src/fv_host.cpp:249-264 render.status

A failed NGX create leaves the state at 'loading' indefinitely, so moving frames trace at full output size, and a failed evaluate logs an error each frame while state stays active and eImgRendered isn't written. Trigger: feature creation fails on low memory, evaluate fails, or NGX is unavailable after a driver update. RTX silently becomes a much slower, noisy moving view, or a frozen one while moving, with no notice and nothing in the badge. render.status has no denoiser field. OIDN's unavailability has no user effect today, since the app sends it off. How often NGX fails can't be read from code.

**Fix:** Add a denoisers object (DLSS state, OptiX and OIDN availability, last error) to render.status or a topic, and raise a notice on each transition into failure. Have evaluate() act on a failed result by dropping to the non-DLSS path.

### M53. One fixed near and far plane on standard depth leaves about 1 mm of depth precision at full-figure distance

- Kind: weak_spot. Status: confirmed. Effort: M. Ids: realtime-renderer-5
- Where: native/nvpro_core2/nvutils/camera_manipulator.hpp:144, :259; native/vk_gltf_renderer/src/gltf_camera_utils.hpp:84

The host path never changes the default near 0.001 and far 100000 on D32 with standard Z. By arithmetic the depth step is 0.24 mm at 2 m, 0.54 mm at 3 m, 1.5 mm at 5 m, 2.4 cm at 20 m. Trigger: Real-time view of a dressed figure from about 4 m or further, or a room-scale DAZ scene. Skin can poke through tight clothing, eye layers can shimmer, and coplanar geometry can flicker while orbiting, which would read as mesh problems. Arithmetic only, not observed. At figure distance this is borderline per-pixel, and room-scale scenes are the stronger case.

**Fix:** Reversed-Z on the existing D32F gives roughly constant relative precision but touches the grid, gizmo and ground depth. A smaller change is to set near and far each frame from the scene's bounds and camera distance, with margin because those bounds can be stale.

### M54. The sun's shadow box comes from bind-pose bounds, so a figure moved by its bones leaves it and loses its shadow

- Kind: weak_spot. Status: confirmed. Effort: S. Ids: realtime-renderer-6
- Where: native/vk_gltf_renderer/src/scene_residency.cpp:578-581 fitBounds; src/scene_residency_vk.cpp:1160-1167; src/renderer.cpp:3009-3011, :3080-3087; shaders/gltf_raster.slang:126-127

Bounds use morphed but unskinned positions, and the shadow fit uses that sphere. Trigger: a large hip translation in the Pose tab or preset, or a skinned glTF clip with root motion, far enough to leave the rest sphere (about 1.25 m radius for a figure, so typical sitting poses stay in). The figure's sun shadow and self-shadow are clipped or vanish with no notice, and the floor disk stays behind too. Frame all and blend sorting share the stale bounds. Decision D7 was signed off without weighing the shadow box.

**Fix:** Leave D7 for ground height. For the shadow fit only, widen the bounds with the world positions of the skin's joints plus a margin, since that data is on the CPU.

### M55. One shadow map over the whole scene sphere leaves a figure almost no shadow resolution in a large scene

- Kind: weak_spot. Status: confirmed. Effort: M. Ids: realtime-renderer-7
- Where: native/vk_gltf_renderer/src/shadow_fit.hpp:80-81; src/renderer.cpp:3009-3011, :3095-3097

The box fits every shown instance, with no cascades or weighting toward the camera, and bias scales with the texel. Trigger: a large ground or environment mesh, or one prop far away. At 100 m across a texel is about 3.5 cm at 4096, and at a 500 m radius about 25 cm, with about 37 cm of normal offset. The figure's sun shadow turns blocky or disappears, contact and self-shadow go, and Shadow quality gains at most a factor of two. A closed sky dome gives 'no sun' rather than a blocky shadow. Other lights and occlusion stay correct.

**Fix:** Past a texel-size threshold, hand the sun to the occlusion pass through the existing shadowLightIndex -1 path. Or fit to the visible frustum or the figures' bounds, adding cascades only if needed.

### M56. A seventh light makes every fragment trace its own shadow rays

- Kind: weak_spot. Status: confirmed. Effort: M. Ids: realtime-renderer-8
- Where: native/vk_gltf_renderer/shaders/gltf_raster.slang:242-246, :1029; shaders/raster_rays.h.slang:157

The occlusion pass stores six lights, and a light at index 6 or above falls through to rayTracedShadow in the fragment shader, regardless of haveOcclusion. Trigger: more than 6 lights, counting the sky sun; hidden lights keep their index and use budget slots. Frame time jumps with no notice, on every shaded fragment and on the ground pass, which writes SV_Depth so it gets no early-Z. The 240 ms-per-light figure comes from a pre-prepass measurement and is an upper-end estimate, so the jump's size needs a measurement; the fall-through does not.

**Fix:** Never trace from the main shader past the budget. Spend the budget on the six lights that matter most and leave the others unshadowed, or add image layers. Tell the user when lights go unshadowed.

### M57. An install killed mid-commit has no recovery, and closing the window does not warn about it

- Kind: weak_spot. Status: confirmed. Effort: L. Ids: library-2
- Where: src-tauri/src/installer.rs:526-542, :135, :569; src-tauri/src/placement.rs:41-43; src/lib/sceneGuard.ts:49-58

Rollback runs only on an error inside commit, and the record is written last. Trigger: closing the window, a crash or a power cut while files are being placed. Placed files stay that no record lists, updates leave a mix of old and new plus .fvold copies nothing looks for again, and staging stays until the next install. bsdtar is outside the kill-on-close job. write_record has no sync, and Store::list silently drops unreadable records, which also removes their files from shared-file protection. Nothing tells the user a package is damaged, though reinstalling the same archive heals most of it. The real library is clean today, and the docs' 'no orphaned files' holds only for failures the process survives.

**Fix:** Before placing, write a journal in .installer with the id, planned paths and set-aside paths, and replay it at startup. Route write_record through write_atomic, have Store::list report unreadable records, add install.running to the close prompt, and put the extractor in the kill-on-close job.

### M58. Extraction has no depth or size limit: a self-containing zip overflows the stack, and a bomb fills the disk

- Kind: weak_spot. Status: confirmed. Effort: M. Ids: library-6
- Where: src-tauri/src/installer.rs:306-324 install_archive, :358-359 scan, :960-966 room_for, :30

install_archive and scan call each other with no depth or running total, and room_for checks only compressed size times 3. Trigger: a hostile or corrupt archive the user installs. A self-containing zip recurses until the 2 MiB blocking stack overflows, which aborts the process and takes the renderer with it; each level takes time, so that takes minutes with visible progress and Cancel works meanwhile (not run). A high-ratio bomb fills the disk until bsdtar fails, and staging is then removed unless the app dies. No library damage.

**Fix:** Pass a nesting depth (8 is generous) and refuse beyond it. Before extracting, sum uncompressed sizes from the listing and check against free space. Add a budget per top-level input and watch staging size during extraction.

### M59. [Done] Per-figure CPU memory only grows: stores pin every parsed file, taken-off items are kept, and every wear copies all of it on the application thread

- Kind: design. Status: confirmed. Effort: L. Ids: figure-5
- Where: native/vk_gltf_renderer/figure/dson/store.hpp:179; figure/figure_wardrobe.cpp:163-171 wearBase, :669-718 removeItem; src/fv_host_wardrobe.cpp:205

Store::m_cache never evicts, so the 1 GiB SharedCache budget can't release anything a figure's store holds. removeItem leaves the mesh and its skin data in place. wearBase copies the whole scene graph, including taken-off meshes, on the application thread. Trigger: try on several strand hairs or heavy outfits on one figure. Memory rises with every try-on and returns only when the figure is removed and past the 4 parked props, and the wear hitch grows with what was already tried. The amount isn't measured: the 400 MB comment includes text that isn't kept, so the pinned amount per hair is lower.

**Fix:** Let the store keep weak references or drop .dsf entries so SharedCache is the one owner. Have removeItem release a taken-off mesh's data while keeping its slot, with null-tolerant readers. Make wearBase copy nodes and the body mesh only.

**Result (2026-11-01, scene-memory-plan.md step 4):** all three as the fix says. `Store::trim` drops what only the store holds, between loads (`Store::Hold`): a loader's raw pointers into a file are good only while it lives.

### M60. Saved looks are replayed from five fixed-order slots while live looks stack chronologically

- Kind: design. Status: confirmed. Effort: L. Ids: presets-and-looks-9
- Where: native/vk_gltf_renderer/src/fv_host_scene.cpp:400-413, :542-608; src/fv_host_looks.cpp:233, :322, :608, :638; src/fv_host_journal.cpp:846-873

Live state is a chronological stack, while the file holds materialPresets, skin, eyes, makeup and per-item colour, replayed in fixed order. Keeping them consistent takes hand-written reconciliation at each operation. Undo uses a different truth (a material snapshot). This produces the partial-preset, colour-slot and replay findings, and a preset that was uninstalled drops its look on reopen. No test calls presetChangedEyes, applyLook, applySkin or sceneRestore, so regressions are invisible.

**Fix:** Pick one representation: an ordered log of look operations per figure, replayed through the same apply functions and compacted when a swap makes earlier entries irrelevant, or per-surface overrides against the baseline with preset names as labels (those overrides still name the product's textures). Add a host-level round-trip test either way.

### M61. The whole library goes through one JSON payload and one UI-thread rebuild on every launch and change

- Kind: design. Status: confirmed. Effort: L. Ids: library-9
- Where: src-tauri/src/lib.rs:261-272 assets_packages; src-tauri/src/metadata.rs:197-198, :167-172; src/lib/state/library.svelte.ts:137

Each launch, install or uninstall reads every record, parses the whole 34 MB metadata cache under a lock, and sends all items (35,472 items, 33.6 MB today) through IPC. buildLibrary then runs on the main thread. Because the index derives from the whole overrides object, a favourite or product hide also rebuilds everything for nothing, about 600 ms now by proportion from the docs' 280 ms (not measured). By arithmetic, the V8 string limit is reached near 9,000 packages, where the Library shows an error (unverified). Fine today apart from the favourite rebuild and two full parses per launch.

**Fix:** First, derive the index from overrides.files only, which is cheap because withProduct keeps that reference. Then cache per-package results by record stamp, possibly in a Worker (mind structured-clone cost). Longer term, keep items in Rust, send slim cards and fetch on open.

### M62. [Done] A dForce settle cannot be cancelled: cancel() only drops the result, and a newer edit waits for the stale run

- Kind: design. Status: fixed 2026-10-31 (renderer 703b8e7). Effort: S. Ids: live-9
- Where: native/vk_gltf_renderer/figure/dforce/dforce.cpp:150-160, :409, :427, :79-86; figure/dforce/solver.cpp:1575-1588

cancel and poke only bump a generation, and the job runs to its end. A new settle starts only when the old one finishes. Trigger: tweak the pose or a dial, or turn dForce off, during a CPU settle (3.1 s on the doc's 11k-vertex synthetic). Each adjustment pays the rest of a run whose result is thrown away, and the destructors wait on the application thread, so pruning a parked figure stalls the frame. The result is correct in the end, so this is delay rather than wrong output.

**Fix:** Pass an atomic or generation token into the settle and check it once per frame in ClothSim::settle, so a cancelled run ends within one frame's solve.

**Result:** A settle on the pool checks a flag once a frame and ends, so the next one needn't wait. A settle on the GPU, which the app now uses, already drops at once. A destructor's wait on a running job is now at most a frame.

### M63. Every cold load composes PNGs into %TEMP%/fv-composed: unbounded, uncapped, and not what the docs say

- Kind: design. Status: confirmed. Effort: M. Ids: materials-3
- Where: native/vk_gltf_renderer/src/fv_textures.hpp:49-57 fallbackOf; src/fv_host_support.cpp:259-271, :301-369; figure/gltf/export_glb.cpp:210-215

On any first load of a surface with a readable roughness, bump, metal or weight map, the fallback decodes at full size with no gate, derives channels and PNG-encodes into a temp folder nothing ever deletes. The cook then lands and the PNG is never used again. File count grows with every product, outside the Cache size cap and Clear, staying on C: even after moving the cache. 8K sets bypass the cooker's memory limit, and workers have no try/catch, so bad_alloc terminates the renderer. improvements.md:586 says this path isn't exercised, which the code contradicts. Composing itself is deliberate (without it skin loses sheen and pores), so 'show a neutral value' gives that up.

**Fix:** Put the output under the texture cache folder, counted and cleared with it, and catch exceptions in the worker. Use the source image where channels can be sampled as they are, keeping composition for what needs it.

### M64. [Done] Cold cutouts, makeup, irises and every .tif are BC7-cooked twice, and the user waits for the wasted one

- Kind: design. Status: fixed 2026-10-31 (renderer 4e74731). Effort: S. Ids: materials-4
- Where: native/vk_gltf_renderer/src/fv_host_support.cpp:240, :267-269, :275-277, :298-299; src-tauri/src/texcache.rs:541

The eCook fallback cooks unflipped and blocks the load, and the same request is then queued with flip=true, which is a different cache key. Trigger: first load of a surface with a cutout, makeup, iris, recolour or layers, or a non-readable source (.tif, .tga, .bmp). Cold hair loads take at least twice the encode time, cache use doubles with entries nothing reads again unless Original textures is on, and workers are held twice. A .tif bump map also shows inverted relief until the second cook lands.

**Fix:** Pass the build's flip into fallbackTexture and cook with flip=true when the figure is built flipped, so the image lands as final. Then leave it out of uncooked.

**Result:** What only a cook can show (something laid in the image, a .tif) is cooked flipped as the load goes and stays, and isn't queued again, so the load waits once and a .tif's bump isn't inverted meanwhile. The test figure's images are all of that kind, so its test no longer sees a fallback swapped for a cook as it lands: that path has no host test now. Cold load time wasn't measured.

### M65. Export the whole scene runs entirely on the application thread, freezing the view and tripping the hung-renderer watchdog

- Kind: design. Status: confirmed. Effort: M. Ids: scene-11
- Where: native/vk_gltf_renderer/src/fv_host.cpp:142; src/fv_host_scene.cpp:255-293; src/fv_compose.cpp:258-312

export.glb {scene:true} builds, composes, reads every texture into one buffer and writes, all inside onApp, with no job, progress or cancel. Trigger: export a scene with several dressed figures and cooked textures on a slow disk. Nothing renders meanwhile, and the app can show 'not answering, Restart it', whose button kills the export and the session. Queued commands fail with 'dropped'. The export itself isn't dropped. Whether it reaches 30 s depends on the disk and isn't measured, but the no-feedback freeze happens on every such export. The single-figure path already uses a worker.

**Fix:** Build figures on the application thread as now, then move compose, pack and write to loaders.spawn under a job, as exportGlb does. Have the watchdog skip a miss while a long-running job is active.

### M66. Stale-exe detection is one hand-bumped integer with no build identity

- Kind: design. Status: confirmed. Effort: M. Ids: engineering-6
- Where: src/lib/state/native.svelte.ts:124; src/lib/native/props.ts:7; native/vk_gltf_renderer/src/fv_protocol.cpp:43; src/utils.hpp:112; CMakeLists.txt:150-180

The only check is protocol < PROTOCOL, two integers kept equal by hand with no test. History shows about 242 pin commits against 10 protocol changes. Trigger: the app or tree moves ahead of the built exe, such as a shader or C++ change not relinked. Time goes to looking at results from the wrong binary, in a project checked by eye, and the user's notes record this class of loss. Shaders compile from today's source tree against old structs. A git stamp exists but is taken at configure time, so it goes stale. A bad FIGURE_VIEWER_RTX falls through silently.

**Fix:** Stamp the exe at build time with git describe of both submodules and publish it in the session topic. In dev runs, compare with the pin and the shader tree's newest mtime and show a viewport badge. Log which exe was chosen and warn on a bad FIGURE_VIEWER_RTX.

### M67. No single-instance guard: two app instances share recovery.json, settings.json and native.log

- Kind: design. Status: confirmed. Effort: M. Ids: lifecycle-8
- Where: src-tauri/src/lib.rs:429-436; src/lib/sceneGuard.ts:16-19, :28-41; src-tauri/src/native.rs:125,128; src-tauri/src/settings_file.rs:12

Trigger: launching the app a second time while it runs. Instance B peeks A's live copy, asks a false 'closed without its scene being closed' question that can restore A's scene into B, then writes its empty scene over A's copy and deletes it on clean close. A's protection is lost until A's next edit. Settings are whole-file last-writer-wins with a shared temporary name, and A's native.log is truncated.

**Fix:** tauri-plugin-single-instance would also block the copied-exe and parallel-session instances this machine runs, so it needs an opt-out. A per-process recovery file and log with an owner lock is the better fit, with orphan detection as its cost.

## Low

### L1. A garment clicked or dropped while the figure is still loading becomes a stand-alone prop

- Kind: bug. Status: confirmed. Effort: M. Ids: figure-8
- Where: native/vk_gltf_renderer/src/fv_host_figure.cpp:107-127; src/lib/actions.ts:178, :186

Nothing in the host knows a figure load is in flight, so a wearable with no target falls through to a plain load. Trigger: drop or multi-pick a character and a garment together, or reopen the Library during the figure's few seconds of loading and pick a garment (a wear pick closes the Library). The dress stands alone in its rest shape, unfitted and not following the pose, with no message. Removing and wearing again fixes it.

**Fix:** Track figure loads once the worker knows it isn't a wearable, and have a wearable with no target wait for it, as a preset waits with afterAddons. At least give a notice that it was added as a prop.

### L2. Slider has no echo guard, so a patch for an older value drags the thumb back

- Kind: bug. Status: confirmed. Effort: S. Ids: live-4
- Where: src/components/Slider.svelte:37, :112; src/components/ColorPicker.svelte:56-61

The slider's value is bound to the prop, and every echo assigns the input, with nothing marking a drag in progress. Trigger: dragging a morph or pose slider with more than a frame of round trip. During continuous motion the next pointer move mostly overwrites it, so the visible case is when the pointer pauses or stops, where the thumb steps back through recent echoes and settles on the final value, and it replays longer with the pose backlog. The value sent is unaffected. The Time scrubber part mostly doesn't hold, since a seek stops play. The app now has three echo policies. How much shows needs a look in the app.

**Fix:** Add the guard once in Slider: between pointerdown and pointerup keep the local value, and on release take the prop once the last sent value returns or after a short timeout. Reuse it in ColorPicker and scrubbers.

### L3. A slider row disappears or moves during its own drag when a filter or Recent is on

- Kind: bug. Status: confirmed. Effort: S. Ids: live-5
- Where: src/lib/morphList.ts:80; src/components/PosePanel.svelte:76; src/components/MorphPanel.svelte:142-143, :188

Filters are re-evaluated on each echo, and the keyed list destroys a row while the pointer holds its thumb. Trigger: with 'Changed only' a frame's value lands exactly on 0, or with 'Posed only' every axis returns to its initial value. A fast drag usually skips the exact value, a slow one can hit it. The rest of the gesture does nothing, though values sent up to then stand. In Recent the dragged row may move on the first frame; whether that ends the drag needs a run. Turning the filter off recovers.

**Fix:** Freeze the filtered and ordered list during a gesture by keeping any row touched in the current press, and apply filter and recent order after release.

### L4. A press and release near the same point counts as a click even after a long drag

- Kind: bug. Status: confirmed. Effort: S. Ids: frame-6
- Where: native/vk_gltf_renderer/src/fv_view.cpp:42, :302-316 onInput

The click test looks only at the release against the press position, and no move clears it. Trigger: orbit or pan and release within 4 frame pixels of the start, two clicks queued behind a stall, or a double-click slower than the fixed 500 ms but within the OS setting. The user sees an occasional selection change at the end of an orbit, with a still restart, or a pick toggled off just before a double-click centres. The threshold is in frame pixels, so it varies with DPI and Max resolution. Uncommon, and the wrong pick is visible and cheap to undo.

**Fix:** Clear m_click once the pointer passes the threshold. Better, decide click versus drag in the viewport using CSS pixels, event timestamps and event.detail, and send {t:'click'}.

### L5. Frame and swapchain sizes use two rounding formulas, so at fractional DPI the frame can be stretched by one pixel

- Kind: bug. Status: confirmed. Effort: S. Ids: frame-8
- Where: src/components/Viewport.svelte:150-152; src/lib/native/presenter.ts:29-33; native/vk_gltf_renderer/src/frame_present_win32.cpp:412, :430-433

measure() uses integer clientWidth times the scale, while layoutFor rounds the rect's edges, and the two can differ by a pixel. Trigger: Windows scale at 125, 150 or 175% at some window widths. When the frame is one pixel smaller than the view, DXGI resamples the whole frame, so a still looks slightly softer and it comes and goes with the width. The other direction shows 1:1. Verifiers disagree on the finder's 125% example, and a 175% case does stretch, so which sizes need a run to pin down. Harmless at 100%.

**Fix:** Derive the frame's size from layoutFor when uncapped, and scale that when capped, so one rectangle drives layer, swapchain, frame and pointer mapping.

### L6. Rotation and azimuth sliders jump to the far left at +180: panel range and host wrap disagree

- Kind: bug. Status: confirmed. Effort: S. Ids: seams-14
- Where: src/components/LightingPanel.svelte:91, :109; native/vk_gltf_renderer/src/fv_lighting.cpp:525-529; src/lib/state/app.svelte.ts:134-147

Sliders run -180 to 180, and the host wraps 180 to -180. Trigger: drag environment Rotation or sun Azimuth to its right end. The thumb jumps to the left end and stays there until the pointer moves, and -180 is saved. The light is correct since it's the same angle. Cosmetic.

**Fix:** Wrap to (-180, 180], or make syncLighting treat values 360 apart as equal.

### L7. The 'Refined' badge stays up over a still that restarted: polling ends at done, and only app-side touches wake it

- Kind: bug. Status: confirmed. Effort: M. Ids: rtx-3
- Where: src/lib/native/rtx.ts:312-315; src/lib/state/native.svelte.ts:41, :459-464, :527-537

Polling stops for good at done, and render.status answers from the old complete still. Trigger: from a converged still, resize the window, pick an HDRI, or do anything that restarts accumulation later or without a touch (figure loads may be partly masked by follow-up commands). The badge reads 'Refined · N samples' with an old count over a visibly noisy still, and its tooltip says it is as refined as asked. Only the label is wrong: the image refines correctly and exports poll separately.

**Fix:** Publish the still's phase, samples and a reset generation from the renderer as a render topic patch and follow that, which also retires the 250 ms poll. Minimal patch: keep a slow poll in done and go back to refining when converged turns false.

### L8. The app's ptAdaptiveSampling: true is undone by ptSamples in the same batch, so Auto SPP is off in every session

- Kind: bug. Status: fixed 2026-11-10 (renderer 3a7eb2e, 277b879; the app asks for one sample a frame: with Auto SPP on, a 64-sample still measured 7-18% longer). Effort: S. Ids: rtx-5
- Where: native/vk_gltf_renderer/src/renderer_pathtracer.cpp:366-368; native/nvpro_core2/nvmcp/parameter_tools.cpp:436-446; src/lib/native/rtx.ts:71-72, :79-80

setParameters applies all values and then fires all callbacks, and ptSamples' callback turns adaptive sampling off, whatever the key order. Every rendering() batch does this, so a still always traces one sample per frame. The image is correct. The possible still-time gain from several samples per frame on light scenes is unmeasured, and the harness sends the same pair, so no measurement shows the difference. The tooltip, README and pipeline-roadmap describe behaviour that doesn't happen.

**Fix:** Decide which is intended. For Auto SPP, drop ptSamples from the batch, measure, and check the denoise schedule against multi-sample frames. For 1 spp, stop sending ptAdaptiveSampling and correct the tooltip and docs.

### L9. The app ignores the history topic's busy flag, so a second Ctrl+Z during a slow undo stacks sticky error notices

- Kind: bug. Status: confirmed. Effort: S. Ids: frontend-15
- Where: src/lib/undo/history.svelte.ts:14, :39; src/lib/commands.svelte.ts:82; native/vk_gltf_renderer/src/fv_host_journal.cpp:608-611, :698

The command is enabled whenever an undo step exists, and the renderer throws while one is running. Trigger: undo a figure's removal that reloads under a job, or undo during a scene open, then press or hold Ctrl+Z. Each press shows an error notice that stays until dismissed, and up to five pile up, pushing older real errors out.

**Fix:** Expose busy from undoHistory, disable Undo and Redo while it is set, and show 'Undoing…' in the tooltip.

### L10. The Export dialog says hidden objects are left out, but figure GLBs include them

- Kind: bug. Status: confirmed. Effort: S. Ids: scene-13
- Where: src/components/ExportDialog.svelte:268; native/vk_gltf_renderer/figure/gltf/gltf_build.cpp:431, :579-585

Hidden nodes are written with their mesh and marked KHR_node_visibility, and their textures are composed; only removed items are left out. Trigger: hide a worn item, then Export GLB. Importers that ignore the extension show the garment, and the file is larger and slower to export. The plan and comments state hidden items stay, so the dialog text is what's wrong.

**Fix:** For the 'other tools' export, drop hidden nodes with their meshes and textures, or change the text and offer the choice.

### L11. The RTX skin mode is written to the scene file and never read back

- Kind: bug. Status: confirmed. Effort: S. Ids: scene-14, seams-7
- Where: src/lib/native/scene.ts:123, :281; src/lib/state/native.svelte.ts:371-373

nativeScene writes render.rtxSkinMode and openScene reads only the mode, then sends the app's own setting. Trigger: save with Skin Thin or Volume, change the Render tab to Measured or open on an app with another setting, then open the scene. The same file renders with visibly different skin, with no notice. The file stores no other RTX Render-tab option, so in practice this is a dead field (subdivision is the one exception).

**Fix:** Decide which is intended: apply it on open, or stop writing it and say skin is an app setting. Render-tab options are treated as settings, so stopping may be cleaner.

### L12. Exporting restarts a converged still, because catching up a refined mesh's CPU vertices is fed as a vertex write

- Kind: bug. Status: confirmed. Effort: S. Ids: figure-feed-gpu-6
- Where: native/vk_gltf_renderer/src/fv_host_scene.cpp:270, :317; figure/morph/morph_set.cpp:826-828; src/fv_host.cpp:551-553, :588-589; src/fv_figure_feed.cpp:769-775, :809-810

catchUpDrawn updates the record's CPU positions and reports a change that the frame loop only partly filters, so setMeshVertices bumps the revision and the refine, skin and refit all re-run, then resetFrame. Trigger: export a scene or figure while an RTX still is converged or accumulating, with a dial, character shape or drape on a GPU-refined mesh. The still restarts from one sample though the picture hasn't changed. It fires once per run of dial edits.

**Fix:** In applyMesh, handle a caught-up change on a refined mesh by updating the record's CPU copy with no revision bump or change entry.

### L13. Auto ground reads a refined mesh's frozen CPU positions, not the morphed shape its comment claims

- Kind: bug. Status: confirmed. Effort: S. Ids: figure-feed-gpu-9
- Where: native/vk_gltf_renderer/src/fv_host_props.cpp:886-890; src/scene_retained.cpp:38-47, :790

The ground comes from MeshRecord::bounds, which reads positions that stay as loaded for a refined mesh, while fitBounds correctly uses the cage. Trigger: a dial moved after the first composition that changes a subdivided mesh's lowest point, then a composition. The ground sits at the older lowest point, so a morphed sole can go through or float. The effect is usually small, larger for height-changing morphs. Shape set before the first composition is included. D7's sign-off isn't met on the default path.

**Fix:** Give MeshRecord::bounds fitBounds' rule: with refine and a cage, take the cage's bounds, widened by the offsets.

### L14. Load and wear prefetch never hits when a path has a space or non-ASCII character

- Kind: bug. Status: confirmed. Effort: S. Ids: materials-9
- Where: native/vk_gltf_renderer/src/fv_host_live.cpp:74; src/fv_host_support.cpp:45-48, :120-136; src/fv_materials.cpp:104-108

The URI is percent-encoded and prefetchImages uses it as a path without decoding, so the file isn't found and the prefetch returns silently. FvMaterials::bake decodes correctly. Trigger: a cache or library path with a space or accented letter, such as a Windows user name with a space. Off-thread decode is lost, so images decode on the application thread and frames hitch during a wear (tens to about 230 ms per the docs), with nothing visibly wrong. It can't appear in timings on the development machine.

**Fix:** Use pathOfUri in fv_host_live.cpp. Add a test with a spaced, non-ASCII folder. Having TextureImage carry a path removes the encode and decode pair.

### L15. Rotating a garment's maps leaves their normals unrotated, so relief is lit from the wrong side

- Kind: bug. Status: confirmed. Effort: S. Ids: materials-11
- Where: native/vk_gltf_renderer/figure/materials/lower.cpp:92-100, :879-891; shaders/gltf_material_eval.h.slang:83-88, :145-157, :306-312

Rotation changes where the map is sampled, but the decoded vector's xy are applied in the mesh's unrotated frame. Trigger: Clothes > Tiling > Rotation on a surface with a normal or bump map. The image turns correctly while relief looks wrong: at 180 degrees raised weave looks sunken, at 90 the light falls across the wrong axis, and small angles are subtle. No error appears.

**Fix:** In the eval, rotate the normal's xy by the inverse of the texture transform's rotation before applying T and B, or detect non-identity rotation in gltf_material_cache and set a flag.

### L16. An archive of content without data, Runtime or People is reported as 'not content' and nothing installs

- Kind: bug. Status: confirmed. Effort: S. Ids: library-3
- Where: src-tauri/src/installer.rs:27 LIBRARY_MARKERS, :337, :367-371 Run::scan; src/lib/libraryKinds.ts:311-331

The installer recognises only data, runtime and people as library roots, while the Library treats Light Presets, Poses, Scenes, Props and others as first-class folders. Trigger: a plain archive holding only such a preset folder. Real .duf presets are called non-content, the panel says 'Nothing to install' and 'Skipped N files that aren't content', and they can't be forced in except by hand, with no record. Most real products ship data or Runtime alongside.

**Fix:** Share one list of top-level folders and treat a folder as a root when a known one holds .duf, .dsf or Runtime files. At minimum, report a skipped .duf or .dsf as a warning.

### L17. A bare number in an item's name adds a false figure generation

- Kind: bug. Status: confirmed. Effort: S. Ids: library-4
- Where: src/lib/libraryFigures.ts:89-95, :126; src/lib/libraryProducts.ts:118-122

After removing the generation token, a fallback meant for 'Genesis 9, 8 and 8.1' runs on the rest of the name. Trigger: 'Angel Secrets 3 G8 Arms' gets [g8, g3], and named fits win over the correct folder. 141 items in the real library have a token plus a bare 2, 3, 8 or 9, and today's cost is spurious G2/G3 listing and fit choices. The wrong-file case holds only for a pair like 'G8F Pose 9' and 'G9 Pose 9', where a G8 pose would load on G9; one replay found no such merged group in the real library.

**Fix:** Accept a bare number only as part of a list directly after a generation token. Rank an exact folder match ahead of a name-derived fit in pickFile.

### L18. skinSub's substring regex sends non-skin material presets to Skin > Makeup

- Kind: bug. Status: confirmed. Effort: S. Ids: library-5
- Where: src/lib/libraryKinds.ts:208, :338-339, :473-475; src/lib/skin.ts:13; src/lib/libraryProducts.ts:185

The regex includes a bare 'mu' with no word boundary, tested on categories, path and name, so Simulation, Samurai, Mule and Much match; /skin/ on Skinny and /iris/ on Chris are similar. About 35 of 35k items become Makeup cards, for example 'Selfie Top Looser Sim', and a click applies them as makeup. A moved file is forced non-foldable and ItemMenu offers only Move, Put back and Hide, so a misfiled colour can't become a swatch. Wardrobe colours given kind 'other' stay foldable swatches, so that part costs little.

**Fix:** Match whole words, keeping 'mu' as a word because real MU presets use it, and check skin, iris and tattoo the same way. Add 'Attach to a piece' to ItemMenu.

### L19. A slicing panic in pretty_name poisons InstallLock, and every later install, uninstall or compact says 'still running'

- Kind: bug. Status: confirmed. Effort: S. Ids: library-7
- Where: src-tauri/src/installer.rs:1049-1051; src-tauri/src/lib.rs:286, :291, :314, :328

pre[..2] panics when byte 2 is inside a character, and the panic unwinds with the install lock held, which poisons it. All three commands map any lock error to a busy message. Trigger: a DIM archive with no Supplement ProductName and a name like 'Hôtel_Set.zip' or '日本_x.zip'. The install dies with a raw panic message, remaining inputs are lost, and all installs and uninstalls are blocked by a false message until restart. Real records have 0 non-ASCII sources, but any future panic here does the same.

**Fix:** Use pre.get(..2). In lib.rs treat only WouldBlock as busy and recover a poisoned guard with into_inner, as metadata.rs does.

### L20. metadata.rs reads .dsx with read_to_string, so one bad byte silently drops a product's metadata, and the empty result is cached

- Kind: bug. Status: confirmed. Effort: S. Ids: library-8
- Where: src-tauri/src/metadata.rs:212, :214; src-tauri/src/installer.rs:1172-1178

A read failure gives an empty entry saved under the file's stamp, so Rescan never retries, and a transient lock is cached the same way. Trigger: a Runtime/Support .dsx in UTF-16 or Windows-1252, most likely in an outside DAZ library. Every item of that product loses its name, artist, type and compatibility and falls back to path guessing, with no message. 0 of 292 locally. The installer's decode_text exists but isn't used, and it lacks UTF-16BE.

**Fix:** Move decode_text to a shared helper, add UTF-16BE and a Windows-1252 fallback, use it in describe, and bump CACHE_VERSION. Don't cache a read error.

### L21. A DAZ root that is the installed library's own folder or a parent of it wipes the metadata cache on every scan

- Kind: bug. Status: confirmed. Effort: S. Ids: library-11
- Where: src-tauri/src/library.rs:76, :85; src-tauri/src/metadata.rs:220, :294

scan_library returns early only when the root equals the excluded folder. Trigger: dazLibraryRoot set to <assets>/daz, which the chooser's text describes, or a parent of <assets>. The scan finds nothing, and describe then drops every cache entry under that root (.dsx entries too for a parent root). Every launch or Rescan re-reads the whole library: seconds on an SSD (the docs measured 3.5 s for 17k files), far longer on an HDD. No wrong result. The saved root today takes the early return.

**Fix:** Return early when the root is inside the excluded folder. In describe, skip the retain when the asked set is empty and exclude paths under a nested root.

### L22. A manifest that lists a file twice fails the whole install from an archive, though the test says duplicates are handled

- Kind: bug. Status: confirmed. Effort: S. Ids: library-13
- Where: src-tauri/src/installer.rs:437-441; src-tauri/src/placement.rs:46, :54-56, :224

Entries aren't deduped, and the first place moves the source so the second can't find it. Trigger: a Manifest.dsx with two File entries resolving to one path, including a case variant, installed from an archive. The whole product fails to install with an OS 'cannot find the file' error for a harmless quirk. The placement test uses move_file=false, the path archives never take. Real records show 0 duplicates.

**Fix:** Dedupe by lowercase rel in install_dim and add a staged duplicate case to the test.

### L23. A truncated or unreadable manifest installs part or none of a package and reports success

- Kind: bug. Status: confirmed. Effort: S. Ids: library-14
- Where: src-tauri/src/installer.rs:1200 elements, :420-448 install_dim, :1172-1178

elements() stops at the first XML error and returns what it has, and only missing listed files warn; files the manifest failed to list are deleted with staging. Trigger: a malformed manifest inside a valid archive, or one in UTF-16BE. A product is silently incomplete or empty while the UI says 'Installed X (0 files)', and a re-install says 'Already installed'. The real library has 0 empty records.

**Fix:** Have elements() report a fault and fail the package on a fault or zero files. Warn when Content holds files the manifest doesn't list.

### L24. Switching Settle to Live during a running settle leaves dForce busy for the whole of Live mode

- Kind: bug. Status: confirmed. Effort: S. Ids: live-12
- Where: native/vk_gltf_renderer/figure/dforce/dforce.cpp:110-113, :150-160, :389-390; src/components/PropInspector.svelte:266-267

cancel doesn't touch the job, pump goes straight to pumpLive, which never consumes it, so busy() stays true. Trigger: enable dForce and choose Live or Live (GPU) before the settle finishes. The spinner never stops and Resimulate stays disabled until the user switches back to Settle.

**Fix:** Drain a finished job at the top of pump() regardless of mode, and make busy() in live mode ignore it, or reap it in setMode.

### L25. A malformed worn entry leaves a job running forever, which silently disables Save, New and Open scene

- Kind: bug. Status: confirmed. Effort: S. Ids: scene-15
- Where: native/vk_gltf_renderer/src/fv_host_scene.cpp:447, :688; src/lib/scene/sceneFile.ts:124-131; src/lib/commands.svelte.ts:45, :74-75, :129-131

sceneRestore posts a running job, then a type error on a bad entry throws and nothing ends the job. Trigger: a hand-edited or damaged .fvscene with worn: [5] or {rel: 5}. working() stays true, so file.save, saveAs, new and openScene are disabled until a renderer restart, and pressing the shortcut does nothing. The stuck job's label does show. The same silence applies during any long job.

**Fix:** Filter worn to objects with a string rel in parseScene, and wrap the setup so any throw ends the job as failed. Have a disabled File command say why when its shortcut is pressed.

### L26. Malformed structure crashes or hangs: cyclic bone parents, deep JSON and long formula chains

- Kind: bug. Status: confirmed. Effort: S. Ids: figure-14, presets-and-looks-10
- Where: native/vk_gltf_renderer/figure/dson/rig.cpp:132-136; figure/scene/graph.cpp:52-56, :112-118; src/fv_host_figure.cpp:101; figure/dson/parsed_cache.cpp:101, :168; figure/dson/presets.cpp:71-81

buildRig has no cycle check, world() recurses up parents and takenOff loops without bound. nlohmann's copy and CBOR conversion recurse, with no depth limit and default thread stacks, and formula evaluation recurses per chain link. Trigger: a hostile or hand-made file. A click in the Pose tab overflows the stack on a cycle, a mount on a cyclic bone hangs the application thread until the watchdog, and a small .duf with tens of thousands of nested arrays overflows when clicked. A stack overflow can't be caught. No memory corruption, and the overflow depth needs a run. The medium-rated invalid-UTF-8 half of presets-and-looks-10 is under the non-UTF-8 finding.

**Fix:** Reject depth over a few hundred in TableSax and parseDocDom. In buildRig, walk up before attaching and treat a bone closing a loop as a root, with a warning. Cap evaluator depth.

### L27. Shadow rays through transmissive surfaces ignore the base colour texture and vertex colour that the BSDF tints by

- Kind: bug. Status: confirmed. Effort: S. Ids: bsdf-and-hair-6
- Where: native/vk_gltf_renderer/shaders/pathtrace_functions.h.slang:366, :416, :446 getShadowTransmission; shaders/gltf_pathtrace.slang:615

The shadow colour uses the base colour factor only, despite a comment promising to follow evaluateMaterial texel by texel. Trigger: a smooth transmissive surface with a base colour map or vertex colours, such as printed glass, lit by a sun or seen by NEE. The sun through a printed window casts the factor's colour, not the print's. The clear-crossing gate also differs (roughness factor against final alpha), so a glTF with anisotropy plus smooth transmission can double count. Uncommon.

**Fix:** Sample pbrBaseColorTexture and multiply by vertex colour in getShadowTransmission. Move the clear test into one shared function fed the final alpha.

### L28. The strand's sign flips on back-face hits and ignores which end is the root, so the R and TRT highlight shifts swap

- Kind: bug. Status: confirmed. Effort: S. Ids: bsdf-and-hair-7
- Where: native/vk_gltf_renderer/shaders/get_hit.h.slang:217, :228-233; shaders/hair_bsdf.h.slang:198-202, :364, :381

A back-face hit negates the bitangent, makeHairHit takes it as the strand, and the cuticle tilt is not symmetric in that sign. Trigger: any fibre-shaded hair, since ribbons and cards are two-sided. The primary and secondary highlight separation mirrors between faces (R 8 and TRT 16 degrees between faces), which smears the highlight at low longitudinal roughness. It can't be judged by eye and no energy is wrong. hairRootV isn't used to orient the strand, and which way it points for a given UV layout wasn't established. lighting-audit.md lists the flip at about ±4 degrees.

**Fix:** Orient the strand independently of the hit side by undoing the flip with frontFace, and for ribbons apply sign(0.5 - hairRootV). Add a test that swaps strand sign against tilt sign.

### L29. [Done] The metal lobe never receives the coat darkening computed for it

- Kind: bug. Status: fixed 2026-10-30 (nvpro c1af468, renderer b384f9c). Effort: S. Ids: bsdf-and-hair-8
- Where: native/nvpro_core2/nvshaders/bsdf_functions.h.slang:408-412, :450, :1429-1434

The darkening is applied to tint, but the metal lobe uses baseColor and never reads it, while coat emission does apply the metal term. Trigger: a metallic surface with a real top coat, such as the Metal look plus Clearcoat. A coated dark metal stays about 14% brighter than the formula for a base of 0.3 at alpha 0.04. The plan calls for full-strength darkening, and tests cover dielectrics only.

**Fix:** Multiply the metal lobe's tint by the factor computed with metallic = 1, or evaluate darkening per layer. Add the metal case to ACoatDarkensADarkBase.

**Result:** The factor multiplies the lobe's value and not its tint, which is the Fresnel's f0.

### L30. The thin-walled BTDF's eval rejects directions its sampler produces

- Kind: bug. Status: confirmed. Effort: S. Ids: bsdf-and-hair-9
- Where: native/nvpro_core2/nvshaders/bsdf_functions.h.slang:1068, :1071, :1185-1186, :1207; native/vk_gltf_renderer/shaders/gltf_pathtrace.slang:887-889

Eval returns zero past a half-vector tilt of 30 degrees, while the sampler uses abs() and never rejects. Trigger: rough thin-walled transmission that also lights both sides, at a single-lobe MIS vertex (glTF with partial scatter, or diffuse plus specular transmission; DAZ's thin scatter isn't affected). The result is a small energy loss on rare materials and a broken eval/sample pairing. The test list has no thin-walled case.

**Fix:** For thin-walled eval, test against the mirrored direction. Add a thin-walled rough case to cases().

### L31. Dispersion refracts only on leaving a medium, because the wavelength is applied to the incident side's index

- Kind: bug. Status: confirmed. Effort: S. Ids: bsdf-and-hair-12
- Where: native/nvpro_core2/nvshaders/bsdf_functions.h.slang:979, :1045-1052, :1147-1154

The dispersed index is applied to ior.x, which is 1 when entering from air, so entry is achromatic while the wavelength tint still adds colour noise. Trigger: a glTF with KHR_materials_dispersion; DAZ lowering doesn't write it. A prism or gem shows about half the chromatic spread plus more noise. lighting-audit.md already lists this as low value.

**Fix:** Disperse whichever of the pair is the material's index, in both functions.

### L32. The path tracer decides a frame is DLSS before the recreate, so a failed create evaluates a null feature

- Kind: bug. Status: confirmed. Effort: S. Ids: denoisers-gpu-failure-8
- Where: native/vk_gltf_renderer/src/renderer_pathtracer.cpp:1132-1140, :1219-1221; src/dlss.cpp:896, :904, :1276-1289

m_dlssFrame is computed while the old feature exists, then the recreate destroys it. If creation fails, the stale flag still calls evaluate, whose only guard is an assert compiled out in Release. Trigger: a DLSS input size or preset change on the exact frame NGX creation fails, for example out of memory. The header's comment predicts a crash inside NGX, but NGX's real behaviour with a null handle can't be read from code; it may just fail and leave a stale frame.

**Fix:** Move the decision after updateDlssResources, as the rasterizer does, and have evaluate() return early when not active in Release too.

### L33. A failed first configure stops pnpm renderer:build from ever configuring again

- Kind: bug. Status: confirmed. Effort: S. Ids: engineering-3
- Where: native/setup.ps1:3, :29, :82

The script configures only if CMakeCache.txt is missing, and CMake saves the cache even when configure fails (from knowledge of CMake, not reproduced). Trigger: a first configure on a fresh machine fails, with the Vulkan SDK missing or a download error. Every later run skips configure and throws 'Build failed' with an unrelated project-not-found error until build/ is deleted, despite the 'Safe to re-run' header. Developers only.

**Fix:** Key the check on the generated solution, or always run cmake -B.

### L34. setup.ps1 never moves a checked-out submodule, so its own advice can loop

- Kind: bug. Status: confirmed. Effort: S. Ids: engineering-4
- Where: native/setup.ps1:18-25; src/lib/state/native.svelte.ts:542

Submodules update only when missing, which is deliberate, but nothing warns that HEAD differs from the pin. Trigger: a pull or branch switch moves the pin, then pnpm renderer:build. The old tree builds silently. If the pin carried a protocol bump, the app says to run renderer:build, and the same message returns after it. Mostly matters for a second checkout; on this machine the submodule is usually ahead of the pin.

**Fix:** Compare git ls-tree HEAD with the submodule's HEAD and print a warning only, tolerating 'ahead'. Failing unless a flag is given would fire on nearly every build.

### L35. Sheer pass writes selection for fully clear texels

- Kind: bug. Status: disputed. Effort: S. Ids: realtime-renderer-10
- Where: native/vk_gltf_renderer/shaders/gltf_raster.slang:542, :565-568; src/renderer_rasterizer.cpp:979-983

The sheer draw writes the selection ID before any test and discards only by the 0.9 split, so a clear card texel overwrites the ID of what's behind, and the motion attachment too. One verifier confirmed the claim that the outline would show card rectangles and break around hair, and notes a helper mesh at opacity 0 overwrites across its whole area. The other refuted the outline effect in the app, because the outline currently doesn't draw at all (see the selection-outline finding), leaving only a minor motion-vector effect. Once that outline is fixed this becomes live again.

**Fix:** In the sheer pass, discard below a small opacity such as 1/255 or the threshold that should count for selection, and check hair's soft edges still look right.

### L36. 42 literal .catch(() => {}) discards; about ten hide a lost edit or failed action, and rejected commands have no global handler

- Kind: weak_spot. Status: confirmed. Effort: S. Ids: frontend-12
- Where: src/components/MorphPanel.svelte:49, :52; src/components/PosePanel.svelte:90; src/components/MaterialPanel.svelte:115, :118; src/components/RenderPanel.svelte:26, :42, :82; src/lib/commands.svelte.ts:130

Most discards are fine, but morph.set, morph.reset, pose.set, material.reset, view and camera sets, render.mode after a skin change, and cache clears swallow failure, while sibling operations do notify. runCommand uses void c.run() and there's no unhandledrejection handler. Trigger: the renderer refuses or drops a command, or a shell call fails. A dropped dial edit makes the slider snap back with no reason, a failed reset looks like nothing happened, an unreadable library folder does nothing, and Clear on the texture cache can fail silently. Commands are rarely refused in normal use.

**Fix:** Add one helper such as editFailed(what) with repeats coalesced, have runCommand catch and notify, and add a window unhandledrejection handler as a net.

### L37. A stream reset or reconnect empties all topics before snapshots return, and the sidebar throws the user off their tab

- Kind: weak_spot. Status: confirmed. Effort: M. Ids: frontend-13
- Where: src/lib/native/props.ts:163-164; src/lib/state/native.svelte.ts:421-427, :523-526; src/components/Sidebar.svelte:26-28

Reset and onopen delete every topic, and snapshots arrive as separate messages with effects flushing in between. Trigger: /events reconnects with the process alive, or a subscriber falls over 1024 events behind. The sidebar sees Pose or Clothes unavailable and switches to Scene with nothing restoring it, and pick mode flips with it. Rarely, a job pruned in the gap (over 32 finished) leaves a waiter, such as a scene open, stuck for 20 minutes.

**Fix:** Treat a reset as a resync: hold old topics until new snapshots are in, then swap in one task. Reject waiters whose job is no longer listed after a resync. Don't fire the sidebar's fallback while resyncing.

### L38. Packages list and search strip bypass the virtual grid, and search re-scans everything on each keystroke with no debounce

- Kind: weak_spot. Status: confirmed. Effort: M. Ids: library-10, frontend-14
- Where: src/components/library/PackagesList.svelte:51; src/components/library/SearchResults.svelte:29; src/components/Library.svelte:427; src/lib/libraryProducts.ts:400-407

Packages and the search strip render every row, and each keystroke re-runs searchLibrary, which rebuilds and lowercases a string per variant although items and products have stored ones. Fine at 592 packages. At tens of thousands, opening Packages or typing a common letter would freeze or lag the window on the viewport's thread. Unmeasured.

**Fix:** Use the virtual window for Packages, cap the strip at about 50 with a count, debounce the filter by about 100-120 ms and precompute variant haystacks at build.

### L39. Every topic is a deep proxy replaced whole on each patch, so the morph panel costs O(all channels) per patch

- Kind: weak_spot. Status: confirmed. Effort: L. Ids: live-6, frontend-11
- Where: src/lib/state/native.svelte.ts:57; src/lib/native/props.ts:153, :166; src/components/MorphPanel.svelte:36-41, :61-66, :144; native/vk_gltf_renderer/figure/morph/morph_set.cpp:315

topics is deep $state, mergePatch spreads through proxies, and assigning the topic invalidates every reader, so per-field tracking is never used. MorphPanel rebuilds, sorts and builds two Maps per patch, and tick++ forces one more rebuild. On the host, a hidden lazy morph landing resends the whole list, and a formula output pointing at an uninstalled file reloads and misses on each driver run. Trigger: thousands of installed morphs during a dial drag with this panel open. The cost is unmeasured and could delay the slider itself; the gain is partial, since sort and rebuild remain.

**Fix:** Keep large topics in per-topic raw references so identity comparison works, derive per-channel values, and remove tick. Bump listVersion only for non-hidden channels, and remember failed loads. Profile one morph drag before and after.

### L40. Morph channel count at real library scale: full snapshots and whole-list walks on the application thread

- Kind: weak_spot. Status: confirmed. Effort: M. Ids: figure-12
- Where: native/vk_gltf_renderer/figure/figure.cpp:113-125; src/fv_host_live.cpp:120-135; figure/pose/figure_driver.cpp:161-163; figure/figure_wardrobe.cpp:528-533, :644-658

Every .dsf in a Morphs folder becomes a lazy channel. FigureDriver::run walks all channels on each dial and pose step with up to two hash lookups each, and a list change sends a full snapshot, at most once per frame. Trigger: a real DAZ library with many thousands of morph files. Dial drags would slow with what is installed rather than what is used. This is a projection: the 0.9 ms and 0.11 s figures come from the test library and nothing has been run at real scale.

**Fix:** Keep an active set in MorphSet for the driver to walk, send list changes as patches, and bump the version only for visible channels. Check a real folder's channel count first.

### L41. The recovery copy's 'atomic' write isn't durable and can replace a good copy with a truncated one

- Kind: weak_spot. Status: confirmed. Effort: S. Ids: lifecycle-9
- Where: native/vk_gltf_renderer/src/fv_host_journal.cpp:713, :736-751, :780-788

writeRecovery tests the stream before it is flushed and doesn't sync before the rename, and a failure isn't retried until the next change. Trigger: disk full on the last buffered chunk, or an OS crash or power loss inside the lazy-write window after the rename. A truncated copy reads as '0 props' with no message and is then overwritten. A renderer process crash, the main case, is handled correctly.

**Fix:** Flush and close, check the stream, FlushFileBuffers, then rename. On failure re-arm and remove the .tmp. Keep the previous copy as a read fallback, and have peek report 'unreadable' apart from 'empty'.

### L42. A settings read failure quietly becomes defaults, and at startup can delete a moved texture cache

- Kind: weak_spot. Status: confirmed. Effort: S. Ids: lifecycle-10, seams-9
- Where: src-tauri/src/lib.rs:59, :74, :78, :411-426, :440-456; src/lib/state/app.svelte.ts:145-146

Any read error returns defaults with no set_aside, including invalid UTF-8, and lighting sync then saves over the real file without a user action. At startup the same fallback treats the chosen cache as moved, so the app's fv-texture-cache folder is renamed or deleted with remove_dir_all (the same happens on a parse error or a deleted settings.json). Trigger: an exclusive lock from another program, a permissions error or a hand edit with bad encoding, all rare since Rust shares reads and writes are atomic. The library root and render settings reset with no trace, and tens of GB of cooked textures may need re-cooking. The eprintln goes nowhere in a release build.

**Fix:** Treat only NotFound as first run; otherwise retry, keep the file aside and report it, holding saves until a read has succeeded. Don't move or delete a cache based on settings that couldn't be read, with its own guard for the missing-file case.

### L43. Settings writes aren't serialized and share one temporary file

- Kind: weak_spot. Status: confirmed. Effort: S. Ids: lifecycle-11
- Where: src/lib/state/app.svelte.ts:104-111, :118; src-tauri/src/lib.rs:88-94; src-tauri/src/settings_file.rs:12, :14, :18

Each save runs on its own thread with a fixed .tmp name. Trigger: sync_all taking longer than the 400 ms debounce on a busy disk, or a final flush during a save. Usually the contents are right with a spurious 'Could not save settings' notice, sometimes a setting is lost or an older snapshot lands last, and if the app dies in that window the file can be partial. Read from code, not run.

**Fix:** Keep one write in flight on the client and coalesce to the newest, or take a per-path mutex in Rust and use a unique temporary name.

### L44. A failed set-up step leaves the whole session without crash protection

- Kind: weak_spot. Status: confirmed. Effort: S. Ids: lifecycle-12
- Where: src/lib/state/native.svelte.ts:267-270, :272-279; native/vk_gltf_renderer/src/fv_host_journal.cpp:713

applySettings, history.clear and onRecover share one try, so a throw skips onRecover, the only sender of recovery.file, and nothing retries. Realistic trigger: a 30 s onApp timeout on a slow cold first frame; at today's 19 s build that needs a slower machine, and mount failure is nearly unreachable. The app looks healthy but keeps no crash copy, so a later crash loses all work. An error stays on the viewport with no Restart button and nothing says protection is off. The earlier copy survives and a later restart restores protection.

**Fix:** Call onRecover in a finally once base is set, independent of settings, and retry applySettings or offer Restart when set-up fails.

### L45. native.log loses its last lines in a crash, and one bad byte blanks the startup error

- Kind: weak_spot. Status: confirmed. Effort: S. Ids: lifecycle-13
- Where: native/nvpro_core2/nvutils/logger.cpp:332, :349-371; src-tauri/src/native.rs:159-161; src-tauri/src/renderer.rs:100-109

INFO and WARN go to cout, which is fully buffered when redirected (from CRT knowledge, not observed), and aren't flushed, so an abort or access violation loses the tail. On the Rust side read_to_string gives an empty string on invalid UTF-8. Trigger: a crash, or a startup exit with system-code-page text in the log. The log misses what happened just before, and startup failures read as 'exited during startup' with no reason, and the port retry can't match 'could not bind'.

**Fix:** In a stream run set cout unitbuf or setvbuf unbuffered at start. In Rust read bytes and use from_utf8_lossy.

### L46. One failed HDR read forgets the user's environment for good

- Kind: weak_spot. Status: confirmed. Effort: S. Ids: seams-13
- Where: native/vk_gltf_renderer/src/fv_host_lighting.cpp:154-170; src/lib/native/lighting.ts:101; src/lib/state/app.svelte.ts:145-146

When no HDR is loaded yet, a read failure falls back to studio and clears the path, the patch reaches syncLighting, and that saves hdri: null. Trigger: the saved HDRI is on a drive not mounted at start, or a scene names one that moved. A transient problem permanently rewrites the setting, and the user must find and pick it again. The 'Could not read' notice does show. Mid-session failures keep the HDR on screen.

**Fix:** Keep the requested path and source in settings when the fallback is forced: add a read-only env.fallback flag and have fromTopic leave hdri and envSource untouched while set.

### L47. Native presentation is lost for the whole session after a transient stall, sometimes with no notice and no way back

- Kind: weak_spot. Status: confirmed. Effort: M. Ids: frame-5
- Where: native/vk_gltf_renderer/src/frame_present.cpp:354-355, :455-456; src/frame_present_win32.cpp:415-416; src/components/Viewport.svelte:70-75, :88, :103-117

One attach plus one retry per session, and a first-attach failure gives no notice, contrary to the README. Trigger: the application thread held over 10 s at attach, or a view-only resize landing on a frame the GPU takes over 1 s for, twice in a session. A race also lets a slow retry's success set the layer transparent after a queued detach, blank for up to 2 s plus a second notice. The app falls back to the stream, with latency and softer moving frames (stills stay full chroma at quality 95) until a renderer restart. Triggers are rare and the picture stays correct.

**Fix:** Defer the resize on a drain timeout instead of failing. Return err from the attach route, retry with backoff, limit retries per time window, try native again periodically, always notify on first fallback, and ignore polls while an attach is in flight.

### L48. /present/view has no ordering, so a crossed POST can leave the swapchain at a stale size until the next resize

- Kind: weak_spot. Status: confirmed. Effort: S. Ids: frame-7
- Where: src/components/Viewport.svelte:56-61, :155-158; native/vk_gltf_renderer/src/frame_present.cpp:474-485

The view is last-arrival-wins with no sequence, posted on every measure, and the debounced send doesn't place again. Trigger: a sidebar or window drag where the final POST loses to an earlier larger one, which needs a delay over about 16 ms. The image stays slightly oversized and soft with picks off by a few pixels until the next resize. A stale smaller view heals itself. Frequency unmeasured.

**Fix:** Add a monotonic seq to /present/view, or call placeLayer again from the debounced send().

### L49. A package silently overwrites another package's file, and uninstalling it leaves the other package with those bytes

- Kind: weak_spot. Status: confirmed. Effort: M. Ids: library-12
- Where: src-tauri/src/placement.rs:38-45, :92-96; src-tauri/src/installer.rs:589-591

place() sets aside and deletes whatever is at the destination with no owner or content check and no warning, by design. Trigger: two packages listing one path with different content, or a hostile archive targeting a base .dsf. An older product can silently downgrade a shared base file, install order decides who wins, and uninstalling B leaves B's bytes as A's file. 5,022 files in the real library are listed by several packages; whether any differ is unknown. Silent overwriting is also how DAZ installs generally behave.

**Fix:** Compare when a file exists and another record lists it, and warn naming both packages if bytes differ. Optionally keep the displaced copy for restore; compaction's same_bytes can be reused.

### L50. Library overrides have no set-aside on a bad read, and saves are not ordered

- Kind: weak_spot. Status: confirmed. Effort: S. Ids: library-15
- Where: src-tauri/src/lib.rs:143-152; src/lib/state/library.svelte.ts:326-339; src/lib/libraryOverrides.ts:87-91

A parse failure or wrong version leaves overrides empty with a console line, and the next hide or favourite overwrites the file with just that change, unlike get_settings' set_aside. Trigger: a hand edit or transient read error. All moves, attachments, hides and favourites can be lost silently. Saves can also land out of order or fail spuriously (fixed .tmp), mainly on an HDD. The edit-during-load claim is hard to reach in practice.

**Fix:** Set the file aside on a parse failure and notify. Serialise saves behind one in-flight promise writing only the newest state.

### L51. [Done] The parsed DSON cache has no disk budget or checksum, and throws where its header promises a miss

- Kind: weak_spot. Status: confirmed. Effort: S. Ids: figure-15
- Where: native/vk_gltf_renderer/figure/dson/parsed_cache.cpp:97-146, :174, :182-189; figure/dson/store.cpp:315

Unlike the bind cache there's no trim, so a .fvd for every large source file ever loaded stays in AppData, bounded by distinct files, reachable only through the shader-cache clear. readParsed doesn't bound h.tables before resize, escapes through a fetch with no try, and doesn't check each start. Trigger: a damaged .fvd whose stamp still matches, or a power loss after an unsynced rename. Rare damage shows as a persistent load failure or wrong geometry that doesn't clear itself.

**Fix:** Share the bind cache's trim. Wrap readParsed in try/catch returning null and delete the file on failure. Bound h.tables by file size, and validate starts or add an XXH64.

**Result (2026-11-01, scene-memory-plan.md step 4):** a shared `io::trimCacheFolder`, 5 GB. Every count is bounded by what the file can hold and every table's starts are validated, with no checksum: a damaged byte among a table's numbers isn't caught. All 161 files on this machine read back.

### L52. A large pose jump in Live mode is one 1/30 s sweep, with an unbounded collision grid

- Kind: weak_spot. Status: confirmed. Effort: M. Ids: live-7
- Where: native/vk_gltf_renderer/figure/dforce/solver.hpp:208-212; figure/dforce/solver.cpp:139-152, :1428; src/fv_dforce_gpu.cpp:393-405

Live has no spreading of motion across frames, substeps are fixed at build and grids have no cap. Trigger, only after the Live space bug is fixed: a large move that drives no corrective, such as a typed hip move, or a figure with no correctives; Reset, Mirror and presets usually take the rebuild path. Cloth can tangle with a multi-second stall, and the GPU table allocation has no catch on the application thread, so a process death or device reset is possible. Stall size and tunnelling need a run.

**Fix:** Spread a target over several frames past a limit, using settle's transition arithmetic, and cap each face's cell span.

### L53. The GPU cloth solver stops silently on a non-finite position, and the CPU solver has no such check

- Kind: weak_spot. Status: confirmed. Effort: S. Ids: live-11
- Where: native/vk_gltf_renderer/src/fv_dforce_gpu.cpp:629-634, :673-679; figure/dforce/dforce.cpp:531-566; figure/dforce/solver.cpp:1477-1483

A non-finite readback logs and sets broken, every later frame is a no-op, and pumpLive keeps applying the frozen positions. Trigger: a GPU frame returning NaN or Inf. The cloth stays fixed in space while the figure moves, with no explanation and a topic that still says active. The stop itself is deliberate; the missing notice is the gap. The CPU path has no finite check, but no concrete trigger is known. The mode is labelled experimental.

**Fix:** Add ClothBackend::failed(). On failure give a notice and rebuild on the CPU or turn the mode off. Do one finiteness check in Dforce::apply.

### L54. An unread morph dial shows range 0..1 and its stem name, and its file's default value is never used

- Kind: weak_spot. Status: confirmed. Effort: M. Ids: live-13
- Where: native/vk_gltf_renderer/figure/figure.cpp:122-125; figure/morph/morph_set.cpp:289-300; figure/pose/figure_driver.cpp:114-117

Lazy channels get min 0, max 1 and a stem label until the file is read. Trigger: a morph not yet set whose file has a negative minimum. The negative half is out of reach on first use, with the workaround of nudging it positive first, and labels and search see stems. finishLoad never copies the file's value, so a default-on switch listed as a dial would be silently off; 'JCMs On' is excluded by regex and no such file was found, so that part is unconfirmed.

**Fix:** Add min, max, label and default to the morph index, which the DSON head cache could supply. In finishLoad, apply the file's value when the user hasn't set the channel.

### L55. Cache self-healing only checks the header and sizes: a damaged payload shows the wrong image until Clear

- Kind: weak_spot. Status: confirmed. Effort: M. Ids: materials-12
- Where: src-tauri/src/texcache.rs:350-362, :401-417, :1704-1748; native/vk_gltf_renderer/src/gltf_scene_vk.cpp:1737-1739

write_entry has no sync, and read_index checks only lengths and offsets, so zeroed level bytes pass as valid, and the renderer's failed decode has no route back to the cooker. Trigger: an OS crash or power loss in the flush window (a process crash can't cause it), or disk damage. One texture stays wrong across restarts, on the default image, and only Clear helps.

**Fix:** sync_all in write_entry. Add a checksum per level or try zstd on the smallest level in read_index. Let the renderer report a failed decode so the entry is cooked again.

### L56. The texture server's workers have no panic isolation, and a failed cook leaves its lock behind

- Kind: weak_spot. Status: confirmed. Effort: S. Ids: materials-13
- Where: src-tauri/src/texserve.rs:34-50; src-tauri/src/texcache.rs:385-398, :1607

A panic in a cook ends that worker thread for the run and poisons that entry's mutex, so later requests return 422. An ordinary cook failure skips map.remove, leaking a small entry, and failures aren't remembered, so bad sources are re-decoded. Trigger: a decoder bug on a malformed image, though no real panic was established. Sixteen panics would leave the server unable to answer, and loads would appear hung with no message, which is speculative.

**Fix:** Wrap answer() in catch_unwind and return 422. Recover the mutex with into_inner, remove the key with a guard on all exits, and remember failed keys by source stamp.

### L57. A remembered cooked path is never rechecked after eviction or Clear

- Kind: weak_spot. Status: confirmed. Effort: S. Ids: materials-14
- Where: native/vk_gltf_renderer/src/fv_host_props.cpp:150-162; src/fv_materials.cpp:638; src-tauri/src/texcache.rs:438-446

f.images keeps absolute paths for the figure's life, and the resolves hook doesn't touch the file. Trigger: Clear in Render > Textures while a figure is loaded (or rare LRU eviction), then Undo or a re-pick to an earlier tone or look. If the GPU image was released the decode fails, and the surface is untextured or magenta until the figure reloads, with no route to the cooker. clear() also stops at the first file it can't remove, leaving the cache half cleared.

**Fix:** Keep the request in f.images and have resolves stat the file, baking again when gone. Make clear() continue past failures, report a count and recompute total.

### L58. A scene file's values go unvalidated into persisted settings, and a bad one blocks renderer setup on every start

- Kind: weak_spot. Status: confirmed. Effort: S. Ids: scene-12
- Where: src/lib/scene/sceneFile.ts:94-173; src/lib/native/scene.ts:172; native/vk_gltf_renderer/src/fv_host.cpp:59; src/lib/state/native.svelte.ts:267-270

parseScene doesn't validate subdivision, lighting, raster or hdri, and subdivision is persisted. Trigger: a hand-edited or hostile file with "subdivision": "2". settings.apply throws on every start, run() then skips history.clear and onRecover, so there's no recovery offer until the setting is repaired, which opening a good file or picking Subdivision does. The allocation-crash claim is refuted because levels clamp to 3. A normal scene also leaves its Subdivision set after undo or New, which matches the stated policy that settings aren't undone.

**Fix:** Validate these sections in parseScene, with subdivision an integer in the UI's range. Apply a scene's subdivision for its own loads without persisting it, and validate types in settings.apply.

### L59. Dragging a figure prop re-skins and refits all its meshes because joint matrices are compared bit for bit after float rounding

- Kind: weak_spot. Status: confirmed. Effort: M. Ids: retained-8, figure-feed-gpu-7
- Where: native/vk_gltf_renderer/src/scene_retained.cpp:698-701; src/scene_residency.cpp:1495-1499, :1612-1630

Rigid root motion leaves joint matrices mathematically unchanged, but float rounding differs, so an exact compare fails. Trigger: move a figure's prop root with the gizmo, a parent it rides on, or a clip on the root. A rigid move pays the full skin and refit cost of a bone drag on the whole wardrobe where a TLAS update would do, and rounding-level noise enters the vertices. Only slower, not wrong. The rounding is inferred from the arithmetic and the cost isn't measured.

**Fix:** Compute joint matrices relative to the mesh entity without going through world space, so a parent's move leaves them bit-identical, or compare with a tolerance scaled to the skin. The first also helps precision far from the origin.

### L60. The BLAS scratch buffer never shrinks, not even when the scene is cleared

- Kind: weak_spot. Status: confirmed. Effort: S. Ids: retained-9
- Where: native/vk_gltf_renderer/src/scene_residency_vk.cpp:132, :917-930; src/resources.hpp:310

flushBuilds only grows the buffer, up to the 512 MB budget, and only the destructor frees it. Trigger: one large load on a low-memory GPU, then a session that only refits. Up to 512 MB of VRAM sits unused for the session, usually less, since it depends on one batch's size. refuseFrameSize counts it as in use, so it can cause a refused viewport size.

**Fix:** After several frames with a plan much smaller than the buffer, retire it and let the next build regrow it, following compaction's retire pattern.

### L61. Slot pool exhaustion is checked only by assert, and release builds then share and free slot 0

- Kind: weak_spot. Status: confirmed. Effort: S. Ids: retained-10
- Where: native/vk_gltf_renderer/src/scene_residency.cpp:631-633, :770-773, :876-885, :1896-1898

A failed createID leaves the slot at 0 and the assert compiles out, so a material overwrites slot 0's state and releasing it frees a slot the first material still uses, or returns the reserved default texture slot. Trigger: a crafted glTF with over 65,536 materials or texture pairs, over 4,096 samplers, or 2^24 instances. Memory corruption or a crash rather than degraded drawing. No real DAZ scene reaches these counts, and the exact crash site wasn't traced.

**Fix:** Treat createID failure as a notice: draw with slot 0's defaults without taking ownership, or skip the instance, and don't release an ID never granted, as the texture-info table does.

### L62. [Done] Shadow quality Ultra and the occlusion images are outside the memory budget check

- Kind: weak_spot. Status: confirmed. Effort: S. Ids: realtime-renderer-9
- Where: native/vk_gltf_renderer/src/renderer_rasterizer.cpp:362, :1281-1285, :1452-1459; src/renderer.cpp:1581-1586

createShadowMap uses NVVK_CHECK with no budget check. Trigger: a GPU truly out of memory, then Shadow quality Ultra (8192², 268 MB, a net add of about 200 MB). A dropdown value can kill the renderer, and the app resends the size so a restart may repeat it (untraced). Whether the allocation fails near budget needs a run, since VMA can try other memory types. kRasterBytesPerPixel of 48 undercounts by about 8% since the prepass, which matters little against the 10% margin.

**Fix:** Check deviceMemoryBudget before creating the map, fall back to the largest size that fits with a notice, and update the constant.

**Result:** createShadowMap falls back a size at a time to 1024 and logs it, and doesn't ask again each frame. An over-budget allocation falls to system memory rather than failing (M49), so this takes both heaps being full.

### L63. The blend sort restarts from raw slot order on every changed sync, which is quadratic for many blended instances

- Kind: weak_spot. Status: confirmed. Effort: S. Ids: realtime-renderer-11
- Where: native/vk_gltf_renderer/src/scene_residency_vk.cpp:1141-1143; src/renderer_rasterizer.cpp:1794-1798, :1823-1840

Any changed sync bumps the transforms revision, which reseeds the list and insertion-sorts from unordered input, about 1e8 moves at 20,000 blended instances, on the application thread. Trigger: thousands of BLEND or MASK instances during a dial or pose drag. Latent today, since a figure has tens to hundreds and no installed scene uses instance groups. Estimated, not measured.

**Fix:** Use std::sort on (depth, node) pairs when reseeding, which is the simple safe option. Reseeding only on drawListsRevision is safe only if the legacy view bumps it too.

### L64. A temporary oversized frame turns the denoiser off for the rest of the session

- Kind: weak_spot. Status: confirmed. Effort: S. Ids: denoisers-gpu-failure-9
- Where: native/vk_gltf_renderer/src/optix_denoiser.cpp:141, :239, :262-272, :414-428; src/oidn_denoiser.cpp:191-197

eUnavailable is set on a failed buffer allocation or CUDA failure, and only init sets it back. Trigger: an export or large frame whose shared buffers can't be allocated after the budget check passed, on a GPU short of memory. After returning to normal size, stills stay on DLSS every frame instead of OptiX's accumulation until a restart, and nothing says so. The OIDN half has no effect in the app.

**Fix:** Separate 'unsupported on this device' (sticky) from 'could not allocate at this size' (retried on the next size change), and report the second as a notice.

### L65. exit() as the fatal path runs static destructors under live threads

- Kind: weak_spot. Status: confirmed. Effort: S. Ids: denoisers-gpu-failure-10
- Where: native/nvpro_core2/nvvk/check_error.cpp:41; native/vk_gltf_renderer/figure/jobs/pool.cpp:15-24, :33-35; figure/jobs/pool.hpp; src/main.cpp:461-462

NVVK_CHECK's exit() destroys the static job pool, which joins and drains its queue, while loader threads keep running and can submit to the destroyed pool with no stop check. Trigger: a fatal GPU failure on the application thread during a figure load, wear or morph job. Idle sessions exit normally. During a load, the exit waits for remaining files, or shows 'not answering' past about 30 s, with a possible access violation during exit. Which happens needs a run. The end state is still a dead process with recovery offered.

**Fix:** Install a CheckError callback in every build that writes the fatal record, flushes cout and cerr, and ends with TerminateProcess or _exit.

### L66. The watchdog's pipeline exemption has no upper bound

- Kind: weak_spot. Status: confirmed. Effort: S. Ids: denoisers-gpu-failure-11
- Where: src/lib/state/native.svelte.ts:511-514; native/vk_gltf_renderer/src/pipeline_build_scope.hpp:13-22; src/renderer_pathtracer.cpp:978

checkResponsive returns without flagging when /stats says a pipeline is building, with no time limit. Trigger: a driver blocking inside pipeline creation on the application thread, which is hypothetical since compiling doesn't wait on the GPU. The app would show nothing and offer no Restart. The user can still restart through Render > Clear shader cache, which stops and kills the process. Without the scope, the hang path works.

**Fix:** Cap the exemption, say 10 minutes from the first miss, or have /stats report how long the build has run and offer Restart past a limit with 'still compiling, or stuck'.

### L67. CUDA_CHECK logs and carries on in Release, so a failed import still counts as a created buffer

- Kind: weak_spot. Status: confirmed. Effort: S. Ids: denoisers-gpu-failure-12
- Where: native/vk_gltf_renderer/src/vk_cuda.hpp:47-56; src/vk_cuda.cpp:298; src/optix_denoiser.cpp:262-292

The macro's assert compiles out, so createCudaBuffer returns a null pointer and createSharedBuffers returns true. Trigger: low GPU memory at the CUDA import right after Vulkan succeeded, or a lost CUDA context, which should be rare. The failure shows later as logged failed denoises with an unclear cause, or possibly a bad-address failure, instead of the 'denoiser unavailable' path.

**Fix:** Have createCudaBuffer report failure, and treat it in createSharedBuffers like exportBuffer's failure.

### L68. The frame goes stale when getHitState swaps the shading normal for the geometric one

- Kind: weak_spot. Status: confirmed. Effort: S. Ids: bsdf-and-hair-10
- Where: native/vk_gltf_renderer/shaders/get_hit.h.slang:236-240; shaders/gltf_material_eval.h.slang:517-524; native/nvpro_core2/nvshaders/bsdf_functions.h.slang:886, :896

Only hit.nrm is replaced, and tangent and bitangent stay orthogonal to the old normal, so the GGX sampler builds a non-unit half vector and eval and sample stop matching. Trigger: a view whose mirror about the shading normal falls below the triangle, on a material with no normal map, detail or anisotropy, at silhouettes of coarse meshes. The result is wrong MIS weight in a thin band, invisible on subdivided figures and more likely on low-poly glTF props.

**Fix:** Re-orthogonalise T and B in the same branch of getHitState, keeping the bitangent's sign.

### L69. makeHairHit's fallback is unreachable: a card with no usable direction gets an arbitrary strand and no signal

- Kind: weak_spot. Status: confirmed. Effort: S. Ids: bsdf-and-hair-11
- Where: native/vk_gltf_renderer/shaders/get_hit.h.slang:213-217; shaders/hair_bsdf.h.slang:361-363; shaders/gltf_pathtrace.slang:1052; figure/materials/hair_strands.cpp:314

get_hit always produces a unit tangent and bitangent, so the zero check never fires and hair never falls back to the sheet's GGX. Trigger: a hair surface with zero tangents or none. The strand then depends on the normal alone, and the highlight runs in an unrelated direction with no warning. A rotated atlas failing the 70% agreement test silently takes UV v. Rare, small in area. A comment is stale.

**Fix:** Have the host warn when a card material's votes are empty or disagree, and drop the fibre BSDF for it in lower(). Remove the dead check and fix the comment.

### L70. The BSDF file's own technical notes describe the model it replaced

- Kind: weak_spot. Status: confirmed. Effort: S. Ids: bsdf-and-hair-13
- Where: native/nvpro_core2/nvshaders/bsdf_functions.h.slang:78-94, :1150

The header says view-only Fresnel, single scattering only and uncorrelated Smith, while the code has per-microfacet Fresnel, Turquin compensation and height-correlated Smith on reflection lobes (the transmission lobe stays uncorrelated). A dispersion comment says 361-716 nm against 399-669 in the code. A reader takes the wrong model as the design, in the file where a wrong lobe can't be seen by eye.

**Fix:** Rewrite the Technical Notes as a short list of what each lobe does now, with pointers to the functions.

### L71. The build is not reproducible from its pins: tracking branches and no hashes

- Kind: weak_spot. Status: confirmed. Effort: M. Ids: engineering-7
- Where: native/vk_gltf_renderer/CMakeLists.txt:651-654, :818; cmake/draco.cmake:7-8; native/nvpro_core2/cmake/DownloadPackage.cmake:65-67, :89, :140

RapidJSON and Draco are downloaded from branch zips, no download has a hash (including nasm.exe, which runs at build time), and a partial extract sticks. The README says 'Vulkan SDK 1.4' while the code needs 1.4.363.0 and find_package asks for no version. There's no rust-toolchain file or packageManager field. Trigger: a fresh clone or deleted build/ after upstream moves. A clean rebuild can break or change behaviour with no commit here, or an older SDK gives an unexplained compile error. Tampering is mostly outside the threat model.

**Fix:** Pin both to commit archives, add EXPECTED_HASH SHA256 to download_package, check tar's result, enforce the minimum SDK and add a rust-toolchain.toml.

### L72. The highest-risk layers have almost no tests

- Kind: weak_spot. Status: confirmed. Effort: L. Ids: engineering-8
- Where: native/vk_gltf_renderer/tests/CMakeLists.txt; src/frame_stream.cpp:799, :808; src/lib/state/native.svelte.ts; src/lib/actions.ts; src-tauri/src/native.rs

native.svelte.ts is always mocked, no actions.ts code is tested, native.rs, viewport.rs and texserve.rs have no #[test], and frame_stream, frame_present and fv_dforce_gpu aren't linked into tests. refuseFrameSize and the token gate, the entire web-reachability defence, are untested. There's no DSON mutation fuzz, though wrong-shape cases exist, and pure presentation logic is tested. Scene loss, crash handling, auth and presentation failures are found by the user or not at all, and several findings above sit in this gap.

**Fix:** Most valuable first: an atomic-save cargo test, a NativeClient test with fake fetch and EventSource covering crash, restart and hung, a pure refuseFrameSize estimate, a socket-level token gate test, and a small DSON mutation fuzz through parseDoc.

### L73. The Rust suite of about 106 tests, including the code that deletes user files, has no script or instruction to run it

- Kind: weak_spot. Status: confirmed. Effort: S. Ids: engineering-13
- Where: package.json scripts; CLAUDE.md testing rule; README.md:28

package.json has no cargo test script, and the README and CLAUDE.md name only vitest and gtest, so an agent following them won't run these. They guard uninstall, rollback, compaction and path escape, the highest data-loss stakes, and are the most likely to rot unnoticed. Whether they compile today is unknown. scripts/test_fv.py is wired to nothing too.

**Fix:** Add pnpm test:rust (cargo test --manifest-path src-tauri/Cargo.toml --lib), include it in the verify command and name it in CLAUDE.md.

### L74. README's manual packaging recipe yields a renderer whose from-source variants silently fall back, and licence notes are incomplete

- Kind: weak_spot. Status: confirmed. Effort: M. Ids: engineering-14
- Where: native/vk_gltf_renderer/src/utils.hpp:108-117; src/renderer_pathtracer.cpp:2364; src-tauri/tauri.conf.json; README.md Licences

pnpm tauri build gives an installer that says the renderer isn't built, and the stated workaround copies _bin/Release, which has only .spv and .deps files. Any non-embedded variant (wireframe, optimal shader, any GPU without SER) then falls back to the embedded shader with a log line, which looks like a rendering bug. The folder is also 2.1 GB with about 38 old exes. There's no root LICENSE, README names only libjpeg-turbo, and the 'samples are CC0' line omits the three.js models. Nothing ships today, so this bites only at packaging. The OpenPBR licence item was mid-flight when checked.

**Fix:** Document cmake --install or a pnpm renderer:package with an explicit file list, feed it to Tauri resources, surface a failed variant compile as a notice, and generate a third-party notices file.

### L75. The pin is ahead of the fork, nothing stops the push, and the root README overstates GPU support

- Kind: weak_spot. Status: confirmed. Effort: S. Ids: engineering-15
- Where: native/README.md:108; README.md:31-32; native/vk_gltf_renderer/src/main.cpp:400-410, :557-560

HEAD pins bd69d8b, which isn't on origin/fv-native, push.recurseSubmodules is unset and there's no pre-push hook, so pushing the app first gives fresh clones an unfetchable commit; origin/native-scene's own pin is safe now. Separately, the README says Real-time runs on any Vulkan 1.3 GPU, but ray tracing extensions are required, so such a GPU gets 'The renderer exited during startup' plus a log tail. A pin ahead between pushes is the normal working state, so the risk is a careless push.

**Fix:** Have setup.ps1 run git config push.recurseSubmodules check. Correct the README to a ray-tracing capable Vulkan GPU and have startup_failure recognise a device-selection failure.

### L76. The port-race retry may not fire on Windows, because the listener binds with SO_REUSEADDR

- Kind: weak_spot. Status: disputed. Effort: S. Ids: lifecycle-14
- Where: native/vk_gltf_renderer/build/_deps/cpp_mcp-src/common/httplib.h:2120-2128; src/frame_stream.cpp:951-957; src-tauri/src/native.rs:93-111

The renderer sets SO_REUSEADDR and no exclusive option. The finder read Winsock's semantics as letting the bind succeed on a port another program holds, leaving a 2-minute wait and a generic failure. One verifier couldn't settle it. The other read Microsoft's table and refuted it: an ordinary or exclusive listener on the port gives WSAEACCES, so the 'could not bind' retry does run, and the undefined case needs the other program to set SO_REUSEADDR too, inside a millisecond window. Read, not run. Rare either way.

**Fix:** Set SO_EXCLUSIVEADDRUSE as a one-line hardening. Better, remove the race: let the renderer bind port 0 and report the port over a pipe or file, which also replaces searching the log.

### L77. Doc contradiction: 'Adaptive sampling keeps half its count across stills' does not happen in the app's sessions

- Kind: weak_spot. Status: disputed. Effort: S. Ids: denoisers-gpu-failure-13
- Where: docs/improvements.md:623, :611; native/vk_gltf_renderer/src/renderer_pathtracer.cpp:2951-2955, :2969-2976; src/renderer.cpp:1223-1224

improvements.md:623 says a view restarts at half its settled count, but that branch is off in the app. Both verifiers agree the doc row is wrong; they differ on what runs. The finder and one verifier say each still re-runs the throughput search from 1 sample, costing at least 250 ms per count. The other refuted that: Auto SPP is off entirely because ptSamples' callback disables it (the rtx-5 finding), the search never runs, and a native.log's denoise thresholds at one sample per frame back this up. Doc and accounting only, with no user-visible fault.

**Fix:** Correct the row and improvements.md:611. Decide whether the app should run a frame-rate target or a search kept across stills, and don't count a DLSS-to-still swap as a new pipeline for it.

### L78. The stream's readback ring stays allocated under native presentation, and its allocation failure is silent

- Kind: design. Status: confirmed. Effort: S. Ids: frame-10
- Where: native/vk_gltf_renderer/src/frame_stream.cpp:306-311, :407, :503, :512-551; src/present_policy.hpp:63-66

Every /size recreates the ring, even though with a local viewer and no client nobody reads it. That's 166-230 MB of host RAM at 4K for the session, plus a few allocations per resize. If allocation fails it only logs, and a later fallback to the stream shows a frozen or absent picture with no notice. A failure needs a host RAM shortage plus a fallback, so it's rare.

**Fix:** Create the ring lazily on the first frame needing a copy and free it after a period with no client. Report a failed ring in /stats and /present.

### L79. Work the docs place off the application thread runs on it: full surface binds at every pose stop, and morph file reads at commit

- Kind: design. Status: confirmed. Effort: S. Ids: figure-11
- Where: native/vk_gltf_renderer/figure/wardrobe/collider.cpp:51, :223; src/fv_host.cpp:573; figure/figure_wardrobe.cpp:535-543; figure/figure.cpp:240, :300

Collider::pump runs prepare() on the application thread, which does a whole bindToSurface per shown item only to get a sort key depending on rest shapes. Trigger: letting go of a pose or dial on a dressed figure, about 120 ms later. commitWear also loads dial files on that thread, against the README, which matters when a wearable's .duf sets dials, especially on a slow disk. The result is a hitch that grows with garments, of several binds' cost by arithmetic from a 96 ms doc figure. Unmeasured, and not a wrong result.

**Fix:** Move restClearance and the sort into the pool job, or cache per mesh until its morphed rest changes. Have prepareWear run drivenMorphs and load those files so the commit is cheap.

### L80. Every Render-tab change resends all RTX parameters and throws the still away, even for settings a still doesn't use

- Kind: design. Status: confirmed. Effort: M. Ids: rtx-9
- Where: src/lib/native/rtx.ts:258-265 applySettings; src/components/RenderPanel.svelte:78-83; native/nvpro_core2/nvmcp/parameter_tools.cpp:441-446

rtxSet always sends the full batch, which contains reset-bearing parameters, and callbacks fire whether or not a value changed. Trigger: dragging Keep detail, or changing Moving bounces, DLSS mode or preset, or Max resolution while looking at a still. Each slider step restarts, so nine seconds to a minute of refinement is lost per tweak, and comparing Keep detail values means a full still each time. The resend is also how ptSamples kills Auto SPP.

**Fix:** Diff against what was last sent, in RtxQuality or params.set, and send only changes, skipping callbacks for unchanged values. Give optixBlendMax a re-denoise of the current image, since an idle re-denoise exists.

### L81. OIDN is on by default in the app's sessions: it allocates at start and on every resize and is never freed, though the app never uses it

- Kind: design. Status: confirmed. Effort: S. Ids: denoisers-gpu-failure-6
- Where: native/vk_gltf_renderer/src/oidn_denoiser.hpp:98; src/oidn_denoiser.cpp:115-124, :204-213; src/renderer_pathtracer.cpp:627

A headless run restores no .ini, so enable stays true until rtx.ts sends off on entering RTX, and updateSize runs in any mode. Real-time-only sessions hold about 400 MB at 4K plus the network and rebuild it on every resize, and RTX sessions keep the images for the session. By the constants' own comment, /size prices growth at 48 B/px against about 76 real, roughly 1.6x. Not visible on a large GPU.

**Fix:** Default it off in a stream session and allocate lazily through ensureTargets on path tracer frames. Release targets and network when disabled.

### L82. Render tests check the legacy scene path the app no longer runs, and keeping that path has a real cost

- Kind: design. Status: confirmed. Effort: M. Ids: retained-7
- Where: native/vk_gltf_renderer/tests/render/firefly_clamp.py:180-181; src/renderer.cpp:1790-1875; docs/retained-scene-plan.md:480-484, :1688-1696

tests/render/*.py run --headless --scenefile, which goes through the legacy backend, so no GPU-level automated check covers the Vulkan retained backend, and a retained-only regression passes them. They remain valid as shading tests over shared shaders. renderer.cpp has 103 references to these branches, and legacy state in shared code caused the outline and prefetch bugs. Legacy plus ui_* is about 30.7k of 109.5k lines. Retiring the legacy GPU objects would re-litigate a weighed decision: fork-boundary.md freezes the editor as debugging tools.

**Fix:** Route --scenefile through importGltf and hostScene so headless runs draw the retained backend, and add the debug check for legacy accessors in host sessions the plan asks for. Leave the frozen editor decision to the owner.

### L83. The material-hold and off-frame variant machinery serves a mode the app never turns on

- Kind: design. Status: confirmed. Effort: M. Ids: realtime-renderer-12
- Where: native/vk_gltf_renderer/src/renderer_pathtracer.cpp:960-966, :2712-2893; src/resources.hpp:326; src/scene_residency.cpp:745, :1030-1033; src/scene_residency.hpp:311

optimalShader defaults to false and the app never sends it, so the hold, retry and job paths never run outside harness runs with ptOptimalShader. Maintenance is the only cost, well over 150 lines plus tests, for a mode measured 'within the noise'. Feature gates must stay honest for unused code: FV_materials_subsurface has no feature bit and is safe only because measured skin brings scatter. If turned on, a held edit shows no notice. The 'tried again each sync' comment is wrong. D15 kept this deliberately, and only the hold and job are candidates, since the optimal path itself is used by a test.

**Fix:** Remove the hold and job path and keep the embedded and DLSS variants, or decide to ship optimal per docs/slang-modules.md. If it stays, publish held materials as notices and correct the comment. This is the owner's call.

### L84. [Done] With DAZ's order on, every dial step refines each posed mesh twice, and the base result is thrown away

- Kind: design. Status: confirmed. Effort: S. Ids: figure-feed-gpu-8
- Where: native/vk_gltf_renderer/src/scene_residency.cpp:1551-1576, :1599-1603, :1940-1941, :1986; src/fv_host_impl.hpp:129

syncVertices refines every refined mesh into base streams, and the posed path then refines again into the drawer's own buffers without reading them. Trigger: figureDazOrder on (off by default), during a dial, drape or collision write, not on bone drags. Roughly double the refine time per step by estimate, which understates how the setting would perform, and a full set of base level buffers is held. It matters for the open 'on by default' decision, not for users today.

**Fix:** Skip the base refine when all a mesh's users are posed drawers, with a one-off refine when a static prim appears.

**Done 2026-11-01** (scene-memory-plan.md step 3): a posed mesh has no base to refine; `Residency::ensureBase` makes and refines one when something needs it.

### L85. The harness's copy of cook_options has drifted: scripted renders cook metal, weight and alpha-cutout maps differently from the app

- Kind: design. Status: confirmed. Effort: S. Ids: seams-8
- Where: src-tauri/examples/texserve.rs:10, :73, :97-111; src-tauri/src/protocol.rs:169-173, :203-207; scripts/fv.py:44

The example reimplements the private parser and never reads aa=, metal= or mul=, all of which the renderer sends. So any scripts/fv.py run (render tests, baselines) drops metal masks and lobe weight multipliers and reads cutouts from green. Measurements on such surfaces differ from what the user sees and look like a renderer change. The app is unaffected. Each new option must be added twice, unchecked by the compiler.

**Fix:** Move Roots, join_inside, cook_options and the cached_texture functions into a lib module free of Tauri types and call them from both.

### L86. The protocol version gates nothing and misses most contract changes, and old-renderer shims persist beside it

- Kind: design. Status: confirmed. Effort: M. Ids: seams-10
- Where: src/lib/state/native.svelte.ts:123-125; src/lib/native/rtx.ts:165-166, :237; src/lib/native/scene.ts:234-238; native/vk_gltf_renderer/src/fv_protocol.cpp:50-52

The check only shows a notice and overlay, every command is still sent, and a newer renderer isn't flagged. render.capture and dlssRrQuality landed after protocol 14 without a bump. Branches remain for renderers the app tells users to rebuild, and hello, which could make this exact, has no sender. Diagnosis stays by symptom, and the shims are unused code with tests. Dev builds only.

**Fix:** Pick one model: a build id compared exactly, replacing the number and the shims, or call hello at start and diff its command and parameter list against the expected set, naming what's missing.

### L87. Dead surface across the layers: controls, fields and commands with one side only

- Kind: design. Status: confirmed. Effort: S. Ids: seams-11
- Where: src/lib/ipc.ts:37-38, :122; src/components/ExportDialog.svelte:40, :116, :144; src/lib/state/native.svelte.ts:35, :41; src/lib/native/props.ts:170

rtxStillSamples and exportImage.quality are saved and never sent. hello, camera.get and params.get have no sender. /cmd's and SSE's rev are compared by nothing though a comment calls them a sync point, view.set.gizmo is never sent, dforce draped and wardrobe channels and collision go unused, and eulerOf has only its test. Docs and code mislead as a result. Two softenings: wear and render.capture are live harness surface, and lighting.set keys no panel sets must stay because recovery replays the full state.

**Fix:** Delete the dead ones with a settings migration for the two fields. Keep hello only if the version finding adopts it, and use rev or remove it from the header comment.

### L88. No CI anywhere, and the fork's one workflow cannot build the fork

- Kind: design. Status: confirmed. Effort: S. Ids: engineering-5
- Where: native/vk_gltf_renderer/.github/workflows/build.yml:3-8, :20-23; package.json scripts; tauri.conf.json beforeBuildCommand

The app has no workflows, and the renderer's inherited one runs only on tags and dispatch and checks out upstream nvpro_core2, which lacks fork-only API, so it can't link. There's no single local command, and pnpm tauri build runs only vite build, so nothing catches a type break, a gtest regression or an unpushed pin. Regression catching depends on one person's discipline in a repo with parallel sessions. No counted regression was found, so this is a missing net on a single-developer repo.

**Fix:** Add pnpm verify running vitest, svelte-check, cargo test and renderer:test. Add a GitHub Action for at least the GPU-free suites, and delete or repoint build.yml.

### L89. Tests pin WebGPU and three.js constraints that outlived those subsystems, at a real cost in the cooker

- Kind: design. Status: confirmed. Effort: M. Ids: engineering-12
- Where: src-tauri/src/texcache.rs:8-9, :30-31, :48, :1361-1371; native/vk_gltf_renderer/src/fv_host_figure.cpp:170

base_size still stretches sources to multiples of 32 so serve can drop levels for WebGPU, but WebGPU is gone and the renderer's path=1 route never reaches level dropping. Trigger: cooking a side that isn't a multiple of 32, such as 1000 becoming 992 with a full resample that softens texels and lengthens cold cooks. Tests protect the leftover and comments still speak of three.js, and fetch-samples downloads an FBX the app can't read. Most DAZ maps are unaffected, and removal re-cooks up to 20 GB. Raising MAX_SIZE isn't supported by the finding, and FV_texture_flip_green isn't tied to the row flip.

**Fix:** Check whether anything needs block-aligned bases. If not, keep sources at their own size and bump COOKER_VERSION. Decide the flip separately, and replace the stale comments, which is the clear gain.

### L90. native/README.md and header comments describe the deleted MCP tools, the old rebuild model and limitations that were fixed

- Kind: design. Status: confirmed. Effort: S. Ids: engineering-9, retained-11, figure-feed-gpu-10
- Where: native/README.md:62, :64, :67, :120, :121; src/mcp_timing.cpp:373; src/scene_residency_vk.hpp:151, :257; src/host_renderer.hpp:66-69

README lines list vk_gltf_edit and friends, appendSceneFile, fvParent, queueVertexUpload, requestAnimationReconcile and vertexSetOwnersOfMesh, none of which exist (mcp_scene.cpp has only vk_gltf_scene_info), and a live tool description at mcp_timing.cpp:373 still tells agents to use vk_gltf_edit. Line 120 says deforming meshes have no motion vectors, but dlssPrevHitPos and prevPositions exist. Line 121 says a wear rebuilds the GPU scene, contradicting line 30. Header comments say compaction is 'not yet' and that replace runs per composition, which hides the prefetch leak. Readers re-diagnose fixed things. Also, docs/command-journal-plan.md says parked assets are bounded in bytes while the code bounds them by count (kParked = 4).

**Fix:** Rewrite lines 62-67 around the retained scene, drop or correct the limitations (what stays true is that a geograft makes a new record with its own BLAS), fix the comments and tool string, and add a script failing on backticked symbols absent from the tree.

### L91. native/README.md's RTX numbers and parameter names are wrong, and other docs and tooltips drifted the same way

- Kind: design. Status: confirmed. Effort: S. Ids: engineering-10, rtx-11, seams-12
- Where: native/README.md:35, :37, :52, :79, :85; src/lib/native/rtx.ts:21, :28, :33, :69, :72; src/components/RenderPanel.svelte:207-218; docs/improvements.md:432, :467

README says dlssInputSize (now dlssRrQuality), optixAutoDenoiseSpp 2, dlssHandoffSpp 64 and half a second, where the code has 8, 32 and 400 ms. Protocol history stops at 8 (code 14), presets omit 3 = F, ptFullLobeEval default is 3 not 2, and the uniform limit is 64 not 16. The Denoise tooltip says 'every other sample'. improvements.md keeps a convergence bar open for a status that does report samples, and says once a second where it is 250 ms. rtxStillSamples is read by nothing. fv_lighting.hpp's replay claim fails for env.sun, fv_host.hpp's lists omit figure* keys, and native.svelte.ts names a deleted component. The next person tunes against the wrong baseline.

**Fix:** Have the README name the constants in rtx.ts instead of repeating values, close the convergence-bar entry for the badge, remove rtxStillSamples, correct the tooltips, and add env.sun or drop the replay claim.

### L92. improvements.md's Done table contradicts the code and its own 'still in use' rule

- Kind: design. Status: confirmed. Effort: S. Ids: engineering-11
- Where: docs/improvements.md:477-478, :598, :604, :609-610, :621, :625, :628, :656; src/lib/native/rtx.ts:72, :254, :281-287; test/native/rtx.test.ts:66-71

Rows claim things the code doesn't do: 'Leaving RTX resets the stream encoding' cites a test that checks only the phase, while stop() sends nothing. refining() has no optixAutoDenoiseInterval, optixAutoDenoiseSpp 2 conflicts with 8, 'ptSamples is not sent' is false, and FV_DFORCE_GPU is ON rather than off. One row cites vertexSetOwnersOfMesh and uploadRuns, both absent; optional parameters go as one batch with retry rather than one by one, so only that wording is stale. A row reads as proof where none exists, and someone may not look for a bug because it's 'done'. The Open intro's 'never run on a real library' is stale too.

**Fix:** Delete or amend these rows and drop the 'still in use' promise unless something enforces it, using the same symbol check.

## Left out of the ranking by the synthesis step

### A preset that misses most of its surfaces reports success (low, weak_spot, presets-and-looks-11)

The answer to Q2: a total miss has a notice, a partial miss doesn't. The user sees a nearly unchanged figure, told the preset was applied.

## Refuted

- frame-9: Restarting during an export keeps the export's frame size, because the viewport never re-measures for a new renderer
   - The stated trigger is unreachable. native.restart has one caller, the button at Viewport.svelte:394. ExportDialog renders a .backdrop (app.css:566 position:fixed; inset:0; z-index 40 in ExportDialog.svelte:290) over the viewport with trapFocus, and close() while running only aborts (:104-108), so the dialog stays up until the export ends. A hung renderer does not trap it either: FvHost's onApp times out at 30 s (fv_host_impl.hpp:612), so render.status throws, exportNativeImage's finally restores native.size to `before`, and only then can the dialog be closed and Restart pressed at the right size. Crash path: checkAlive captures the export size, but stop() and start() are quick for a dead process, the next 400 ms poll throws with base null, finally sets the size back, and run()'s 'resized while it started' (native.svelte.ts:266) corrects it. A stuck 8K needs the poll's rejection to land exactly between the capture and start(), a window of milliseconds. Even then the frame is 1:1 with x in device pixels, so picks would be right, not wrong as claimed.
   - The stated trigger cannot be reached. The only native.restart() caller is Viewport.svelte:394, inside the viewport. During an export the dialog's `.backdrop` (src/app.css:566, position fixed, inset 0; ExportDialog.svelte:290 z-index 40) covers it, and focus is trapped. The pick claim is also wrong under native presentation: a frame larger than the view shows 1:1 at the layer origin, so x in device pixels already equals the frame pixel. Picks go wrong only on the stretched stream. The crash path mostly heals. checkAlive reads this.size only after `await invoke('native_status')`, so an export finally that ran first gives the viewport size. A finally that runs after start() goes through run()'s 'resized while it started' (native.svelte.ts:266). Only a finally landing in the short gap between that read and start() leaves the export size. Related problem seen while reading, not run: if the renderer hangs during an export, native.cmd's fetch has no timeout, so `await status()` in waitForStill never returns and the abort is never checked. `running` stays true, the dialog cannot close, and Restart stays behind the backdrop. That looks worth its own finding.
- frontend-10: A double-click on a Library item with colours wears it twice: the busy guard ends when the command is answered, not when the wear finishes
   - The busy gap is real: Library.svelte holds L.busy only across the load answer, and fv_host_figure.cpp:118 passes an empty name, so startWear's dedupe doesn't apply. But the claimed result, two copies on the figure, can't occur for a garment. Figure::commitWear (figure/figure_wardrobe.cpp:354-366) has the comment 'the same garment again replaces the worn one', and removes every worn item sharing a source. dson/figure_loader.cpp:922-924 sets sources to file#geometry-id, so the same file matches. wearMutex in startWear serializes the two wears, so the second commit replaces the first. fv_host_wardrobe.cpp:346 and 375 record this for undo, and docs/command-journal-plan.md:300 describes it. What remains is low: a second full prepare, an extra undo step, and libraryPick's header overstating its guarantee.
   - The race exists: L.busy clears when the `load` answer returns, and nativeLoad sees no worn item yet, so a second click does send a second load. The claimed result does not follow. figure/figure_wardrobe.cpp commitWear lines 354-366 says 'the same garment again replaces the worn one': it gathers the wear's item sources (file#def id, figure_loader.cpp:922-924) and removes any worn item that shares one, reporting it in result.replaced. The batch holds wearMutex through prepare and commit, so the second wear commits after the first and replaces it, leaving one copy. fv_host_wardrobe.cpp:375-377 also records this for undo. The finder checked startWear's name-based check and missed this one. What is left is a wasted second load, an extra undo step and an overstated libraryPick.ts header comment, all minor.

## What each inspector did not read

### lifecycle (46 files read)

I did not read the following. The presenter (src/lib/native/presenter.ts) and frame_present_win32.cpp beyond the attach routes, so handle leaks on a failed attach are unchecked. native/vk_gltf_renderer/src/fv_host_scene.cpp beyond its job-error lines, because the recovery code now lives in fv_host_journal.cpp. propRestore and journalState in depth: I read how recovery runs its ops, not whether every prop kind restores faithfully. The fv_host_* load and wear paths beyond the error strings they publish. The first 200 lines of main.cpp (parameter setup). I also did not trace every error string that reaches `notices`, so the list of invalid UTF-8 sources in the first finding is a sample, not a complete list.

### frame (40 files read)

Not read: camera_controls.cpp and the nvutils CameraManipulator internals. Only partly read: the hand-off and DLSS logic behind the frame (dlss.cpp beyond updateSizeRr, denoiser_handoff.cpp). Not verifiable by reading alone: whether the DirectComposition device (`Comp.device`) survives a driver reset or DWM restart, since it is never recreated (a failed `new_surface` would at least fall back to the stream); what Chromium fires for pointer capture on Alt+Tab; and how visible the one-pixel DXGI stretch is. Nothing was built, run or rendered.

### library (34 files read)

Not read: ColorTray.svelte, ProductCard.svelte, libraryPick.ts, libraryRecent.ts, libraryText.ts, the rest of ProductPage.svelte, and installer.rs tests 1234-1553. Three behaviours depend on external tools or the OS and could not be tested under the read-only rules. (1) Multi-volume RAR through Windows tar.exe: installer.rs is_archive assumes later volumes are read through the first; from memory, bsdtar opens only the one -f file, which would make these installs fail, adding a concrete trigger to the known "Archive extraction fallback" item. (2) Whether a Manifest path segment like ".. " (dot dot space) escapes after Win32 normalisation: safe_rel treats it as a normal component and I found no proof either way. (3) The exact stack depth at which the recursion in finding 4 overflows. The extrapolations to 50k products are arithmetic from the measured sizes, not measurements.

### figure (57 files read)

src/lib/native/presenter and other non-slice UI. figure/gltf/gltf_build.cpp and export_glb.cpp, read only through grep. fv_figure_feed.cpp, grepped only for its error paths (it has no catch or notice) and the hidden-poly check. figure/dson/materials.cpp, material_preset.cpp (only definitionsIn read), dforce.cpp, shell.cpp, presets.cpp and legacy_materials. wardrobe/fit/bases, bones, collide, heel, regions and transfer. The first half of bind.cpp and the rest of catmark.cpp. placement.rs past line 80. Nothing was run, so no timing or memory figure here is measured by me.

### live (49 files read)

I did not read shaders/dforce_cloth.comp.slang or dforce_cloth_io.h.slang, so GPU kernel correctness is unchecked. I also skipped solver.cpp's collide, recoverLost and holdContacts internals, the normal welder (figure/mesh/normals.cpp), figure_wardrobe.cpp's follower and projection code, and pose_rig.hpp. The rotation-order and orient conventions and poseMirror's axis flips were checked only for internal consistency, not against real DAZ content. No runtime behaviour was observed: Chromium's handling of a range input during a DOM move is inferred, and the cost figures are estimates from the code.

### materials (52 files read)

Not read: fv_host_looks.cpp; figure/dson/legacy_materials*, material_preset.cpp, skin_materials.cpp and eye_materials.cpp; figure/materials/hair_strands.cpp and most of lobes.cpp; src/lib/eyes.ts, fabrics.ts, native/skin.ts and native/eyes.ts; EyeGrid.svelte; ColorPicker's colour conversions and internals (grep only); texcache.rs tests from line 1900 on; the shader eval beyond the normal, detail and texture-fetch parts; fabrics.rs after line 140. Partly checked: the struct-layout parity claim rests on the static_asserts in gltf_material_cache.cpp and the shared header naming, not on a field-by-field compare. Shader-feature changes from live edits (scene_residency isSupersetOf, renderer.cpp featuresChanged) were only grepped; they look handled, but I did not trace them. Whether fig.items order always matches material order after a take-off and re-wear (materialKeys' "#n" names) was not settled.

### scene (49 files read)

I did not read fv_scene_map.cpp, scene_import_gltf.cpp, SceneTree.svelte or Vec3Input.svelte beyond their commands. The GLB's skinning was read only as far as the accessors and inverse bind matrices; I did not check it in another tool or derive it for DAZ-skinned poses. I did not trace the journal oracle test in test_fv_host.cpp, or dForce state across undo. Nothing was run, per the task's rules: every trace is from reading the code.

### retained (34 files read)

Denoisers were not read (`dlss.cpp`, `optix_denoiser.cpp`, `oidn_denoiser.cpp`) beyond grep, so frame ordering with them is checked only at the `onRender` level. Shaders were not read, apart from a grep confirming the skin pass bounds joint indices. Most of the path tracer and rasterizer, `gltf_scene.cpp`, `gltf_scene_rtx.cpp` (legacy), `developer.md` and `foundations-roadmap.md` were covered only by grep or not at all. Test bodies were listed, not read. The shader SPIR-V disk cache's stamping was seen only through grep. I did not check whether DSON polygon indices are validated downstream of `meshInput`, or what tinygltf validates about accessor ranges.

### rtx (41 files read)

I did not read these, or read only a grep of them:
- nvshaders `bsdf_functions.h.slang`, `hdr_env_sampling.h.slang` and `light_contrib.h.slang`, so the lobe evals and `singleLightContribution` are taken as named
- `hair_bsdf.h.slang`, `sobol.h.slang`, `light_tree.h.slang`
- `shaders/openpbr` (in M2, stopped, and comparison-only)
- `getShadowTransmission` and the `TraceShadow` bodies
- OIDN internals beyond its availability and final-denoise paths
- DLSS feature recreate and `updateDlssResources`
- `PresetChooser.svelte` (grep only; it has no RTX code)
- `docs/pathtracer-perf-audit.md` (grep only)

Nothing was run, so all effects come from reading the code, not from observing them.

### seams (39 files read)

Not read in full: the whole of fv_materials.cpp and edits_json.cpp beyond key names, fv_host_looks.cpp, startWear, scene-file ops for looks, and fv_figure_feed. I checked Library and library-index payloads at field level only and did not trace libraryKinds logic. The shaders and scripts/pipeline-baseline.py were not inspected. Mirrored per-slider numeric ranges were spot-checked (lighting, lens, DLSS, shadow sizes), not every Material slider against edits_json. The tiny_http concurrency and cancellation behaviour of the cooker was not examined.

### frontend (65 files read)

Read only for their key handling or by grep: ColorPicker.svelte, EyeGrid, EyesSection, SkinSection, WornItemSection, GarmentMaps, GarmentFabric, GarmentTiling, SurfaceValues, PresetChooser, LensControls, ViewPanel, ViewGizmo, StatsOverlay, FrameTimeGraph, Section and SelectField. Not read: the Library's sub-components beyond their click wiring, libraryKinds, and most of libraryProducts. Nothing was run. Three things rest on platform behaviour I did not observe: WebView2's reload accelerators and context menu, a range input taking focus on click, and Chromium dispatching each SSE message as its own task. src/lib/state/native.svelte.ts picked up uncommitted watchdog edits from another session during this read (git diff at the end of the inspection). src/components/RenderPanel.svelte also has uncommitted edits, so line numbers in both files may shift.

### engineering (54 files read)

Nothing was executed, so I cannot say whether any suite passes today or whether `cargo test` still compiles. The failed-configure trap relies on CMake's behaviour of saving CMakeCache.txt after a failed configure, not on a reproduction. I scanned test bodies by script and sampled them; I did not read most of tests/figure or the fv_host tests line by line. Not read: docs/retained-scene-plan.md and the other plan documents, native/vk_gltf_renderer/docs/, and the render-test scripts' logic (only their flags). Argument-name cross-checking is coarse: a name read anywhere in the host counts as read, and it checks neither result shapes nor which command reads it. git status was clean when I checked, so the M2 work is now committed. The only M2 line touched by any finding is the setting list around rtx.ts, and no finding sits in M2 logic.

### presets-and-looks (39 files read)

I did not read PresetChooser.svelte, WornItemSection.svelte or src/lib/native/colors.ts beyond the call sites.

I did not follow a preset image that isn't installed past FvMaterials::refresh and its bake, so what the user sees for a missing map is unchecked.

I did not read httplib's exception handling for a throw from a chunked content provider, so finding 10 states both possible outcomes.

Scene-level dial and take-off losses are left to the scene slice. I only checked that hiddenMorph-classed channels are also missing from keepLook.

Nothing was checked against real DAZ products. Where a finding depends on how real presets or garments are named, the trace comes from the code and from the fixtures in test_materials.cpp.

### figure-feed-gpu (43 files read)

Nothing was built or run, so the shader-versus-CPU claims are from reading only. I did not check catmark.cpp's crease, sharpness and UV rules (lines 210-686) against OpenSubdiv: I read the stencil emit and refine loop, not the rules. I did not check whether Slang short-circuits the ternaries in skinning.comp.slang lines 81 and 100-101, which read weights1/joints1/dualQuatShares through possibly null pointers. Only the compiled SPIR-V would settle that. I did not read the legacy transform path (dispatchTransformUpdate at renderer.cpp:5500) beyond the fact that its caller branch is the non-retained one. I did not read the raster draw recording, TLAS build internals or BLAS scratch batching, which belong to the retained slice. The bodies of the collider's and dForce's background jobs were not read in full, so what those jobs can throw is inferred, not traced to one throw site.

### realtime-renderer (29 files read)

Read only in part or not at all:
- The DLSS-SR branch of the rasterizer (dlss.cpp internals and fallback targets). The app's raster view does not obviously use it, so I did not trace it. One thing I noticed but did not trace: the frame-info patch barrier at renderer_rasterizer.cpp:733 names only vertex and fragment stages, while traceOcclusion reads frame info from compute.
- nvshaders pbr_ibl_eval.h.slang, read only by grep, not line by line.
- get_hit.h.slang and the retained TLAS row layout. I relied on the path tracer using the same instance index as rayOpacity.
- scene_import_gltf.cpp beyond a grep, so how a skinned glTF's node scale reaches inst->world is unverified.
- The legacy scene path beyond its bucket code, gizmo and grid depth interaction, and the tone-map stage.

No rendering, build or harness was run, as instructed.

### denoisers-gpu-failure (43 files read)

vk_oidn is a prebuilt package, so its Denoiser::create and cmdDenoise internals, network memory size and tile behaviour are unread. nvvk::RenderTarget::update and the allocator were not read; I took a failed allocation surfacing as a VkResult from the NVVK_CHECK call sites and the README. DLSS-NR was read only in dlss.cpp, and I did not establish whether USE_DLSSNR is on in the shipped build. The rest of frame_present_win32.cpp and presenter.ts (the present fallback on device removal) were only grepped, so I did not trace whether a device removal shows a misleading fallback notice before the process exits. OptiX's denoise body (470-700) was not read line by line. The D3D11 path on a TDR, what the NVIDIA driver actually returns on device loss, and whether a second crash during exit brings up a WER dialog cannot be determined from code and were not run, per the read-only rules.

### bsdf-and-hair (26 files read)

I read only the rest of rahitShadow's any-hit by grep, and surface_opacity by grep. Of mesh_build.cpp I read a few lines and grepped the rest, so whether it validates vertex indices further on is a grep result, not a full read. The rest of lower.cpp, the raster BSDF (pbr_direct_eval) and the volume walk's internals (processVolumeSegment, makeVolumeMedium) were not read. The albedo table's values were not re-integrated; I checked only the lookup and that the rows at alpha 0 and alpha 1 look sane. The sheen lobe's albedo is bounded by reading the code, not computed. Nothing was run, so every magnitude is hand arithmetic from the formulas.

## Completeness critic

Coverage is good across most of the stack. Lifecycle, presentation, library and installer, the DSON loader, live edits, the journal, the residency store, path tracer estimators, contract names and engineering were all read, some by several slices. Saving and recovery were read so often that they produced many duplicate findings.

The gaps are specific modules that every slice stepped around, checked against git ls-files and each slice's files_read and not_covered:
- The figure's preset parsers and the rest of fv_host_looks.cpp.
- All of fv_figure_feed.cpp (grepped or read 105-270 only) and the GPU compute shaders it feeds.
- The whole Real-time renderer (renderer_rasterizer.cpp and gltf_raster.slang). This is the default preview, and it was only grepped.
- Most of dlss.cpp, oidn_denoiser.cpp and any device-loss path. grep finds no DEVICE_LOST handling in src/ beyond one comment.
- The BSDF and hair lobes, which the RTX slice took "as named".

I looked at these and did not list them, as lower value:
- ies_profile.cpp is already bounds-checked: it caps its axes, and the part I read returns false on a failed token read.
- gltf_build's strand maps check for expired geometry.
- The remaining fit files (wardrobe/fit/transfer, bones, bases, heel, regions) are unread, but they have test_wardrobe coverage and a bad fit is visible by eye. They are the next candidate if there is budget for a sixth reader.
- scene_clip_player.cpp, camera_controls.cpp, env_baker.cpp and the sky code are unread but small or low-stakes.

Everything here comes from reading the code and git history. Nothing was run. The specific leads in the gaps are spot checks, not traced findings. None of the gaps sit in the uncommitted M2 work, except that the Real-time and BSDF readers should ignore shaders/openpbr.
