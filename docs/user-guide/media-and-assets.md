# Media & Assets (Left Rail)

[Back to Table of Contents](index.md)

The vertical icon rail on the far left of CutPro opens 9 asset and creative browsers.

| Rail Icon | What It Contains |
| :--- | :--- |
| **Media** | Project videos, audio, images, folders, search, and proxy status |
| **Audio** | Built-in music & SFX, project audio, video-to-audio extract, and voiceover recorder |
| **Text** | Text presets, titles, and custom saved text styles |
| **Stock** | Built-in procedural stock videos and pictures |
| **Images** | Still-image editor (Edit, Retouch, Cutout, Design, Create) |
| **Stickers** | Built-in vector stickers and custom PNG/GIF/SVG/sprite-sheet imports |
| **Effects** | Filters, Video FX, and Transitions |
| **Captions** | Captions, transcript, timing, subtitle I/O, translation, and speech |
| **Templates** | Reusable `.cptpl` templates and replaceable placeholder slots |

---

## Media Library (`Media`)

**Where to find it:** First icon on the left rail.

**What it does:** Manages every imported video, audio, and image file in your project.

**How to use it:**
1. Click **+ Import** (or drag files from File Explorer onto the bin) to add media. Supported file dialogs accept `.mp4`, `.mov`, `.mkv`, `.avi`, `.webm`, `.m4v`, `.wav`, `.mp3`, `.m4a`, `.aac`, `.flac`, `.png`, `.jpg`, `.jpeg`.
2. Use the search box to filter by name.
3. Click the **New Folder** icon to organize assets into folders, and use the sort menu to reorder items.
4. Drag any asset straight onto a timeline track, or select a file and press `Shift+O` to preview it in the **Source** monitor.
5. **Proxy mode dropdown** (`Proxies: heavy` / etc.) lets CutPro generate lightweight short-GOP proxy files for heavy media (such as 4K or long-GOP clips) in the background. You can also toggle proxy playback globally from the lightning **Proxy** icon in the top bar. **Exports always use original full-resolution files, never proxies.**

---

## Audio (`Audio`)

**Where to find it:** Second icon on the left rail.

Contains four tabs: **Music**, **Effects**, **Project**, and **Record**.
- **Music / Effects:** Built-in procedural sounds synthesized locally on your computer. Free to use with no credit needed. Hover to preview, click to add at the playhead, or use the background-music button to span the timeline.
- **Project:** Lists audio clips and video files with sound, lets you import your own audio, extract sound **From video**, add credit/license notes, and **Copy credits** for video descriptions.
- **Record:** Records a voiceover directly onto a Voiceover track using a selectable microphone.

See [Audio & Captions](audio-and-captions.md) for step-by-step instructions.

---

## Text (`Text`)

**Where to find it:** Third icon on the left rail.

**What it does:** Lets you add default titles, styled text presets, and saved custom text styles.

**How to use it:**
1. Browse or search presets.
2. Click a preset (or drag it onto a video track above your footage) to insert a text clip at the playhead.
3. Select the text clip on the timeline and edit its words, font, color, stroke, shadow, background box, and animation in the **Inspector → Text** and **Anim** tabs.

---

## Stock (`Stock`)

**Where to find it:** Fourth icon on the left rail.

**What it does:** Provides built-in **Videos** and **Pictures** drawn locally on your computer in the aspect ratio of your active sequence (no internet required).

**How to use it:**
1. Switch between **Videos** and **Pictures**.
2. Filter with the search box or category chips.
3. Click an item to add it to your project and timeline.

---

## Images (`Images`)

**Where to find it:** Fifth icon on the left rail.

**What it does:** Opens a built-in still-image editor with five tabs: **Edit**, **Retouch**, **Cutout**, **Design**, and **Create**.

- **Edit:** Auto tone (`Light and color`), `Brighten shadows`, `Remove noise`, `Detail`, brush-based object removal, text removal, and `Original / 2x / 3x / 4x` resizing.
- **Retouch:** Face smoothing, even skin tone, brighten face, whiten teeth, brighten/enlarge eyes, slimmer face (face detection uses Windows WinRT APIs on supported systems).
- **Cutout:** Background removal and custom background replacement (requires a compatible local ONNX matting model).
- **Design:** Layout and text design templates for thumbnails and social graphics.
- **Create:** Optional local Stable Diffusion 1.x / LCM ONNX image generation (**no model is bundled or downloaded**; requires a user-supplied 2–4 GB ONNX model folder).

---

## Stickers (`Stickers`)

**Where to find it:** Sixth icon on the left rail.

**What it does:** Provides static and animated overlays.

**How to use it:**
1. Browse built-in vector stickers by category or search.
2. Click the import button to add your own `.png`, `.gif`, `.svg`, `.jpg`, `.jpeg`, `.bmp`, `.ico`, or sprite-sheet `.json` sticker.
3. Drag onto a track above your video. Resize, move, rotate, and set looping or playback rate in **Inspector → Basic** and **Anim**.

---

## Effects (`Effects`)

**Where to find it:** Seventh icon on the left rail.

Contains three tabs: **Filters**, **Video FX**, and **Transitions**.
- **Filters:** 1-click visual color looks with adjustable intensity.
- **Video FX:** Stackable GPU shader effects (stylize, glow, halation, film grain, overlays, etc.).
- **Transitions:** Single-track and cross-clip GLSL transitions (cross dissolve, directional wipes, zoom, slide, blur, and more), including saving and exporting custom `.cptran` transition presets.

**How to use them:**
1. Drag a **Filter** or **Video FX** onto a clip (or onto an **Adjustment Layer** to affect all tracks below it).
2. Drag a **Transition** onto the cut between two adjacent clips (or click the clip and choose **Add Cross Dissolve** from the context menu).
3. Adjust parameters in **Inspector → FX** (or the **Transition Inspector** when a transition is selected).

---

## Captions (`Captions`)

**Where to find it:** Eighth icon on the left rail.

Provides **Create**, **Edit**, **Style**, **Translate**, and **Voice** tabs. See [Audio & Captions](audio-and-captions.md) for the complete step-by-step guide, including local Whisper model setup.

---

## Templates (`Templates`)

**Where to find it:** Ninth icon on the left rail.

**What it does:** Lets you start videos from built-in layouts or your own reusable `.cptpl` templates with replaceable media placeholders.

**How to use it:**
1. Search or filter templates by category.
2. Click a template card to load it. If your current project has unsaved edits, CutPro asks **Save / Don't Save / Cancel** first.
3. Open **Placeholder Slots** and drag media from the **Media** bin onto each slot (or click **Replace**) to swap in your own clips while keeping timing, transitions, effects, and text styles.
4. To save your own project as a template, choose **File → Save as Template (.cptpl)...**. Local file paths and per-file analysis data are stripped automatically when exporting `.cptpl` templates.

---

Next: [Timeline & Precision Editing](timeline-and-editing.md)
