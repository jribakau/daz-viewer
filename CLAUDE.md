# Agent notes: Figure Viewer

The renderer fork has its own guide: [native/vk_gltf_renderer/CLAUDE.md](native/vk_gltf_renderer/CLAUDE.md).

## The native app (branch develop)

A Qt 6 app (`app/`) with the engine in-process (`engine/`), replacing the Tauri app and the renderer
process piece by piece; both of those keep building as before until then. The engine draws on a render
thread of its own and the UI only posts commands to it (`fv::render::Viewport`), so nothing the
engine does can freeze the window. Build with `pnpm app:build` (the root `CMakeLists.txt`, Qt from
`FV_QT_DIR`), test with `pnpm app:test`; `build/bin/Release/figure_viewer.exe --validation --smoke 4000`
opens it for four seconds and exits 1 if anything logged an error (`--scene file.glb` opens a glTF
too). A smoke run opens behind the user's windows without taking the focus and shows no dialogs;
still, run the app only when a change needs it, not as a loop of experiments on their screen. Shaders are Slang, compiled at build time (`engine/CMakeLists.txt`, `FV_SHADERS`).
The document lives on the UI thread in `fv::session::Session`, which owns the camera's controls and
opens files on a loader thread of its own; the viewport only draws what it is sent (a copy of the
stage, a scene to build) and is never read back. A scene's GPU build runs on the viewport's build
thread, on a second queue (`SceneBuilder`), so anything that waits for the whole device
(`Device::waitIdle`, a swapchain rebuild) must hold `Device::queueLock()`; the render thread waits on
its own queue otherwise. The renderer path traces a still into an accumulation, lit by the environment, the
sun, the scene's lights (`scene::Light` on a model's node: a scene file's light props, glTF's KHR_lights_punctual,
a DAZ set's; one picked a bounce by what it could give there) and its emitting triangles (`render/scene_lights.*`:
a table drawn by power, weighed against the rays that meet them); while the view
changes, DLSS Ray Reconstruction draws it instead (`render/ray_reconstruction.*`, the shader's
`path_trace_dlss.slang` variant), and a second network of it denoises the still as it refines
(`render/still_denoiser.*`, `path_trace_still.slang`). Either light becomes the picture in the develop pass
(`render/develop_pass.*`), in the old renderer's order: bloom's glow and star (`render/bloom_pass.*`), local
exposure's regions (`render/local_exposure_pass.*`), then the exposure and white balance, the tone map, the grade and
the frame guide (`shaders/develop.slang`); the document's `scene::Look` acts there only, so it never traces the still again. How it draws is the user's `render::RenderSettings`,
which the sidebar's Render tab (`app/sidebar.*`, `app/render_panel.*`) keeps between runs; its Light and Camera tabs (`app/stage_panels.*`) edit the document's stage through the session; an HDR environment (`Environment::Source::Image`) is read on the session's loader, its sampling made on the viewport's build thread and its upload on the render thread, and the document takes it once it is drawn; a `--smoke` run draws with the defaults. Materials' images are decoded at import
(`io/image_decode.*`: KTX2 through nvimageformats, PNG and JPEG through stb_image, TIFF through `io/tiff.*`) and read by the
path tracer from a bindless set (`render/scene_textures.*`), their level of detail by ray cones. Its SDK is the old renderer's build's copy
when that exists, otherwise nvpro_core2's FindNGX downloads it (1.4 GB unpacked). A scene file's DAZ figures are read
by `engine/daz` (a port of the old `fv_figure`, reworked) from the content library, `assets/daz` above the exe or the settings'
`daz/libraries`: every node of the asset's scene a node of the model's (a set's props, groups, lights and other figures, each
where its channels put it under its parent; a photometric light as the renderer's, `daz/light.*`), their geometry skinned to their skeleton (what they wear following its bones) and posed as
the scene has them (`Prop::pose`, skinned by `scene::flatten`, linear and dual quaternion), shaped by the dials of the
Morphs folder beside the figure's .dsf (`daz/morph.*`: every file skimmed once a store, its formulas evaluated with the
bones' channels in `daz/formula.*`: a character's shape, its joints, an expression, the joint correctives), what they wear
fitted to that shape as DAZ Studio's auto-follow fits it (`daz/follow.*`: each vertex bound to the closest point of the body
at rest, of its own limb, and moved as that point is, but by an item's own copy of a dial where it has one; a rigidity
group as one block), a SubD mesh subdivided as the scene file asks (`daz/subdivide.*`, OpenSubdiv's numbering, its cage
posed first: `scene::Subdivision`, refined by `flatten`) with its HD morphs' detail (`daz/dhdm.*`), a strand hair's
strands posed as its cage and drawn as flat ribbons (`scene::Strands`, expanded by `flatten`: their width and root-to-tip
colour its material's; a dForce hair of a figure the scene file has dForce on for settles under gravity on the GPU over
its first frames, `render/strand_settle*` and `shaders/strand_settle.h`: each guide stepped follow-the-leader with its
surface's shape stiffness, kept off the scene by rays from each point's parent, out of sight, then its ribbons drawn
again and its own BLASes built; the Render tab's Settle dForce hair, and its experiment Show hair settling,
`RenderSettings::liveHair` or `--live-hair`: the hair drawn as it falls, each frame a share of its strands, wider,
traced from a BLAS made as the settle starts and built anew over the head of each part's triangles, which the import
appends in level-of-detail order (`scene::lodPlace`, `Strands::lodOrdered`; `render::SettlePace`,
`GpuScene::makeLiveHair`), but not where nobody watches the frames, `Renderer::setUnwatched`), then the material
presets a character's script and the scene put on, lowered to the renderer's materials (Iray's emission, and its lights,
in the scene's light at the old renderer's EV 13: `daz::kScenePerNit`); DAZ figures load side by side, each
reading its files ahead in parallel and decoding its images on a thread of their own beside its meshes' work, their helpers
late (`core::Urgency::Late`: the lowest priority, and a process-wide cap on how many decode at once), its steps' times in
the log; an import's threads are `core::parallelFor`'s, not a `std::async` each. What is slow to make of the
library's files (a Morphs folder's index, what an item's vertices are fitted by) is kept between runs in the user's
cache folder (`daz/disk_cache.*`; `%LOCALAPPDATA%/Figure Viewer/Figure Viewer/cache/daz`), checked against the files'
sizes and times: bump `kIndexCacheVersion` (`daz/morph.cpp`) or `kBindingCacheVersion` (`daz/editable.cpp`) whenever
the same files would be indexed or fitted otherwise. A scene file's view
through its active camera prop is its view, leaning as the camera leans (`scene::CameraView::rollDeg`, `scene::viewThrough`).
Tests that read the real library run only when `FV_DAZ_LIBRARY` names it.
File › Save Image (`app/image_saver.*`) saves the picture shown, cropped to the frame guide: `Viewport::capture` copies it in the
next frame's commands and hands it back once the frame timeline passes it (`render/readback.*`), the saver's thread encodes
and writes it (`io/image_write.*`). A PNG or JPEG is the developed picture; an EXR the light the develop pass took, through
the look's exposure and white balance but not ACES's 1/0.6 (so either tone map saves the same EXR). `--smoke N --save-image f`
saves at the run's end.
A left click in the viewport (`app/click.hpp`: released within 4 px of the press; past that a drag orbits) picks
(`Session::pickAt`, `Viewport::pick`): a camera ray through the pixel's centre, as the path tracer's (`shaders/camera_ray.h`),
traced against the TLAS on the render thread (`render/selection_pass.*`, `shaders/selection.slang`; a surface half
opaque or more stops it, `shaders/selection.h`) and read back once the frame timeline passes it. The prop travels as
`scene::Placement::prop` (flatten's `FlattenOptions::prop`, the document's `Prop::id`), the GPU's `GpuPart::prop`;
the node is found on the CPU (`HitOwners`, `blas_layout.*`). The session's selection (`selected`, `setSelected`,
the selection listener; Esc clears) is outlined over the picture after a capture's copy, so a saved image has none:
each pixel's prop traced again only when the view, scene or size changed, its edge from a 5 x 5 window
(`outlineCover`). `--pick u,v` picks once the scene is drawn and logs what it selected.

The document (`engine/doc`) is its stage and a version of its scene: every prop a scene file lists (a camera,
a group, one hidden or unreadable too; a hidden one is read once it is shown), each placed in its parent. A
version is never changed: an edit (`Session::setPlacement`, `setShown`) makes a new one sharing the models,
and undo and redo move between versions (`doc::History`; quick edits of a kind merge into one step). The
stage is saved; its light and its backdrop are undo steps (each version carries them), its view and look aren't. The newest version is drawn one at a time, sharing with the one drawn
what didn't change (below); edits made meanwhile coalesce into the next draw. A save (`io::writeSceneFile`) writes over
the JSON the file was read as, so what the app doesn't read is kept, and writes only what changed since it
was read: a field of the look is a line in `writeLook`, beside `readLook`. The Scene tab (`app/scene_panel.*`)
lists and places props; File › Save, Save As and Edit › Undo, Redo are the main window's.

A draw makes only what changed, end to end. The session flattens a version on a draw worker of its own
(`m_drawer`, not the loader; `session/session_draw.*`, `detail::DrawCache`), each prop by `scene::flattenProp`
(`scene/flat_prop.*`) sharing with its last flatten: a prop as it was is placed anew, and a figure's vertex set is
made again only where its model's set (the `SharedItems` object a reshape kept) or the joints that move it changed
(`skinning.*`, posed on the pool's threads). Skinned sets are posed in the prop's own space and placed by its
transform (`FlattenOptions::skinInPlace`), so a move moves no vertex (settling hair stays posed in the world); a set
drawn as it is is its model's own object. `RenderScene::vertices` (`SharedItems`) and `Part::indices` (`SharedVector`)
are shared objects, which the GPU knows a set and its triangles by, and each set's bounds are kept
(`scene::BoundsCache`). On the GPU a version is a `GpuScene` planned on the one built last (`SceneBuilder::m_previous`,
its scene kept for a polish) and sharing with it by those objects: vertex sets (`Geometry`, a buffer of what moves and
a `Still` one of texture coordinates and triangles, shared by a set posed again), BLASes (each prop's own and each
posed set's own: `layOutBlases`), images (each version's texture set over shared images), and settling hair
(`GpuScene::Settle`, kept settled unless it, its parts' opacity or what it collides with changed: `Change::settleKept`).
A BLAS an edit changed is built to be refitted and refitted from then on (`movedFar` builds it again, `blasMakeOf`), and a
polish (`SceneBuilder::polish`, `Viewport::kPolishDelay` after the last edit, on the render thread where the GPU has no
upload queue) builds those again compacted and still refittable (the old renderer's blasCompactDeforming), so a later
drag refits from its first step, drawing the same picture (`Change::samePicture`: the still goes on). The tables are each
version's; its TLAS is built by the first frame that draws it (`GpuScene::recordTlasBuild`), so nothing a frame reads is
written by the build thread; what the build thread counts of what the render thread moves is atomic
(`Settle::blasBytes`, `m_settleScratchBytes`). A settle anew shows the hair as styled from its first frame
(`Renderer::putBackHair`), and a new settle over vertex sets a version before has (whose ribbons the frames write) has
its BLASes built by that frame, not the build thread (`GpuScene::settleBuilt`). The memory check counts what an
update makes (`need`) and frees only what it doesn't share (`markShared`); one that doesn't fit beside the scenes held
lets go of what the props hidden kept, then is built whole. What a hidden prop drew (`RenderScene::hidden`, from the
draw's kept flatten) is kept by the builder (`GpuScene::Hidden`: vertex sets, BLASes, images), so showing it again
shares them. Settled hair's BLASes are compacted and its scratch let go once its last frame is done (`compactSettled`,
`render/after_frame.hpp`, tried again while the sizes aren't in), made again by what settles it anew. A flatten finds
the last one's sets by their objects, not their places, so an item put on or taken off (whose sets after it move down)
shares the rest; a worn item hidden (`FlattenOptions::hidden`, `FlatProp::Set::hidden`) is never made, and what was made
of it is kept as a hidden prop's is (`RenderScene::hidden`), so showing it again draws it as it was. The light mix's
lamps and glow and the props isolated are the draw's `DrawOptions` (a prop not isolated kept as a hidden one), and
each prop's bounds, which frame and aim at it, are the cache's (`BoundsCache::boundsByProp`).
`--drag-steps n` drags a dial, a bone, the bone again once its polish is due, a material value and the figure, then
hides and shows it, each step waiting for the last to be drawn, and logs how soon each was drawn (`app/drag_steps.*`).

The Library (`app/library_dock.*`, a dock of its own beside the viewport, View › Library) browses the content library by
product or by file, by kind and by search, from `library::buildIndex` (`engine/library/*`): each content folder listed a
level of folders at a time on `core::parallelFor`, its products from DAZ's install manifests (`Runtime/Support/*.dsx`), a
file no manifest types by its head's `asset_info.type`, a file no manifest lists in its Vendor/Product folder's product;
what was read is kept in the disk cache, so bump `kCacheVersion` (`library/index.cpp`) whenever the same files would be
read otherwise. It indexes the first time it shows; its cards' pictures are decoded off the UI thread as they are drawn
(`app/thumbnails.*`). A figure, a prop, a set or a light preset goes into the scene through `Session::addDazAsset`;
`--add-daz <library path>` adds one in a smoke run, and `--library` shows the Library in one.

A loaded DAZ figure stays editable (`daz/editable.*`, `daz::EditableFigure`, kept on `doc::Prop::figure` and shared by
every version): its meshes at rest, its rig, its formulas (one `ChannelGraph`), what its items are bound by, its SubD
refinements; a dial's deltas and an HD morph are read the first time they are used and kept by the figure while it
lives (`daz::KeptOnce`, not the store); a dial whose deltas only an item's copy holds (Genesis 9's Eye Pupils
Dilate) moves that item, and a real dial takes its id over an alias of it (`alias_head_` files). `reshape`
makes a new `scene::Model` from dial values and bones' channels (`daz::ShapeValues`), sharing what came out the same:
a model's vertex sets are shared one by one (`scene::SharedItems`), its parts and skin weights whole
(`scene::SharedVector`), a SubD set's HD detail apart from its refinement (`ModelVertices::detail`). The dials the
user set are the prop's `shaping` (a scene file's `figure.morphs`, by the old app's names: a character's dial by its
id, the rest by their file's name, those off where the figure's file stands them; one the figure hasn't is kept as it
came and saved back), with its bones' channels (`figure.pose`, a shape preset's scale too); `Session::setDials` makes a
version at once and reshapes on a worker of its own (`m_shaper`): until the model catches up the version drawn stays,
and dials set meanwhile go after it, the newest only. A version posed while a drag went on is drawn on the way to the
newest, not dropped; after an undo, a redo or an open (`m_jumps`) neither a draw nor a reshape asked for before goes
into the version now. Steps more than `kShapedSteps` away share one model of the figure and are reshaped when gone
back to (`thinHistory`); a drag is one undo step however long it pauses (`doc::History::Merge::Gesture`), and a restyle or
a preset that lands during one goes beneath its step (`History::recordLanded`). The Morphs
tab (`app/morphs_panel.*`, its sorting in `app/morph_list.*`, the old app's morphList.ts) lists the dials of the figure
selected, else the last, else the only one (`morphTarget`; an Editing box picks between several), with the old app's
body sliders (`daz/body_sliders.*`, its Shape tab), keys (Tab, the arrows, Page Up and Down, Home, End, Enter) and
number field; a shape preset from the Library goes on that figure (`Session::applyShapePreset`, `daz/shape_preset.*`),
and what it did is a `Session::Notice` in the status bar. `--dial name=value` sets a dial of the first figure in a smoke run.

A figure is posed through the same reshape: its bones' channels are the prop's `shaping->pose` (a scene file's
`figure.pose`, the old app's `{bone, kind, axis, value}`), `Session::setPose` holding each within its DSON limits
(`daz::ChannelControl`, read with the rig: label, min, max, clamped, locked, visible) and leaving out what isn't posed
or is back at its files' value (`daz::applyPose`); the joint correctives follow as the formulas read the bones, and
each reshape keeps its bones as posed (`daz::Shape::bones`). `daz/pose.*` lists a figure's own bones as the Pose tab
does (`daz::PoseRig`, made once by the figure: the old app's groups, counterparts by name, the face rig; every channel
not locked, those DAZ Studio hides too, `PoseAxis::hidden`, as the old app posed them) and holds the tools (reset, Zero
Figure Pose, mirror, symmetry, copy, the eyes' aim, a joint's Euler forms); what reads the whole pose reads it in one
pass (`daz::PoseReading`), not channel by channel. A scene file's names of a channel's kind and axis are
`io/pose_names.hpp`'s. The Pose tab (`app/pose_panel.*`; its list in `app/pose_bones.*`, each open group's bones with
their sliders, made as a group opens; its order and ranges in `app/pose_list.*`) edits the figure the Morphs tab's rule
picks, and reads the document only while it shows; while it shows (`Session::setPosing`, from
`Sidebar::setTabListener`) a click picks a bone: the strongest skin of the vertex nearest the hit, each where its
strongest joint poses it, found on a worker of its own, not behind a reshape (`daz::pickBone`, `PoseRig::pickOf`: the
face rig's head, a twist helper's limb), and dropped if the selection was asked for since; and the selected bone has a
gizmo (`scene::Gizmo`, laid out by `scene::gizmoLines`; its rings about the joint's channel axes, a gimbal's, or the
world's, an arrow per move channel and a plane per two) that `session/session_pose.cpp` hits and drags
(`session/pose_gizmo.*`, one undo step a drag, from the document's values) and the render thread draws after the
outline (`render/gizmo_pass.*`, `shaders/gizmo.slang`), never into a capture. A pose preset from the Library goes on
through `applyPosePreset` (the shape preset's reader: its last keys); Load… takes one from a content folder the
library hasn't too (`daz::Library::placeOf`: a `data` folder above it). `--pose bone/kind/axis=value` poses the first
figure in a smoke run, the Pose tab shown and its gizmo drawn.

The Material tab (`app/material_panel.*`, its values' table, looks and metals `app/material_values.*`) edits the selected
prop's surfaces, one picked by a click (the pick reports the model's part: `Placement::modelPart`, `Session::selectedPart`)
or from its list, alone or with every surface of its kind. An edit is data: `scene::MaterialEdits` (`scene/material_edits.*`,
the old app's `material.set` keys by name with their ranges; `EditKey::drawn` says which the path tracer draws yet, a clear
coat as its `specular2`: the rest are kept, saved and shown once edited) in the prop's `doc::PropMaterials`
(`doc/materials.*`), with a DAZ figure's presets chosen (`scene::MaterialChoices`) and the materials they made; `flatten`
draws its `drawn` set in place of the model's (`FlattenOptions::materials`), so a version shares the geometry and images.
`Session::setMaterialValues` is an undo step (a drag merges); a preset, or a map swapped, has a DAZ figure's materials made
again on the session's restyler (`daz/restyle.*`: its surfaces as it came, kept by its load as a `daz::MaterialSource`, the
choices laid over them by `applyChoices`, lowered, only the images not decoded before decoded), without reading it again.
A scene file keeps them as the old app wrote them (`io/scene_materials.*`: `figure.materials` and `model.materials`,
`{key: {edits}}` by `scene::materialKeys`, and a figure's choices), each part written only where it changed, an edit this
app doesn't know kept, and so are a file's edits of materials the model hasn't (a hidden or missing worn item's:
`PropMaterials::kept`). A `MaterialSource` holds its decoded images weakly, so an image no version reads is let go; a
restyle stops only once its document is replaced (`m_restyleStop`), and what it couldn't make is told the user. The Library's
material presets go on the selected figure (`LibraryDock::setPutOn`): in the part a Change button asked for, else the part
its name says (`presetPartOf`: makeup, eyes, a tattoo where it reaches the skin, a shader on the surface picked), else where
they land (her eyes alone, her eyes; her own skin alone, most of it, her skin); a part's preset must land on that part, and
choosing it takes the presets laid over the part before under it (the old `choiceReplaced`). DAZ Studio's script material
presets (.dsa) are read as the .duf they stand for (`daz/script_preset.*`). `--material-preset <library path>` puts one on a
smoke run's first DAZ figure (after its `--dial` and `--pose`), then sets a value and undoes it. A figure's reshape and its restyle change the same prop
from two workers without losing each other: a reshape makes the geometry alone (its materials stay the version's
`PropMaterials`), and a restyle lands on any model of the figure it was made for, its `MaterialSource` kept by the
figure as well as the model it was read as (`Session::materialSource`); a version whose drawn materials changed is never
drawn alike (`drawnAlike`).

What a figure wears is its `EditableFigure`'s items (`EditableFigure::Item`: each node of a worn file that hangs from
none of that file's others, keyed `w<n>` for the n-th file and `.<k>` for its k-th piece as the old app keyed them, with
its share of the model: vertex sets, parts, materials, lights; its surfaces know its key, `daz::Surface::worn`). An item's
own dials (a garment's Loosen Neck, a hair's style: `EditableFigure::itemDials`, its Morphs folder's dials that aren't
copies of the body's) are named `<stem>@<key>` in the prop's shaping, as `figure.morphs` names them. The Library's
wardrobe and hair go on through `Session::putOn` (a file worn already comes off), on the restyler: `daz::wearItems`
(`daz/wardrobe.*`, in `figure.cpp` for its builder) reads only the item's files against the figure's rig, merges it into
the model and makes a new figure of the same body (`EditableFigure(store, body, parts)`: the body's index, deltas read,
formulas and fitting surface shared, `EditableFigure::Body`), then reshapes with the shape before so only the item is
fitted; the same garment (a node definition in common) comes off first; a key or number a scene file's unworn entry
holds isn't given again (`Wearer::takenKeys`). A heel's file poses the feet (its foot bones' turns, a G9 foot dial),
kept by the item to put back as it comes off where nothing moved them (`Item::feet`, `FootChange`, `putFeet`); an
item's own joint correctives (hidden morphs of its Morphs folder the figure has no dial for) fire as the bones drive
them; a 3Delight-era item takes its product's installed Iray preset that keeps its look (`chooseIrayPreset`, the
Library's candidates). `takeOffItems` takes an item's sets, parts, materials, images and lights out (its bones and
skins stay, the pose of bones only it was skinned to dropped: `bonesGone`), nothing reshaped. A figure's meshes at rest
are shared by every figure of the body that wears them (`OwnMesh::mesh`, `WornMesh::mesh`), and `thinHistory` keeps a
stand-in for each figure a prop has been. Each lands as an undo step on the version it was made for (else it is made
again, as a restyle that lands on a figure it wasn't made for is), the Material tab's edits moved with their materials
and the prop's `MaterialSource` one more of its list; materials a restyle made are made again for it. A hidden item is
the prop's `hiddenItems` (flatten leaves its sets out whole, not posed or put on the GPU, and its lights dark:
`FlattenOptions::hidden`, `hiddenLights`; an export writes them hidden); a colour is `MaterialChoices::colors` (laid
over the item as it came, after the presets and tattoos, before the shaders: the old app's order). A tint (recolor,
recolorStrength) is baked into the surface's colour map as its materials are made (`daz/recolour.*`: the old app's
Oklab shift; a strand hair's colours, a flat colour), so it is a restyle like a map swap (`remadeEditKeys`), a drag's
restyles coalescing into one step.
A scene file's `figure.worn` (`io/scene_worn.*`) is read whole, hidden items too (put on and hidden, so the "#n" material
keys count them as the old app did), and written over the entries it was read from, what this app doesn't read of one
kept (its cloth, tight, fit), those it couldn't put on (`Prop::unworn`) kept as they were. A pose preset's node
visibility (a geograft's Apply and Remove) and a worn item's dial by its node go through `applyPosePreset`. The Wardrobe
tab (`app/wardrobe_panel.*`, its shelves `app/wardrobe_list.*`) lists them under Hair, Clothing, Props and Body for the
figure the Morphs tab edits (by what its file and label say it is, `wornKindOf`), with a row's colours (its product's
material presets that land on it, told off the UI thread, an Iray file over its 3Delight twin: `colourChoices`), tint
(hair colours offered), fit dials (also the Morphs tab's Fit, under the item), parts, and but for a hair its surfaces'
maps (their size read off the UI thread), tiling and fabric (`scene/fabric.*`: the old app's fabrics.rs weaves, made in
memory for the tiles; the fabric isn't drawn yet); brows and lashes have their colour there too, and Its values in
Material hands the row's surfaces over as one group. A Library colour of a worn piece goes on as its colour, a piece of
a one-piece product not worn goes on in it, and Shift adds a wearable as a prop of its own. `--wear <library path>`
puts one on a smoke run's first figure, hides it, takes it off and undoes each.

File › Export glTF (`app/model_exporter.*`) writes the scene, or the selected prop and what stands in it (at the
origin), as a .glb (`io/gltf_export.*`, round-tripped through `io::importGltf` in its tests) from the document's
version the dialog showed, on a thread of its own: each prop placed under a node of its own, a hidden one hidden
(`KHR_node_visibility`), a skinned vertex set flattened at its model's rest and keeping its skin with that rest as
its bind pose, its joints at their pose (the old app's figure export; a subdivision's or a ribbon's weights carried
from its cage's), materials as the importer reads them back, images as PNGs (BC blocks decoded by basis_universal's
`unpack_bc*`), lights with `EXT_lights_ies`, the view as a camera; it is written beside its path and moved into place
once whole, and one past 4 GB is refused as soon as that shows, before its images are encoded where the geometry
alone is too much. `--export-glb f` exports a smoke run's scene. File › Save Turntable (`app/turntable.*`) turns the
view about its target (`session::turntableViews`), each frame's still waited for (the viewport idle once it has
drawn the view, not on a picture held while a scene builds: `Viewport::Stats::held`) and saved as Save Image saves one; `--turntable folder` saves four in a smoke run. A light's
photometric web (`scene::Light::profile`, `io/ies_profile.*`: glTF's `EXT_lights_ies`, a DAZ point light's Light
Profile with its flux spread over the web) shapes it in the path tracer's light sampling (`GpuLight::profile`,
`PathFrame::lightProfiles`); one that can't be read leaves its light even, one of no light leaves it dark (the old
renderer's). The View menu's overlays (`app/viewport_overlays.*`) are translucent tool windows of their own over the
viewport, so never in a saved image: the performance stats (the viewport's `FrameHistory` and the renderer's
`FrameProfiler`, each pass's CPU and GPU time; the memory a build checks, `Device::memoryBudget`), the axis gizmo (`Session::setViewListener`) and the
standard views (`session/view_presets.*`, `Session::setView`), and the pixel readout's card: the pick reads the
surface's material on the GPU against the scene it traced (`shaders/surface_read.h`, `Pick::surface`), the stage's
ground on the CPU as the path tracer meets it (`shaders/ground.h`), and a one-pixel Linear capture the light; its
cd/m2 are the scene's light over `scene::kScenePerNit`. The ground grid is the engine's, drawn over the picture beside
the outline on the world's floor (`selection.slang`'s grid and gridOpen, `shaders/grid.h`: decades of lines from
10 cm to 1 km, the Y axis upright; none over a picture held while a scene builds, which has no scene to hide it
behind; the Pose tab's gizmo is drawn after it), off in a smoke run unless `--grid` asks. `--stats`, `--grid` and `--readout u,v`
show them in a smoke run and log what they say.

View › Display (`app/display_menu.*`; `render::DisplayMode`, `render/display_mode.*`) draws the old Display menu's modes, kept
in the settings: Clay (one material on every surface a ray meets; an emitter lights it as it lights the picture, but
the camera sees it as clay), Wire (the camera's triangles' edges mixed into the light, red at any exposure:
`PathFrame::wireScale`, and into the guides' albedo so a denoiser keeps them), Exposure (the develop pass's false
colour), and the views that check the scene (Normals, Material, Object, Density, Facing, Time), whose camera hit is a
colour (`shaders/display_modes.h`, the old renderer's debug colours, C++ and Slang) that the develop pass shows as it is
(`kDevelopFlat`): no moving network or denoiser, a still of `kFlatStillSamples`, a linear capture taking them unexposed;
where the ray misses, the background as the picture shows it, through the look's exposure and Neutral's curve
(`PathFrame::flatExposure`). A mode whose rays take the exposure is traced again for a new one (`tracesExposure`).
Object's colour is a prop's node's (`GpuPart::node`, `entryNodes`). Time is a fourth path tracer
variant (`path_trace_time.slang`, made on a thread the first time it is asked for, and again when asked for after it
failed, on a GPU with VK_KHR_shader_clock's device clock: `Device::shaderClock`): each pixel's sample timed against the
last frame's average, summed by what its camera ray met into a ring of host-visible buffers read back without waiting
(`render/pixel_times.*`), the legend's breakdown by prop. Samples maps how many samples each pixel needs before its noise
settles under Keep detail's threshold, from the still denoiser's moments (there is no adaptive stop to map). A saved
image shows the mode, as the old app's did; the legend (its content `app/display_legend.*`) is an overlay panel in the
viewport's corner, never saved, that names every mode but Shaded, says on hover what each part stands for, folds to its
title at a click (kept in the settings) and goes above the stats panel where the two would meet; why Time or Samples
isn't drawn as it says (being made, failed, no still denoiser running) it reads from `Viewport::Stats::displayNote`
(`displayNoteOf`). The stats overlay names the mode too. Mid grey is one value for the shaders and the scene
(`shaders/mid_grey.h`, `scene::kMidGrey`), and Khronos PBR Neutral one curve for SDR and HDR (`hdr_output.h`'s
`hdrNeutral`, display.h.slang's `tonemapNeutral` at a peak of 1). HDR display
output (Render tab › Display › HDR, on by default as the old app's, and set ahead of a display in HDR as on one; the old
renderer's HdrOutput): on a display Windows shows in HDR
(`render/display_hdr.*`: DXGI's output, the display configuration's SDR white level; looked at once a second), the
swapchain is made scRGB or HDR10 (`Viewport::checkDisplay`, VK_EXT_swapchain_colorspace), the develop pass writes the
picture a second time with its highlights raised toward the peak (`shaders/hdr_output.h`'s gain), and `render/hdr_pass.*`
puts what the overlays drew at paper white and encodes the signal (PQ for HDR10); saved images stay SDR. A still that
waits for its denoiser to start draws nothing meanwhile (`Renderer::waiting`, `Stats::waiting`; `takesUpDenoiserStart`:
the denoiser's pipelines come in long before NGX), one of display values keeps nothing back for it (`denoiserMayStart`),
and a hand-off longer than the still ends with it (`handoffEndFor`); the log says how many frames before a rest traced
nothing, and why. `--display mode` draws a smoke run in a mode and logs its legend.

A camera prop carries its lens, its orbit (`targetDistance`) and its lock (`doc::PropCamera`), a light prop its light and its
light-mix group (`doc::PropLight`, its model made of it: `session/session_props.*`'s `lightModel`), read and written over a
scene file's records field by field as the old app wrote them (`io/scene_props.*`; what this app doesn't read, a light's
linking, a camera's flash, kept). The camera the view looks through is the document's (`doc::Scene::viewCamera`):
`Session::lookThrough` (`session/session_cameras.cpp`) is an undo step ("Look through Wide", "Free view", the old app's),
and the view follows the version it is (`followViewCamera`, the free view kept where it was left). The view's moves then
move it, leaning as it leans (`scene::cameraToWorld`), unless it is locked (the moves refused, said once): a drag or the
wheel's turns until they rest (the viewport's release, its `m_wheelEnd`) move the view alone and are written once it
ends (`endViewGesture`, `writeViewCamera`: one version, one undo step), and anything that reads or edits the camera
first (an undo, a save, its lens, a lock) writes them first. The document changing it (an undo, a parent moved) moves
the view after it, and a turntable's frames go through `showView`, which moves no camera. A scene file's `view.active`
is looked through as it opens and saved back, its free view kept apart; a file that only sets the stage, opened through
a camera, is the free view to go back to. Cameras and lights show as the old renderer's line
helpers (`scene/markers.*`: a frustum, a star, a cone, an arrow, a size held on the screen), drawn by the gizmo pass after
the capture's copy (`GizmoPass::setMarkers`, a dispatch over each marker's pixels); a click within 14 px of one's anchor
picks its prop on the CPU before the GPU's pick (View › Camera and light markers). What has no model counts in
`drawnAlike` only through what stands in it, so a camera moved draws no new scene. The Scene tab (`app/scene_panel.*`,
its list `app/prop_tree.*`) adds (several model files at once, a .duf of the content library as the Library does),
copies (sharing the model and what reshapes it; a loop of parents copied once), removes (what stood in one into the
world, as the old app's removeProp), groups, renames, re-parents by drag (each where it stands in the world, what stands
in another of them going with it: `Session::setParent`), aims, isolates (`Session::setIsolated`: drawn alone, not an
edit nor saved), lists the props chosen (a click chooses one alone) and treats props as another DAZ kind; a DAZ prop a
file names no DAZ kind of (a version 2 file's "figure"), or one added, is taken as the old renderer's classifyDaz took
it (`detail::dazKindName`: its library folder, a Genesis rig; the Library's reading making a prop more exact). A save
gives a prop no file had a record id none of the file's records has had (`Session::RecordIds`, kept with the file), so it
never lands on a removed prop's record, and a copy's record starts from a copy of its original's (`doc::Prop::copyOf`,
`io::SceneProp::copyOf`), so a copy of one not read yet keeps its wardrobe, dials and what else its file had. The Light
tab's Lights section and the Scene tab's Light share `app/light_fields.*`. The light mix (`scene::LightMix`, in
`Surroundings`, a file's `lighting.mix`) scales the sky and the sun in the renderer's path frame (an image's tint in
`envColor`), and the lamps by group and the glow as the session flattens (`detail::mixLights`, `mixGlow`: a change of
those draws the scene again, a drag's steps drawn on the way as a light's are, `onTheWay`). A preset lights the scene
judged on what shows, within a float's saving (`LightPreset::lights`, the old app's lookMatches); the user's are kept in
the settings (`light/presets`, `SavedLightPreset`). File › New (`Session::newDocument`) takes every prop out, an undo
step, the stage as it was, the document of no file. View › Frame (F) frames the props chosen, else the scene (Shift+F),
Numpad 5 is the free view, Ctrl+A chooses every prop. `--cameras` adds a camera and a light in a smoke run, looks
through and orbits the camera, locks it, mixes the light and undoes it all.

What moves over time is document data (`doc/animation.*`, a prop's `doc::Animation`): the clip of its model that
plays (a glTF's animations, every one read by `io::importGltf` into `scene::Model::clips` in the file's order and posed
by `scene::clipPose`; its first unless the prop says another or none, chosen as no undo step), a DAZ animation on a
figure (`doc::FigureAnimation`: a pose preset whose keys run over time, read and resolved on the loader by
`daz/pose_clip.*`, one made for another Genesis retargeted from that figure's skeleton by `daz/retarget.*`, the old app's
retargetClip; with where its channels stood before it came and a time of its own on it), and the user's keys
(`doc::Keys`: placement keys, and each bone channel a `scene::Curve` of its own). The session's timeline
(`session/session_animation.cpp`, `Session::Playback`, its limits `scene/playback.hpp`) shows the document at its time by
putting a version evaluated there (`detail::animatedAt`) in place of the document's as no undo step (the old app's way:
the pose shown is the figure's, which a save keeps, written against what the file holds, `m_saved`; a saved version
shown stays unmodified, `m_savedShown`), so figures reshape and models flatten through the usual draw: while it plays
(`tickAnimation`, the Animation tab's timer) a frame waits only for the reshape of the one before, frames shown while
one builds coalesce into the newest, the panels read it ten times a second, and a frame that can't be built or shaped
stops it. A figure's DAZ animation is put at the time only as the timeline moves (a seek, a step, a frame played);
shown again after an undo or an edit, a figure stays as its version poses it, so what the user posed stays theirs. An
edit of a prop with keys keys what it changed there (`autoKeyed`, in the edit's own step). A pose preset from the
Library whose keys run over time is held on its figure at its end, the timeline and the rest staying where they are;
one put on another takes that one off first; one made for another Genesis goes on retargeted. A scene file keeps a
figure's animation as the old app did (`figure.animation`: its file, its own time, playing and `before`; a VaM Timeline
clip the old app played is kept as it came, not played) and this app's own beside it (`model.clip`, a prop's `keys`,
the file's `animation` timeline; `io/scene_animation.*`); a figure's is in the document as the file names it from the
open, and read from its file once its figure is (`Session::readAnimations`: a hidden one once shown, one an open of
another stopped read again), so a save keeps one never read. The Animation tab (`app/animation_panel.*`, its frames and
strip `app/timeline.*`) lists the clips (a DAZ animation's × takes it off), plays and scrubs them to the millisecond and
keys the selected prop; File › Save Animation Frames (`app/frame_sequence.*`) saves a range of frames, the timeline
divided evenly at the rate chosen (the old app's clipTimes), each refined to its still as the turntable does (both a
`StillSequence`, `app/still_sequence.*`). `--play` plays a smoke run's scene and logs its frames drawn a second,
`--animation <library path>` puts a DAZ animation on its first figure, and `--frames folder` saves its first four frames.

A DAZ figure's gaits (`daz/gait.*`, `daz::GaitRig`): an idle, a walk and a light run made from its own skeleton, its
joints found by their bones' names across Genesis 2 to 9 (retarget.hpp's `readBoneName`, the shallowest of a kind: a
limb's Bend, not its Twist). A gait is made in the figure's axes (+Y up, +Z ahead, +X its left) and turned into each
bone's channels by `poseRotationOf`; a knee, an elbow, an ankle in the swing and the toes bend about their own bend
channel's axis (`Joint::hinge`), so the bend lands on that channel alone. The stance's thigh is solved on a two-link leg
so the planted ankle passes under the hip at an even pace (`LegCycle`), and `grounded` stands the hip so the lowest sole
is on the floor, a run's flight above it; `stride` is what a cycle carries the figure while its foot is flat, so a
figure moved a stride a cycle doesn't slide. Its tests pose the library's Genesis 2, 3, 8 and 9 skeletons through
`boneLocals` against the design (`FV_DAZ_LIBRARY`). The Animation tab's Gaits put one on a figure as its DAZ animation
(`Session::putGait`, a loop of `kGaitClipFps` keys, saved as `figure.animation` `fv:gait/<gait>` and made again as the
file opens). View › Walk the figure (Ctrl+G; `session/session_walk.*`, the controller `session/walker.*`) walks one by
the keys as a third-person character: `ViewportWidget` holds W A S D, the arrows and Shift and steps it a frame at a
time (`tickWalking`), the idle, walk and run mixed by its pace, on the level it stood on (no collision yet); each step
a version as no undo step, as the timeline's frames are (`moving()`: the panels read it ten times a second, frames
aren't logged, the skin's rain waits), placed at once and reshaped as fast as it can be; the free view follows it
(`OrbitCamera::follow`). Stopping (Esc, the action again, an undo, a redo, an open, File › New, Play) makes where it
went one step (`Walk <name>`) in the pose it set off in (`Walk::channels`). `--walk` walks a smoke run's first figure
and logs the frames drawn a second.

File › Render Image (`app/image_render.*`, the old app's Export › Image) renders the picture at any size: the old presets,
the view's own in the frame guide's shape, or one typed, at most `render::kMostPictureSide` a side (`render/picture.hpp`).
`Viewport::setPictureSize` has the renderer draw at that extent offscreen (`Renderer::setStillOnly`: the still alone,
framed by its own shape, no moving network, outline, grid or gizmo; drawn while the window is minimised too) and shows it
scaled to fit the window; a sample past `kMostDispatchPixels` is traced a band of rows a dispatch (`PathTracePush::firstRow`;
whole `kBandRowStep`s, the work group's rows, so no row is traced twice a sample), as many bands a frame as the pace allows,
the still denoiser's guides begun only with a sample's first band. Before it begins the GPU's memory is checked for its images
(`Renderer::pictureBytes`, `render::roomForPicture` against `Device::memoryBudget`) and the dialog warns as a size is
chosen. One picture, a turntable or the animation's frames at the size go through `StillSequence` (`setPictureSize`,
`beginOne`; every sequence stops the timeline while it runs and plays it again after, the old app's sequencePlayback);
`--render-image f` (`--render-size WxH`) renders one in a smoke run. File › Preferences (`app/preferences.*`)
keeps the content library's folders (`daz/libraries`, in search order after the repository's assets/daz, which is always
searched first as the old app's installed products were: `contentLibrary`, `searchOrder`; the session, the Library and the
Material tab read them again at once), the cache folder (`daz/cache`; counted, cleared and moved on the window's
`CacheJobs`, which outlive the dialog, only `daz::isCacheFile`'s files),
the largest texture and the subdivision where a scene doesn't say (`Session::setLoading`: the document's level is its
file's, else the preference's, and a save writes it as the old app did) and the interface's size (`QT_SCALE_FACTOR`, from
the next start). Help › Commands (Ctrl+K, F1, ?; `app/command_palette.*`, its search `app/command_search.*`) lists every
menu action and sidebar tab, found by words or letters in order. What the session and the window's parts tell the user is a
notice over the viewport's bottom right (`app/notices.*`, `app/notice_list.*`, the old app's Notices: an error stays until
dismissed, the rest go after their time, held while the pointer is on one), never a modal message box; a question still
asks in one. The session's errors taken at once that share a subject (an open's problems, each `<file>: ...`) are one
notice that counts them (`foldErrors`), and a failure's notice of where it was asked for isn't told again beside its error.

The physical sky (`Environment::Source::Sky`, its own settings `scene::Sky` in `Surroundings`: the Air's visibility, the
clock's hour and season, the moon, the night sky, whether the exposure follows the sun, and the clouds' three tiers, seed
and wind) is the old renderer's, its Slang shaders under `render/shaders/sky/` (Bruneton's precomputed scattering,
takram's clouds, the night sky: copied). The clock is the old app's
sunPath.ts (`scene/sun_path.*`: the sun and the moon at an hour, the stops, the meter `skyMeter`) with the dial's geometry
(`scene/sun_dial.*`), and what the renderer lights with is `scene::skyLightOf` (`scene/sky_light.*`: the sun, or the moon once
its light beats the twilight's, the other body's sky, the celestial axes). On the render thread `render::Sky`
(`render/sky.*`, `renderer_sky.cpp`) makes, the first time a sky is drawn, its tables (`render/sky_tables.*`, built again
only when the air changes: a drag's quality at once, the settled one once the edits pause, `Sky::kSettleAfter`), its
clouds (`render/sky_clouds.*`, made the first time it has some: a drag's quarter-size preview, the full bake once they
rest, every frame a preview while they drift) and its lighting field (`sky_bake.slang`: the sky without its sun into a
1024 x 512 image, each texel's alpha its light sample's pdf, drawn by a sum pyramid on the GPU, `sampleSkyField`, so a new
sky needs nothing of the CPU; baked again only for what its bake reads, `Sky::BakedLight`), all recorded into the frame's
command buffer behind a wait for the frames reading them (their mips blitted in GENERAL, `sky::generateMips`: a level
taken through UNDEFINED by an inferred barrier isn't ordered after those reads); `Sky::owes` keeps the viewport drawing
until the settled ones are made, and what couldn't be made is freed and tried again only once the sky is asked for anew.
The path tracer reads it through set 2 and `PathFrame::sky` (`shaders/sky/sky_trace.h.slang`): the camera, a mirror and
a narrow lobe see it per ray (the clouds, the stars, the moon's face, the sun's disk through the clouds; while the moon
is the light a mirror sees its face alone and a narrow lobe its even disk, weighed against its light sample), the sky's
albedo guide raised toward 1 by the stars' share there (so a denoiser keeps them), the sun's light is the disk's
through the air times the clouds' shadow where it lands, the air between the eye and the camera's first hit is the
old renderer's aerial perspective (`skyAirBefore`, path_trace.slang's `throughAir`: the Air's atmosphere marched from the
eye's height over the scene's floor, its sun's share shadowed by one ray from a point picked along it, traced as often
as it can matter), and a night's light is kept scaled by whole powers of four (`PathFrame::lightScale`) for the moving
view's half floats, the develop pass's exposure over it (`Renderer::developedLook`, which also follows the sun and what
the clouds leave, read back from the bake's meter; a linear capture says the scale, `Capture::lightScale`, which the
pixel readout takes out, `render::sceneLightOf`). The Camera tab says what the metering adds under Follow the sky
(`skyMeterHint`, the clouds' reading from `Viewport::Stats::cloudReading`). A scene file's sky keys are `io/scene_sky.*`, read
as the old app opened them (a file from before the clouds clear, its clock following the sun); the Light tab's sky
rows and the sun dial are `app/sky_controls.*` and `app/sun_dial.*`, the sky's presets `app/light_presets.*`. The
light round the scene is an undo step now (`doc::Scene::surroundings`, `session/session_sky.cpp`: each version carries
the surroundings asked for, an undo or a redo lights the stage as its version does, and a file that only sets the
stage is a step too; one step a gesture of the Light tab's controls, `Controls::gesture`: a drag however long it
pauses, a run of one control's steps while they come within the history's merge window, `Controls::held`). A lighting
step tells the light listener alone (`Session::setLightListener`: the history, the Light and Camera tabs), not the
document's, and a version of it drawn while an opened scene built frames it as the scene would have (`sceneDrawn`'s
`drawnAlike`). `--sky-compare` times a still under the Studio and under the scene's own light.

The weather is the old renderer's, put on this path tracer's lights. Its settings are `scene::Haze` and `scene::Rain`
(`scene/weather.*`) in `Surroundings`, and the ground's wet floor and body of water in `Ground`. The path tracer reads
them through `PathFrame::weather` (`shaders/weather_io.h`, packed by `render/weather.*`, written by `renderer_weather.cpp`).
The haze is `shaders/haze.h`, the ground's water `ground_water.h` and `water_optics.h`, and the rain where it lands `rain.h`.
`shaders/weather_trace.h.slang` hooks them into path_trace.slang: the water's surface the rays meet and refract through,
the shadow catcher, the wet materials, and a point of the air lit by a light sample of each kind (a still's lamps and
emitters four each, stratified, as the old still's `hazeCandidates`), one kept (`AirReservoir`), one shadow ray. `airLightAt` has two call sites, the haze's after the loop and the water's or catcher's in it, since the driver
inlines every call and each is a copy of all the light sampling: keep it at two. The rain in the air is its own pass
(`render/rain_pass.*`, `rain.slang`, `rain_io.h`). It runs after the trace: shelter map, depth, light table, culled sheared
cells, splashes, then the streaks drawn into an overlay and composed over the light before develop. A figure's rain is
the old app's rain_sim (`scene/skin_rain.*`). It is simulated on `Session::m_rainer` (`session/session_rain.*`) off the
version that asked for it, never the draw worker's last flatten: its model posed by its pose, a SubD set's cage polygons
(as the old app ran it) and another set welded at its UV seams, so runs cross seams. A pass asked for while one waits
takes its place, and `Session::stop` cancels the one running. It reaches the GPU as `RenderScene::water`, per-material uv
grids that `water.h.slang` samples.
It is set by the Physics tab (`app/physics_panel.*`), and its `figure.rain` record keeps the same seed so the drops come
out the same. The scene file's keys are `io/scene_weather.*`, the Light tab's rows `app/weather_controls.*`. `--weather`
puts it all on, logs what a sample costs, then undoes it.

Where the lanes meet: a frame played is a version flattened on the last (the draw worker's cache), so a pose-only frame
makes only the sets its joints move and refits their BLASes after its first; a wear, a take-off, a hidden item, a camera
or a light moved keep the rest on the GPU as an edit does. A picture of a size of its own (Render Image) is traced a band
at a time in every View › Display mode (Time's variant too), sent as HDR where frames are, and draws no markers, grid,
outline or gizmo (`recordSelection` isn't recorded); its sequences and the turntable re-send the view through `showView`,
so a camera looked through, locked or not, stays where it is. File › New also leaves the timeline at rest and the
subdivision to the preference (the document has no file). The animation's and the wardrobe's scene-file fields go into the
same `figure` record (`figure.animation`, `figure.worn`), each written over what it read. While the timeline plays the
panels read the document ten times a second, but the view through a camera and the markers follow every frame
(`documentShown`). A keyed prop put in another, grouped, ungrouped or left by a parent removed keeps where its keys stood
it: each placement key is made in the new parent's space at its own time (`moveInto`, `worldAt`). A wear gives a prop a
new `EditableFigure` of the same body, so a DAZ animation or a pose preset read while one lands goes on the figure the
prop has then (`putAnimation`, `animationRead`), and a pose preset over time shows or hides the items it names and sets
their dials as its still form does (`PoseFile::nodeDials`, `clipOnFigure`'s `<dial>@<item>`, `detail::itemsShown`). An
item put on is read at the size its figure's images were (`wearItems` takes its `MaterialSource`'s, as it takes the
figure's subdivision). A pick of the scene the GPU still draws after a wear renumbered the parts is read as the same part
of the figure now (`m_onGpu`, `detail::samePart`). Preferences' content folders reach the Wardrobe tab too
(`WardrobePanel::setLibraries`). Display › Time's scale and legend over a picture traced in bands are the whole
picture's (`PixelTimeSweep` sums the frames' readings until they hold every band), and the pacing log counts a frame
that traced a band as traced. Under the physical sky the land and the sea
are lit as the scene is: every light sample of the sun, a ray that meets its disk, the haze's and the water's light
and the air's sun take `sunThroughAt` (world_path.h: the clouds' shadow, the bodies before the sun, and over a planet
the air over the point, `skySunThroughOver`, Earth's tables over the planet's curve, so the light reddens toward its
dusk and ends at its terminator), the camera's first hit has the aerial perspective with the backdrop's air over land
(`worldAirScale`, `GpuWorld::land`, once over a planet) and a meadow's or forest's land fading into the sky's own
ground before it ends (`WorldFrame::kLandFadeFrom`), and the sky's air bounces off the land's colour
(`atmosphere::groundAlbedo`'s `land`). The bodies stand past the air in the physical sky: before its stars, its moon
and the sun's disk, the air and the clouds in front of them (`worldSkyBehind`, `skyInFront`), lit by the sun above
the air (`GpuWorld::bodySun`) whether the sun or the moon lights the scene. The sea and the ground's water are one
water: `water_optics.h` (its index, absorption, scattering, phase and Fresnel) and `ground_water.h`'s waves, the sea's
laid larger and moved by the planet's clock (`seaMotion`). A smoke run's log is written line
by line, and a crash says in it where it happened and on which thread (`app/crash_log.*`: each frame a module and an
offset, which the linker's `build/bin/Release/figure_viewer.map` names).

The World tab (`app/world_panel.*`, the old app's WorldPanel.svelte) edits the stage's `scene::Backdrop`
(`scene/backdrop.*`, a scene file's `backdrop` record read and written field by field as the old app did,
`io/scene_backdrop.*`, its old `raster` keys read too; an undo step as the light is, "Backdrop", each version carrying
it, `doc::Scene::backdrop`, the old app's journaled backdrop.set: `session_sky.cpp`): none, a meadow
or a forest (planted land, kept and saved, the plants' to draw) or a planet. The planet is `engine/world` (the old
renderer's fv_world*, Vulkan-free: its fields' stages, biomes, base map of rain, wear, rivers and lakes,
`world/base_map.*`; a planet file's features, `world/features.*`, from `resources/planets`, `world/planet.*`; its map,
`world/chart.*` and `world/map_view.*`; the bodies' light, `world/body_light.*`), made by `Session::setBackdrop` on a
worker of its own (`session/session_world.*`, `detail::Planet`), the one under way stopped when another is asked for and
made again only for what makes its land (the waves, wind and bodies are the stage's; a clearing round the props' reach,
`world::levelFor`, its quads alone, and one asked while it is made is taken when it is; a planet file read again at
every backdrop set, made again when it says otherwise). The clearing is the old renderer's Standing: the furthest
triangle no skin poses between the floor and 25 m over it (`world::standingReach`), measured on the planet's second
worker once the props have stood still `Planet::kStandStill` (`core::Later`, a debounce), so a drag or a play levels the
land once it stops. The planet's floor is the scene's lowest point taken as props come and go, not as they pose, play or
are dragged (the old autoGround). The cut drawn carries the planet it is of (`detail::PlanetCut::world`): the last
planet stands, with its own sea, until the next one's first cut is whole (`PlanetInfo::Stand::Making` until then,
`PlanetInfo::made` saying which planet the panel's places and map are of). Its ground is streamed for the eye
(`world/stream.*`: the old followPlanet's whole cuts of a cube's quadtrees, a batch of quads at a time on
`core::parallelFor`; an eye that stops is followed where it stands every `Planet::kSpeedStep` until its speed has died
down, as the old one's every frame), each cut a `world::Chunk`'s shared vertex sets (their colours
`scene::Vertices::colors`, 8 bits a channel, read by the path tracer as glTF's COLOR_0 would be) appended to the draw's
scene after its flatten (`Session::addPlanet`) with `RenderScene::world` (`scene/world_draw.hpp`), so the GPU shares
what a cut keeps and its memory is the build's to check; a cut streamed under the same scene restarts the still but
keeps Ray Reconstruction's history (`GpuScene::Change::groundStreamed`). The path tracer meets the sea as the sphere at
its level and the lakes' and rivers' meshes as its surface (`shaders/world_sea.h`, `world_path.h`: refraction, a clear
crossing for MIS as the old `clearCrossing`, light samples off its reflection's Gaussian-slope lobe,
`seaReflectionDensity`, the sun's glitter; extinction, the water's single scattering, a shadow ray's Fresnel share and
caustic), sees the bodies where a ray leaves the scene and their shadow on the sun (`world_sky.h`, `world_bodies.h`;
under the physical sky alone, `WorldFrame::skyHasWorld`, which takes the sky lane's `Source::Sky` when it is there), all
from `PathFrame::world` (`render/world_frame.*`; the water's clock runs in a wind and keeps the view a moving one); the
ground plane gives way to it, and so do the weather's wet floor, body of water and shadow catcher
(`Renderer::floorDrawn`, `WeatherInputs::floor`). Go to (`world::goToSpots`, `Session::goToSpot`, its horizon levelled by the view's roll, which a scene file's
`view.free.up` keeps both ways) and the Map (`app/planet_map.*`: the image drawn off the UI thread,
`Session::drawPlanetMap`, its marks over it, a click copying a latitude and longitude) are the tab's. `--world`
exercises a smoke run's planet (samples/00.fvscene stands on one).

The backdrop's plants are `engine/plants` (the old renderer's fv_backdrop.cpp and fv_world_plants.cpp, their numbers
kept): a meadow's or a forest's land (`plants/land.*`: its height and ground mesh, its layers scattered, its grass and
drifts as tiles laid round the figures and the eye, kept clear of what stands in the scene, `plants::Standing`), and what
grows on a planet by its biomes (`plants/planet_plants.*`: each quad's stands with their reach, a far wood's canopy as
its ground's lift, the grass tiled on its cube's faces). The kit is a folder of Poly Haven's models and ground maps
(`plants/kit.*`, the app's assets/backdrop, kit.json and the user's kit.local.json); its plants are read on the
session's reader, only those the backdrop plants, into one table (`plants/garden.*`: every model's materials, images,
sets and parts, each role's variants, each tile's plants merged into one mesh). The session plants on a worker of its
own (`session/session_plants.*`, `detail::Plants`) and hands each cut to the UI thread, which appends it to the draw
after the planet's (`Session::addPlants`): the garden's parts placed many times (each such part a BLAS of its own, an
instance a place: `blas_layout`), their objects shared draw to draw so the GPU keeps them and its memory check counts
them once; a land's own ground with `WorldDraw::land`, which takes the floor's place. A planet's quads are made with
the plants' plan (`world::ChunkPlan`: their stands as `world::ChunkExtra`, the canopy's lift; `Planet::plant`), each
plant shown from as near as its reach, grown in by steps. A planet's grass is `Placement::shadowless`, an instance of
`kWorldShadowlessMask` that a shadow ray leaves out unless the World tab's Grass shadows asks
(`RenderSettings::grassShadows`, `GpuWorld::shadowMask`). The World tab's Plants section (`app/world_plants.cpp`)
has the old one's controls and its Download the plants (`app/kit_download.*`, `plants/kit_fetch.*`: the old
backdrop_kit.rs over WinHTTP, `plants/kit_http.cpp`; its images UASTC KTX2s, which the reader transcodes to BC7; its
tests serve a Poly Haven of their own, never the network). `--plants` logs a smoke run's planting and plants it again,
timed; `FV_BACKDROP_KIT` names the kit for the test that reads the real one (with `FV_PLANET_FILES`, resources/planets,
the one that plants samples/00.fvscene's planet). A planet's places (the old fv_world_places*: estates, farms, the roads
between them) aren't settled yet: the backdrop's `places` is kept and saved.

## Conventions for `engine/` and `app/`

The renderer fork and nvpro_core2 keep nvpro's own style (`native/.clang-format`) until the fork is
retired.

- C++23. `.clang-format` (nvpro_core2's, with opening braces attached to their line) is the style,
  with clang-format 22 (Visual Studio 18 ships it). A Claude Code hook (`.claude/settings.json`)
  formats each C++ file in `engine/` and `app/` after every edit; `python scripts/clang_format.py
  --fix` formats the lot, and `--check` lists what isn't formatted.
- Every target of ours goes through `fv_module`, `fv_test` or `fv_target_defaults`
  (`cmake/FvTargets.cmake`); include our headers from the repository root
  (`#include "engine/core/worker.hpp"`). Warnings are errors.
- Tests sit beside their module (`engine/<module>/tests/`), one exe per module (`fv_<module>_tests`).
- **No magic numbers.** Every tunable value, limit or default is a named `constexpr` constant
  (`kMaxNodeDepth`, `kAcquireTimeout`), defined once beside the code it governs, with a comment
  saying what it is, its unit, why it has that value, and what happens past it. Facts of a format
  (a bit layout, a spec's value) are named too where they're used more than once; test data may
  stay inline.
- **Doc comments on declarations,** so the editor shows them on hover: `///` above a declaration in
  a header (`///<` after a member), its first line a one-line summary; `@param` and `@return` where
  a function's arguments aren't obvious. A class's description sits on the class, not at the top of
  the file. Plain `//` is for notes inside function bodies. Keep them short: they are tooltips.
- Slang shaders, not GLSL. **Initialise a struct you declare in Slang** (`Foo f = {};`): a bare
  `Foo f;` gets none of its member defaults.
- Text files are stored as LF (`.gitattributes`). Never commit CRLF.
- **Strings are UTF-8,** paths included. Every executable runs with UTF-8 as its code page
  (`cmake/utf8.manifest`, through `fv_target_defaults`), so `argv`, the environment and a narrow
  `std::filesystem::path` are UTF-8 too. Give the Win32 `W` functions UTF-16 (a path's `c_str()`);
  from Qt, hand the engine `QString::toStdWString()` and take its strings with `fromStdString`.
- Reuse before you write: nvpro_core2's helpers and the engine's own first.

## Unit tests yes, manual QA by request

The user checks the result by eye in the app. Agent-run QA used to take up to 90% of a small
change's time, so it is not a default step.

- **Do:** write and run unit tests (the renderer's gtest suite with `pnpm renderer:test`, vitest)
  for the code you change.
  Build what it touches: a renderer C++ or shader change ships only once the exe is relinked
  (`pnpm renderer:build`). Hand over saying exactly what to look at, and where.
- **Not by default:** manual QA, meaning anything that checks the result by rendering or driving
  it:
  - headless renders and render tests (`tests/render/*.py`);
  - the pipeline harness (`scripts/pipeline-baseline.py`), benchmarks, or A/B builds;
  - screenshots or crop sheets;
  - review workflows.
- **QA without asking** only when the user can't check it by eye, or would struggle to: timing and
  performance, numbers (energy, parity, a solver's error), something that shows only in rare frames
  or on assets they don't have. Use the narrowest check.
- **Ask first** when a check would take more than a few minutes. Ask in one line: what it would
  show and roughly how long it takes. Carry on meanwhile, or offer it at handover.
- When the user says otherwise ("render it", "run the harness", "A/B it"), do that.

## Removed docs

The plans, audits, idea lists and the backlog (`docs/improvements.md`) were removed on 2026-11-20.
A comment that still names one points into history: `git log --diff-filter=D --oneline -- docs/<name>.md`
finds the commit, and `git show <commit>^:docs/<name>.md` prints the file.
