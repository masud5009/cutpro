# Menus, Dialogs & Keyboard Shortcuts

[Back to Table of Contents](index.md)

## Top Bar Controls & Menus

### `File` Menu
- **New Project** — Starts a fresh project (prompts **Save / Don't Save / Cancel** if unsaved edits exist).
- **Open Project...** (`Ctrl+O`) — Opens a `.cutpro` project asynchronously (prompts if unsaved edits exist).
- **Save Project** (`Ctrl+S`) — Saves atomically off the UI thread.
- **Save Project As...** (`Ctrl+Shift+S`) — Saves to a new `.cutpro` path.
- **Collect Project in One Folder...** — Copies project and media into one folder.
- **Find Missing Files...** — Locates and relinks missing media.
- **Save as Template (.cptpl)...** — Exports a shareable template with local paths stripped.
- **Import Timeline...** — Imports FCP7 XML or CMX 3600 EDL.
- **Export Timeline...** — Exports FCP7 XML or CMX 3600 EDL.
- **Export Video / Audio...** (`Ctrl+E`) — Opens the Export Dialog.
- **Export Queue...** — Opens the batch export queue.
- **Convert or Compress Files...** — Opens the standalone converter.
- **Upscale Video...** — Opens the video upscaler.

### `Edit` Menu
- **Undo** (`Ctrl+Z`) / **Redo** (`Ctrl+Y`, `Ctrl+Shift+Z`)
- **Copy Clip** (`Ctrl+C`) / **Paste at Playhead** (`Ctrl+V`) / **Duplicate Clip** (`Ctrl+D`)
- **Copy Attributes** (`Ctrl+Alt+C`) / **Paste Attributes...** (`Ctrl+Alt+V`)
- **Replace Clip...** (`Ctrl+R`)
- **Split at Playhead** (`S`, `Ctrl+B`)
- **Delete** (`Del`) / **Ripple Delete** (`Shift+Del`)
- **Memory and Caches...** — Opens the live RAM/cache dashboard.
- **Keyboard Shortcuts...** — Opens the customizable shortcut editor.

### `Sequence` Menu
- **Canvas & Aspect Ratio...** — Opens Sequence Settings.
- **New Empty Sequence** — Adds another timeline tab.
- **Insert Adjustment Layer** (`Ctrl+Alt+A`)
- **Nest Selected Clips** (`Ctrl+Shift+N`)
- **Set Cover at Playhead** — Sets the video thumbnail/cover frame.
- **Add Marker** (`M`) / **Next Marker** (`Shift+M`) / **Previous Marker** (`Ctrl+Shift+M`) / **Delete All Markers**
- **Multi-Camera Clip...** — Syncs multiple camera/audio clips into a multicam clip.
- **Camera View** (`Alt+C`) — Opens/closes multi-camera cutting mode (enabled when multicam clips exist).

### `Help` Menu
- **Keyboard Shortcuts...** — Opens the shortcut editor.
- **About & Open Source Licenses...** — Shows CutPro version, LGPL/MIT third-party notices, and the exact FFmpeg build configuration (`Copy` button included).

### Top Bar Right Cluster
- **Canvas Pill (`16:9 · 1080p`)** — Opens Sequence Settings.
- **Proxy Toggle** (lightning icon) — Enables/disables proxy playback globally.
- **Scopes Toggle** (`Alt+S`) — Shows/hides Video Scopes.
- **Audio Mixer Toggle** (`Alt+M`) — Shows/hides Audio Mixer & DSP.
- **Queue Button** — Appears when jobs exist in the Export Queue.
- **Export Button** — Opens the Export Dialog.

---

## Dialogs Reference

| Dialog | Where to Open | Purpose |
| :--- | :--- | :--- |
| **Save Changes?** | Close / New / Open / Template load (when unsaved) | `Cancel`, `Don't Save`, or `Save` before discarding edits |
| **Export in Progress** | Closing CutPro during an active export | Choose **Keep Exporting** or **Stop Export and Close** |
| **Export** | `Ctrl+E` / **Export** button | Export one file or multiple presets with encoder advice |
| **Export Queue** | **File → Export Queue...** | Monitor, pause/retry, or clear queued exports |
| **Convert or Compress Files** | **File → Convert or Compress Files...** | Re-encode or shrink standalone files |
| **Upscale Video** | **File → Upscale Video...** | Upscale video files up to 4K |
| **Canvas & Sequence Settings** | Canvas pill / **Sequence → Canvas & Aspect Ratio...** | Aspect ratio, resolution, Fit/Fill default, Solid/Blur backdrop, cover frame export |
| **Collect Project** | **File → Collect Project in One Folder...** | Copy project + media into a portable folder |
| **Find Missing Files** | **File → Find Missing Files...** | Relink offline/moved media |
| **Import / Export Timeline** | **File → Import / Export Timeline...** | Exchange FCP7 XML and CMX 3600 EDL with compatibility reports |
| **Save Template** | **File → Save as Template (.cptpl)...** | Create reusable `.cptpl` templates |
| **Replace Clip** | Right-click clip / `Ctrl+R` | Swap a clip's source media while preserving edits |
| **Paste Attributes** | Right-click clip / `Ctrl+Alt+V` | Selectively paste transform, color, effects, or audio settings |
| **Multi-Camera Clip** | **Sequence → Multi-Camera Clip...** | Sync camera/audio clips by audio waveform |
| **Memory and Caches** | **Edit → Memory and Caches...** | Inspect live RAM + GPU cache usage and clear preview RAM while paused |
| **Keyboard Shortcuts** | **Edit / Help → Keyboard Shortcuts...** | Search, rebind (up to 3 keys per action), detect conflicts, and reset shortcuts |
| **About CutPro** | **Help → About & Open Source Licenses...** | Version, license list, and copyable FFmpeg build flags |

---

## Complete Default Keyboard Shortcuts

All shortcuts below are customizable in **Edit → Keyboard Shortcuts...** (saved in `%LOCALAPPDATA%\CutPro\CutPro\shortcuts.json`). Shortcuts also work inside the pop-out preview window.

### Project
| Action | Default Shortcut |
| :--- | :--- |
| Save project | `Ctrl+S` |
| Save project as | `Ctrl+Shift+S` |
| Open project | `Ctrl+O` |
| Export | `Ctrl+E` |
| Undo | `Ctrl+Z` |
| Redo | `Ctrl+Y`, `Ctrl+Shift+Z` |

### Playback & Render
| Action | Default Shortcut |
| :--- | :--- |
| Play or pause | `Space` |
| One frame back | `Left` |
| One frame forward | `Right` |
| Go to the start | `Home` |
| Go to the end | `End` |
| Play backwards (press again for faster) | `J` |
| Stop | `K` |
| Play forwards (press again for faster) | `L` |
| Render the slow parts | `Shift+Return` |
| Render the selected clips | *(Unassigned by default)* |

### Source Monitor
| Action | Default Shortcut |
| :--- | :--- |
| Show selected file / switch back to timeline | `Shift+O` |
| Mark in | `I` |
| Mark out | `O` |
| Go to the in mark | `Shift+I` |
| Go to the out mark | `Ctrl+Shift+O` |
| Clear the marks | `Ctrl+Shift+X` |
| Insert at the playhead | `,` |
| Overwrite at the playhead | `.` |

### Editing
| Action | Default Shortcut |
| :--- | :--- |
| Split at the playhead | `S`, `Ctrl+B` |
| Copy clips | `Ctrl+C` |
| Paste clips at the playhead | `Ctrl+V` |
| Duplicate clips | `Ctrl+D` |
| Copy attributes | `Ctrl+Alt+C` |
| Paste attributes | `Ctrl+Alt+V` |
| Replace clip | `Ctrl+R` |
| Delete | `Del` |
| Delete and close the gap (Ripple Delete) | `Shift+Del` |
| Group clips | `Ctrl+G` |
| Ungroup clips | `Ctrl+Shift+G` |
| Nest clips into a sequence | `Ctrl+Shift+N` |
| Insert an adjustment layer | `Ctrl+Alt+A` |
| Freeze frame | *(Unassigned by default)* |
| Snapping on or off | *(Unassigned by default)* |

### Tools
| Action | Default Shortcut |
| :--- | :--- |
| Select | `V` |
| Ripple trim | `B` |
| Roll | `N` |
| Slip | `Y` |
| Slide | `U` |

### Markers
| Action | Default Shortcut |
| :--- | :--- |
| Add a marker at the playhead | `M` |
| Go to the next marker | `Shift+M` |
| Go to the previous marker | `Ctrl+Shift+M` |

### View & Windows
| Action | Default Shortcut |
| :--- | :--- |
| Zoom the timeline in | `=` |
| Zoom the timeline out | `-` |
| Keyframe curves | `Shift+K` |
| Video scopes | `Alt+S` |
| Audio mixer | `Alt+M` |
| Camera view | `Alt+C` |
| Pop out or dock preview | `Alt+P` |
| Full screen *(inside pop-out preview window)* | `F11` *(built-in, `Esc` exits)* |

### Multi-Camera (While Camera View Is Open)
| Action | Default Shortcut |
| :--- | :--- |
| Cut to camera 1–9 | `1` – `9` |
| Change this piece to camera 1–9 | `Ctrl+1` – `Ctrl+9` |

### Fixed Drawing / Tool Keys
- `Enter` / `Return` — Closes an active Pen Bezier path or starts marked object removal/follow.
- `Escape` — Exits pop-out full screen, cancels eyedropper, cancels object marking, or finishes/cancels pen path.

---

Next: [Troubleshooting & Known Limitations](troubleshooting-and-limits.md)
