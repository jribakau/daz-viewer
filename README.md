# Figure Viewer

A desktop viewer for DAZ Studio figures and glTF models. A native Vulkan renderer owns the scene and
path traces it with DLSS Ray Reconstruction: while you orbit or edit it rebuilds each frame from one
sample per pixel; half a second after the view stops it accumulates samples, which Ray
Reconstruction denoises into a converged image. It lights the figures with an HDRI or the physical sky and a sun with soft
shadows, over a floor (dry, damp or with puddles), clear water with gentle waves that the figures
stand in, or a shadow catcher; or in a meadow that reaches the horizon, grass and flowers underfoot
and firs beyond (the World tab's Backdrop; its plants are downloaded on first use). DAZ skin is rendered as a volume under the surface with Iray's own
scattering measurements.

The renderer is our fork of NVIDIA's [vk_gltf_renderer](https://github.com/nvpro-samples/vk_gltf_renderer)
in `native/`, with the DAZ figure logic as a C++ library inside it (`figure/`). The UI is Tauri 2 and
Svelte 5: the panels talk to the renderer over loopback HTTP and show its frames as a stream.
[native/README.md](native/README.md) describes how the app drives it.

## Screenshots

![Leyla 9 in a photo studio, path traced, with the Light tab's presets and HDRI](docs/screenshots/light.png)

| | |
|---|---|
| ![The Wardrobe tab on Lena's curls: colour presets, gravity and volume](docs/screenshots/wardrobe.png) | ![The Material tab: eyes, skin, makeup and tattoos](docs/screenshots/material.png) |
| **Wardrobe**: what the figure has on, each item's colour, fit and surfaces | **Material**: the body's eyes, skin, makeup, brows and lashes |
| ![The Camera tab looking through a 200 mm camera at f/1.2 in a Santorini street](docs/screenshots/camera.png) | ![The Library on hair for Genesis 9](docs/screenshots/library.png) |
| **Camera**: the lens, depth of field, exposure and image of the camera looked through | **Library**: installed products by category, filtered to what fits the figure |

## Run it

```
pnpm install
pnpm renderer:build   # builds the renderer (native/vk_gltf_renderer) once; Windows, needs Visual Studio 2022
pnpm samples          # optional: downloads free test models and HDRIs into samples/
pnpm tauri dev        # desktop app with hot reload
pnpm tauri build      # NSIS installer in src-tauri/target/release/bundle/nsis
pnpm check            # TypeScript + Svelte checks
pnpm test             # the UI's unit tests (test/); the renderer's are in its own repo
```

Needs an NVIDIA RTX GPU: every frame is path traced (there is no raster view), and DLSS Ray
Reconstruction is the only denoiser. Without it the path tracer still runs, undenoised. The app starts the renderer itself (`src-tauri/src/native.rs`) and stops it when
it exits.

## Formats

| Format | Notes |
|---|---|
| DAZ `.duf` / `.dsf` | Read from a DAZ content library: geometry, UV sets, skeleton and skin weights, Iray Uber and PBRSkin materials (including PBRSkin's detail and makeup layers), morphs, ERC formulas and joint correctives, worn items, dForce settings. Morphs a character applies load immediately; every other morph installed for the figure appears as a slider and loads on first use. |
| glTF / GLB | Loaded by the renderer as it is: skinning, morph targets, animation clips (the **Anim** tab), PBR extensions. Best choice for Blender exports. |
| OBJ + MTL | Static meshes with textures. |
| HDR / EXR | Drop or open one to use as the environment. |

Add files to the scene with **Open**, by dragging them onto the window, or by picking them in
**Library**, which also lists the test models and HDRIs from `pnpm samples`. FBX is not read.

## Scenes

A scene holds any number of **props**: DAZ characters, creatures, vehicles, sets and props, glTF, GLB
and OBJ models, cameras, lights and groups. What a DAZ file is comes from the file and its library
folder (a Genesis rig or People is a character, Animals a creature, Vehicles a vehicle, Environments,
Scenes or a scene subset a set, anything else a prop), sharpened by the Library's own reading of the
product. Only a character or a creature gets the Wardrobe and Physics tabs: a set, a car or a chair is
placed and posed, with nothing worn and nothing draped. The inspector's **Treat as** changes what a
DAZ object is, kept in the scene file. Opening a figure or model adds it to the scene; nothing is replaced. **File › New scene** (Ctrl+N) empties the scene.

- **Scene tab**: the props as an outliner. Click one to select it, double-click to rename it, use the
  eye to hide it. Drag a prop onto another to make it ride on it (a figure carrying a prop, a camera
  following a car), or pick what it rides on in its **Rides on** menu; drop it on the row under the
  list to detach it. Its place in the world stays put either way. On a figure, its **On bone** menu
  puts it on one of the figure's bones, so posing carries it: a hat on the head, a sword in the hand,
  a camera on the head for the figure's view. **Add** places a camera where the view is, a point, spot or directional
  light, or an empty group to drag props onto. **Duplicate** (Ctrl+D) and **Remove** (Delete) act on the
  selection; removing a DAZ object asks first, since undo loads it again.
- **Several at once**: Ctrl+click, in the list or the viewport, adds a prop to the selection or takes it
  out, Shift+click in the list takes the rows between, Ctrl+A takes all. The gizmo then moves them
  together about their bottom middle, and Delete, H (hide), Drop and Isolate act on all of them, each as
  one step of undo. A right-click on a row opens Frame, Isolate, Hide, Drop, Duplicate, Group, Ungroup,
  Rename, Remove and Treat as. The chips above the list show one kind; the box finds props by name.
- **Placing**: **Drop** (End) rests the selection on what is under it, or on the ground, up out of what it
  is sunk in too: a chair on the floor, a figure on the chair. Shift+drag in the viewport slides it over
  the scene, its bottom on whatever the pointer meets. The arrow keys nudge it along X and Z, Page Up and
  Down along Y. Beside Move, Rotate and Scale, **World**/**Local** (X) turns the gizmo with the prop, and
  the magnet (Shift+X) snaps a drag to whole steps from where it started. **Isolate** (I) shows only the
  selection; **Aim at** turns a spot, a directional light or a camera to a prop; **Group** (Ctrl+G) puts
  the selection on an empty carrier, **Ungroup** (Ctrl+Shift+G) lets it go.
- **Inside a prop**: the **Nodes** list's eye hides a part of a set, a car or a model (a wall, a roof),
  and the selected part has its own Position, Rotation and Scale and Put back. The scene file keeps them.
  A click in the viewport on a **set** selects the part it hits (a lamp, a road, a sign) instead of the
  whole set: the gizmo and the arrow keys then move that part, and H or Delete hide it. Anything else is
  selected whole; **Treat as** in a row's right-click menu says whether a prop is a set. Holding **Ctrl**
  over the viewport outlines what a click would add or take out.
- **The view**, as a game engine's editor has it (Unity, Unreal): **Alt+drag** orbits, middle-drag
  pans, **Alt+right-drag** or the wheel dollies (Shift+wheel toward the pointer). The orbit turns about
  the selection's middle; with nothing selected, about what is under the pointer when the drag starts.
  Double-click a surface to turn the view to it, the point it then orbits until something else is
  selected; double-click empty space to frame the whole scene. **F** frames the selection (the whole
  scene with nothing selected, Shift+F the whole scene always). Hold the right button to look around,
  and with it W A S D to fly, E and Q to rise and sink, Shift to go faster and the wheel to set the
  speed. The cursor is a hand with Alt held, where a drag moves the camera.
- **Moving props**: a click in the viewport selects the prop under the pointer and puts the gizmo on
  it (a left drag alone doesn't move the camera). W, E and R switch it between move, rotate and scale, as the buttons over the viewport do. The
  Scene tab has the same values as numbers: position in metres, rotation in degrees about X, Y and Z,
  and scale. Cameras and lights have no mesh, so they show as line markers (a frustum, a star, a
  cone, an arrow) that can be clicked; **View › Helpers** hides the markers.
- **Per-prop panels**: Morphs, Pose and Material edit the selected prop, or the only one there is, and
  name it when the scene has several. Clothing and hair from the Library go on the selected figure.
- **Body sliders**: the Morphs panel's Shape tab has general sliders from -1 to +1, 0 being the
  character as loaded. Girths (chest, waist, belly, hips, glutes, neck, arms, thighs, calves) are made
  from the figure's own skin and bones, on Genesis 8 and 9. Height, lengths and sizes (head, shoulders,
  hands, feet) drive the figure's Proportion dials, where it has them: Genesis 9, in this library.
- **Cameras**: the viewport has a free **Perspective** view and can look through any camera prop,
  from the menu over the viewport, the Camera tab or the camera's own button; 0 cycles through the
  cameras and Numpad 5 goes back to the free view. Orbiting, panning and zooming through a camera
  move it, unless it is **Locked** (Camera tab). Each camera has its own lens and depth of field; the
  Camera tab's lens settings are those of the view in use.
- **Lights**: point, spot and directional lights with a colour, a strength, a size that softens their
  shadows, and a spot's cone. The sun and the environment stay in the
  Light tab.

**File › Save scene as…** writes a `.fvscene` file (JSON): every prop, where it stands and what it rides on. For
a figure, where it came from, what it wears, every morph dial, the pose and material edits; for a
model, its file and material edits; for a camera, its lens and lock; for a light, its settings. It
also records the lighting (environment file, intensity, rotation, background, sun), exposure and
tone mapping, the free view and the camera looked through, the render options and the render mode.
**File › Open scene…**, **Open** and drag-drop read it back in place of the scene there is, after asking
when the scene has something in it. Files are referred to by path (a DAZ figure also by its
library-relative path), so a scene opens on another machine only when its content sits in the same
places. **Save scene** (Ctrl+Shift+S) saves again into the scene's own file (the one it was opened from or last
saved to); the toolbar shows that file and a dot while there are changes it doesn't have. Scene
files from before the scene of props (one figure, version 1) are no longer read. Version 3 (2026-11-07) names
each prop's kind; a version 2 file opens with each DAZ object's kind read from its file.

**Undo** (Ctrl+Z, or the arrows in the toolbar) and **Redo** (Ctrl+Shift+Z or Ctrl+Y) cover the
scene's edits: a prop's place (the gizmo too), name, visibility and what it rides on, a camera's
lens, a light; adding, duplicating and removing props; morphs, pose (the bone rings too), material
edits, presets, skins, eyes and makeup; wearing, taking off and hiding clothing, dForce; the Light
tab, the camera looked through, the scene's order, New, and opening a scene file (one step). A drag
of a slider, the gizmo or a bone's rings is one step. A removed figure or a taken-off item comes
back as it was. The renderer keeps this history, and a renderer restart starts it again. The
Camera tab's lens and exposure on the free view, the Render tab and Preferences are settings and are
not undone.

The scene is also guarded as a whole: closing the window with unsaved changes asks first, and the
renderer keeps a copy of the scene as `recovery.json` next to the settings, rewritten a second after
each change. If the renderer stops unexpectedly, or the app does, the copy is offered back once a
renderer runs again: every prop as it was, up to the last edit. The history starts again from it.

**Scripting.** `scripts/fv.py` drives a headless renderer from Python with the same commands: load
a figure, wear, set dials and bones, undo and redo, and save an `.fvscene` the app opens. Its
docstring has an example; it needs the renderer and the texture server example built.

The sidebar's tabs sit in a rail at the window's edge; the app opens on the tab it was closed on, and
each panel's sections fold under their headings and stay as you left them. **Ctrl+K** (or **?**, or
F1) opens the command palette: every command by name with its shortcut, found by typing a few letters
of it; with nothing typed it is the list of keyboard shortcuts.

## DAZ content

1. Install *Genesis 9 Starter Essentials* (free) with DAZ Central or Daz Install Manager.
2. In the app, press **Library**, choose **DAZ library** in the source menu and choose the library folder. It is the folder that contains `data`, `People` and `Runtime`.
3. Pick a figure or character from the grid.

The **Library** lists one card per installed product (or per product folder, for content that isn't a package). Opening a card shows that product's pieces, with colors as swatches on the piece they recolor, then poses, shapes and the rest. A color that recolors the whole set is on the product, not a card of its own. With a figure loaded the list defaults to that figure's generation, and other generations sit behind a checkbox; **Recent** lists the pieces and colors you wore. The lists are saved, so the window opens on the last scan and refreshes behind it. The sidebar still sorts by type. Scripts, shaders, reset poses and readmes stay hidden until **Show utilities**. **Packages** uninstalls a product and warns when a base figure is missing. A file installed twice is listed once.

### Installing product archives

Product archives you downloaded can be installed without DAZ Studio. Press **Library**, then **Install…**: pick archives, or go to a folder and press **Install this folder**. You can also drop .zip, .rar or .7z files or folders onto the window. The Library lists installed packages with their product images, lets you browse their characters, clothing, hair and poses, loads an item on click, and uninstalls packages. It warns when a package needs a base figure that isn't installed, e.g. Genesis 8 Starter Essentials (free from DAZ).

The same installer runs from the command line:

```
pnpm assets install "C:\Downloads\Victoria_8_Pro_Bundle.rar"   # .zip/.rar/.7z or a folder; --dry-run, --force
pnpm assets list
pnpm assets uninstall 43673                                      # id, product name or SKU
```

It unpacks nested archives, installs Install Manager packages (`Manifest.dsx` + `Content/`) and loose library folders, and skips promo images and UV templates. From source, content goes to `assets/daz/` (gitignored); a packaged build uses `%LOCALAPPDATA%\io.github.jribakau.figureviewer\assets`. DAZ files resolve against the installed assets first and then the **DAZ library** folder, so content in either can depend on the other. Extraction uses Windows' built-in `tar.exe` (bsdtar) or 7-Zip. Progress shows each archive's size and how far through the inputs the install is; **Cancel** stops it after the step running now (what is installed stays). An archive needs about three times its size free to unpack, and is refused with a message when the drive lacks it. A plain library archive is known by the files it holds, so the same product under another name is already installed; an Install Manager package with other files than the one installed is another version and replaces it. The installer is `src-tauri/src/installer.rs`.

**Not supported yet**: the mesh smoothing of DAZ's smoothing modifier (its collision is applied, see Dressing), dForce strand hair as round strands (it is drawn as flat ribbons), and DAZ Studio instances (node instances and scattered instance groups aren't drawn; the load warns).

### Dressing a figure

Clothing, hair, anatomy (eyes, mouth, lashes, brows, geografts) and hand props from the Library go **on** the selected figure (or the only one in the scene), as in DAZ Studio. The Library filters to that figure's content and marks what it wears; click a worn item again to take it off, or Shift+click to add an item to the scene as a prop of its own. Dropping or opening a wearable .duf does the same. With several figures and none selected, select one first.

- **Fit**: items conform to the figure's skeleton and pose, and bind at the joint centres a character's shape moved. Body morphs carry over to every item: an item's own fitted copy of a morph is used when there is one, otherwise the morph is projected from the closest point on the body (a left leg's cloth from the left leg, never across to the other). Rigid parts move as a block, and geograft seams stay welded while the body polygons they replace are hidden. Items made for another Genesis generation are refitted to its skeleton and, when that generation's base figure is installed, to its shape; footwear keeps its sole and is pushed out of the foot.
- **Collision**: where a pose or a body shape still puts a garment inside the skin, it is pushed out of the posed body to a small clearance and the push smoothed over the cloth, as DAZ Studio's smoothing modifier does. Items are layered inside out, each pushed out of the body and of the items under it (the order is how close each lies to the body in its rest shape, a bra under a shirt), so a shirt clears the bra by the same clearance it clears the skin. The pass runs on a worker a moment after the pose or a dial stops changing, for every clothing item and for any item whose file carries a smoothing modifier (its collision iterations are used); hair, anatomy and dForce-draped items are left alone. The Wardrobe list's **Collide with body** checkbox turns it off for the figure, and the scene file keeps the choice.
- **Adjustments**: an item's own morphs (Loosen Neck, Expand All, hair styles) appear in the Morphs tab.
- **Presets**: material and pose presets apply to the figure and what it wears.
- The **Wardrobe** tab lists what the figure has on, under Hair, Clothing, Props and Body: each row shows or hides it and takes it off, and a hair worn as several pieces is one row. Pick a row, or click the item on the figure, for its **Colour** (the library's presets and a tint), **Fit**, its parts, and its **Surface**: a shader preset and values, or a garment's maps, tiling and fabric. Anatomy, brows and lashes are part of the body: their colour and surfaces are in the Material tab, with the skin and eyes.

**dForce.** Polygon dForce surfaces (a Dynamic Surface on clothing, hair cards, a cape) drape against
the posed figure: the surface's stiffness, density and influence map are read from the scene (a
vertex the map leaves out follows the skin, as a skirt's waistband does; a partial weight is a
tether to the skin as loose as the weight makes it), the cage is simulated on a worker thread
against the body and the plain items worn (a belt, a bra), and the result is kept as a hidden morph.
The Wardrobe tab's **dForce** checkbox turns the drape off, **Resimulate** runs it again, and the
mode next to it picks how it runs. **Settle** (the default) runs once the pose or shape stops
changing: the figure moves from its memorized pose to the pose along its bones while the cloth
falls, then holds until the cloth is still; a few seconds on a dressed figure. **Live** keeps the
simulation going and steps it every frame against the bones as you pose them or as a clip plays, so
the cloth follows a drag a frame behind; it starts with a settle and settles again, after a short
pause, when a dial changes a shape or something is put on. **Live (GPU, experimental)** is the same
on a compute solver in the renderer, about three times as fast a frame, offered only by a renderer
built with `FV_DFORCE_GPU` (the default build); it does not yet put cloth back that a limb has
swept through, nor collide the cloth with itself. It is this viewer's solver (`figure/physics/cloth` in
the renderer), so a preset reads as the same kind of fabric rather than a frame copied from DAZ
Studio. A pose beyond the garment (a long stride in a tight skirt) still pinches cloth between the
limbs.

Strand hair falls on its own solver (`figure/physics/hair` in the renderer), each guide hanging from its root and
resting on the body at its surface's Collision Offset, in about half a second. A hair whose long
strands don't hang as authored (Toyen's dForce Long Hair stands straight out) settles by itself and
falls all the way. Any other strand hair is a style: it stays as it is until its **Gravity** switch
is on (hair's name for the Cloth switch), and then only droops, keeping its curls, and turning the
switch off puts it back. The **Volume** slider under the switch sets how much body it keeps against
gravity, from 0 to 1: on a styled hair, how little it droops; on a hair that falls all the way, how
far its roots stand off the head and shoulders (about 4 cm at the default, 8 cm at full on Toyen's).
This viewer's setting, not DAZ's. It settles once rather than following a pose live, strands don't
collide with each other, and its stiffness is a first guess, not matched to DAZ Studio.

**Dynamic hair** (experimental, the Physics tab) simulates a figure's strand hair every frame instead, as
a game does, on the GPU in the same frame as the body it hangs from: moved with the gizmo, posed or played, the hair trails behind, swings and settles back to its
style (or to where its Gravity let it fall), and rests once it has stopped. A styled hair moves too, its
Gravity off. **Simulated strands** (4096 by default) are simulated and the rest follow the nearest of
them; **Drawn strands** is the share of the hair drawn while it is on (half by default, each strand
twice as wide), which is most of what it costs the GPU; **Stiffness** sets how hard it is pulled back
to its shape and **Damping** how soon it stops swinging. It is apart
from the cloth: it leaves dForce off or on as it was, runs while the cloth is off, and the cloth's switch
and Resimulate don't stop or reset it. The scene file keeps it.

Every worn item with polygons has a **Cloth** switch under its **Fit** in the Wardrobe tab, and a
**Keep shape** slider (its dynamics strength) while it is on. An item whose file carries no dForce settings (a bra, a belt, a jacket that
only conforms) is simulated at DAZ Studio's defaults, as *Add dForce Modifier: Dynamic Surface*
would (strength 1: fully simulated; lower it to keep a tight item closer to the skin). An item that
brings its own settings can be switched off, which holds it as it conforms while the others drape
around it, and its strength scales the file's weights. Turning an item's cloth on turns the figure's
dForce on. The scene file keeps the choices.

### Posing DAZ figures

DAZ figures wire their dials together with ERC formulas, and they run as DAZ Studio runs them: a character preset's controller drives its shape morphs, an expression or hand-pose controller drives morphs and bone rotations, a bone's bend drives its joint correctives, and a body shape moves the joint centres (every skin re-binds there). Figures get a **Pose** tab: a slider for every movable bone channel, with the figure's own limits and labels, grouped by body region, and a rotate gizmo on the bone you click in the viewport. Opening a DAZ pose preset applies it. **Mirror** swaps the pose's left and right sides, as DAZ Studio's mirror tools do (left bones take the right ones' values and back, rotations about Y and Z flip); it is one undo step.

The **Morphs** tab lists every dial a figure has, searchable. A dial's star keeps it in **Favourites**, and **Recent** lists the dials changed last, newest first; both are saved with the settings and work across figures (a figure shows the ones it has). The tabs leave out dials that do next to nothing by themselves (under 0.2 cm across its range, none of a joint, or only with other dials) until **Show all**, the eye beside Favourites and Recent, unless they are changed; a dial's tooltip says what it does, and search, **Changed**, Favourites and Recent list them all, dimmed where they do little. A list under the tabs picks one part of a tab. On the Expression tab a product's pack of expressions folds to its heading and its changed dials; click the heading or pick it from that list to see the rest. **Changed** and **Reset all**, in the menu beside the search, go by each dial's default, which isn't always 0.

### Subdivision

**Render › Detail › Subdivision** smooths DAZ figures and clothing as DAZ Studio does: Catmull-Clark subdivision with OpenSubdiv's rules, at level 1 or 2 (DAZ Studio renders figures at level 2). It applies to the next figure you load. Only meshes DSON marks as SubD are subdivided. HD morphs (a morph's `.dhdm` detail, such as Genesis 9's FACS Details expression wrinkles) are added as the figure is subdivided, up to the level set here: at 0 a figure shows none of that detail.

Figures are made and posed as DAZ Studio does, on the GPU:

- Subdivided figures and strand hair are made from their morphed base mesh, so a dial drag redraws fast (the raster view's dial drag went from about 41 to 57 frames a second on a dressed Genesis 9). Morphs move only the base mesh, and the subdivided one is made on the CPU only for an export.
- A figure is skinned as its file asks: up to eight bones a vertex, and dual quaternions where the file wants them (Genesis 3 and 8 all, Genesis 9 half and half with the linear blend), so raised shoulders and twisted forearms keep their volume. dForce and the clothing collider use the same skin.
- The base mesh is posed and subdivided after, in DAZ Studio's order, so bent elbows and knees come out as DAZ draws them, and a hair ribbon's width turns with the bone under it.

A glTF export stays linear with four bones a vertex after subdividing, which is all glTF has, and says so.

### GPU memory

**Render › GPU memory** shows what the scene holds against the card's budget, what is giving way and what would next. A scene can grow past the budget: nothing is refused. As memory runs short, what costs least goes first: textures nothing is using, hidden items (until you show them), then what you aren't editing settles (it looks the same, and your first edit of it waits a moment), then the largest textures a size down, the face staying a size above the rest. **Keep full** on an item picked in the Wardrobe tab keeps its textures until nothing else can give way. What doesn't fit at all goes to system memory and frames get slower, and it all comes back by itself when there is room.

### Texture cache

DAZ textures go to the renderer through a compressed cache. The first time a texture is used, it is decoded, given mipmaps and compressed to BC7 (normal maps at BC7's slowest, best preset), then kept on disk in the asset library's `.cache/textures` folder, so it grows on the same drive as the content. Each file is also zstd-compressed, to about 38% of its BC7 size; the renderer unpacks it as it loads. The renderer reads the cooked KTX2 files straight from disk. Conversions the renderer needs (a cutout folded into alpha, makeup baked into the base colour, bump maps blended into normal maps, roughness as metallic-roughness) are cooked variants. **Preferences › Texture cache** shows its size and clears it, and **Render › Detail › Original textures** loads the source images instead (on the next load; formats the renderer can't read, such as .tif, are still cooked). It is capped at 20 GB by default, dropping the least recently used textures first, though never one in use since the app started, so a scene larger than the cap stays over it until the next start; **Cache size** sets the cap (lowering it trims the cache at once), and **Move…** puts the cache in another folder from the next start (what is cached is cleared). The cooker is `src-tauri/src/texcache.rs`, served on loopback by `texserve.rs`.

### Lights in DAZ scenes

Iray lights are glowing surfaces: a lamp's diffuser or a screen with a luminance in cd/m² (or lumens or watts), an emission colour or texture, and a colour temperature. RTX renders them at that brightness against the scene's exposure and samples them as area lights. The real-time view shows a plain glow.

## View, camera and export

The **Camera** tab is the camera the viewport looks through, saved between sessions:

- **Look through**: the free view or a camera prop, whether that camera is **Locked**, and **Camera from view**, which places a camera prop where the view is (cameras replace the saved views of earlier versions).
- **Lens**: focal length (35 mm film, fitted to the viewport's long edge) with lens presets. It is the lens of the view in use: the free view's, or the camera's.
- **Depth of field**: f-stop and focus on the orbit target or at a fixed distance. RTX renders it; the real-time view stays sharp.
- **Exposure** and **Image**: simple exposure or a physical camera's, white balance, tint, contrast, saturation, vignette.

The bar over the viewport has the rest of the view: the camera looked through, **Views** (front, back, sides, top, three-quarter, *Frame all* / *Frame selected*), the frame's aspect, and **Display**: Shaded, Clay, Wire or Normals, ground grid, camera and light markers, axis gizmo (click an axis to look along it), performance stats, and whether a click selects.

Shortcuts: Ctrl+K command palette, Ctrl+, Preferences, F frame all, Shift+F frame selected, 1 / 3 / 7 front, right and top (Ctrl for the opposite side), 0 next camera, Numpad 5 free view, W / E / S move, rotate, scale, Delete remove, Ctrl+D duplicate, G grid, R Real-time / RTX, L Library, Ctrl+N new scene, Ctrl+S save image, Ctrl+E export.

**Export…** renders an image at any size (presets up to 4K and posters, or custom; PNG or JPEG) in the mode the renderer is in; an RTX still is left to refine first. **Render** can also be a **turntable** (12 to 72 views of the free view turning about its target) or a **clip sequence** (the Anim tab's clip at 12, 24 or 30 fps), saved as numbered files in a folder you pick, each frame refined to its still; the view and the clip are put back after. The **Model** tab saves the selected figure or model as GLB with its current pose, morphs and materials, skeleton and skin weights, for Blender and similar tools, or the whole scene in one GLB.

The Render tab's **RTX** section sets bounces, the DLSS input size and network, the skin model and the largest frame the renderer streams.

## Layout

```
src/components/      Svelte UI: the viewport (the renderer's frame stream), the sidebar panels, Library, Export,
                     the command palette
src/components/ui/   shared controls: Icon, Section (a foldable group), Switch, SelectField, Menu
src/lib/commands.svelte.ts  every command with its label and shortcut: the File menu, the keyboard and
                     the palette read it
src/lib/ui/          the icon set, key bindings, command search and section folds (pure, unit-tested)
src/lib/state/       app state, the renderer client (native.svelte.ts: commands, topics, input), the library index
src/lib/native/      lighting, the backdrop, RTX quality and scene files as the renderer takes them
src/lib/actions.ts   open, drop, install, save and load scenes, export
src-tauri/src/       starts the renderer (native.rs, renderer.rs), model:// file protocol, settings,
                     library scan, the product installer, the texture cooker and its loopback server,
                     the download of the backdrop's plants (backdrop_kit.rs)
native/              the renderer (vk_gltf_renderer) and nvpro_core2, as git submodules
```

The figure logic (DAZ loading, morphs, formulas, posing, wardrobe and fitting, materials, dForce,
GLB export) is in the renderer's repo under `figure/`, with its unit tests under `tests/figure/`.

## Licences

Sample assets downloaded by `pnpm samples` come from the Khronos glTF Sample Assets and Poly Haven (CC0); see each source for terms. The backdrop's plants and ground are Poly Haven's too (CC0), fetched by the app from polyhaven.com when asked for and not shipped with it; Poly Haven's API, which lists the files, asks for a credit where its content is offered, which the Light tab gives. The renderer and the DLSS runtime are NVIDIA's, under Apache 2.0 and the NVIDIA DLSS SDK licence; [native/README.md](native/README.md) has what our fork changes. DAZ content is not redistributable and is never bundled.
