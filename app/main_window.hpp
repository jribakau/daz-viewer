#pragma once

#include <glm/glm.hpp>

#include <QMainWindow>
#include <QTimer>

#include <memory>
#include <optional>
#include <string>
#include <utility>

class QAction;
class QLabel;
class QMenu;

namespace fv::render {
class Device;
}
namespace fv::session {
class Session;
}

namespace fv::app {

class AnimationPanel;
class CameraPanel;
class CommandPalette;
class DisplayMenu;
class FrameSequence;
class ImageRender;
class ImageSaver;
class LibraryDock;
class LightPanel;
class WorldPanel;
class MaterialPanel;
class ModelExporter;
class MorphsPanel;
class Notices;
class PosePanel;
class WardrobePanel;
class PhysicsPanel;
class RenderPanel;
class ScenePanel;
class Sidebar;
class Turntable;
class ViewportOverlays;
class ViewportWidget;

/// Figure Viewer's window: the viewport, the menus, the sidebar (Sidebar: the Scene, Light, Camera and
/// Render tabs), and a status bar with what the viewport is drawing. It holds the session (the document
/// being worked on), which the menus, the viewport's mouse and keys, and the files opened and saved all
/// go through. Its title names the document, marked while it has changes not saved, which closing it or
/// opening another asks to save first.
class MainWindow final : public QMainWindow {
  Q_OBJECT

public:
  explicit MainWindow(render::Device& device);
  ~MainWindow() override;

  /// Starts the viewport's render thread. Call once the window is shown.
  /// @return what went wrong, for the user; empty on success
  [[nodiscard]] QString startViewport();
  /// Opens a .gltf, .glb or .fvscene into the session (session::Session::open)
  void open(const QString& path);
  /// Shows the window for an unattended run (--smoke): behind the other windows, never taking the
  /// focus. From then on nothing waits on a dialog: a failed open is logged as an error instead, and
  /// changes aren't asked about.
  void showUnattended();
  /// File › Save Image's: what saves the picture the viewport shows
  ImageSaver& imageSaver() { return *m_imageSaver; }
  /// The document and what draws it (a smoke run's steps drive it)
  session::Session& session() { return *m_session; }
  /// File › Export glTF's: what writes the scene, or the selection, as a .glb
  ModelExporter& modelExporter() { return *m_modelExporter; }
  /// File › Save Turntable's: what saves the view turned about its target, a frame at a time
  Turntable& turntable() { return *m_turntable; }
  /// File › Save Animation Frames': what saves the timeline's frames, each refined to its still
  FrameSequence& frameSequence() { return *m_frameSequence; }
  /// File › Render Image's: what renders the picture at a size of its own
  ImageRender& imageRender() { return *m_imageRender; }
  /// The notices over the viewport: what the session and the window's parts tell the user
  Notices& notices() { return *m_notices; }
  /// The Animation tab: the clips, the transport, the keys
  AnimationPanel& animationPanel() { return *m_animationPanel; }
  WorldPanel&     worldPanel() { return *m_worldPanel; }
  /// The viewport's overlays: the stats, the axis gizmo, the pixel readout (View menu)
  ViewportOverlays& overlays() { return *m_overlays; }
  /// View › Display: how the viewport draws the scene, and its legend
  DisplayMenu& displayMenu() { return *m_displayMenu; }
  /// The Render tab: how the renderer draws
  RenderPanel& renderPanel() { return *m_renderPanel; }
  /// Once the scene opened is drawn, exports it whole to `path` (File › Export glTF): an unattended
  /// run's (--export-glb); the log says what came of it
  void exportWhenDrawn(const QString& path);
  /// Once the scene opened is drawn, times an edit (timeEdit) and its undo, each drawn, then closes:
  /// what an edit costs, in the log (--time-edit)
  void timeEditOnceDrawn();
  /// Once the scene opened is drawn, selects what is under `at` in the view as a click there would
  /// (session::Session::pickAt), for an unattended run (--pick) to try the GPU's pick; the log says
  /// what it selected
  void pickWhenDrawn(glm::vec2 at) { m_pickWhenDrawn = at; }
  /// Once the scene opened is drawn, selects its first DAZ figure and sets its dial `dial` (its name,
  /// id or file's stem) to `value` as its Morphs tab would, for an unattended run (--dial); the log
  /// says how long its reshape and its drawing took
  void setDialWhenDrawn(std::string dial, float value) { m_dialWhenDrawn = {std::move(dial), value}; }
  /// Once the scene opened is drawn, picks bone `bone` of its first DAZ figure in the Pose tab's way, its
  /// gizmo drawn, and sets its channel of `kind` ("rotation", "translation", "scale") about `axis` ("x",
  /// "y", "z", "general") to `value`, for an unattended run (--pose); the log says how long its reshape
  /// and its drawing took
  void setPoseWhenDrawn(std::string bone, std::string kind, std::string axis, float value);
  /// Adds the DAZ content library's file at library path `file` to the scene, as the Library's Add to
  /// scene does (session::Session::addDazAsset), saved as a scene file's prop of kind `kindName`
  void addDazAsset(const QString& file, const QString& kindName = {});
  /// Shows the Library, an unattended run's too (which hides it), so it indexes the content library
  void showLibrary();
  /// Once the scene opened is drawn, and the run's dial and pose after it, puts the DAZ material preset at
  /// library path `file` on its first DAZ figure as the Library does (where it lands), sets a value on its
  /// first surface, undoes it, and says in the log what each did: what the Material tab does, for an
  /// unattended run (--material-preset)
  void putMaterialPresetWhenDrawn(const QString& file);
  /// Once the scene opened is drawn, shows the Wardrobe tab and puts the DAZ file at library path `file`
  /// (clothing, a hair) on its first DAZ figure as the Library does, then hides it, undoes that, takes it
  /// off and undoes that, and says in the log what each did, for an unattended run (--wear)
  void wearWhenDrawn(const QString& file);
  /// Once the scene opened is drawn, adds a camera from the view and a spot light, looks through the
  /// camera and orbits it (moving it), locks it and orbits again (holding it), goes back to the free view
  /// and undoes what moved, saying in the log what each did: the cameras, for an unattended run (--cameras)
  void camerasWhenDrawn();
  /// Once the scene opened is drawn, walks its first DAZ figure by the keys, stops and undoes it, saying in
  /// the log how far it went and how many frames were drawn a second: an unattended run's (--walk)
  void walkWhenDrawn();

protected:
  void closeEvent(QCloseEvent* event) override;

private:
  void buildMenus();
  void buildFrameMenu(QMenu* menu);
  void buildEditMenu(QMenu* menu);
  /// File › Preferences: the dialog, each change applied as it is made
  void preferences();
  /// The content library's folders or its cache's changed: the session, the Library and the Material tab
  /// read them again
  void libraryChanged();
  /// Help › Commands: the command palette, every menu action and sidebar tab by name
  void showCommands();
  void openDialog();
  /// File › New: every prop out of the scene (an undo step), once the user says so where it has some
  void newDocument();
  /// View › Frame (F): the props chosen in the Scene tab, else the selected one, else the scene
  void frameChosen();
  /// View › Walk the figure (Ctrl+G): walks the Animation tab's figure by the keys, or stops walking it
  void toggleWalk();
  /// The session's walk started or stopped: the viewport takes the keys or lets them go, and the menu and
  /// the Animation tab say so
  void walkChanged();
  /// Saves the document to its scene file, or asks where when it has none
  /// @return whether it was saved
  bool save();
  /// Asks where to save the document, and saves it there
  /// @return whether it was saved
  bool saveAs();
  /// Asks whether to save changes not saved (Save, Discard, Cancel), and saves them if so
  /// @return whether to go on: saved, discarded, or nothing to save
  bool settleChanges();
  /// The document changed: its title, the Edit menu and the Scene tab show it again
  void documentChanged();
  /// The document's history changed: its title's modified mark and the Edit menu's undo and redo
  void historyChanged();
  /// Moves the selected prop (else the first drawn) up a centimetre: an edit whose drawing the
  /// session logs (Debug › Time an edit)
  /// @return false when there is no prop to move
  bool timeEdit();
  void updateStatus();
  /// setDialWhenDrawn's step: sets the dial once the scene is drawn, then logs once that is drawn
  void setDialOnceDrawn();
  /// setPoseWhenDrawn's step: poses the bone once the scene is drawn, then logs once that is drawn
  void setPoseOnceDrawn();
  /// The selected prop's name, and the node a click met it at where that has a name of its own; empty
  /// for none
  QString selectionName() const;

  render::Device&                              m_device;
  ViewportWidget*                              m_viewport      = nullptr;
  Sidebar*                                     m_sidebar       = nullptr;
  ScenePanel*                                  m_scenePanel    = nullptr;  // m_sidebar's
  LightPanel*                                  m_lightPanel    = nullptr;  // m_sidebar's
  WorldPanel*                                  m_worldPanel    = nullptr;  // m_sidebar's
  CameraPanel*                                 m_cameraPanel   = nullptr;  // m_sidebar's
  RenderPanel*                                 m_renderPanel   = nullptr;  // m_sidebar's
  MaterialPanel*                               m_materialPanel = nullptr;  // m_sidebar's
  LibraryDock*                                 m_library       = nullptr;
  std::unique_ptr<session::Session>            m_session;           // draws with m_viewport
  QAction*                                     m_undo   = nullptr;  // the Edit menu's
  QAction*                                     m_redo   = nullptr;
  QAction*                                     m_walk   = nullptr;  // the View menu's Walk the figure
  QLabel*                                      m_status = nullptr;
  QTimer                                       m_statusTimer;
  ImageSaver*                                  m_imageSaver    = nullptr;  // a child: File › Save Image
  ModelExporter*                               m_modelExporter = nullptr;  // a child: File › Export glTF
  ViewportOverlays*                            m_overlays      = nullptr;  // a child: the stats, the gizmo, the readout
  DisplayMenu*                                 m_displayMenu   = nullptr;  // a child: View › Display
  Turntable*                                   m_turntable     = nullptr;  // a child: File › Save Turntable
  bool                                         m_unattended    = false;
  bool                                         m_reportedFailure = false;  // the viewport's failure() has been shown
  QTimer                                       m_timingTimer;              // timeEditOnceDrawn's
  int                                          m_timingStep = 0;
  std::optional<glm::vec2>                     m_pickWhenDrawn;             // pickWhenDrawn's, until it is picked
  std::optional<std::pair<std::string, float>> m_dialWhenDrawn;             // setDialWhenDrawn's, until it is drawn
  bool                                         m_dialSet        = false;    // and set
  MorphsPanel*                                 m_morphsPanel    = nullptr;  // m_sidebar's
  PosePanel*                                   m_posePanel      = nullptr;  // m_sidebar's
  WardrobePanel*                               m_wardrobePanel  = nullptr;  // m_sidebar's
  PhysicsPanel*                                m_physicsPanel   = nullptr;  // m_sidebar's
  AnimationPanel*                              m_animationPanel = nullptr;  // m_sidebar's
  FrameSequence*                               m_frameSequence  = nullptr;  // a child: File › Save Animation Frames
  ImageRender*                                 m_imageRender    = nullptr;  // a child: File › Render Image
  Notices*                                     m_notices        = nullptr;  // a child: the notices over the viewport
  CommandPalette*                              m_palette        = nullptr;  // a child: Help › Commands
  // setPoseWhenDrawn's: the bone, the channel's kind and axis, and the value, until it is drawn
  struct PoseWhenDrawn {
    std::string bone, kind, axis;
    float       value = 0.0f;
    bool        set   = false;
  };
  std::optional<PoseWhenDrawn> m_poseWhenDrawn;
};

}  // namespace fv::app
