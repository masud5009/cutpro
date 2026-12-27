# Timeline Tabs, Tracks, Clips and Markers

[Back to Table of Contents](index.md) | [Timeline & Precision Editing](timeline-and-editing.md) | [Timeline Toolbar](timeline-toolbar.md)

This page has one entry for every control in the timeline panel outside the toolbar: the tabs, the track headers, the ruler, the clips, the right-click menu and the markers. The buttons between the tabs and the ruler are in [Timeline Toolbar](timeline-toolbar.md).

All pictures were taken in CutPro 0.1.0 with the sample project **Coastal Trip**. Its videos and music come from the stock library that is built into CutPro. The orange frames and labels were added for this guide.

**[Sequence tabs](#sequence-tabs)**

| Control | Shortcut |
| :-- | :-- |
| [Sequence tab](#sequence-tab) | - |
| [Rename field](#rename-sequence) | - |
| [Close Sequence Tab](#close-tab) | - |
| [Create New Empty Sequence](#new-sequence) | - |
| [Open Sequence...](#open-sequence) | - |
| [Delete Active Sequence](#delete-sequence) | - |

**[Player controls and render status](#player-controls-and-render-status)**

| Control | Shortcut |
| :-- | :-- |
| [Previous Frame](#previous-frame) | `Left Arrow` |
| [Play / Pause](#play-pause) | `Space` |
| [Next Frame](#next-frame) | `Right Arrow` |
| [Mute Audio / Unmute Audio](#mute-audio) | - |
| [Dock Preview](#dock-preview) | `Alt+P` |
| [Stop Rendering](#stop-rendering) | - |

**[Track headers](#track-headers)**

| Control | Shortcut |
| :-- | :-- |
| [Scroll through the tracks](#scroll-tracks) | - |
| [Track target](#track-target) | - |
| [Hide Track](#hide-track) | - |
| [Mute Track](#mute-track) | - |
| [Solo (S)](#solo-track) | - |
| [Lock Track](#lock-track) | - |
| [Sync-Lock Track](#sync-lock) | - |
| [Magnetic Track](#magnetic-track) | - |

**[Ruler, tracks and clips](#ruler-tracks-and-clips)**

| Control | Shortcut |
| :-- | :-- |
| [Scroll through time](#scroll-time) | `Shift` + mouse wheel |
| [Time ruler](#time-ruler) | - |
| [Empty place on a track](#empty-lane) | - |
| [Empty template slot](#template-slot) | - |
| [Clip](#clip) | - |
| [Left edge of a clip](#left-edge) | - |
| [Right edge of a clip](#right-edge) | - |
| [Keyframe on a clip](#keyframe-dot) | - |
| [Transition](#transition-sign) | - |
| [Cover sign](#cover-sign) | - |
| [Playhead](#playhead) | `Left Arrow` and `Right Arrow` move it by one frame |

**[Clip right-click menu](#clip-right-click-menu)**

| Control | Shortcut |
| :-- | :-- |
| [Split at Playhead](#clip-split) | `S` or `Ctrl+B` |
| [Duplicate](#clip-duplicate) | `Ctrl+D` |
| [Copy](#clip-copy) | `Ctrl+C` |
| [Copy Attributes](#copy-attributes) | `Ctrl+Alt+C` |
| [Paste Attributes...](#paste-attributes) | `Ctrl+Alt+V` |
| [Replace Clip...](#replace-clip) | `Ctrl+R` |
| [Delete](#clip-delete) | `Del` |
| [Ripple Delete](#clip-ripple-delete) | `Shift+Del` |
| [Detach Audio](#detach-audio) | - |
| [Merge Audio Clips](#merge-audio) | - |
| [Stabilize Video Clip](#clip-stabilize) | - |
| [Detect & Split Scene Cuts](#clip-detect-scenes) | - |
| [Multi-Camera Clip...](#clip-multicam) | - |
| [Nest into Sequence](#clip-nest) | `Ctrl+Shift+N` |

**[Markers](#markers)**

| Control | Shortcut |
| :-- | :-- |
| [Marker](#marker) | - |
| [Marker editor](#marker-editor) | - |
| [Marker name](#marker-name) | - |
| [Note](#marker-note) | - |
| [Marker colors](#marker-colors) | - |
| [Delete marker](#delete-marker) | - |

**[Size of the timeline](#size-of-the-timeline)**

| Control | Shortcut |
| :-- | :-- |
| [Timeline height](#timeline-height) | - |

---

## Sequence tabs

A sequence is one timeline. A project can hold several, for example the full video and a short teaser. Every open sequence has a tab above the timeline toolbar. The text at the right end of this row tells you what CutPro did last.

<a id="sequence-tab"></a>

### Sequence tab

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Sequence tab](screenshots/timeline-tracks-and-clips/sequence-tab-closeup.png) | ![Sequence tab marked in the full window](screenshots/timeline-tracks-and-clips/sequence-tab-location.png) |

**Where to find it:** Tab row above the timeline toolbar, at the left.

**Shortcut:** None

**What it does:** Opens a sequence. The timeline, the preview and the Inspector then show that sequence.

**How to use it:**

1. Click the name of a sequence.

**Values:**

- No settings. The open sequence has a light name on a lighter tab.
- A sequence that is used as a clip in another one has a small nest icon.
- To change the name, double-click the tab. See [Rename field](#rename-sequence).

**Result:** The timeline now shows **Teaser** with its own clips. **Main Sequence** did not change.

Before:

![Sequence tab, before](screenshots/timeline-tracks-and-clips/sequence-tab-before.png)

After:

![Sequence tab, after](screenshots/timeline-tracks-and-clips/sequence-tab-after.png)

<a id="rename-sequence"></a>

### Rename field

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Rename field](screenshots/timeline-tracks-and-clips/rename-sequence-closeup.png) | ![Rename field marked in the full window](screenshots/timeline-tracks-and-clips/rename-sequence-location.png) |

**Where to find it:** Tab row above the timeline toolbar, double-click the name of a tab.

**Shortcut:** None

**What it does:** Changes the name of a sequence.

**How to use it:**

1. Double-click the name of the sequence.
2. Type the new name.
3. Press `Enter`.

**Values:**

- Any text. An empty name is not accepted, and the old name stays.
- You can take the new name back with `Ctrl+Z`.
- Known problem in CutPro 0.1.0: the text field can stay open after `Enter`, although the name is saved. Click in the field and press `Enter` again to close it.

While you type:

![Rename field: while you type](screenshots/timeline-tracks-and-clips/rename-sequence-during.png)

**Result:** The sequence **Teaser** is now called **Short Version**.

Before:

![Rename field, before](screenshots/timeline-tracks-and-clips/rename-sequence-before.png)

After:

![Rename field, after](screenshots/timeline-tracks-and-clips/rename-sequence-after.png)

<a id="close-tab"></a>

### Close Sequence Tab

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Close Sequence Tab](screenshots/timeline-tracks-and-clips/close-tab-closeup.png) | ![Close Sequence Tab marked in the full window](screenshots/timeline-tracks-and-clips/close-tab-location.png) |

**Where to find it:** Tab row above the timeline toolbar, the small **x** next to a name.

**Shortcut:** None

**What it does:** Closes a tab. The sequence stays in the project.

**How to use it:**

1. Click the **x** on the tab.
2. To open the sequence again, use [Open Sequence...](#open-sequence).

**Values:**

- No settings. The last open tab cannot be closed.

**Result:** The tab is gone. The list **Open Sequence...** appeared, because the project still has the sequence.

Before:

![Close Sequence Tab, before](screenshots/timeline-tracks-and-clips/close-tab-before.png)

After:

![Close Sequence Tab, after](screenshots/timeline-tracks-and-clips/close-tab-after.png)

<a id="new-sequence"></a>

### Create New Empty Sequence

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Create New Empty Sequence](screenshots/timeline-tracks-and-clips/new-sequence-closeup.png) | ![Create New Empty Sequence marked in the full window](screenshots/timeline-tracks-and-clips/new-sequence-location.png) |

**Where to find it:** Tab row above the timeline toolbar, the **+** button after the last tab.

**Shortcut:** None

**What it does:** Adds an empty sequence to the project and opens it.

**How to use it:**

1. Click **+**.
2. Double-click the new tab if you want another name.

**Values:**

- The new sequence takes the picture size, the frame rate and the sound rate of the sequence that was open.
- It starts with four tracks: V2, V1, A1 and A2.
- Its name is **Sequence** and a number. You can take the step back with `Ctrl+Z`.

**Result:** **Sequence 3** is open. It is empty, so the preview is black.

Before:

![Create New Empty Sequence, before](screenshots/timeline-tracks-and-clips/new-sequence-before.png)

After:

![Create New Empty Sequence, after](screenshots/timeline-tracks-and-clips/new-sequence-after.png)

<a id="open-sequence"></a>

### Open Sequence...

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Open Sequence...](screenshots/timeline-tracks-and-clips/open-sequence-closeup.png) | ![Open Sequence... marked in the full window](screenshots/timeline-tracks-and-clips/open-sequence-location.png) |

**Where to find it:** Tab row above the timeline toolbar, the list after the **+** button. It shows only when at least one sequence has no tab.

**Shortcut:** None

**What it does:** Opens a sequence whose tab was closed.

**How to use it:**

1. Click **Open Sequence...**.
2. Click the name of the sequence.

**Values:**

- The list holds all sequences of the project. A click on one that already has a tab opens that tab.

The open list:

![Open Sequence...: the open list](screenshots/timeline-tracks-and-clips/open-sequence-during.png)

**Result:** **Teaser** has a tab again and is open.

Before:

![Open Sequence..., before](screenshots/timeline-tracks-and-clips/open-sequence-before.png)

After:

![Open Sequence..., after](screenshots/timeline-tracks-and-clips/open-sequence-after.png)

<a id="delete-sequence"></a>

### Delete Active Sequence

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Delete Active Sequence](screenshots/timeline-tracks-and-clips/delete-sequence-closeup.png) | ![Delete Active Sequence marked in the full window](screenshots/timeline-tracks-and-clips/delete-sequence-location.png) |

**Where to find it:** Tab row above the timeline toolbar, the trash button at the right end. It shows only when the project has more than one sequence.

**Shortcut:** None

**What it does:** Deletes the open sequence from the project. Your media files stay.

**How to use it:**

1. Open the sequence that you want to delete.
2. Check the name on the light tab. CutPro does not ask first.
3. Click the trash button.

**Values:**

- No settings. A sequence that is used as a clip in another sequence cannot be deleted.
- `Ctrl+Z` brings the sequence back.

**Result:** **Teaser** is gone and **Main Sequence** is open.

Before:

![Delete Active Sequence, before](screenshots/timeline-tracks-and-clips/delete-sequence-before.png)

After:

![Delete Active Sequence, after](screenshots/timeline-tracks-and-clips/delete-sequence-after.png)

---

## Player controls and render status

The player controls show in the tab row only while the preview is in its own window. To move the preview to its own window, press `Alt+P`. The render status shows only while CutPro renders.

<a id="previous-frame"></a>

### Previous Frame

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Previous Frame](screenshots/timeline-tracks-and-clips/previous-frame-closeup.png) | ![Previous Frame marked in the full window](screenshots/timeline-tracks-and-clips/previous-frame-location.png) |

**Where to find it:** Move the preview to its own window with `Alt+P`. Then: tab row above the timeline toolbar, first button after the time.

**Shortcut:** `Left Arrow`

**What it does:** Moves the playhead one frame back.

**How to use it:**

1. Click the button once for each frame.

**Values:**

- One click is exactly one frame. The blue time to the left shows hours, minutes, seconds and frames.

**Result:** The time went from 00:00:01:00 to 00:00:00:29. This project has 30 frames per second.

Before:

![Previous Frame, before](screenshots/timeline-tracks-and-clips/previous-frame-before.png)

After:

![Previous Frame, after](screenshots/timeline-tracks-and-clips/previous-frame-after.png)

<a id="play-pause"></a>

### Play / Pause

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Play / Pause](screenshots/timeline-tracks-and-clips/play-pause-closeup.png) | ![Play / Pause marked in the full window](screenshots/timeline-tracks-and-clips/play-pause-location.png) |

**Where to find it:** Move the preview to its own window with `Alt+P`. Then: tab row above the timeline toolbar, second button after the time.

**Shortcut:** `Space`

**What it does:** Starts and stops playing.

**How to use it:**

1. Move the playhead to the start point.
2. Click the button. The video plays in the preview window.
3. Click it again to stop.

**Values:**

- No settings. The icon shows two bars while the video plays.

**Result:** The video is playing. The playhead moved on, and the button shows the pause icon.

Before:

![Play / Pause, before](screenshots/timeline-tracks-and-clips/play-pause-before.png)

While it plays:

![Play / Pause, while it plays](screenshots/timeline-tracks-and-clips/play-pause-after.png)

<a id="next-frame"></a>

### Next Frame

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Next Frame](screenshots/timeline-tracks-and-clips/next-frame-closeup.png) | ![Next Frame marked in the full window](screenshots/timeline-tracks-and-clips/next-frame-location.png) |

**Where to find it:** Move the preview to its own window with `Alt+P`. Then: tab row above the timeline toolbar, third button after the time.

**Shortcut:** `Right Arrow`

**What it does:** Moves the playhead one frame forward.

**How to use it:**

1. Click the button once for each frame.

**Values:**

- One click is exactly one frame.

**Result:** The time went from 00:00:02:00 to 00:00:02:01.

Before:

![Next Frame, before](screenshots/timeline-tracks-and-clips/next-frame-before.png)

After:

![Next Frame, after](screenshots/timeline-tracks-and-clips/next-frame-after.png)

<a id="mute-audio"></a>

### Mute Audio / Unmute Audio

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Mute Audio / Unmute Audio](screenshots/timeline-tracks-and-clips/mute-audio-closeup.png) | ![Mute Audio / Unmute Audio marked in the full window](screenshots/timeline-tracks-and-clips/mute-audio-location.png) |

**Where to find it:** Move the preview to its own window with `Alt+P`. Then: tab row above the timeline toolbar, the speaker button.

**Shortcut:** None

**What it does:** Turns the sound of the player off and on. It does not change the project.

**How to use it:**

1. Click the speaker button to turn the sound off.
2. Click it again to turn the sound on.

**Values:**

- Two states: on (default) or off. The button is red while the sound is off.
- To silence only one track, use [Mute Track](#mute-track).

**Result:** The button is red and the sound of the player is off.

Before:

![Mute Audio / Unmute Audio, before](screenshots/timeline-tracks-and-clips/mute-audio-before.png)

After:

![Mute Audio / Unmute Audio, after](screenshots/timeline-tracks-and-clips/mute-audio-after.png)

<a id="dock-preview"></a>

### Dock Preview

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Dock Preview](screenshots/timeline-tracks-and-clips/dock-preview-closeup.png) | ![Dock Preview marked in the full window](screenshots/timeline-tracks-and-clips/dock-preview-location.png) |

**Where to find it:** Move the preview to its own window with `Alt+P`. Then: tab row above the timeline toolbar, the button with the text **Dock Preview**.

**Shortcut:** `Alt+P`

**What it does:** Brings the preview back into the main window.

**How to use it:**

1. Click **Dock Preview**.

**Values:**

- No settings. The player controls leave the tab row, because the docked preview has its own.

**Result:** The preview is back above the timeline.

Before:

![Dock Preview, before](screenshots/timeline-tracks-and-clips/dock-preview-before.png)

After:

![Dock Preview, after](screenshots/timeline-tracks-and-clips/dock-preview-after.png)

<a id="stop-rendering"></a>

### Stop Rendering

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Stop Rendering](screenshots/timeline-tracks-and-clips/stop-rendering-closeup.png) | ![Stop Rendering marked in the full window](screenshots/timeline-tracks-and-clips/stop-rendering-location.png) |

**Where to find it:** Tab row above the timeline toolbar, the small **x** next to the green progress bar. It shows only while CutPro renders.

**Shortcut:** None

**What it does:** Stops the preparation of slow parts. You start it with [Render Slow Parts](timeline-toolbar.md#menu-render-slow).

**How to use it:**

1. Click the **x** next to the progress bar.

**Values:**

- No settings. Parts that are finished stay ready. Start the render again to do the rest.

**Result:** The progress bar is gone. The finished parts are still green, and the others are orange again.

Before:

![Stop Rendering, before](screenshots/timeline-tracks-and-clips/stop-rendering-before.png)

After:

![Stop Rendering, after](screenshots/timeline-tracks-and-clips/stop-rendering-after.png)

---

## Track headers

Each track has a header on the left with its name and its small buttons. The tracks from top to bottom are the layers of the picture: a higher picture track covers the ones below it.

<a id="scroll-tracks"></a>

### Scroll through the tracks

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Scroll through the tracks](screenshots/timeline-tracks-and-clips/scroll-tracks-closeup.png) | ![Scroll through the tracks marked in the full window](screenshots/timeline-tracks-and-clips/scroll-tracks-location.png) |

**Where to find it:** Timeline, point at the track headers or at the tracks. There is also a scroll bar at the right edge.

**Shortcut:** None

**What it does:** Shows tracks that do not fit in the panel.

**How to use it:**

1. Point at the track headers.
2. Turn the mouse wheel. You can also drag the bar at the right edge.

**Values:**

- Works only when the project has more tracks than fit. The time ruler stays in place.
- To see more tracks at once, make the timeline higher. See [Timeline height](#timeline-height).

**Result:** The panel first showed the upper tracks **V4** to **V1**. After scrolling it shows the lower ones, down to **Music**.

Before:

![Scroll through the tracks, before](screenshots/timeline-tracks-and-clips/scroll-tracks-before.png)

After:

![Scroll through the tracks, after](screenshots/timeline-tracks-and-clips/scroll-tracks-after.png)

<a id="track-target"></a>

### Track target

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Track target](screenshots/timeline-tracks-and-clips/track-target-closeup.png) | ![Track target marked in the full window](screenshots/timeline-tracks-and-clips/track-target-location.png) |

**Where to find it:** Timeline, track header on the left, the round target button at the top right of the header.

**Shortcut:** None

**What it does:** Chooses the track that gets the clip when you use **Insert** or **Overwrite** in the Source monitor.

**How to use it:**

1. Click the target button of the track that should get the clip. The button turns blue.
2. Use **Insert** or **Overwrite** in the Source monitor.

**Values:**

- One picture track and one sound track can be marked.
- Click a marked button to turn it off. The Source monitor then leaves out the picture or the sound.
- Caption tracks do not have this button. The choice is not an edit, so `Ctrl+Z` does not change it.

**Result:** The same recording was inserted twice. First **V1** was marked, then **V2**. The picture went to the marked track each time.

With V1 marked:

![Track target, with V1 marked](screenshots/timeline-tracks-and-clips/track-target-before.png)

With V2 marked:

![Track target, with V2 marked](screenshots/timeline-tracks-and-clips/track-target-after.png)

<a id="hide-track"></a>

### Hide Track

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Hide Track](screenshots/timeline-tracks-and-clips/hide-track-closeup.png) | ![Hide Track marked in the full window](screenshots/timeline-tracks-and-clips/hide-track-location.png) |

**Where to find it:** Timeline, track header on the left, the eye button on picture tracks.

**Shortcut:** None

**What it does:** Hides a picture track in the preview and in the export.

**How to use it:**

1. Click the eye button.
2. Click it again to show the track.

**Values:**

- Two states: shown (default) or hidden. The button is red while the track is hidden.

**Result:** The title track is hidden, so the title is gone from the picture. The clip is still on the timeline.

Before:

![Hide Track, before](screenshots/timeline-tracks-and-clips/hide-track-before.png)

After:

![Hide Track, after](screenshots/timeline-tracks-and-clips/hide-track-after.png)

<a id="mute-track"></a>

### Mute Track

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Mute Track](screenshots/timeline-tracks-and-clips/mute-track-closeup.png) | ![Mute Track marked in the full window](screenshots/timeline-tracks-and-clips/mute-track-location.png) |

**Where to find it:** Timeline, track header on the left, the speaker button on sound tracks.

**Shortcut:** None

**What it does:** Turns off the sound of one track.

**How to use it:**

1. Click the speaker button.
2. Click it again to turn the sound on.

**Values:**

- Two states: on (default) or off. The button is red while the track is off.

**Result:** The button of the **Music** track is red. The clips on the track did not change.

Before:

![Mute Track, before](screenshots/timeline-tracks-and-clips/mute-track-before.png)

After:

![Mute Track, after](screenshots/timeline-tracks-and-clips/mute-track-after.png)

<a id="solo-track"></a>

### Solo (S)

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Solo (S)](screenshots/timeline-tracks-and-clips/solo-track-closeup.png) | ![Solo (S) marked in the full window](screenshots/timeline-tracks-and-clips/solo-track-location.png) |

**Where to find it:** Timeline, track header on the left, the **S** button on sound tracks.

**Shortcut:** None

**What it does:** Plays only this sound track. All sound tracks without **S** are silent.

**How to use it:**

1. Click **S** on the track that you want to hear.
2. Click **S** again to hear all tracks.

**Values:**

- Two states: off (default) or on. You can turn on **S** for several tracks. You then hear all of them.
- Turn it off before you export, unless you want only these tracks in the video.

**Result:** The **S** of the track **A1** is lit. Only the sound of the videos plays, without the music.

Before:

![Solo (S), before](screenshots/timeline-tracks-and-clips/solo-track-before.png)

After:

![Solo (S), after](screenshots/timeline-tracks-and-clips/solo-track-after.png)

<a id="lock-track"></a>

### Lock Track

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Lock Track](screenshots/timeline-tracks-and-clips/lock-track-closeup.png) | ![Lock Track marked in the full window](screenshots/timeline-tracks-and-clips/lock-track-location.png) |

**Where to find it:** Timeline, track header on the left, the padlock button.

**Shortcut:** None

**What it does:** Protects a track. Its clips cannot be moved, trimmed, cut or deleted by accident.

**How to use it:**

1. Click the padlock.
2. Edit the other tracks.
3. Click the padlock again when you want to change the track.

**Values:**

- Two states: open (default) or locked. The button is orange while the track is locked.

**Result:** **Split** with nothing selected cuts all clips at the playhead. Without the lock the music was cut too. With the lock it stayed in one piece.

Music track open:

![Lock Track, music track open](screenshots/timeline-tracks-and-clips/lock-track-before.png)

Music track locked:

![Lock Track, music track locked](screenshots/timeline-tracks-and-clips/lock-track-after.png)

<a id="sync-lock"></a>

### Sync-Lock Track

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Sync-Lock Track](screenshots/timeline-tracks-and-clips/sync-lock-closeup.png) | ![Sync-Lock Track marked in the full window](screenshots/timeline-tracks-and-clips/sync-lock-location.png) |

**Where to find it:** Timeline, track header on the left, the button with two round arrows.

**Shortcut:** None

**What it does:** Keeps a track in step with the others. When a ripple edit moves later clips, the clips on this track move by the same time.

**How to use it:**

1. Leave the button blue on tracks that belong to the video, such as titles.
2. Turn it off on tracks that must stay in place.

**Values:**

- Two states: on (default) or off.
- It matters for **Ripple Delete**, for the **Ripple Trim Tool** and for **Insert**.

**Result:** A clip was removed with **Ripple Delete**. The title **City Lights** belongs to the next clip. With Sync-Lock it moved with that clip. Without it, the title stayed behind.

Sync-Lock on:

![Sync-Lock Track, sync-Lock on](screenshots/timeline-tracks-and-clips/sync-lock-before.png)

Sync-Lock off:

![Sync-Lock Track, sync-Lock off](screenshots/timeline-tracks-and-clips/sync-lock-after.png)

<a id="magnetic-track"></a>

### Magnetic Track

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Magnetic Track](screenshots/timeline-tracks-and-clips/magnetic-track-closeup.png) | ![Magnetic Track marked in the full window](screenshots/timeline-tracks-and-clips/magnetic-track-location.png) |

**Where to find it:** Timeline, track header on the left, the magnet button.

**Shortcut:** None

**What it does:** Closes the gap when you delete or trim a clip on this track.

**How to use it:**

1. Click the magnet on the track.
2. Delete a clip, or trim one of its edges. The later clips move up by themselves.

**Values:**

- Two states: off (default) or on.
- Gaps that were there before stay. If you drag a clip away, its gap stays too.

**Result:** The same clip was deleted each time. Without the magnet the gap stayed open. With it, the next clip moved up.

Magnetic off:

![Magnetic Track, magnetic off](screenshots/timeline-tracks-and-clips/magnetic-track-before.png)

Magnetic on:

![Magnetic Track, magnetic on](screenshots/timeline-tracks-and-clips/magnetic-track-after.png)

---

## Ruler, tracks and clips

This is the main area of the timeline. The time runs from left to right.

<a id="scroll-time"></a>

### Scroll through time

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Scroll through time](screenshots/timeline-tracks-and-clips/scroll-time-closeup.png) | ![Scroll through time marked in the full window](screenshots/timeline-tracks-and-clips/scroll-time-location.png) |

**Where to find it:** Timeline, point at the time ruler or at the tracks. There is also a scroll bar at the bottom.

**Shortcut:** `Shift` + mouse wheel

**What it does:** Shows an earlier or later part of the timeline.

**How to use it:**

1. Point at the tracks, hold `Shift` and turn the mouse wheel.
2. Or point at the time ruler and turn the wheel without `Shift`.
3. Or drag the bar at the bottom.

**Values:**

- One step of the wheel moves the view by the width of 60 pixels. How much time that is depends on the [zoom](timeline-toolbar.md#zoom-slider).
- When all tracks fit in the panel, the wheel works without `Shift` over the tracks too.

**Result:** The view moved to a later part. The clips and the playhead kept their places in time.

Before:

![Scroll through time, before](screenshots/timeline-tracks-and-clips/scroll-time-before.png)

After:

![Scroll through time, after](screenshots/timeline-tracks-and-clips/scroll-time-after.png)

<a id="time-ruler"></a>

### Time ruler

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Time ruler](screenshots/timeline-tracks-and-clips/time-ruler-closeup.png) | ![Time ruler marked in the full window](screenshots/timeline-tracks-and-clips/time-ruler-location.png) |

**Where to find it:** Timeline, the row with the times above the tracks.

**Shortcut:** None

**What it does:** Moves the playhead. The preview shows the picture at that time.

**How to use it:**

1. Click a time on the ruler.
2. To look through the video, hold the mouse button and drag along the ruler.

**Values:**

- The playhead goes to the nearest frame.
- When you drag close to the left or right end of the panel, the timeline scrolls along.

**Result:** A click at 13 seconds moved the playhead from the beach to the fireworks.

Before:

![Time ruler, before](screenshots/timeline-tracks-and-clips/time-ruler-before.png)

After:

![Time ruler, after](screenshots/timeline-tracks-and-clips/time-ruler-after.png)

<a id="empty-lane"></a>

### Empty place on a track

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Empty place on a track](screenshots/timeline-tracks-and-clips/empty-lane-closeup.png) | ![Empty place on a track marked in the full window](screenshots/timeline-tracks-and-clips/empty-lane-location.png) |

**Where to find it:** Timeline, any place on a track without a clip.

**Shortcut:** None

**What it does:** Clears the selection and moves the playhead.

**How to use it:**

1. Click a place on a track where there is no clip.

**Values:**

- No settings. When nothing is selected, the Inspector shows the settings of the whole sequence.

**Result:** **Mountain Morning** is no longer selected. The playhead is at the place of the click.

Before:

![Empty place on a track, before](screenshots/timeline-tracks-and-clips/empty-lane-before.png)

After:

![Empty place on a track, after](screenshots/timeline-tracks-and-clips/empty-lane-after.png)

<a id="template-slot"></a>

### Empty template slot

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Empty template slot](screenshots/timeline-tracks-and-clips/template-slot-closeup.png) | ![Empty template slot marked in the full window](screenshots/timeline-tracks-and-clips/template-slot-location.png) |

**Where to find it:** Timeline, a clip with the sign **SLOT**. You find it in projects that were made from a template.

**Shortcut:** None

**What it does:** A free place that waits for your own video or photo. The preview shows its name and a hint.

**How to use it:**

1. Import your file into the Media panel.
2. Drag the file from the Media panel to the slot.
3. Let go when the slot has a blue frame.

**Values:**

- The slot keeps its place and its length. If your file is shorter than the slot, CutPro tells you.
- A slot on a locked track does not take files.

During the drag, the file name follows the pointer:

![Empty template slot: during the drag, the file name follows the pointer](screenshots/timeline-tracks-and-clips/template-slot-during.png)

**Result:** The slot **Night shot** now holds the video **City Handheld**. The length is still 3.5 seconds.

Before:

![Empty template slot, before](screenshots/timeline-tracks-and-clips/template-slot-before.png)

After:

![Empty template slot, after](screenshots/timeline-tracks-and-clips/template-slot-after.png)

<a id="clip"></a>

### Clip

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Clip](screenshots/timeline-tracks-and-clips/clip-closeup.png) | ![Clip marked in the full window](screenshots/timeline-tracks-and-clips/clip-location.png) |

**Where to find it:** Timeline, any clip on a track.

**Shortcut:** See [Select & Move Tool](timeline-toolbar.md#select-move)

**What it does:** A piece of a video, a sound, a title or another element. Drag it to change its time or its track.

**How to use it:**

1. Click the clip to select it.
2. Hold `Shift` or `Ctrl` and click to select more clips.
3. Drag the middle of the clip to a new place.
4. Right-click it for the [clip menu](#clip-right-click-menu).
5. Double-click a nested clip to open its sequence.

**Values:**

- Rest the pointer on the clip for half a second to see its name, its length and its effects.
- Colors: video is blue, sound is green, titles and captions are purple.
- Signs on the clip: **SLOT** (empty template slot), **MISSING** (the file was not found), **HOLD** (freeze frame), **RAMP** (changing speed), a number such as 2x (speed) and **MULTICAM** (several cameras).
- A chain icon means that the picture and the sound are linked.

**Result:** **City Handheld** was dragged from **V1** up to **V2**. It is now a layer above the main video.

Before:

![Clip, before](screenshots/timeline-tracks-and-clips/clip-before.png)

After:

![Clip, after](screenshots/timeline-tracks-and-clips/clip-after.png)

<a id="left-edge"></a>

### Left edge of a clip

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Left edge of a clip](screenshots/timeline-tracks-and-clips/left-edge-closeup.png) | ![Left edge of a clip marked in the full window](screenshots/timeline-tracks-and-clips/left-edge-location.png) |

**Where to find it:** Timeline, the left end of a clip. The pointer changes when you are on it.

**Shortcut:** None

**What it does:** Changes where the clip starts.

**How to use it:**

1. Point at the left end of the clip.
2. Drag right to cut off the beginning. Drag left to bring it back.
3. To trim only the picture or only the sound, hold `Alt` while you drag.

**Values:**

- No sliders. The clip cannot get longer than its recording. The edge turns red at that limit.
- A gap stays. To close it as you trim, use the [Ripple Trim Tool](timeline-toolbar.md#ripple-trim) or turn on [Magnetic](#magnetic-track).

**Result:** The first 1.5 seconds of the clip are gone. The end did not move, and there is now a gap in front.

Before:

![Left edge of a clip, before](screenshots/timeline-tracks-and-clips/left-edge-before.png)

After:

![Left edge of a clip, after](screenshots/timeline-tracks-and-clips/left-edge-after.png)

<a id="right-edge"></a>

### Right edge of a clip

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Right edge of a clip](screenshots/timeline-tracks-and-clips/right-edge-closeup.png) | ![Right edge of a clip marked in the full window](screenshots/timeline-tracks-and-clips/right-edge-location.png) |

**Where to find it:** Timeline, the right end of a clip. The pointer changes when you are on it.

**Shortcut:** None

**What it does:** Changes where the clip ends.

**How to use it:**

1. Point at the right end of the clip.
2. Drag left to cut off the end. Drag right to bring it back.
3. To trim only the picture or only the sound, hold `Alt` while you drag.

**Values:**

- No sliders. The limits are the same as for the [left edge](#left-edge).

**Result:** The last 1.5 seconds of the clip are gone. The start did not move, and there is now a gap behind it.

Before:

![Right edge of a clip, before](screenshots/timeline-tracks-and-clips/right-edge-before.png)

After:

![Right edge of a clip, after](screenshots/timeline-tracks-and-clips/right-edge-after.png)

<a id="keyframe-dot"></a>

### Keyframe on a clip

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Keyframe on a clip](screenshots/timeline-tracks-and-clips/keyframe-dot-closeup.png) | ![Keyframe on a clip marked in the full window](screenshots/timeline-tracks-and-clips/keyframe-dot-location.png) |

**Where to find it:** Timeline, the small diamonds at the bottom of a clip that has keyframes.

**Shortcut:** None

**What it does:** Jumps to a keyframe. A keyframe stores a value at one moment, for example a size of 160%.

**How to use it:**

1. Click a diamond.
2. Change the value in the Inspector.

**Values:**

- No settings. A click selects the clip and the keyframe, and moves the playhead there.
- To change how the value moves between keyframes, open the [curve editor](timeline-toolbar.md#keyframe-curves).

**Result:** The playhead is on the keyframe, the clip is selected, and the Inspector shows its values.

Before:

![Keyframe on a clip, before](screenshots/timeline-tracks-and-clips/keyframe-dot-before.png)

After:

![Keyframe on a clip, after](screenshots/timeline-tracks-and-clips/keyframe-dot-after.png)

<a id="transition-sign"></a>

### Transition

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Transition](screenshots/timeline-tracks-and-clips/transition-sign-closeup.png) | ![Transition marked in the full window](screenshots/timeline-tracks-and-clips/transition-sign-location.png) |

**Where to find it:** Timeline, the small sign on the cut between two clips.

**Shortcut:** None

**What it does:** Selects a transition, so that you can change or remove it.

**How to use it:**

1. Click the sign on the cut.
2. Change the length or the style in the Inspector on the right.
3. To remove the transition, press `Del`.

**Values:**

- The settings are in the Inspector: the type, the duration, the place at the cut and the easing.

**Result:** The sign is blue, and the Inspector shows the settings of **Cross Dissolve**.

Before:

![Transition, before](screenshots/timeline-tracks-and-clips/transition-sign-before.png)

After:

![Transition, after](screenshots/timeline-tracks-and-clips/transition-sign-after.png)

<a id="cover-sign"></a>

### Cover sign

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Cover sign](screenshots/timeline-tracks-and-clips/cover-sign-closeup.png) | ![Cover sign marked in the full window](screenshots/timeline-tracks-and-clips/cover-sign-location.png) |

**Where to find it:** Time ruler, the orange sign **COVER**. It shows only when the sequence has a cover frame.

**Shortcut:** None

**What it does:** Jumps to the frame that was chosen as the cover picture of the video.

**How to use it:**

1. Click the sign.

**Values:**

- No settings. You choose the cover with the cover button under the preview or in the **Sequence** menu.

**Result:** The playhead jumped to the cover frame at 9 seconds.

Before:

![Cover sign, before](screenshots/timeline-tracks-and-clips/cover-sign-before.png)

After:

![Cover sign, after](screenshots/timeline-tracks-and-clips/cover-sign-after.png)

<a id="playhead"></a>

### Playhead

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Playhead](screenshots/timeline-tracks-and-clips/playhead-closeup.png) | ![Playhead marked in the full window](screenshots/timeline-tracks-and-clips/playhead-location.png) |

**Where to find it:** Timeline, the red line with the handle in the time ruler.

**Shortcut:** `Left Arrow` and `Right Arrow` move it by one frame

**What it does:** Shows the moment that you see in the preview. **Split**, **Paste** and many other tools work at this place.

**How to use it:**

1. Drag the red handle left or right.
2. Watch the preview while you drag.

**Values:**

- The playhead goes to the nearest frame.
- When you drag close to the left or right end of the panel, the timeline scrolls along.

**Result:** The playhead was dragged from 2 to 12 seconds. The preview shows the fireworks.

Before:

![Playhead, before](screenshots/timeline-tracks-and-clips/playhead-before.png)

After:

![Playhead, after](screenshots/timeline-tracks-and-clips/playhead-after.png)

---

## Clip right-click menu

Right-click a clip to open this menu. The right-click also selects the clip. If several clips are selected and you right-click one of them, all of them stay selected.

<a id="clip-split"></a>

### Split at Playhead

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Split at Playhead](screenshots/timeline-tracks-and-clips/clip-split-closeup.png) | ![Split at Playhead marked in the full window](screenshots/timeline-tracks-and-clips/clip-split-location.png) |

**Where to find it:** Right-click a clip > **Split at Playhead**.

**Shortcut:** `S` or `Ctrl+B`

**What it does:** Cuts the clip in two at the playhead.

**How to use it:**

1. Move the playhead to the place of the cut.
2. Right-click the clip and click **Split at Playhead**.

**Values:**

- No settings. The linked sound is cut at the same place.
- If the playhead is not on the selected clip, CutPro cuts all clips that lie under the playhead, except on locked tracks.

**Result:** **City Handheld** has two parts. Nothing changes when you play them, until you move or change one part.

Before:

![Split at Playhead, before](screenshots/timeline-tracks-and-clips/clip-split-before.png)

After:

![Split at Playhead, after](screenshots/timeline-tracks-and-clips/clip-split-after.png)

<a id="clip-duplicate"></a>

### Duplicate

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Duplicate](screenshots/timeline-tracks-and-clips/clip-duplicate-closeup.png) | ![Duplicate marked in the full window](screenshots/timeline-tracks-and-clips/clip-duplicate-location.png) |

**Where to find it:** Right-click a clip > **Duplicate**.

**Shortcut:** `Ctrl+D`

**What it does:** Makes a copy of the selected clips.

**How to use it:**

1. Right-click the clip and click **Duplicate**.
2. Drag the copy to where you need it.

**Values:**

- No settings. The copy has all effects of the clip. Linked sound is copied too, unless [Linked A/V Selection](timeline-toolbar.md#linked-selection) is off.
- The copy starts at the end of the selected clips. If that place is taken, CutPro puts it on another track or on a new one.

**Result:** A second **Festival Night** starts right after the first one.

Before:

![Duplicate, before](screenshots/timeline-tracks-and-clips/clip-duplicate-before.png)

After:

![Duplicate, after](screenshots/timeline-tracks-and-clips/clip-duplicate-after.png)

<a id="clip-copy"></a>

### Copy

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Copy](screenshots/timeline-tracks-and-clips/clip-copy-closeup.png) | ![Copy marked in the full window](screenshots/timeline-tracks-and-clips/clip-copy-location.png) |

**Where to find it:** Right-click a clip > **Copy**.

**Shortcut:** `Ctrl+C`

**What it does:** Remembers the selected clips, so that you can paste them at another place.

**How to use it:**

1. Right-click the clip and click **Copy**.
2. Move the playhead to the new place.
3. Press `Ctrl+V` to paste.

**Values:**

- No settings. You can paste as often as you like.
- If the track is not free at that place, CutPro puts the copy on a new track.

**Result:** The title was copied. After `Ctrl+V` there is a second one at 6 seconds.

Before:

![Copy, before](screenshots/timeline-tracks-and-clips/clip-copy-before.png)

After:

![Copy, after](screenshots/timeline-tracks-and-clips/clip-copy-after.png)

<a id="copy-attributes"></a>

### Copy Attributes

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Copy Attributes](screenshots/timeline-tracks-and-clips/copy-attributes-closeup.png) | ![Copy Attributes marked in the full window](screenshots/timeline-tracks-and-clips/copy-attributes-location.png) |

**Where to find it:** Right-click a clip > **Copy Attributes**.

**Shortcut:** `Ctrl+Alt+C`

**What it does:** Remembers the settings of a clip, such as size, color and effects. The clip itself is not copied.

**How to use it:**

1. Right-click the clip that has the look you like.
2. Click **Copy Attributes**.
3. Go on with [Paste Attributes...](#paste-attributes).

**Values:**

- No settings. You choose what to use when you paste.

**Result:** The timeline did not change. The text at the right of the tab row says that the settings of **Beach Walk** were copied.

Before:

![Copy Attributes, before](screenshots/timeline-tracks-and-clips/copy-attributes-before.png)

After:

![Copy Attributes, after](screenshots/timeline-tracks-and-clips/copy-attributes-after.png)

<a id="paste-attributes"></a>

### Paste Attributes...

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Paste Attributes...](screenshots/timeline-tracks-and-clips/paste-attributes-closeup.png) | ![Paste Attributes... marked in the full window](screenshots/timeline-tracks-and-clips/paste-attributes-location.png) |

**Where to find it:** Right-click a clip > **Paste Attributes...**.

**Shortcut:** `Ctrl+Alt+V`

**What it does:** Gives the copied settings to other clips.

**How to use it:**

1. Use [Copy Attributes](#copy-attributes) on the first clip.
2. Select the clips that should get the settings.
3. Right-click one of them and click **Paste Attributes...**.
4. Turn on what you want to paste.
5. Click **Paste**.

**Values:**

- **Position, size and rotation**, **Opacity and blend mode**, **Color**, **Effects and filter**, **Masks**, **Animation**, **Speed**, **Volume and sound**, **Text style** and **Face, body and makeup**: one switch each. You see only the ones that fit the clips.
- By default, the switches are on for everything that was changed on the first clip. The others are off and say **Not changed**.
- What you turn on replaces the settings of the other clip.
- **Cancel** closes the window without a change. The menu entry is gray until you have copied settings.

The window. Only the size and the rotation were changed on the first clip:

![Paste Attributes...: the window. only the size and the rotation were changed on the first clip](screenshots/timeline-tracks-and-clips/paste-attributes-during.png)

**Result:** **Mountain Morning** now has the size and the rotation of **Beach Walk**.

Before:

![Paste Attributes..., before](screenshots/timeline-tracks-and-clips/paste-attributes-before.png)

After:

![Paste Attributes..., after](screenshots/timeline-tracks-and-clips/paste-attributes-after.png)

<a id="replace-clip"></a>

### Replace Clip...

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Replace Clip...](screenshots/timeline-tracks-and-clips/replace-clip-closeup.png) | ![Replace Clip... marked in the full window](screenshots/timeline-tracks-and-clips/replace-clip-location.png) |

**Where to find it:** Right-click a clip > **Replace Clip...**.

**Shortcut:** `Ctrl+R`

**What it does:** Puts another recording in the place of a clip. The place, the effects, the color, the animation and the speed stay.

**How to use it:**

1. Right-click the clip and click **Replace Clip...**.
2. Click the new recording in the list.
3. Set **Start at** if you do not want to use the beginning.
4. Click **Replace**.

**Values:**

- **List**: all fitting recordings of the project. **In use** marks the one that the clip has now.
- **Start at**: the first moment of the new recording that you will see. From 0 to the end of the recording, default 0. The blue part of the line is the part that the clip will show.
- **Play slower instead**: shown only when the rest of the recording is shorter than the clip. Off (default): the clip gets shorter. On: the recording plays slower and fills the clip.
- **From File...**: takes a file that is not in the project yet.
- **Cancel** closes the window without a change.

The window with the new recording chosen:

![Replace Clip...: the window with the new recording chosen](screenshots/timeline-tracks-and-clips/replace-clip-during.png)

**Result:** The city is now **Stage Camera 1**. The clip kept its place and its length, and its linked sound changed too.

Before:

![Replace Clip..., before](screenshots/timeline-tracks-and-clips/replace-clip-before.png)

After:

![Replace Clip..., after](screenshots/timeline-tracks-and-clips/replace-clip-after.png)

<a id="clip-delete"></a>

### Delete

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Delete](screenshots/timeline-tracks-and-clips/clip-delete-closeup.png) | ![Delete marked in the full window](screenshots/timeline-tracks-and-clips/clip-delete-location.png) |

**Where to find it:** Right-click a clip > **Delete**.

**Shortcut:** `Del`

**What it does:** Removes the clip and leaves a gap.

**How to use it:**

1. Right-click the clip and click **Delete**.

**Values:**

- No settings. Linked sound is removed too. Your media file stays.
- Only the clip you selected last is removed, also when several clips are selected.
- On a track with [Magnetic](#magnetic-track) on, the gap closes by itself.

**Result:** **Mountain Morning** is gone. The other clips did not move.

Before:

![Delete, before](screenshots/timeline-tracks-and-clips/clip-delete-before.png)

After:

![Delete, after](screenshots/timeline-tracks-and-clips/clip-delete-after.png)

<a id="clip-ripple-delete"></a>

### Ripple Delete

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Ripple Delete](screenshots/timeline-tracks-and-clips/clip-ripple-delete-closeup.png) | ![Ripple Delete marked in the full window](screenshots/timeline-tracks-and-clips/clip-ripple-delete-location.png) |

**Where to find it:** Right-click a clip > **Ripple Delete**.

**Shortcut:** `Shift+Del`

**What it does:** Removes the clip and closes the gap.

**How to use it:**

1. Right-click the clip and click **Ripple Delete**.

**Values:**

- No settings. Later clips on tracks with [Sync-Lock](#sync-lock) move too.
- Only the clip you selected last is removed.

**Result:** **City Handheld** is gone and **Festival Night** moved up. The music kept its length.

Before:

![Ripple Delete, before](screenshots/timeline-tracks-and-clips/clip-ripple-delete-before.png)

After:

![Ripple Delete, after](screenshots/timeline-tracks-and-clips/clip-ripple-delete-after.png)

<a id="detach-audio"></a>

### Detach Audio

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Detach Audio](screenshots/timeline-tracks-and-clips/detach-audio-closeup.png) | ![Detach Audio marked in the full window](screenshots/timeline-tracks-and-clips/detach-audio-location.png) |

**Where to find it:** Right-click a clip > **Detach Audio**.

**Shortcut:** None

**What it does:** Separates the sound from the picture. You can then move, trim or delete each of them alone.

**How to use it:**

1. Right-click the video clip and click **Detach Audio**.
2. Edit the sound clip.

**Values:**

- No settings. Gray when the clip has no sound that can be separated.
- If the sound was still inside the video clip, CutPro makes a sound clip for it.

**Result:** The chain icon is gone from both clips of **City Handheld**. The video clip looks darker, because it has no sound of its own any more.

Before:

![Detach Audio, before](screenshots/timeline-tracks-and-clips/detach-audio-before.png)

After:

![Detach Audio, after](screenshots/timeline-tracks-and-clips/detach-audio-after.png)

<a id="merge-audio"></a>

### Merge Audio Clips

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Merge Audio Clips](screenshots/timeline-tracks-and-clips/merge-audio-closeup.png) | ![Merge Audio Clips marked in the full window](screenshots/timeline-tracks-and-clips/merge-audio-location.png) |

**Where to find it:** Right-click a clip > **Merge Audio Clips**.

**Shortcut:** None

**What it does:** Makes one sound clip out of several.

**How to use it:**

1. Click the first sound clip.
2. Hold `Ctrl` and click the others.
3. Right-click one of them and click **Merge Audio Clips**.
4. Wait until CutPro is done.

**Values:**

- No settings. Gray when fewer than two sound clips are selected.
- The volume, the balance and the fades of the clips are built into the new sound. The settings of the track are not. `Ctrl+Z` brings the single clips back.

**Result:** The two sound clips are now one clip, **Merged Audio**. Its length is 7.5 seconds, the same as before.

Before:

![Merge Audio Clips, before](screenshots/timeline-tracks-and-clips/merge-audio-before.png)

After:

![Merge Audio Clips, after](screenshots/timeline-tracks-and-clips/merge-audio-after.png)

<a id="clip-stabilize"></a>

### Stabilize Video Clip

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Stabilize Video Clip](screenshots/timeline-tracks-and-clips/clip-stabilize-closeup.png) | ![Stabilize Video Clip marked in the full window](screenshots/timeline-tracks-and-clips/clip-stabilize-location.png) |

**Where to find it:** Right-click a clip > **Stabilize Video Clip**.

**Shortcut:** None

**What it does:** Makes a shaky recording calm. It does the same as the [stabilize button](timeline-toolbar.md#stabilize) in the toolbar.

**How to use it:**

1. Right-click the video clip and click **Stabilize Video Clip**.
2. Wait until the text at the right of the tab row says that the clip is stabilized.

**Values:**

- **Smoothness** 50%, **Max Auto-Crop** 20% and **Mirror Borders** off are the defaults. Change them in **Inspector > FX**. See [Stabilize](timeline-toolbar.md#stabilize).

**Result:** Each strip shows the same four moments, 0.2 seconds apart, with a straight line across. Before, the houses move up and down against the line. After, they stay almost level.

Before:

![Stabilize Video Clip, before](screenshots/timeline-tracks-and-clips/clip-stabilize-before.png)

After:

![Stabilize Video Clip, after](screenshots/timeline-tracks-and-clips/clip-stabilize-after.png)

<a id="clip-detect-scenes"></a>

### Detect & Split Scene Cuts

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Detect & Split Scene Cuts](screenshots/timeline-tracks-and-clips/clip-detect-scenes-closeup.png) | ![Detect & Split Scene Cuts marked in the full window](screenshots/timeline-tracks-and-clips/clip-detect-scenes-location.png) |

**Where to find it:** Right-click a clip > **Detect & Split Scene Cuts**.

**Shortcut:** None

**What it does:** Finds the places where the scene changes and cuts the clip there. It does the same as the [scene button](timeline-toolbar.md#detect-scenes) in the toolbar.

**How to use it:**

1. Right-click a clip that holds several scenes.
2. Click **Detect & Split Scene Cuts**.
3. Wait until the search is done.

**Values:**

- **Scene Cut Threshold** in **Inspector > FX**: 0.10 to 0.75, default 0.30. A lower number finds more cuts.

**Result:** This part of **Festival Night** has three scenes. Each one is a clip now, and the sound was cut at the same places.

Before:

![Detect & Split Scene Cuts, before](screenshots/timeline-tracks-and-clips/clip-detect-scenes-before.png)

After:

![Detect & Split Scene Cuts, after](screenshots/timeline-tracks-and-clips/clip-detect-scenes-after.png)

<a id="clip-multicam"></a>

### Multi-Camera Clip...

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Multi-Camera Clip...](screenshots/timeline-tracks-and-clips/clip-multicam-closeup.png) | ![Multi-Camera Clip... marked in the full window](screenshots/timeline-tracks-and-clips/clip-multicam-location.png) |

**Where to find it:** Right-click a clip > **Multi-Camera Clip...**.

**Shortcut:** None

**What it does:** Joins several recordings of the same event into one clip. You can then cut between the cameras in [Camera View](timeline-toolbar.md#camera-view).

**How to use it:**

1. Select the clips of all cameras.
2. Right-click one of them and click **Multi-Camera Clip...**.
3. Check the switches. The selected recordings are already on.
4. Choose the recording that gives the sound.
5. Choose how to line up the recordings, then click **Create**.

**Values:**

- Gray when only one clip is selected.
- **Plays this sound / Use this sound**: chooses the recording that you will hear.
- **By their sound** (default): finds the moment that all microphones hear.
- **Same start**: lines up the first pictures of all recordings.
- **As on the timeline**: keeps the places of the selected clips. This was used here.

The window with two cameras chosen:

![Multi-Camera Clip...: the window with two cameras chosen](screenshots/timeline-tracks-and-clips/clip-multicam-during.png)

**Result:** One clip with the sign **MULTICAM** took the place of the two recordings. Camera View opened with both cameras. The sound of the event went to its own track, further down.

Before:

![Multi-Camera Clip..., before](screenshots/timeline-tracks-and-clips/clip-multicam-before.png)

After:

![Multi-Camera Clip..., after](screenshots/timeline-tracks-and-clips/clip-multicam-after.png)

<a id="clip-nest"></a>

### Nest into Sequence

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Nest into Sequence](screenshots/timeline-tracks-and-clips/clip-nest-closeup.png) | ![Nest into Sequence marked in the full window](screenshots/timeline-tracks-and-clips/clip-nest-location.png) |

**Where to find it:** Right-click a clip > **Nest into Sequence**.

**Shortcut:** `Ctrl+Shift+N`

**What it does:** Puts the selected clips into a new sequence. On the timeline they become one clip.

**How to use it:**

1. Select the clips.
2. Right-click one of them and click **Nest into Sequence**.
3. Double-click the new clip when you want to change what is inside.

**Values:**

- No settings. The name is **Nested Sequence** and a number. The new sequence also gets a tab.

**Result:** **Mountain Morning** and **City Handheld** are now one clip, **Nested Sequence 1**.

Before:

![Nest into Sequence, before](screenshots/timeline-tracks-and-clips/clip-nest-before.png)

After:

![Nest into Sequence, after](screenshots/timeline-tracks-and-clips/clip-nest-after.png)

---

## Markers

A marker is a small flag in the time ruler. Use it to remember a moment, for example a beat in the music. You add one with the [marker button](timeline-toolbar.md#add-marker) or with `M`.

<a id="marker"></a>

### Marker

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Marker](screenshots/timeline-tracks-and-clips/marker-closeup.png) | ![Marker marked in the full window](screenshots/timeline-tracks-and-clips/marker-location.png) |

**Where to find it:** Time ruler, the small colored flag.

**Shortcut:** None

**What it does:** Marks a moment. A click moves the playhead to it.

**How to use it:**

1. Click the flag to jump to it.
2. Drag the flag to move it to another time.
3. Right-click the flag to change its name, note or color.

**Values:**

- Rest the pointer on the flag to read its name and its note.
- A flag starts to move after 4 pixels. It snaps to clip edges and to the playhead when it is closer than 8 pixels.
- If the playhead is on the marker, its red handle covers the start of the flag. Move the playhead away before you drag the flag.
- You can take changes back with `Ctrl+Z`.

**Result:** The playhead jumped from 2 seconds to the marker **Beat** at 8 seconds.

Before:

![Marker, before](screenshots/timeline-tracks-and-clips/marker-before.png)

After:

![Marker, after](screenshots/timeline-tracks-and-clips/marker-after.png)

<a id="marker-editor"></a>

### Marker editor

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Marker editor](screenshots/timeline-tracks-and-clips/marker-editor-closeup.png) | ![Marker editor marked in the full window](screenshots/timeline-tracks-and-clips/marker-editor-location.png) |

**Where to find it:** Time ruler, right-click a marker.

**Shortcut:** None

**What it does:** A small window with the name, the note and the color of a marker.

**How to use it:**

1. Right-click the marker.
2. Change the name, the note or the color.
3. Click any place outside the window, or press `Esc`. Both save your changes.

**Values:**

- There is no Cancel button. Use `Ctrl+Z` to take a change back.
- Known problem in CutPro 0.1.0: the help text on the flag says **Double-click to edit**, but a double-click often does not work, because the first click puts the playhead on top of the flag. A right-click always works.

**Result:** The editor is open below the marker.

Before:

![Marker editor, before](screenshots/timeline-tracks-and-clips/marker-editor-before.png)

After:

![Marker editor, after](screenshots/timeline-tracks-and-clips/marker-editor-after.png)

<a id="marker-name"></a>

### Marker name

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Marker name](screenshots/timeline-tracks-and-clips/marker-name-closeup.png) | ![Marker name marked in the full window](screenshots/timeline-tracks-and-clips/marker-name-location.png) |

**Where to find it:** Right-click a marker > first text field.

**Shortcut:** None

**What it does:** Gives the marker a name that you can read in the time ruler.

**How to use it:**

1. Right-click the marker. The name field is ready to type.
2. Type the name.
3. Press `Enter` to save and close.

**Values:**

- Up to 120 characters. Empty by default. Long names are cut off in the ruler, but the help text shows them in full.

**Result:** The flag now shows the name **Chorus**.

Before:

![Marker name, before](screenshots/timeline-tracks-and-clips/marker-name-before.png)

After:

![Marker name, after](screenshots/timeline-tracks-and-clips/marker-name-after.png)

<a id="marker-note"></a>

### Note

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Note](screenshots/timeline-tracks-and-clips/marker-note-closeup.png) | ![Note marked in the full window](screenshots/timeline-tracks-and-clips/marker-note-location.png) |

**Where to find it:** Right-click a marker > second text field.

**Shortcut:** None

**What it does:** Holds a longer text for the marker.

**How to use it:**

1. Right-click the marker.
2. Click the field **Note** and type.
3. Click outside the window to save.

**Values:**

- Up to 2000 characters. Empty by default. `Enter` starts a new line here.
- The note does not show in the video.

**Result:** The note shows when the pointer rests on the marker.

Before:

![Note, before](screenshots/timeline-tracks-and-clips/marker-note-before.png)

After:

![Note, after](screenshots/timeline-tracks-and-clips/marker-note-after.png)

<a id="marker-colors"></a>

### Marker colors

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Marker colors](screenshots/timeline-tracks-and-clips/marker-colors-closeup.png) | ![Marker colors marked in the full window](screenshots/timeline-tracks-and-clips/marker-colors-location.png) |

**Where to find it:** Right-click a marker > colored dots.

**Shortcut:** None

**What it does:** Changes the color of the flag, so that you can sort your markers.

**How to use it:**

1. Right-click the marker.
2. Click a color. A white ring shows your choice.
3. Click outside the window to save.

**Values:**

- Six colors: blue (default), green, yellow, orange, red and purple.
- New markers take the color that you used last.

**Result:** The marker **Beat** changed from blue to red.

Before:

![Marker colors, before](screenshots/timeline-tracks-and-clips/marker-colors-before.png)

After:

![Marker colors, after](screenshots/timeline-tracks-and-clips/marker-colors-after.png)

<a id="delete-marker"></a>

### Delete marker

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Delete marker](screenshots/timeline-tracks-and-clips/delete-marker-closeup.png) | ![Delete marker marked in the full window](screenshots/timeline-tracks-and-clips/delete-marker-location.png) |

**Where to find it:** Right-click a marker > trash button.

**Shortcut:** None

**What it does:** Removes the marker.

**How to use it:**

1. Right-click the marker.
2. Click the trash button.

**Values:**

- No settings, and CutPro does not ask first. `Ctrl+Z` brings the marker back.

**Result:** The marker **Beat** is gone. **Finale** is still there.

Before:

![Delete marker, before](screenshots/timeline-tracks-and-clips/delete-marker-before.png)

After:

![Delete marker, after](screenshots/timeline-tracks-and-clips/delete-marker-after.png)

---

## Size of the timeline

<a id="timeline-height"></a>

### Timeline height

| Close-up | Where it is |
| :-: | :-: |
| ![Close-up of Timeline height](screenshots/timeline-tracks-and-clips/timeline-height-closeup.png) | ![Timeline height marked in the full window](screenshots/timeline-tracks-and-clips/timeline-height-location.png) |

**Where to find it:** The thin line between the preview and the tab row. It turns blue when you point at it.

**Shortcut:** None

**What it does:** Makes the timeline higher or lower.

**How to use it:**

1. Point at the line until it is blue.
2. Drag up for more room for tracks. Drag down for a bigger preview.
3. Double-click the line to go back to the standard height.

**Values:**

- The standard is 36% of the space. CutPro stops you before the timeline or the preview gets too small.
- CutPro remembers the height for the next start. While the preview is in its own window, the height is not remembered.

**Result:** The timeline is higher and the preview is smaller.

Before:

![Timeline height, before](screenshots/timeline-tracks-and-clips/timeline-height-before.png)

After:

![Timeline height, after](screenshots/timeline-tracks-and-clips/timeline-height-after.png)

---

Back to [Timeline & Precision Editing](timeline-and-editing.md).
