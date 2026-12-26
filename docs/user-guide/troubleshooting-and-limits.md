# Troubleshooting & Known Limitations

[Back to Table of Contents](index.md)

## Recovery Files

### Where Recovery Files Live
CutPro stores rotating autosaves and recovery backups in:
```text
%LOCALAPPDATA%\CutPro\CutPro\autosave\
```
- `recovery_latest.cutpro` and `recovery_1.cutpro` through `recovery_4.cutpro` hold up to 5 rotating snapshots.
- If you start editing a new session while an older recovery banner is still waiting, CutPro writes your new session's autosaves to `session_latest.cutpro` (through `session_4.cutpro`) so the older recovery files are **never overwritten**.

### How to Recover After a Crash
1. Reopen CutPro.
2. When the amber **Unsaved session recovery found** banner appears, click **Recover**.
3. Your recovered work opens marked **unsaved** (`*`).
4. Press `Ctrl+S` (or `Ctrl+Shift+S`) to save it to a permanent `.cutpro` file.
5. Only after the save succeeds (or after you explicitly click **Discard**) does CutPro delete the recovery files.

### What If the Latest Recovery File Is Damaged?
If `recovery_latest.cutpro` is empty or truncated (for example after a sudden power loss), CutPro automatically falls back through older rotating slots (`recovery_1.cutpro` … `recovery_4.cutpro`) and tells you which backup slot succeeded.

### Why Does the Recovery Banner Stay After "New Project" or "Don't Save"?
By design. CutPro never deletes an unrecovered/undiscarded recovery file until you either **Recover and Save** it or explicitly click **Discard**.

---

## Uninstall & Cache Cleanup Policy

- **Default uninstall:** Removes only the installed application folder, shortcuts, and installer entry. It **never** deletes your `.cutpro` projects, exported videos, or `%LOCALAPPDATA%\CutPro\CutPro`.
- **Optional cache cleanup checkbox** (unchecked by default): Removes only regenerable cache subfolders (`thumbnails`, `waveforms`, `proxies`, `mattes`, `renders`, `cache`) plus Qt's `qtpipelinecache-*` folders inside `%LOCALAPPDATA%\CutPro\cache`.
- **Always preserved on uninstall:** `recordings/`, `generated_audio/`, `speech/`, `images/`, `sound_library/`, `stock_library/`, `fonts/`, `templates/`, `text_presets/`, `transitions/`, `color_presets/`, `autosave/`, `models/`, settings JSON files (`favorites.json`, `shortcuts.json`, `performance.json`, `export_queue.json`, `timeline_layout.json`, `preview_window.json`).

---

## Common Problems & Fixes

### "This PC cannot encode \<codec\> at \<width\> x \<height\> and \<fps\> fps"
- **Cause:** Your GPU driver or Windows Media Foundation does not support that codec at that resolution/frame rate (common with `AV1` on older integrated GPUs or very high resolutions).
- **Fix:** Click the **Use \<codec\>** button in the amber warning banner (usually `H.264`, `H.265`, or `ProRes (MOV)`), or lower the resolution / frame rate.

### Playback Stutters or Uses High RAM on an 8 GB Laptop
1. Turn on the **Proxy** toggle (lightning icon in the top bar) and keep **Proxies: heavy** enabled in the **Media** bin.
2. Switch the preview quality dropdown to **`Auto`** or **`Fast`** (skips heavy live effects while playing, restores them on pause and export).
3. Open **Edit → Memory and Caches...** while paused and click **Clear preview RAM**.
4. Pre-render dense sections with `Shift+Return`.

### Pop-Out Preview Window Opened Off-Screen After Unplugging a Monitor
CutPro automatically checks connected screens when popping out and when monitors are removed. If a saved monitor is disconnected, CutPro centers the pop-out window safely on your primary screen.

### Frame Grid Lines Are Not Visible on the Timeline
Frame lines automatically hide when zoomed out so frames would be closer than `6 px` apart. Zoom in with the zoom slider (up to `1200 px/s`) or press `=` until individual frames are at least `6 px` wide.

### A Save Failed When Closing or Switching Projects
CutPro will **not** continue closing, creating a new project, opening another file, or applying a template if saving fails. Check disk space, write permissions, or drive connectivity, then use **File → Save Project As...** to save to a writable location.

### Auto Captions / AI Background Removal / Translation / Image Gen Says No Model Found
CutPro does **not** bundle or download AI models automatically. Place your own compatible permissive-licensed local model files under `%LOCALAPPDATA%\CutPro\CutPro\models\` (or select the file when prompted by the feature). Runtime guards reject known GPL/non-commercial matting models (`rvm_*`, `rmbg-1.4*`).

---

## Honest List of Current Limitations

- **AI models not bundled:** Whisper GGML captions, ONNX video matting, Marian translation, Stable Diffusion 1.x/LCM image generation, and Real-ESRGAN upscaling require user-supplied local model files.
- **Spectral-only audio noise reduction:** CutPro includes a built-in spectral noise reducer; no AI audio denoise model (`RNNoise` / ONNX) is bundled or installed.
- **Export formats & encoders:** Supports `MP4`, `MOV` (`ProRes`), `M4A`, and `WAV`. `MKV`, `WebM`, animated `GIF`, alpha-channel video export, and GPL encoders (`x264`/`x265`) are not included.
- **No Recent Projects / Preferences dialog yet:** Use **File → Open Project...** (`Ctrl+O`) to open saved `.cutpro` files.
- **Timeline editing gaps:** No marquee/lasso selection on the timeline canvas, fixed `50 px` track lane height, no on-clip audio fade/volume drag handles, and no Undo History list panel.
- **Audio & plugins:** No audio output device picker (uses Windows default device), no VST3/AU audio plugins, no OpenFX video plugins.
- **Color & scopes:** No node-based color graph, no ACES/OCIO or 10-bit HDR10/HLG mastering export pipeline, and scopes use `320×180` downsampled readback rather than full-resolution 10-bit GPU compute scopes.
- **Interchange:** FCP7 XML and CMX 3600 EDL only (some attributes such as audio pan, disabled clips, unsupported speed ramps, and channels beyond stereo are skipped). No `AAF`, `OMF`, `FCPXML v1.10+`, or `OTIO`.
- **Installer notice:** Builds compiled with Inno Setup 7.1.1 show its `Non-commercial use only` notice; replace with a commercial license before commercial distribution, and complete the H.264/HEVC/AAC patent audit noted in [RELEASE_AUDIT.md](../RELEASE_AUDIT.md).
- **Platform:** Windows 10/11 (x64) only for now (engine boundaries are designed for future macOS/Linux ports).

---

Back to [Table of Contents](index.md) · [README.md](../../README.md)
