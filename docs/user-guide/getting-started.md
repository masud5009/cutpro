# Getting Started

[Back to Table of Contents](index.md)

## Interface Overview

CutPro is organized into four main areas inside a single dark studio window:

![CutPro main workspace](screenshots/main-workspace.png)

1. **Top Bar** — CutPro menus (`File`, `Edit`, `Sequence`, `Help`), Undo/Redo, project name and save dot, canvas size pill (`16:9 · 1080p`), Proxy toggle, Video Scopes toggle (`Alt+S`), Audio Mixer toggle (`Alt+M`), Export Queue button (when items exist), and **Export**.
2. **Left Panel (Asset Browser)** — Icon rail switching between **Media**, **Audio**, **Text**, **Stock**, **Images**, **Stickers**, **Effects**, **Captions**, and **Templates**.
3. **Center Preview Stage** — Shows your active sequence (or Source monitor), interactive overlays (transform gizmo, masks, motion path, chroma eyedropper), and the transport bar (timecode, playback controls, quality selector, volume, pop-out preview).
4. **Right Panel (Inspector)** — Shows **Sequence Details** when no clip is selected, or context-sensitive tabs (**Basic**, **Anim**, **Color**, **FX**, **Mask**, **Speed**, **Audio**, **Text**, or **Transition**) for the selected item.
5. **Bottom Panel (Timeline)** — Sequence tabs, editing toolbar, track headers, virtualized multi-track lanes, ruler with frame grid, and zoom controls. Drag its top border up or down to resize it (double-click the border to reset).

Optional docked panels appear only when opened:
- **Video Scopes** (`Alt+S`) opens beside the preview stage.
- **Keyframe Curve Editor** (`Shift+K`) and **Audio Mixer & DSP** (`Alt+M`) open beside the timeline.

## Creating, Opening, and Saving Projects

CutPro saves projects as `.cutpro` JSON files (`schemaVersion = 1`). Project files store references to your media files rather than embedding huge videos inside the project file.

### New Project
1. Choose **File → New Project**.
2. If your current project has unsaved edits, CutPro asks whether to **Save**, **Don't Save**, or **Cancel**.

### Open Project
1. Choose **File → Open Project...** or press `Ctrl+O`.
2. If your current project has unsaved edits, CutPro prompts **Save / Don't Save / Cancel** first.
3. Choose a `.cutpro` file. CutPro reads the file on a background thread and shows a progress bar at the top while opening.
4. If the file cannot be opened or is damaged, an error dialog explains why and your current project stays untouched.

### Save and Save As
- **Save:** **File → Save Project** or `Ctrl+S`. If the project has never been saved, CutPro opens **Save Project As**.
- **Save As:** **File → Save Project As...** or `Ctrl+Shift+S`.
- Saves run **off the UI thread** and are **atomic**: CutPro writes to a temporary file, flushes it to disk, checks its size, and replaces the target file only after the write completes. A progress bar appears at the top while saving.
- If you keep editing while a save is running, CutPro keeps the unsaved indicator (`*` in the title bar and amber dot in the top bar) on so those new edits are not marked saved by mistake.
- If a save fails (for example, unwritable path or disconnected drive), CutPro keeps your project open, keeps it marked unsaved, keeps recovery files intact, and shows a **Save Failed** dialog.

## Unsaved-Changes Safety Prompt

Whenever you have unsaved edits (`*` in the window title) and try to:
- **Close CutPro** (`X` or `Alt+F4`)
- Create a **New Project**
- **Open Project** (`File → Open Project...` or `Ctrl+O`)
- Apply a **Template**

CutPro opens the **Save Changes?** dialog with three choices:
- **Save** — Saves your project in the background first and continues only if the save succeeds. If you cancel **Save As** or the save fails, CutPro stops and leaves everything unchanged.
- **Don't Save** — Continues without saving. Existing recovery files on disk are **not** deleted.
- **Cancel** (or `Esc` / `X` / click outside) — Closes the dialog and changes nothing.

## Autosave and Crash Recovery

- While your project has unsaved edits, CutPro automatically writes rotating backups every **30 seconds** on a background thread inside `%LOCALAPPDATA%\CutPro\CutPro\autosave\` (up to 5 rotating slots: `recovery_latest.cutpro` and `recovery_1.cutpro` through `recovery_4.cutpro`).
- If an unsaved session recovery file is found when CutPro starts, an amber banner appears under the top bar with **Recover** and **Discard** buttons.
- **Recovery file protection rules:**
  - CutPro **never deletes** a recovery file unless you **save** that work or explicitly click **Discard**.
  - Starting a new project, opening another project, applying a template, choosing **Don't Save**, or saving a different project does **not** overwrite or delete an unresolved old recovery file. While an old recovery banner is still waiting, new session autosaves are written to separate `session_*.cutpro` slots.
  - Clicking **Recover** loads the recovered session and marks it **unsaved** (`*`). The recovery file stays on disk until you save the recovered project or explicitly click **Discard**.
- See [Troubleshooting & Known Limitations](troubleshooting-and-limits.md#recovery-files) for details if a recovery file is damaged.

## Low-Memory Profiles

At startup, CutPro checks your computer's installed RAM and sets hard cache limits automatically:
- **8 GB RAM profile:** Target total working set under `1.5 GB` (`256 MB` decoded frame cache, `192 MB` GPU texture pool).
- **16 GB+ RAM profile:** Target total working set under `3.0 GB` (`512 MB` decoded frame cache, `384 MB` GPU texture pool).
- When paused for 30 seconds without preview requests, CutPro releases idle video decoders and cached frames automatically while keeping the displayed picture visible.
- You can monitor live memory and clear preview RAM from **Edit → Memory and Caches...**.

---

Next: [Media & Assets](media-and-assets.md)
