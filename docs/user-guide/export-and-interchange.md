# Export, Convert, Upscale & Interchange

[Back to Table of Contents](index.md)

## Export Dialog (`Ctrl+E`)

Click **Export** in the top bar or press `Ctrl+E`. **Exports always use original full-resolution media files, never proxies.**

![Export Dialog](screenshots/export-dialog.png)

### Presets
- **Video:** `1080p HD`, `2K (1440p)`, `4K Ultra HD`, `Draft 720p`, `Master (ProRes)`, `Small file (25 MB)`
- **Social media:** `YouTube`, `Shorts, Reels, TikTok`, `X`
- **Sound only:** `Sound (M4A)`, `Sound (WAV)`

### One File vs Several Presets
- **One file:** Pick a preset or customize **Format** (`MP4`, `MOV`, `M4A`, `WAV`), **Codec** (`H.264`, `H.265`, `AV1`, `ProRes`), **Resolution**, **Frames per second**, rate mode (**Quality**, **Bitrate**, or **File size** target in MB), **Include sound**, **Sound quality** (`128`–`320 kbps`), and **Only a part (seconds)** for custom in/out range export.
- **Several presets:** Check multiple presets to queue them all at once.

### Unsupported Codec Warnings & 1-Click Switch
CutPro tests hardware/OS encoders on your PC in the background when the Export or Convert dialog opens.
- If a chosen codec is **not** supported at your resolution/frame rate (for example, `AV1` on a PC without AV1 hardware encoding), an amber warning banner appears directly beneath the codec dropdown explaining **why** and suggesting a codec that **is** supported on your PC (such as `H.264`, `H.265`, or `ProRes (MOV)`).
- Click **Use \<codec\>** to switch automatically in one click.
- *Current limits:* Export uses **no GPL encoders** (`x264`/`x265` are not bundled). Video export relies on Intel QSV, AMD AMF, Windows Media Foundation (`h264_mf`, `hevc_mf`, `aac_mf`), and CPU-based `prores_ks` (`MOV`). Containers `MKV`, `WebM`, animated `GIF`, and alpha-channel video export are not yet supported.

### Export Queue
- Click **+ Add to Queue** to save export jobs without blocking your editing.
- Open the queue via **File → Export Queue...** or the **Queue** button in the top bar.
- Unfinished queue items are saved automatically; if CutPro closes before they finish, a startup banner lets you **Continue**, **Retry Interrupted**, **Open Queue**, or **Clear**.

---

## Convert or Compress Files

**Where to find it:** **File → Convert or Compress Files...**

Re-encodes or compresses standalone video and audio files (accepts common formats such as `.mp4`, `.mov`, `.mkv`, `.webm`, `.avi`, `.m4v`, `.mts`, `.m2ts`, `.ts`, `.wmv`, `.flv`, `.3gp`, `.mpg`, `.mpeg`, `.mp3`, `.wav`, `.m4a`, `.aac`, `.flac`, `.ogg`, `.opus`, `.wma`) using the same encoder availability checks and smart fallback suggestions as Export.

---

## Upscale Video

**Where to find it:** **File → Upscale Video...**

Upscales video files up to 4K using tiled GPU upscaling, or an optional local **Real-ESRGAN** ONNX model supplied by the user (**no model is bundled or downloaded**). Includes a free-disk-space check before writing output.

---

## Collect Project & Find Missing Files

- **Collect Project in One Folder...** (`File` menu): Copies your project and referenced media into one portable folder so you can archive or move it to another computer.
- **Find Missing Files...** (`File` menu): Scans for offline/moved media clips and helps you relink them cleanly.

---

## Import & Export Timeline (FCP7 XML & CMX 3600 EDL)

- **File → Import Timeline...**: Imports Final Cut Pro 7 XML (`xmeml` v4/v5) and CMX 3600 EDL timelines. Shows a clear report of any unsupported/skipped items and offers **Find Missing Files** when media paths are missing.
- **File → Export Timeline...**: Exports FCP7 XML or CMX 3600 EDL. Shows a report of unsupported/simplified features **before** writing.
- *Current limits:* Audio pan, disabled clips, unsupported speed ramps, and extra audio channels beyond stereo may be skipped or simplified during XML/EDL interchange. `AAF`, `OMF`, `FCPXML v1.10+`, and `OTIO` are not yet supported.

---

## Save as Template (`.cptpl`)

**Where to find it:** **File → Save as Template (.cptpl)...**

Packages your sequence as a reusable template with replaceable placeholder slots. Local file paths and per-file analysis data are stripped automatically for safe sharing.

---

Next: [Menus, Dialogs & Keyboard Shortcuts](menus-dialogs-and-shortcuts.md)
