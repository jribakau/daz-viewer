# Face capture

## The idea

Figure Viewer's figures can be posed and dressed, but their faces stay still unless someone dials
every expression by hand. Face capture copies a face onto the selected figure: from a photo, or live
from an ordinary camera, no depth sensor needed. A face tracker (Google's MediaPipe Face Landmarker)
runs inside the app on the PC. For each image it gives the 52 standard ARKit expression values and
the head's rotation. Those values come from FACS, the facial action vocabulary that Genesis 8.1 and
Genesis 9 faces are rigged with, so most of them land one to one on a dial the figure already has.
Genesis 3 and 8 get a rougher match through their expression dials.

The camera's frames and the photo stay in the app; only the values go to the renderer, through the
same commands the sliders use (`morph.set`, `pose.set`). A photo, or a camera session from start to
stop, is one step of the history: Ctrl+Z takes the whole capture off. The capture transfers
expressions only, never a person's facial identity.

## What is built (2026-11-09)

- **Pose › Face capture** (`src/components/FaceCapture.svelte`): *Photo…* reads one image, *Camera*
  drives the face live until *Stop camera*, the reset button puts the face dials at rest and the head
  straight. Strength (the expression's size, 0 to 2), Smoothing (the camera's 1€ filter), Head turn,
  Eyes follow, Mirror (swap left and right: a selfie saved mirrored). *Set neutral face* while the
  camera runs reads the person's relaxed face as the figure's resting one; it is kept in the settings
  (`face.neutral`) and applies to the camera only. The camera keeps going on other tabs.
- **The mapping** (`src/lib/faceCapture.ts`, pure, `test/faceCapture.test.ts`): a figure's face is
  told by its dials (the morphs topic's names: `facs_bs_JawOpen` Genesis 9, `facs_bs_*_div2`
  Genesis 8.1, `eCTRL*` Genesis 3 and 8). Each rig's table lists every dial it sets and the values
  that make it; every dial is sent each frame, so a face that relaxes goes back to rest. The names
  are file stems, checked against the installed library when the test finds one.
  - Genesis 9: the `facs_bs_` units, and the `facs_ctrl_` controllers where ARKit has one value for
    what Genesis 9 splits (pucker, funnel, rolls, shrugs, press, eye wide).
  - Genesis 8.1: the `_div2` shapes, and the `facs_jnt_` joint units for the eyelids and jaw. Those
    were hidden as correctives until now (`dson::hiddenMorph`); they are DAZ's own Pose Controls
    dials, so they now show in the Morphs tab too.
  - Genesis 3 and 8: `eCTRL` dials, signed by DAZ's convention (the first word of "Up-Down" is
    positive; "Side-Side" is positive toward the figure's right). No dimples, shrugs or mouth close.
  - The eyes: each eye's Up-Down and Side-Side controller (both eyes as one on Genesis 3 and 8).
  - The head: Euler angles from the tracker's face matrix. The camera's axes are the subject's own
    (x to their left, y up, z forward), as a DAZ figure's are, so the angles carry over as they are.
    The upper neck takes 40% of the turn, the head the rest, each within its limits.
- **The tracker** (`src/lib/faceTracker.ts`): `@mediapipe/tasks-vision` 1.1.1, the GPU delegate with
  a CPU fallback, loaded on first use. The model is `public/models/face_landmarker.task` (float16
  v1, 3.7 MB, Apache 2.0). The WebView2 asks for the camera itself (the app sets no permission
  handler).
- **The history** (renderer, protocol 54): one gesture id's steps merge whatever command each is,
  under the gesture's `label` (docs/command-journal-plan.md, C2).

## Left out

- **A phone as the camera.** The tracker runs on the PC; a phone sending ARKit values over the
  network (Live Link Face and the like) would need a receiver in the app. The mapping already takes
  ARKit's names, `tongueOut` included, which MediaPipe doesn't give.
- **Recording a capture as a clip.** Captures aren't saved as pose clips for playback; the face
  stays as it was last.
- **Per-value calibration.** Neutral is one relaxed face; there is no per-value gain or range.
- **Genesis 1 and 2**, and figures with no face dials face capture knows: the panel says so.
- **Teeth and tongue, cheek hollows, nostril flare**: Genesis 9 has units ARKit doesn't measure.
