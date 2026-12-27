# Timeline & Precision Editing

[Back to Table of Contents](index.md)

The Timeline panel sits at the bottom of CutPro and supports multi-track video, audio, and caption editing with exact rational timing (`23.976`, `29.97`, `59.94`, `30`, `60` fps, and `48 kHz` audio) and Variable Frame Rate (VFR) media support.

## Resizing the Timeline & Scrolling Tracks

- **Resize height:** Hover over the thin border between the preview area and the timeline tabs. When the vertical resize cursor and subtle blue highlight appear, drag **up** to make the timeline taller or **down** to make it shorter.
- **Bounds:** Minimum and maximum heights keep the preview, player controls, and side panels usable at any window size.
- **Reset height:** Double-click the top border to return to the default height.
- **Remembered across restarts:** CutPro saves your preferred docked height automatically in `timeline_layout.json`.
- **10+ tracks:** When tracks do not fit vertically, scroll over the track lanes, scroll over the track headers, or drag the vertical scrollbar pinned to the visible right edge below the ruler. The time ruler stays fixed at the top and track headers scroll in sync with the tracks.
- *Current limit:* All tracks use a fixed lane height (`50 px`). Individual per-track height resizing is not yet supported.

## Sequence Tabs

Across the very top of the Timeline panel:
- Click a sequence tab (e.g., `Main Sequence`) to switch timelines.
- Click **+** to create a new empty sequence.
- Use the **Open Sequence...** dropdown to re-open closed tabs (such as nested compound sequences).
- Click **X** on a tab to close it (closing a tab does not delete the sequence).
- Click the trash icon (visible when more than one sequence exists) to delete the active sequence (blocked if it is nested inside another sequence).
- While the preview is popped out (`Alt+P`), a compact synced transport cluster (`timecode`, previous/play/next frame, mute, and **Dock Preview**) appears on the right side of the tab bar.

## Playhead, Left Inset & Frame-Level Grid

- **Left inset at `00:00`:** There is a small inset before `00:00` so the full red playhead head is visible at the start of the timeline. Clicking, seeking, markers, clips, snapping, and zoom stay aligned to that offset, and time cannot go below `00:00`.
- **Dragging the playhead:** Dragging the red playhead handle or scrubbing the ruler moves only the playhead while keeping the timeline still. Smooth edge auto-scrolling activates only when the pointer is near the left or right edge of the visible timeline.
- **Scrolling manually:** Use the horizontal scrollbar at the bottom or the mouse wheel (`Shift + Wheel`, wheel over the ruler, or wheel when tracks don't scroll vertically).
- **Frame-level grid lines:** When zoomed in enough (at least `6 px` per frame), CutPro draws thin vertical grid lines for every frame across the ruler, empty tracks, and on top of clips, using the active sequence's actual frame rate. Whole-second lines are drawn stronger.
- **Exact frame snapping:** `Left` and `Right` arrow keys move the playhead exactly one frame onto a grid line. Clicking, dragging, and trimming snap to frame boundaries.
- **Zoom:** Use the `-` / `+` buttons, the zoom slider (up to `1200 px/s`), the **Fit Timeline to Window** button, or `=` / `-` shortcuts.

## Timeline Toolbar

Every button and every **More** action has its own entry with pictures, steps, and values on the **[Timeline Toolbar](timeline-toolbar.md)** page. This table is a short overview.

| Control | Action | Shortcut |
| :--- | :--- | :--- |
| [**Select & Move**](timeline-toolbar.md#select-move) | Default move, select, and edge trim tool | `V` |
| [**Ripple Trim**](timeline-toolbar.md#ripple-trim) | Trims a clip edge and shifts later clips to keep gaps closed | `B` |
| [**Rolling Edit**](timeline-toolbar.md#rolling-edit) | Moves a cut point between two touching clips without changing total length | `N` |
| [**Slip**](timeline-toolbar.md#slip) | Shifts the source in/out window inside a clip without moving its timeline slot | `Y` |
| [**Slide**](timeline-toolbar.md#slide) | Moves a clip between neighbors while trimming their adjacent edges | `U` |
| [**Scissors (Split)**](timeline-toolbar.md#split) | Splits the clip(s) at the playhead | `S` or `Ctrl+B` |
| [**Trash (Delete)**](timeline-toolbar.md#delete) | Deletes the clip selected last, with its linked sound, or the selected transition (`Shift+Del` ripple deletes and closes the gap) | `Del` / `Shift+Del` |
| [**Duplicate**](timeline-toolbar.md#duplicate) | Duplicates the selected clip(s) | `Ctrl+D` |
| [**Marker**](timeline-toolbar.md#add-marker) | Adds a timeline marker at the playhead | `M` |
| [**Camera View**](timeline-toolbar.md#camera-view) | Opens multi-camera angle cutting (visible when multicam clips exist) | `Alt+C` |
| [**Freeze Frame**](timeline-toolbar.md#freeze-frame) | Inserts a 3-second freeze frame at the playhead | — |
| [**Group / Ungroup**](timeline-toolbar.md#group-ungroup) | Groups or ungroups selected clips so that edits go to all of them | `Ctrl+G` / `Ctrl+Shift+G` |
| [**Nest**](timeline-toolbar.md#nest) | Wraps selected clips into a compound nested sequence | `Ctrl+Shift+N` |
| [**Adjustment Layer**](timeline-toolbar.md#adjustment-layer) | Inserts an adjustment layer above `V1` affecting all lower video tracks | `Ctrl+Alt+A` |
| [**Stabilize**](timeline-toolbar.md#stabilize) | Analyzes and stabilizes the selected video clip | — |
| [**Detect Scene Cuts**](timeline-toolbar.md#detect-scenes) | Automatically scans and splits scene cuts on the selected video clip | — |
| [**Keyframe Curves**](timeline-toolbar.md#keyframe-curves) | Opens the Cubic Bezier Curve Editor beside the timeline | `Shift+K` |
| [**More**](timeline-toolbar.md#more) | Menu for Freeze Frame, Reverse Clip, Cross Dissolve, Group/Ungroup, Nest, Adjustment Layer, Multi-Camera Clip, Stabilize, Detect Scenes, Render Slow Parts, Render Selected Clips, Delete All Renders, and Ripple Delete | — |
| [**Linked A/V Selection**](timeline-toolbar.md#linked-selection) | Handles linked picture and sound together when dragging, duplicating, nesting, and detecting scenes (hold `Alt` while trimming for J/L-cut split edits) | — |
| [**Snapping**](timeline-toolbar.md#snapping) | Turns magnetic snap-to-edge/playhead/marker guides on or off | — |

## Track Headers

Every button has its own entry with pictures in [Track headers](timeline-tracks-and-clips.md#track-headers). Each track header on the left has:
- **Color strip:** Blue for video, teal for audio, purple for captions.
- **Target button:** Marks the default video/audio destination track for **Source** monitor insert/overwrite edits.
- **Mute / Hide (Eye / Speaker):** Hides a video track or mutes an audio track.
- **Solo (`S`, audio only):** Silences all other non-solo audio tracks.
- **Lock:** Prevents accidental edits or trims on that track.
- **Sync-Lock:** Keeps this track aligned when ripple edits shift other tracks.
- **Magnetic:** Closes the gap when you delete or trim a clip on this track. Older gaps stay, and so does the gap of a clip that you drag away.

## Editing Clips (Context Menu)

Every entry of this menu is explained with pictures in [Clip right-click menu](timeline-tracks-and-clips.md#clip-right-click-menu).

Right-click a clip on the timeline to access:
- **Split at Playhead** (`S` / `Ctrl+B`)
- **Duplicate** (`Ctrl+D`)
- **Copy** (`Ctrl+C`)
- **Copy Attributes** (`Ctrl+Alt+C`) and **Paste Attributes...** (`Ctrl+Alt+V`)
- **Replace Clip...** (`Ctrl+R`)
- **Delete** (`Del`) and **Ripple Delete** (`Shift+Del`)
- **Detach Audio** / **Merge Audio Clips**
- **Stabilize Video Clip**
- **Detect & Split Scene Cuts**
- **Multi-Camera Clip...**
- **Nest into Sequence** (`Ctrl+Shift+N`)

> **J/L-cut split edits:** Hold `Alt` while trimming the edge of a linked video or audio clip to trim only the picture or only the sound independently.

> **Dual-up trim monitor:** Dragging with **Ripple (`B`)**, **Roll (`N`)**, **Slip (`Y`)**, or **Slide (`U`)** automatically switches the preview stage to a side-by-side `OUT | IN` trim monitor showing clip names, handle limits, and exact frame delta.

## Markers

- Press `M` (or click the flag button) to add a marker at the playhead.
- Press `Shift+M` to jump to the next marker, `Ctrl+Shift+M` for the previous marker.
- Choose **Sequence → Delete All Markers** to clear all markers.

## Preview Render Bar for Heavy Sections

When parts of your timeline have many layers or heavy effects:
- Press `Shift+Return` (or use **More → Render Slow Parts**) to pre-render slow sections, or select clips and use **More → Render Selected Clips**. Renders are kept in `%LOCALAPPDATA%\CutPro\CutPro\renders` (hard cap: `2 GB`).
- The bar above the ruler shows unrendered heavy sections and rendered green sections.
- Any edit to a rendered section invalidates it automatically (undoing restores it). **Exports always render freshly from original files.**

## Current Timeline Limits

- No marquee/lasso box selection on the timeline canvas yet (click or multi-select clips individually; marquee selection exists inside the Keyframe Curve Editor).
- No per-track height resizing (`50 px` fixed lane height).
- No on-clip audio volume line or corner fade drag handles (adjust clip gain, pan, and fades in **Inspector → Audio**).
- No undo history panel (use linear `Ctrl+Z` / `Ctrl+Y`).

---

Next: [Preview Window & Dual-Monitor Editing](preview-and-dual-monitor.md)
