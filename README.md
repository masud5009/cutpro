# CutPro

CutPro is a fast, offline desktop video editor for Windows that combines easy creative editing with precision multi-track timeline, color, masking, and audio tools.

- **Lightweight by design:** Runs smoothly on everyday laptops with **8–16 GB RAM** and integrated graphics (Intel UHD / Iris Xe, AMD Radeon).
- **Offline and private:** No accounts, no cloud uploads, no watermarks, and no paid APIs required.
- **Clean licensing:** Built only with LGPL and permissive open-source libraries (no GPL or non-free components bundled). See [THIRD_PARTY_LICENSES.md](docs/THIRD_PARTY_LICENSES.md) and [RELEASE_AUDIT.md](docs/RELEASE_AUDIT.md).

![CutPro main workspace](docs/user-guide/screenshots/main-workspace.png)

## System Requirements

- **Operating System:** Windows 10 or Windows 11 (64-bit)
- **Memory (RAM):** 8 GB minimum (16 GB recommended for 4K or many layers)
- **Graphics:** Integrated GPU (Intel UHD / Iris Xe, AMD Radeon) or dedicated GPU with Direct3D 11 support
- **Storage:** About 200 MB for the app, plus space for your videos, exports, and optional proxies/caches
- **Optional:** Hardware encoding support (Intel Quick Sync, AMD AMF, or Windows Media Foundation) for H.264 / H.265 / AV1 export; local model files if you choose to use optional AI features

## How to Install

### Option 1: Windows Installer
1. Run `CutPro-Setup-0.1.0-win64.exe`.
2. Follow the setup steps (installs per user without needing administrator rights).
3. Launch **CutPro** from the Start menu or desktop shortcut.

> **Uninstalling safely:** Default uninstall removes only CutPro's own files and shortcuts. Your projects, exported videos, recordings, templates, settings, and recovery files in `%LOCALAPPDATA%\CutPro\CutPro` are never deleted. An optional cache cleanup checkbox (unchecked by default) removes only regenerable cache folders.

### Option 2: Portable ZIP
1. Extract `CutPro-0.1.0-win64-portable.zip` to any folder.
2. Run `CutPro.exe`.

### Build from Source (Developers)
CutPro uses C++20 (Visual Studio 2022 / MSVC 19.30+), CMake, `vcpkg`, and Qt 6.8 (LGPLv3). See [AGENTS.md](AGENTS.md) and [docs/PLAN.md](docs/PLAN.md) for architecture and build commands.

## Quick Start

1. **Import media:** Click **+ Import** in the **Media** panel (top left) or drag video, audio, or image files into the bin.
2. **Add clips to the timeline:** Drag a clip onto `V1 • Main Video` (or `A1 • Main Audio`).
3. **Play and edit:** Press `Space` to play or pause, `Left` / `Right` to step one frame, and `S` (or `Ctrl+B`) to split a clip at the playhead.
4. **Adjust clips:** Select a clip and use the **Inspector** (top right) for position, scale, color, effects, masks, speed, and audio.
5. **Save your project:** Press `Ctrl+S` to save a `.cutpro` file. CutPro saves atomically and asks to **Save / Don't Save / Cancel** before closing or switching projects with unsaved edits.
6. **Export:** Click **Export** (top right) or press `Ctrl+E`, choose a preset (such as `1080p HD` or `Shorts, Reels, TikTok`), and click **Export**.

## User Documentation

Read the full user guide in **[docs/user-guide/index.md](docs/user-guide/index.md)**:

- [Getting Started](docs/user-guide/getting-started.md) — workspace tour, creating/opening/saving projects, recovery protection
- [Media & Assets](docs/user-guide/media-and-assets.md) — all 9 left-rail browsers (Media, Audio, Text, Stock, Images, Stickers, Effects, Captions, Templates)
- [Timeline & Editing](docs/user-guide/timeline-and-editing.md) — tools (`V`/`B`/`N`/`Y`/`U`), frame grid, resizing, tracks, markers, multicam, nested sequences, adjustment layers
- [Preview & Dual-Monitor](docs/user-guide/preview-and-dual-monitor.md) — transport bar, Source monitor, pop-out preview window, fullscreen, quality modes
- [Inspector, Color, FX & Curves](docs/user-guide/inspector-and-effects.md) — every Inspector tab, Color Wheels/Curves/LUTs, Video Scopes, Keyframe Graph Editor, Image Studio
- [Audio & Captions](docs/user-guide/audio-and-captions.md) — Audio Browser, voiceover recording, Audio Mixer & DSP, Spectral Noise Reduction, Captions & Transcript
- [Export & Interchange](docs/user-guide/export-and-interchange.md) — Export Dialog, Export Queue, encoder fallback advice, Convert, Upscale, Collect, Missing Files, XML/EDL
- [Menus, Dialogs & Shortcuts](docs/user-guide/menus-dialogs-and-shortcuts.md) — every menu, dialog, and keyboard shortcut
- [Troubleshooting & Known Limits](docs/user-guide/troubleshooting-and-limits.md) — recovery files, cache cleanup, common errors, honest limitations

## Honest Notes on Current Limitations

- **AI models are not bundled:** Auto Captions (Whisper), AI background removal (ONNX), translation (Marian), image generation (SD 1.x/LCM ONNX), and Real-ESRGAN upscaling require you to place compatible local model files in `%LOCALAPPDATA%\CutPro\CutPro\models\`. CutPro does not download models automatically.
- **Audio noise reduction is spectral:** CutPro uses its built-in zero-allocation spectral noise reducer (no AI audio denoise model is installed or bundled).
- **No GPL encoders:** Export uses hardware encoders (Intel QSV, AMD AMF) and Windows Media Foundation (`h264_mf`, `hevc_mf`, `aac_mf`), plus CPU-based ProRes (`prores_ks`). AV1 export requires supported QSV or AMF hardware.
- **Installer notice:** Builds compiled with Inno Setup 7.1.1 show its `Non-commercial use only` notice until replaced with a commercial license for commercial distribution.

## Project Documentation

- [Architecture & Plan](docs/PLAN.md)
- [Release & Licensing Audit](docs/RELEASE_AUDIT.md)
- [Third-Party Licenses](docs/THIRD_PARTY_LICENSES.md)
- [Engineering Rules](AGENTS.md)
