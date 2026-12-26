# Timeline Toolbar

[Back to Table of Contents](index.md) | [Timeline & Precision Editing](timeline-and-editing.md)

The timeline toolbar is the row of buttons between the sequence tabs and the time ruler. This page has one entry for every button in it, and one for every action in its **More** menu.

All pictures were taken in CutPro 0.1.0 with the sample project **Coastal Trip**. Its videos and music come from the stock library that is built into CutPro. The orange frames and labels were added for this guide.

**Buttons**

| Tool | Shortcut |
| :-- | :-- |
| [Select & Move Tool](#select-move) | `V` |
| [Ripple Trim Tool](#ripple-trim) | `B` |
| [Rolling Edit Tool](#rolling-edit) | `N` |
| [Slip Source Window Tool](#slip) | `Y` |
| [Slide Clip Tool](#slide) | `U` |
| [Split at Playhead](#split) | `S` or `Ctrl+B` |
| [Delete Selected](#delete) | `Del`. To also close the gap: `Shift+Del` |
| [Duplicate Clip](#duplicate) | `Ctrl+D` |
| [Add Marker at Playhead](#add-marker) | `M` |
| [Camera View](#camera-view) | `Alt+C` |
| [Insert 3s Freeze Frame at Playhead](#freeze-frame) | - |
| [Group Selected Clips / Ungroup Clips](#group-ungroup) | `Ctrl+G` to group, `Ctrl+Shift+G` to ungroup |
| [Nest Selected Clips into Compound Sequence](#nest) | `Ctrl+Shift+N` |
| [Insert Adjustment Layer above V1](#adjustment-layer) | `Ctrl+Alt+A` |
| [Stabilize Selected Video Clip](#stabilize) | - |
| [Auto Detect & Split Scene Cuts](#detect-scenes) | - |
| [Toggle Keyframe Cubic Bezier Curve Editor](#keyframe-curves) | `Shift+K` |
| [More](#more) | - |
| [Linked A/V Selection](#linked-selection) | - |
| [Timeline Snapping](#snapping) | - |
| [Zoom Out Timeline](#zoom-out) | `-` |
| [Zoom Slider](#zoom-slider) | - |
| [Zoom In Timeline](#zoom-in) | `=` |
| [Fit Timeline to Window](#zoom-fit) | - |

**"More" menu**

| Tool | Shortcut |
| :-- | :-- |
| [Freeze Frame (3s)](#menu-freeze-frame) | - |
| [Reverse Clip / Unreverse Clip](#menu-reverse) | - |
| [Add Cross Dissolve](#menu-cross-dissolve) | - |
| [Group Selected Clips](#menu-group) | `Ctrl+G` |
| [Ungroup Clips](#menu-ungroup) | `Ctrl+Shift+G` |
| [Nest into Sequence](#menu-nest) | `Ctrl+Shift+N` |
| [Insert Adjustment Layer](#menu-adjustment-layer) | `Ctrl+Alt+A` |
| [Multi-Camera Clip...](#menu-multicam) | - |
| [Stabilize Selected Clip / Stop Video Stabilization](#menu-stabilize) | - |
| [Auto Detect & Split Scenes / Stop Scene Cut Scan](#menu-detect-scenes) | - |
| [Render Slow Parts / Stop Rendering](#menu-render-slow) | `Shift+Return` |
| [Render Selected Clips](#menu-render-selected) | - |
| [Delete All Renders](#menu-delete-renders) | - |
| [Ripple Delete](#menu-ripple-delete) | `Shift+Del` |

---

## Toolbar buttons

<a id="select-move"></a>

### Select & Move Tool

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Select & Move Tool](screenshots/timeline-toolbar/select-move-closeup.png) | ![Select & Move Tool marked in the full window](screenshots/timeline-toolbar/select-move-location.png) |

**Where to find it:** Timeline toolbar, tool group at the far left, button 1 of 5.

**Shortcut:** `V`

**What it does:** The standard tool. Use it to select clips, to move them, and to trim their edges.

**How to use it:**

1. Click the arrow button or press `V`.
2. Click a clip to select it. A light frame shows the selection.
3. Hold `Shift` or `Ctrl` and click more clips to add or remove them.
4. To move a clip, drag its middle to a new place or track.
5. To trim a clip, drag its left or right edge.
6. For a J-cut or L-cut, hold `Alt` while you drag the edge of a clip with linked sound. Only the picture or only the sound is trimmed.

**Values:**

- No sliders. A move starts after 3 pixels sideways or 6 pixels up or down.
- A clip dropped on another clip replaces the part under it.
- Picture clips stay on picture tracks, and sound clips stay on sound tracks. Any other drop changes nothing.
- A trim with this tool leaves a gap. To close the gap as you trim, use the [Ripple Trim Tool](#ripple-trim).
- A light edge under the pointer can be dragged. A red edge means the recording has no more material.

**Result:** The title was dragged from 0.5 seconds to 5.1 seconds.

Before:

![Select & Move Tool, before](screenshots/timeline-toolbar/select-move-before.png)

After:

![Select & Move Tool, after](screenshots/timeline-toolbar/select-move-after.png)

<a id="ripple-trim"></a>

### Ripple Trim Tool

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Ripple Trim Tool](screenshots/timeline-toolbar/ripple-trim-closeup.png) | ![Ripple Trim Tool marked in the full window](screenshots/timeline-toolbar/ripple-trim-location.png) |

**Where to find it:** Timeline toolbar, tool group at the far left, button 2 of 5.

**Shortcut:** `B`

**What it does:** Makes a clip shorter or longer and moves all later clips with it, so no gap opens.

**How to use it:**

1. Click the button or press `B`.
2. Click the clip to select it.
3. Drag its left or right edge. The preview shows the last picture before the cut (**OUT**) and the first picture after it (**IN**).
4. Let go to finish.

**Values:**

- No sliders. How far you drag sets the length. The preview shows the change in frames and as timecode.
- Tracks with **Sync-Lock** on move along. Locked tracks do not change.

The preview during the drag:

![Ripple Trim Tool: the preview during the drag](screenshots/timeline-toolbar/ripple-trim-during.png)

**Result:** The clip is 1.5 seconds shorter. The two clips after it and their sounds moved left, so there is no gap. The music kept its length.

Before:

![Ripple Trim Tool, before](screenshots/timeline-toolbar/ripple-trim-before.png)

After:

![Ripple Trim Tool, after](screenshots/timeline-toolbar/ripple-trim-after.png)

<a id="rolling-edit"></a>

### Rolling Edit Tool

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Rolling Edit Tool](screenshots/timeline-toolbar/rolling-edit-closeup.png) | ![Rolling Edit Tool marked in the full window](screenshots/timeline-toolbar/rolling-edit-location.png) |

**Where to find it:** Timeline toolbar, tool group at the far left, button 3 of 5.

**Shortcut:** `N`

**What it does:** Moves the cut between two touching clips. One clip gets longer, the other gets shorter, and the total length stays the same.

**How to use it:**

1. Click the button or press `N`.
2. Point at a cut where two clips touch.
3. Drag the cut left or right. The preview shows **OUT** and **IN** side by side.
4. Let go to finish.

**Values:**

- No sliders. The cut can move only as far as both recordings have spare material.
- The tool does nothing at an edge that has no touching clip.

The preview during the drag:

![Rolling Edit Tool: the preview during the drag](screenshots/timeline-toolbar/rolling-edit-during.png)

**Result:** The cut moved from 4 to 5.5 seconds. The first clip is longer, the second is shorter, and nothing else moved.

Before:

![Rolling Edit Tool, before](screenshots/timeline-toolbar/rolling-edit-before.png)

After:

![Rolling Edit Tool, after](screenshots/timeline-toolbar/rolling-edit-after.png)

<a id="slip"></a>

### Slip Source Window Tool

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Slip Source Window Tool](screenshots/timeline-toolbar/slip-closeup.png) | ![Slip Source Window Tool marked in the full window](screenshots/timeline-toolbar/slip-location.png) |

**Where to find it:** Timeline toolbar, tool group at the far left, button 4 of 5.

**Shortcut:** `Y`

**What it does:** Shows a different part of the recording inside the same clip. The clip keeps its place and its length.

**How to use it:**

1. Click the button or press `Y`.
2. Drag inside the clip. Drag left for a later part of the recording, drag right for an earlier part.
3. Watch the new first and last picture in the preview.
4. Let go to finish.

**Values:**

- No sliders. The clip can slip only as far as the recording has spare material before and after the used part.
- Slip does not snap.

The preview during the drag:

![Slip Source Window Tool: the preview during the drag](screenshots/timeline-toolbar/slip-during.png)

**Result:** The clip kept its place and its length. At the same playhead position you now see the confetti, which comes 2.6 seconds later in the recording.

Before:

![Slip Source Window Tool, before](screenshots/timeline-toolbar/slip-before.png)

After:

![Slip Source Window Tool, after](screenshots/timeline-toolbar/slip-after.png)

<a id="slide"></a>

### Slide Clip Tool

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Slide Clip Tool](screenshots/timeline-toolbar/slide-closeup.png) | ![Slide Clip Tool marked in the full window](screenshots/timeline-toolbar/slide-location.png) |

**Where to find it:** Timeline toolbar, tool group at the far left, button 5 of 5.

**Shortcut:** `U`

**What it does:** Moves a clip between its two neighbors. The clip itself does not change. The neighbor on one side gets longer and the other gets shorter.

**How to use it:**

1. Click the button or press `U`.
2. Drag the middle of a clip that has a neighbor on both sides.
3. Watch the preview while you drag.
4. Let go to finish.

**Values:**

- No sliders. The clip can slide only as far as the two neighbors have spare material.

The preview during the drag:

![Slide Clip Tool: the preview during the drag](screenshots/timeline-toolbar/slide-during.png)

**Result:** The clip starts 1.5 seconds later and has the same length. The clip before it is longer, and the clip after it is shorter.

Before:

![Slide Clip Tool, before](screenshots/timeline-toolbar/slide-before.png)

After:

![Slide Clip Tool, after](screenshots/timeline-toolbar/slide-after.png)

<a id="split"></a>

### Split at Playhead

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Split at Playhead](screenshots/timeline-toolbar/split-closeup.png) | ![Split at Playhead marked in the full window](screenshots/timeline-toolbar/split-location.png) |

**Where to find it:** Timeline toolbar, scissors button.

**Shortcut:** `S` or `Ctrl+B`

**What it does:** Cuts a clip in two at the playhead. Nothing is removed.

**How to use it:**

1. Move the playhead to the place for the cut.
2. Click the clip you want to cut.
3. Click the scissors or press `S`.

**Values:**

- No settings, but the selection matters:
- With a clip selected under the playhead, only that clip and its linked sound are cut.
- With nothing selected, every clip under the playhead is cut on all unlocked tracks, also titles and music.

**Result:** The clip became two clips, and the right part is selected. The linked sound was cut at the same place.

Before:

![Split at Playhead, before](screenshots/timeline-toolbar/split-before.png)

After:

![Split at Playhead, after](screenshots/timeline-toolbar/split-after.png)

<a id="delete"></a>

### Delete Selected

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Delete Selected](screenshots/timeline-toolbar/delete-closeup.png) | ![Delete Selected marked in the full window](screenshots/timeline-toolbar/delete-location.png) |

**Where to find it:** Timeline toolbar, trash button.

**Shortcut:** `Del`. To also close the gap: `Shift+Del`

**What it does:** Removes the selected clip and its linked sound, or the selected transition. The empty space stays open.

**How to use it:**

1. Click a clip or a transition.
2. Click the trash button or press `Del`.
3. To close the gap as well, use [Ripple Delete](#menu-ripple-delete).

**Values:**

- No settings. The button is gray when nothing is selected.
- With several clips selected, only the clip you selected last is removed. To remove clips together, [group](#group-ungroup) them first.
- On a track with **Magnetic** on, the gap closes by itself.

**Result:** The clip and its sound are gone. The later clip did not move.

Before:

![Delete Selected, before](screenshots/timeline-toolbar/delete-before.png)

After:

![Delete Selected, after](screenshots/timeline-toolbar/delete-after.png)

<a id="duplicate"></a>

### Duplicate Clip

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Duplicate Clip](screenshots/timeline-toolbar/duplicate-closeup.png) | ![Duplicate Clip marked in the full window](screenshots/timeline-toolbar/duplicate-location.png) |

**Where to find it:** Timeline toolbar, copy button.

**Shortcut:** `Ctrl+D`

**What it does:** Makes a copy of the selected clips and puts it right after them.

**How to use it:**

1. Select one or more clips.
2. Click the copy button or press `Ctrl+D`.

**Values:**

- No settings. If the space after the clip is not free, the copy goes to another track. A new track is made if needed.
- With [Linked A/V Selection](#linked-selection) on, the linked sound is copied too.

**Result:** The copy starts where the title ends, and it is selected.

Before:

![Duplicate Clip, before](screenshots/timeline-toolbar/duplicate-before.png)

After:

![Duplicate Clip, after](screenshots/timeline-toolbar/duplicate-after.png)

<a id="add-marker"></a>

### Add Marker at Playhead

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Add Marker at Playhead](screenshots/timeline-toolbar/add-marker-closeup.png) | ![Add Marker at Playhead marked in the full window](screenshots/timeline-toolbar/add-marker-location.png) |

**Where to find it:** Timeline toolbar, flag button.

**Shortcut:** `M`

**What it does:** Puts a colored flag on the time ruler, for example to remember a beat or a place to fix.

**How to use it:**

1. Move the playhead to the place.
2. Click the flag button or press `M`.
3. Press `Shift+M` for the next marker or `Ctrl+Shift+M` for the previous one.

**Values:**

- The button has no settings. The first marker is blue. New markers use the color you chose last, out of six.
- A frame can hold only one marker.

**Result:** A blue flag stands at 8 seconds. The playhead was then moved to 2 seconds so that you can see the flag.

Before:

![Add Marker at Playhead, before](screenshots/timeline-toolbar/add-marker-before.png)

After:

![Add Marker at Playhead, after](screenshots/timeline-toolbar/add-marker-after.png)

<a id="camera-view"></a>

### Camera View

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Camera View](screenshots/timeline-toolbar/camera-view-closeup.png) | ![Camera View marked in the full window](screenshots/timeline-toolbar/camera-view-location.png) |

**Where to find it:** Timeline toolbar, button with four fields, next to the flag. It shows only when the timeline has a multi-camera clip.

**Shortcut:** `Alt+C`

**What it does:** Shows all cameras of a multi-camera clip next to the finished picture (**PROGRAM**), so that you can cut between them.

**How to use it:**

1. Make a multi-camera clip first. See [Multi-Camera Clip...](#menu-multicam).
2. Put the playhead on that clip.
3. Click the button or press `Alt+C`.
4. Press `1` to `9` to cut to that camera at the playhead.
5. Press `Ctrl+1` to `Ctrl+9` to change the camera of the whole piece under the playhead.
6. Click the button again to close the view.

**Values:**

- **Sound follows**: off by default. When it is on, the sound changes together with the camera.

**Result:** The preview changed from one picture to both cameras on the left and the finished picture on the right.

Before:

![Camera View, before](screenshots/timeline-toolbar/camera-view-before.png)

After:

![Camera View, after](screenshots/timeline-toolbar/camera-view-after.png)

<a id="freeze-frame"></a>

### Insert 3s Freeze Frame at Playhead

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Insert 3s Freeze Frame at Playhead](screenshots/timeline-toolbar/freeze-frame-closeup.png) | ![Insert 3s Freeze Frame at Playhead marked in the full window](screenshots/timeline-toolbar/freeze-frame-location.png) |

**Where to find it:** Timeline toolbar, snowflake button.

**Shortcut:** None by default. You can set one for **Freeze frame** in the keyboard shortcuts window.

**What it does:** Stops the picture at the playhead for 3 seconds, then the clip goes on.

**How to use it:**

1. Move the playhead to the picture you want to hold.
2. If clips lie on top of each other, select the one to freeze.
3. Click the snowflake.

**Values:**

- Length: always 3 seconds with this button.
- The button is gray when no video clip is under the playhead.

**Result:** The clip was cut, and a still clip marked **HOLD** was put between the two parts. All later clips moved 3 seconds. The music was cut too and is silent during the still picture.

Before:

![Insert 3s Freeze Frame at Playhead, before](screenshots/timeline-toolbar/freeze-frame-before.png)

After:

![Insert 3s Freeze Frame at Playhead, after](screenshots/timeline-toolbar/freeze-frame-after.png)

<a id="group-ungroup"></a>

### Group Selected Clips / Ungroup Clips

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Group Selected Clips / Ungroup Clips](screenshots/timeline-toolbar/group-ungroup-closeup.png) | ![Group Selected Clips / Ungroup Clips marked in the full window](screenshots/timeline-toolbar/group-ungroup-location.png) |

**Where to find it:** Timeline toolbar, button with four squares.

**Shortcut:** `Ctrl+G` to group, `Ctrl+Shift+G` to ungroup

**What it does:** Joins clips so that they act as one. Deleting, splitting or duplicating one clip does the same to the whole group. The same button takes a group apart.

**How to use it:**

1. Click the first clip.
2. Hold `Ctrl` and click the other clips.
3. Click the button or press `Ctrl+G`.
4. To take the group apart, click one of its clips and press `Ctrl+Shift+G`.

**Values:**

- No settings. You need two or more clips to group.
- The button can show the ungroup icon while it still says **Group Selected Clips**. This happens when a selected clip has linked sound. Read the tooltip: it always names what the click will do.

**Result:** Both clips now show the group icon in front of their name. A click still puts the light frame on one clip only, but edits go to both.

Before:

![Group Selected Clips / Ungroup Clips, before](screenshots/timeline-toolbar/group-ungroup-before.png)

After:

![Group Selected Clips / Ungroup Clips, after](screenshots/timeline-toolbar/group-ungroup-after.png)

<a id="nest"></a>

### Nest Selected Clips into Compound Sequence

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Nest Selected Clips into Compound Sequence](screenshots/timeline-toolbar/nest-closeup.png) | ![Nest Selected Clips into Compound Sequence marked in the full window](screenshots/timeline-toolbar/nest-location.png) |

**Where to find it:** Timeline toolbar, layers button.

**Shortcut:** `Ctrl+Shift+N`

**What it does:** Packs the selected clips into one clip with its own timeline. This keeps a long timeline tidy and lets you treat many clips as one.

**How to use it:**

1. Select one or more clips.
2. Click the button or press `Ctrl+Shift+N`.
3. Double-click the new clip, or click its tab, to edit what is inside.

**Values:**

- No settings. The new clip is named **Nested Sequence** with a number.
- With [Linked A/V Selection](#linked-selection) on, the linked sound is packed too.

**Result:** Two clips became one purple clip, and its timeline has its own tab at the top.

Before:

![Nest Selected Clips into Compound Sequence, before](screenshots/timeline-toolbar/nest-before.png)

After:

![Nest Selected Clips into Compound Sequence, after](screenshots/timeline-toolbar/nest-after.png)

<a id="adjustment-layer"></a>

### Insert Adjustment Layer above V1

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Insert Adjustment Layer above V1](screenshots/timeline-toolbar/adjustment-layer-closeup.png) | ![Insert Adjustment Layer above V1 marked in the full window](screenshots/timeline-toolbar/adjustment-layer-location.png) |

**Where to find it:** Timeline toolbar, half-filled circle.

**Shortcut:** `Ctrl+Alt+A`

**What it does:** Adds an empty layer above your clips. Colors and effects that you give to this layer change every video track below it.

**How to use it:**

1. Move the playhead to where the layer should start.
2. Click the button or press `Ctrl+Alt+A`.
3. With the new layer selected, set colors or effects in the Inspector on the right.

**Values:**

- Length: 5 seconds.
- The layer goes to the first free video track above V1. If none is free, a new track is made.

**Result:** The new layer lies on V2 and starts at the playhead. The picture does not change until you set a color or an effect.

Before:

![Insert Adjustment Layer above V1, before](screenshots/timeline-toolbar/adjustment-layer-before.png)

After:

![Insert Adjustment Layer above V1, after](screenshots/timeline-toolbar/adjustment-layer-after.png)

<a id="stabilize"></a>

### Stabilize Selected Video Clip

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Stabilize Selected Video Clip](screenshots/timeline-toolbar/stabilize-closeup.png) | ![Stabilize Selected Video Clip marked in the full window](screenshots/timeline-toolbar/stabilize-location.png) |

**Where to find it:** Timeline toolbar, button with a frame and corners.

**Shortcut:** None

**What it does:** Makes a shaky recording calm. CutPro follows the movement and shifts and zooms every picture to balance it.

**How to use it:**

1. Select a video clip.
2. Click the button. The work runs in the background.
3. To stop it, click the button again.
4. To change the result, open **Inspector > FX > Stabilization & Scene Cuts**.

**Values:**

- The button starts with the values from the Inspector:
- **Smoothness**: 0 to 100%, default 50%. Higher is calmer.
- **Max Auto-Crop**: 0 to 35%, default 20%. The most the picture may be zoomed to hide moving borders.
- **Mirror Borders (Zero Zoom)**: off by default. Fills the borders with mirrored picture instead of zooming.

**Result:** Each strip shows the same four moments, 0.2 seconds apart, with a straight line across. Before, the buildings jump up and down against the line. After, they stay almost level.

Before:

![Stabilize Selected Video Clip, before](screenshots/timeline-toolbar/stabilize-before.png)

After:

![Stabilize Selected Video Clip, after](screenshots/timeline-toolbar/stabilize-after.png)

<a id="detect-scenes"></a>

### Auto Detect & Split Scene Cuts

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Auto Detect & Split Scene Cuts](screenshots/timeline-toolbar/detect-scenes-closeup.png) | ![Auto Detect & Split Scene Cuts marked in the full window](screenshots/timeline-toolbar/detect-scenes-location.png) |

**Where to find it:** Timeline toolbar, button with two frames.

**Shortcut:** None

**What it does:** Looks for hard scene changes inside one clip and cuts the clip there.

**How to use it:**

1. Select a video clip that holds several scenes.
2. Click the button.
3. To stop it, click the button again.

**Values:**

- **Scene Cut Threshold** in **Inspector > FX**: 0.10 to 0.75, default 0.30. Lower finds more cuts, higher finds only strong changes.
- Scenes shorter than about a quarter of a second are not cut out.
- With [Linked A/V Selection](#linked-selection) on, the linked sound is cut too.

**Result:** Two scene changes were found, so one clip became three.

Before:

![Auto Detect & Split Scene Cuts, before](screenshots/timeline-toolbar/detect-scenes-before.png)

After:

![Auto Detect & Split Scene Cuts, after](screenshots/timeline-toolbar/detect-scenes-after.png)

<a id="keyframe-curves"></a>

### Toggle Keyframe Cubic Bezier Curve Editor

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Toggle Keyframe Cubic Bezier Curve Editor](screenshots/timeline-toolbar/keyframe-curves-closeup.png) | ![Toggle Keyframe Cubic Bezier Curve Editor marked in the full window](screenshots/timeline-toolbar/keyframe-curves-location.png) |

**Where to find it:** Timeline toolbar, curve button.

**Shortcut:** `Shift+K`

**What it does:** Opens or closes the curve editor next to the timeline. There you see and shape how a value changes over time.

**How to use it:**

1. Select a clip that has keyframes.
2. Click the curve button or press `Shift+K`.
3. In the editor, click the value you want to see, for example **Scale X**.
4. Click the button again to close the editor.

**Values:**

- The button only opens and closes the editor. The tools inside the editor get their own section in this guide.

**Result:** The editor opened on the right. It shows the zoom of the clip: up to 160% in the middle and then down again.

Before:

![Toggle Keyframe Cubic Bezier Curve Editor, before](screenshots/timeline-toolbar/keyframe-curves-before.png)

After:

![Toggle Keyframe Cubic Bezier Curve Editor, after](screenshots/timeline-toolbar/keyframe-curves-after.png)

<a id="more"></a>

### More

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of More](screenshots/timeline-toolbar/more-closeup.png) | ![More marked in the full window](screenshots/timeline-toolbar/more-location.png) |

**Where to find it:** Timeline toolbar, button with three dots.

**Shortcut:** None

**What it does:** Opens a menu with 14 more actions. Each one has its own entry below.

**How to use it:**

1. Select a clip if the action needs one.
2. Click **More**.
3. Click an action. Press `Esc` to close the menu without a change.

**Values:**

- Gray actions cannot be used now, mostly because nothing fitting is selected.

**Result:** The menu is open. Shortcuts are shown on the right side.

Before:

![More, before](screenshots/timeline-toolbar/more-before.png)

After:

![More, after](screenshots/timeline-toolbar/more-after.png)

<a id="linked-selection"></a>

### Linked A/V Selection

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Linked A/V Selection](screenshots/timeline-toolbar/linked-selection-closeup.png) | ![Linked A/V Selection marked in the full window](screenshots/timeline-toolbar/linked-selection-location.png) |

**Where to find it:** Timeline toolbar, chain button on the right.

**Shortcut:** None

**What it does:** Sets if a picture and its linked sound are handled together.

**How to use it:**

1. Click the chain button to turn it off. The icon changes to a broken chain.
2. Do your edit, for example duplicate a clip.
3. Click the button again to turn it back on.

**Values:**

- On by default.
- It affects dragging, [Duplicate](#duplicate), [Nest](#nest) and [scene detection](#detect-scenes).
- It does not affect [Split](#split), [Delete](#delete) and [Freeze Frame](#freeze-frame). They always include the linked sound. To treat picture and sound apart there, use [Ungroup Clips](#menu-ungroup) first.
- `Alt` while dragging does the opposite of this setting for that one drag.

**Result:** The last clip was duplicated both times. With the button on, the sound was copied too. With the button off, only the picture was copied.

On:

![Linked A/V Selection, on](screenshots/timeline-toolbar/linked-selection-before.png)

Off:

![Linked A/V Selection, off](screenshots/timeline-toolbar/linked-selection-after.png)

<a id="snapping"></a>

### Timeline Snapping

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Timeline Snapping](screenshots/timeline-toolbar/snapping-closeup.png) | ![Timeline Snapping marked in the full window](screenshots/timeline-toolbar/snapping-location.png) |

**Where to find it:** Timeline toolbar, magnet button on the right.

**Shortcut:** None by default. You can set one for **Snapping on or off** in the keyboard shortcuts window.

**What it does:** Makes a dragged clip jump to nearby points, so that clips meet exactly.

**How to use it:**

1. Click the magnet to turn snapping on or off.
2. Drag a clip near another clip edge, the playhead or a marker.
3. When it snaps, a thin blue line shows the point.

**Values:**

- On by default.
- A clip snaps within 10 pixels, a trimmed edge within 8 pixels.
- It snaps to the start of the timeline, clip edges, the playhead, markers and beats.

**Result:** The title was dragged to the same place both times. With snapping off it hangs at 4.1 seconds. With snapping on it sits exactly on the cut at 4 seconds. Both pictures were taken during the drag.

Off:

![Timeline Snapping, off](screenshots/timeline-toolbar/snapping-before.png)

On:

![Timeline Snapping, on](screenshots/timeline-toolbar/snapping-after.png)

<a id="zoom-out"></a>

### Zoom Out Timeline

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Zoom Out Timeline](screenshots/timeline-toolbar/zoom-out-closeup.png) | ![Zoom Out Timeline marked in the full window](screenshots/timeline-toolbar/zoom-out-location.png) |

**Where to find it:** Timeline toolbar, minus button on the right.

**Shortcut:** `-`

**What it does:** Shows more time in the same space.

**How to use it:**

1. Click the minus button or press `-`.
2. Repeat until you see enough.

**Values:**

- Each click divides the zoom by 1.35.
- The timeline can show from 10 to 1200 pixels for one second. The default is 85.

**Result:** After two clicks, all clips fit in the window.

Before:

![Zoom Out Timeline, before](screenshots/timeline-toolbar/zoom-out-before.png)

After:

![Zoom Out Timeline, after](screenshots/timeline-toolbar/zoom-out-after.png)

<a id="zoom-slider"></a>

### Zoom Slider

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Zoom Slider](screenshots/timeline-toolbar/zoom-slider-closeup.png) | ![Zoom Slider marked in the full window](screenshots/timeline-toolbar/zoom-slider-location.png) |

**Where to find it:** Timeline toolbar, slider between minus and plus.

**Shortcut:** None. Use `-` and `=` for steps.

**What it does:** Sets the zoom of the timeline in one move.

**How to use it:**

1. Drag the handle left to see more time.
2. Drag it right to see more detail.

**Values:**

- The timeline can show from 10 to 1200 pixels for one second. The default is 85.
- Far to the right you see lines for single frames.

**Result:** The handle was dragged to the right. One second now takes 239 pixels instead of 76, and lines for single frames appear.

Before:

![Zoom Slider, before](screenshots/timeline-toolbar/zoom-slider-before.png)

After:

![Zoom Slider, after](screenshots/timeline-toolbar/zoom-slider-after.png)

<a id="zoom-in"></a>

### Zoom In Timeline

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Zoom In Timeline](screenshots/timeline-toolbar/zoom-in-closeup.png) | ![Zoom In Timeline marked in the full window](screenshots/timeline-toolbar/zoom-in-location.png) |

**Where to find it:** Timeline toolbar, plus button on the right.

**Shortcut:** `=`

**What it does:** Shows less time with more detail, for exact cuts.

**How to use it:**

1. Click the plus button or press `=`.
2. Repeat until you see enough detail.

**Values:**

- Each click multiplies the zoom by 1.35.
- The timeline can show from 10 to 1200 pixels for one second. The default is 85.

**Result:** After two clicks, the clips are wider and easier to work on.

Before:

![Zoom In Timeline, before](screenshots/timeline-toolbar/zoom-in-before.png)

After:

![Zoom In Timeline, after](screenshots/timeline-toolbar/zoom-in-after.png)

<a id="zoom-fit"></a>

### Fit Timeline to Window

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Fit Timeline to Window](screenshots/timeline-toolbar/zoom-fit-closeup.png) | ![Fit Timeline to Window marked in the full window](screenshots/timeline-toolbar/zoom-fit-location.png) |

**Where to find it:** Timeline toolbar, last button on the right.

**Shortcut:** None

**What it does:** Sets the zoom so that the whole project fits in the window, and scrolls to the start.

**How to use it:**

1. Click the button.

**Values:**

- No settings. It leaves a little free space after the last clip.
- It uses 10 to 260 pixels for one second, so a very long project may still need scrolling.

**Result:** Before, only the first 6 seconds were visible. After, the whole project of 16 seconds is visible.

Before:

![Fit Timeline to Window, before](screenshots/timeline-toolbar/zoom-fit-before.png)

After:

![Fit Timeline to Window, after](screenshots/timeline-toolbar/zoom-fit-after.png)

---

## More menu

<a id="menu-freeze-frame"></a>

### Freeze Frame (3s)

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Freeze Frame (3s)](screenshots/timeline-toolbar/menu-freeze-frame-closeup.png) | ![Freeze Frame (3s) marked in the full window](screenshots/timeline-toolbar/menu-freeze-frame-location.png) |

**Where to find it:** Timeline toolbar > **More** > **Freeze Frame (3s)**.

**Shortcut:** None by default

**What it does:** The same action as the [snowflake button](#freeze-frame).

**How to use it:**

1. Move the playhead to the picture you want to hold.
2. Click **More**, then **Freeze Frame (3s)**.

**Values:**

- Length: always 3 seconds.
- Gray when no video clip is under the playhead.

**Result:** The last clip was cut at 13.5 seconds and holds a still picture until 16.5 seconds.

Before:

![Freeze Frame (3s), before](screenshots/timeline-toolbar/menu-freeze-frame-before.png)

After:

![Freeze Frame (3s), after](screenshots/timeline-toolbar/menu-freeze-frame-after.png)

<a id="menu-reverse"></a>

### Reverse Clip / Unreverse Clip

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Reverse Clip / Unreverse Clip](screenshots/timeline-toolbar/menu-reverse-closeup.png) | ![Reverse Clip / Unreverse Clip marked in the full window](screenshots/timeline-toolbar/menu-reverse-location.png) |

**Where to find it:** Timeline toolbar > **More** > **Reverse Clip**.

**Shortcut:** None

**What it does:** Plays the selected clip backwards. For a reversed clip the entry is called **Unreverse Clip**.

**How to use it:**

1. Select a video or sound clip.
2. Click **More**, then **Reverse Clip**.
3. To go back, click **More**, then **Unreverse Clip**.

**Values:**

- No settings. The clip keeps its place and its length.

**Result:** The playhead stayed at 12 seconds. Before, it shows the fireworks from the start of the clip. After, it shows the confetti from the end.

Before:

![Reverse Clip / Unreverse Clip, before](screenshots/timeline-toolbar/menu-reverse-before.png)

After:

![Reverse Clip / Unreverse Clip, after](screenshots/timeline-toolbar/menu-reverse-after.png)

<a id="menu-cross-dissolve"></a>

### Add Cross Dissolve

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Add Cross Dissolve](screenshots/timeline-toolbar/menu-cross-dissolve-closeup.png) | ![Add Cross Dissolve marked in the full window](screenshots/timeline-toolbar/menu-cross-dissolve-location.png) |

**Where to find it:** Timeline toolbar > **More** > **Add Cross Dissolve**.

**Shortcut:** None

**What it does:** Blends one clip softly into the next.

**How to use it:**

1. Select a clip that touches another clip.
2. Move the playhead near the cut you want. The cut closest to the playhead is used.
3. Click **More**, then **Add Cross Dissolve**.
4. Change it in the Inspector, which now shows **Transition**.

**Values:**

- Length: starts at 0.50 seconds. The Inspector shows how long it can be for your clips.
- **Cut Alignment**: **End at Cut**, **Center** (default) or **Start at Cut**.
- A clip with no touching neighbor gets the blend at its own start or end, whichever is closer to the playhead.

**Result:** At the cut you now see both pictures at once: the sea and the mountains. A small blue sign marks the transition on the timeline.

Before:

![Add Cross Dissolve, before](screenshots/timeline-toolbar/menu-cross-dissolve-before.png)

After:

![Add Cross Dissolve, after](screenshots/timeline-toolbar/menu-cross-dissolve-after.png)

<a id="menu-group"></a>

### Group Selected Clips

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Group Selected Clips](screenshots/timeline-toolbar/menu-group-closeup.png) | ![Group Selected Clips marked in the full window](screenshots/timeline-toolbar/menu-group-location.png) |

**Where to find it:** Timeline toolbar > **More** > **Group Selected Clips**.

**Shortcut:** `Ctrl+G`

**What it does:** The same action as the [group button](#group-ungroup). The menu entry always groups and never ungroups.

**How to use it:**

1. Click one clip, then hold `Ctrl` and click another.
2. Click **More**, then **Group Selected Clips**.

**Values:**

- No settings. Gray when fewer than two clips are selected or when they already are one group.

**Result:** Both clips and their sounds now show the group icon instead of the chain.

Before:

![Group Selected Clips, before](screenshots/timeline-toolbar/menu-group-before.png)

After:

![Group Selected Clips, after](screenshots/timeline-toolbar/menu-group-after.png)

<a id="menu-ungroup"></a>

### Ungroup Clips

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Ungroup Clips](screenshots/timeline-toolbar/menu-ungroup-closeup.png) | ![Ungroup Clips marked in the full window](screenshots/timeline-toolbar/menu-ungroup-location.png) |

**Where to find it:** Timeline toolbar > **More** > **Ungroup Clips**.

**Shortcut:** `Ctrl+Shift+G`

**What it does:** Takes a group apart. It also separates a picture from its linked sound.

**How to use it:**

1. Click a clip of the group, or a clip with a chain icon.
2. Click **More**, then **Ungroup Clips**.

**Values:**

- No settings. Gray when the selected clip is not grouped or linked.

**Result:** The chain icon is gone. The sound clip was then deleted to show that the picture now stays.

Before:

![Ungroup Clips, before](screenshots/timeline-toolbar/menu-ungroup-before.png)

After:

![Ungroup Clips, after](screenshots/timeline-toolbar/menu-ungroup-after.png)

<a id="menu-nest"></a>

### Nest into Sequence

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Nest into Sequence](screenshots/timeline-toolbar/menu-nest-closeup.png) | ![Nest into Sequence marked in the full window](screenshots/timeline-toolbar/menu-nest-location.png) |

**Where to find it:** Timeline toolbar > **More** > **Nest into Sequence**.

**Shortcut:** `Ctrl+Shift+N`

**What it does:** The same action as the [nest button](#nest).

**How to use it:**

1. Select the clips.
2. Click **More**, then **Nest into Sequence**.

**Values:**

- No settings. Gray when nothing is selected.

**Result:** The title and the clip below it became one clip. The title track is empty now, because the title moved into the nested sequence.

Before:

![Nest into Sequence, before](screenshots/timeline-toolbar/menu-nest-before.png)

After:

![Nest into Sequence, after](screenshots/timeline-toolbar/menu-nest-after.png)

<a id="menu-adjustment-layer"></a>

### Insert Adjustment Layer

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Insert Adjustment Layer](screenshots/timeline-toolbar/menu-adjustment-layer-closeup.png) | ![Insert Adjustment Layer marked in the full window](screenshots/timeline-toolbar/menu-adjustment-layer-location.png) |

**Where to find it:** Timeline toolbar > **More** > **Insert Adjustment Layer**.

**Shortcut:** `Ctrl+Alt+A`

**What it does:** The same action as the [adjustment layer button](#adjustment-layer).

**How to use it:**

1. Move the playhead to where the layer should start.
2. Click **More**, then **Insert Adjustment Layer**.

**Values:**

- Length: 5 seconds.

**Result:** The title was in the way on V2, so CutPro made a new track, **V3 Adjustment**, for the layer.

Before:

![Insert Adjustment Layer, before](screenshots/timeline-toolbar/menu-adjustment-layer-before.png)

After:

![Insert Adjustment Layer, after](screenshots/timeline-toolbar/menu-adjustment-layer-after.png)

<a id="menu-multicam"></a>

### Multi-Camera Clip...

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Multi-Camera Clip...](screenshots/timeline-toolbar/menu-multicam-closeup.png) | ![Multi-Camera Clip... marked in the full window](screenshots/timeline-toolbar/menu-multicam-location.png) |

**Where to find it:** Timeline toolbar > **More** > **Multi-Camera Clip...**.

**Shortcut:** None

**What it does:** Joins several recordings of the same event into one clip. You can then cut between the cameras in [Camera View](#camera-view).

**How to use it:**

1. Import the recordings into the project.
2. Move the playhead to where the clip should start.
3. Click **More**, then **Multi-Camera Clip...**.
4. Turn on the switch of each camera.
5. Choose the recording that gives the sound.
6. Choose how to line up the recordings, then click **Create**.

**Values:**

- **By their sound** (default): finds the moment that all microphones hear. The cameras can start at different times.
- **Same start**: lines up the first pictures of all recordings.
- **As on the timeline**: shown only when the recordings are already selected on the timeline. Keeps their places.
- **Plays this sound / Use this sound**: chooses the recording you will hear.

The window with two cameras chosen:

![Multi-Camera Clip...: the window with two cameras chosen](screenshots/timeline-toolbar/menu-multicam-during.png)

**Result:** The new clip starts at the playhead and has the sign **MULTICAM**. Camera View opened by itself.

Before:

![Multi-Camera Clip..., before](screenshots/timeline-toolbar/menu-multicam-before.png)

After:

![Multi-Camera Clip..., after](screenshots/timeline-toolbar/menu-multicam-after.png)

<a id="menu-stabilize"></a>

### Stabilize Selected Clip / Stop Video Stabilization

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Stabilize Selected Clip / Stop Video Stabilization](screenshots/timeline-toolbar/menu-stabilize-closeup.png) | ![Stabilize Selected Clip / Stop Video Stabilization marked in the full window](screenshots/timeline-toolbar/menu-stabilize-location.png) |

**Where to find it:** Timeline toolbar > **More** > **Stabilize Selected Clip**.

**Shortcut:** None

**What it does:** The same action as the [stabilize button](#stabilize). While it works, the entry is called **Stop Video Stabilization**.

**How to use it:**

1. Select a video clip.
2. Click **More**, then **Stabilize Selected Clip**.

**Values:**

- **Smoothness** 50%, **Max Auto-Crop** 20% and **Mirror Borders** off are the defaults. Change them in **Inspector > FX**. See [Stabilize](#stabilize).

**Result:** The Inspector on the right now has the stabilization switch on and shows **Re-Analyze Shake**. The picture is zoomed in a little.

Before:

![Stabilize Selected Clip / Stop Video Stabilization, before](screenshots/timeline-toolbar/menu-stabilize-before.png)

After:

![Stabilize Selected Clip / Stop Video Stabilization, after](screenshots/timeline-toolbar/menu-stabilize-after.png)

<a id="menu-detect-scenes"></a>

### Auto Detect & Split Scenes / Stop Scene Cut Scan

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Auto Detect & Split Scenes / Stop Scene Cut Scan](screenshots/timeline-toolbar/menu-detect-scenes-closeup.png) | ![Auto Detect & Split Scenes / Stop Scene Cut Scan marked in the full window](screenshots/timeline-toolbar/menu-detect-scenes-location.png) |

**Where to find it:** Timeline toolbar > **More** > **Auto Detect & Split Scenes**.

**Shortcut:** None

**What it does:** The same action as the [scene button](#detect-scenes). While it works, the entry is called **Stop Scene Cut Scan**.

**How to use it:**

1. Select a clip that holds several scenes.
2. Click **More**, then **Auto Detect & Split Scenes**.

**Values:**

- **Scene Cut Threshold** in **Inspector > FX**: 0.10 to 0.75, default 0.30.

**Result:** All four scenes of this 10-second recording were found. The sound was cut at the same places.

Before:

![Auto Detect & Split Scenes / Stop Scene Cut Scan, before](screenshots/timeline-toolbar/menu-detect-scenes-before.png)

After:

![Auto Detect & Split Scenes / Stop Scene Cut Scan, after](screenshots/timeline-toolbar/menu-detect-scenes-after.png)

<a id="menu-render-slow"></a>

### Render Slow Parts / Stop Rendering

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Render Slow Parts / Stop Rendering](screenshots/timeline-toolbar/menu-render-slow-closeup.png) | ![Render Slow Parts / Stop Rendering marked in the full window](screenshots/timeline-toolbar/menu-render-slow-location.png) |

**Where to find it:** Timeline toolbar > **More** > **Render Slow Parts**.

**Shortcut:** `Shift+Return`

**What it does:** Prepares parts that are too heavy to play smoothly, such as many videos on top of each other. The export does not use these files. It always starts from your original files.

**How to use it:**

1. Look at the thin bar above the time ruler. Orange marks a slow part.
2. Click **More**, then **Render Slow Parts**.
3. Wait until the bar is green. To stop, click **More**, then **Stop Rendering**.

**Values:**

- No settings. Gray when there is no slow part.
- Rendering waits while you play the video or export.
- An edit inside a rendered part makes the render invalid. Undo brings it back.

**Result:** Four videos play at once from 4 to 8 seconds. The bar changed from orange to green. The picture itself stays the same.

Before:

![Render Slow Parts / Stop Rendering, before](screenshots/timeline-toolbar/menu-render-slow-before.png)

After:

![Render Slow Parts / Stop Rendering, after](screenshots/timeline-toolbar/menu-render-slow-after.png)

<a id="menu-render-selected"></a>

### Render Selected Clips

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Render Selected Clips](screenshots/timeline-toolbar/menu-render-selected-closeup.png) | ![Render Selected Clips marked in the full window](screenshots/timeline-toolbar/menu-render-selected-location.png) |

**Where to find it:** Timeline toolbar > **More** > **Render Selected Clips**.

**Shortcut:** None by default. You can set one for **Render the selected clips** in the keyboard shortcuts window.

**What it does:** Prepares the selected clips for smooth playing, also when they have no orange bar.

**How to use it:**

1. Select one or more video clips.
2. Click **More**, then **Render Selected Clips**.

**Values:**

- No settings. Gray when nothing is selected or when a render is running.

**Result:** A green bar now lies above the selected clip.

Before:

![Render Selected Clips, before](screenshots/timeline-toolbar/menu-render-selected-before.png)

After:

![Render Selected Clips, after](screenshots/timeline-toolbar/menu-render-selected-after.png)

<a id="menu-delete-renders"></a>

### Delete All Renders

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Delete All Renders](screenshots/timeline-toolbar/menu-delete-renders-closeup.png) | ![Delete All Renders marked in the full window](screenshots/timeline-toolbar/menu-delete-renders-location.png) |

**Where to find it:** Timeline toolbar > **More** > **Delete All Renders**.

**Shortcut:** None

**What it does:** Deletes the prepared files to free disk space. Your clips and your original files stay.

**How to use it:**

1. Click **More**, then **Delete All Renders**.

**Values:**

- No settings, and CutPro does not ask first. Gray when there are no renders.

**Result:** The green bar is gone. The timeline did not change.

Before:

![Delete All Renders, before](screenshots/timeline-toolbar/menu-delete-renders-before.png)

After:

![Delete All Renders, after](screenshots/timeline-toolbar/menu-delete-renders-after.png)

<a id="menu-ripple-delete"></a>

### Ripple Delete

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Ripple Delete](screenshots/timeline-toolbar/menu-ripple-delete-closeup.png) | ![Ripple Delete marked in the full window](screenshots/timeline-toolbar/menu-ripple-delete-location.png) |

**Where to find it:** Timeline toolbar > **More** > **Ripple Delete**.

**Shortcut:** `Shift+Del`

**What it does:** Removes the selected clip and closes the gap.

**How to use it:**

1. Click a clip.
2. Click **More**, then **Ripple Delete**.

**Values:**

- No settings. As with [Delete](#delete), only the clip you selected last is removed.
- A single music clip that runs under the whole project is not cut.

**Result:** The clip is gone and the last clip moved left. The music kept its length, so it is now longer than the video.

Before:

![Ripple Delete, before](screenshots/timeline-toolbar/menu-ripple-delete-before.png)

After:

![Ripple Delete, after](screenshots/timeline-toolbar/menu-ripple-delete-after.png)

---

Back to [Timeline & Precision Editing](timeline-and-editing.md).
