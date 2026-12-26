# Preview Window & Dual-Monitor Editing

[Back to Table of Contents](index.md)

The center preview stage uses Qt's shared GPU `QRhi` renderer (`D3D11` on Windows) so decoded `NV12` / `P010` video frames are color-converted and composited directly on the GPU without copying uncompressed RGBA frames into RAM.

## Transport Bar (Player Controls)

Below the preview canvas:
- **Timecode (left):** Current position / total duration in `HH:MM:SS:FF`, plus a playback speed badge (e.g., `2x`, `-2x`) when shuttling with `J`/`K`/`L`.
- **Playback buttons (center):**
  - **Jump to Start** (`Home`)
  - **Previous Frame** (`Left`)
  - **Play / Pause** (`Space`)
  - **Next Frame** (`Right`)
  - **Jump to End** (`End`)
- **Right controls:**
  - **Quality selector:**
    - `Auto` — lowers playback resolution (`1/2` or `1/4`) automatically when playback falls behind, then sharpens to full resolution when paused.
    - `Full` / `1/2` / `1/4` — fixed preview resolution during playback.
    - `Fast` — adaptive resolution **plus** temporarily skips heavy live effects (motion blur, video cleanup, retouching, relighting) during playback. All effects return automatically on pause and export.
  - **Motion Path toggle** — shown when a visual clip with a custom motion path is selected.
  - **Set Cover Frame** (camera icon) — saves the current playhead frame as the project's cover/thumbnail frame.
  - **Monitor Volume & Mute** (speaker icon) — opens a popover with mute toggle and master monitor volume (`0%–125%`).
  - **Blurred Canvas Backdrop** — toggles blurred fill behind media that does not match the sequence aspect ratio.
  - **Canvas & Sequence Settings** — opens the sequence canvas/aspect dialog.
  - **Pop Out Preview** (`Alt+P`) — detaches the preview into a separate window for dual-monitor editing.

## Source Monitor & 3-Point Editing

1. Select a file in the **Media** bin and press `Shift+O` to open it in the **Source** monitor (press `Shift+O` again to switch back to the timeline).
2. Click the **side-by-side** icon in the Source monitor header to compare Source and Program frames together; click either half to choose which side plays.
3. Mark your range:
   - `I` — Mark In
   - `O` — Mark Out
   - `Shift+I` — Go to In mark
   - `Ctrl+Shift+O` — Go to Out mark
   - `Ctrl+Shift+X` — Clear marks
4. Edit onto the targeted timeline tracks at the playhead:
   - `,` — **Insert** (pushes later clips right)
   - `.` — **Overwrite** (replaces existing clips under the range)

## Interactive Viewport Overlays

When viewing the program picture (not dual-up/source/multicam modes):
- **Transform Gizmo:** Drag inside the cyan box to move, drag corners to scale, drag the top circle handle to rotate.
- **Mask & Pen Bezier Tool:** Drag mask corners/vertices and Bezier handles (`Alt`-drag to break tangent symmetry; double-click a vertex to toggle smooth/corner). Press `Enter` to close a pen path, `Esc` to cancel.
- **Tracker ROI:** Position and resize the tracking box over a textured feature.
- **Chroma Key Eyedropper:** Hover to preview the hex color; click to sample the screen color (`Esc` cancels).
- **Remove Object / Follow Object:** Draw a box or paint brush strokes directly over the object in the video frame.
- **Image Studio Brush:** Paint keep/remove strokes when editing still images.

## Pop-Out Preview Window (Dual-Monitor Editing)

Click the **Pop Out Preview** button at the far right of the player controls — or press `Alt+P` — to detach the preview into its own window for a second monitor.

![Pop-out preview window](screenshots/popout-preview.png)

![Main CutPro window while preview is detached](screenshots/main-detached.png)

### What Happens While Detached
- **Freed workspace:** The **Media** bin (and **Scopes** if open) expand across the freed horizontal space, and the **Timeline** automatically grows taller so more tracks are visible. You can still drag the timeline's top border while detached without changing your saved docked height.
- **One GPU viewport:** CutPro unloads the docked viewport while detached so only one `VideoViewportItem` and texture pool live in GPU memory at a time.
- **Full sync:** Playback (`Space`, `J`/`K`/`L`, `Left`/`Right`), scrubbing, audio volume/mute, quality settings, and keyboard shortcuts work from **both** windows and stay in sync.
- **Pop-out scrub bar:** A slim scrub bar sits above the pop-out transport bar so you can scrub either the timeline or the active Source monitor directly from your second monitor.
- **Main-window controls:** The timeline tab bar shows a compact synced timecode, frame-step, play/pause, mute, and **Dock Preview** cluster.

### Maximize, Full Screen & Docking Back
- **Move & maximize:** Drag the window to any monitor and use its standard title-bar maximize button.
- **Full screen:** Click the **Full Screen** button in the pop-out controls, press `F11`, or double-click the preview picture (when no drawing/mask/eyedropper tool is active). Move the mouse near the bottom edge in full screen to reveal the scrub bar and transport controls. Press `F11` or `Esc` to exit full screen.
- **Dock back:** Close the pop-out window (`X` or `Alt+F4`), click **Dock Preview** in the main window, click the dock-in button in the pop-out, or press `Alt+P`.
- **Monitor memory & disconnect safety:** CutPro remembers the pop-out window's monitor, position, size, and maximized state in `preview_window.json` (CutPro always starts docked). If that monitor is disconnected later (or unplugged while open), CutPro moves the window safely back onto your primary screen instead of leaving it off-screen.

---

Next: [Inspector, Color Grading, FX & Keyframes](inspector-and-effects.md)
