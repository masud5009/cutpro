# CutPro — Step 5.2 Release, Licensing & Portability Audit

This document records the pre-commercial compliance, dynamic-linking, codec patent, and cross-platform boundary audit for **CutPro 0.1.0**.

---

## 1. LGPL Dynamic-Linking & Zero-GPL Compliance

- **Qt 6.8.3 LTS** (`Core`, `Gui`, `Qml`, `Quick`, `QuickControls2`, `Svg`, `ShaderTools`): linked dynamically as standalone shared `.dll` files and QML plugins via `windeployqt`. Zero GPL-only Qt modules (`QtCharts`, `QtDataVisualization`, `QtLottie`) are linked or shipped.
- **FFmpeg 9.1 (vcpkg)** (`avcodec`, `avformat`, `avutil`, `swresample`, `swscale`): built with `"default-features": false`, linked dynamically as standalone `.dll` files (`avcodec-63.dll`, `avformat-63.dll`, `avutil-61.dll`, `swresample-7.dll`, `swscale-10.dll`).
  - Enforced at runtime startup in `src/app/main.cpp` (`cutpro::media::isFfmpegLgplCompliant()`) and in `cutpro_media_tests` (`ffmpeg_license_guard_test.cpp`): rejects `--enable-gpl`, `--enable-nonfree`, `--enable-libx264`, `--enable-libx265`, `--enable-libfdk-aac`, `--enable-frei0r`, `--enable-libvidstab`, and `--enable-librubberband`.
  - Exact `avcodec_configuration()` string is displayed in `Help -> About & Open Source Licenses...` inside the app.
- **Other shipped runtime DLLs**:
  - `whisper.dll`, `ggml.dll`, `ggml-base.dll`, `ggml-cpu.dll` (MIT)
  - `onnxruntime.dll`, `onnxruntime_providers_shared.dll`, `DirectML.dll` (MIT)
  - `libvpl.dll` (MIT — Intel oneVPL dispatcher)
  - `libz.dll` (Zlib)
  - Non-debug MSVC C++ runtime DLLs (`vcruntime140*.dll`, `msvcp140*.dll`, `concrt140.dll`, etc.) via `InstallRequiredSystemLibraries` in Release builds.
- **Test/build tools excluded from distribution**: `gtest*.dll`, `gmock*.dll`, `pkgconf*.dll`, `.lib`, `.exp`, `.obj`, `.pdb` (in Release), and source headers/files are excluded and checked automatically by `tools/verify_release_bundle.ps1`.
- **Bundled license texts (`licenses/`)**:
  - `LGPL-2.1.txt`, `LGPL-3.0.txt`, `GPL-3.0.txt` (included solely as the companion text referenced by LGPL v3.0 Section 0 — CutPro uses zero GPL code), `FFmpeg-NOTICE.txt`, `MIT-whisper-cpp.txt`, `MIT-ggml.txt`, `MIT-libvpl.txt`, `AMD-AMF-NOTICE.txt`, `MIT-nlohmann-json.txt`, `miniaudio-LICENSE.txt`, `Zlib.txt`, `MIT-onnxruntime.txt`, `MIT-directml.txt`, `DirectML-NOTICE.txt`.
  - Full dependency inventory is shipped alongside `CutPro.exe` as `THIRD_PARTY_LICENSES.md`.

---

## 2. Pre-Commercial Codec & Model Patent Audit

> **Required legal review before commercial sale or broad public distribution.**

| Component / Format | Status in CutPro 0.1.0 | Notes for Legal Audit |
| :--- | :--- | :--- |
| **H.264 / AVC** | Hardware (`h264_amf`, `h264_qsv`) + Windows OS (`h264_mf`) | No software x264 or source-built `libopenh264` bundled. Source-built `libopenh264` does **not** carry Cisco's MPEG-LA patent coverage; keep using OS/HW encoders or perform explicit AVC patent review. |
| **HEVC / H.265** | Hardware (`hevc_amf`, `hevc_qsv`) + Windows OS (`hevc_mf`) | No software x265 bundled. Confirm regional HEVC patent pool obligations (Access Advance / Via LA) prior to commercial distribution. |
| **AV1** | Hardware (`av1_amf`, `av1_qsv`) | Royalty-free codec specification. |
| **AAC** | Windows OS (`aac_mf`) + FFmpeg native LGPL `aac` | Confirm AAC patent pool obligations prior to commercial distribution. |
| **Apple ProRes** | FFmpeg LGPL `prores_ks` | ProRes is a trademark of Apple Inc.; `prores_ks` is **not certified by Apple**. Do not market as Apple-certified. |
| **Whisper / Matting / Image Models** | **None bundled or auto-downloaded** | Users supply optional models locally under `%LOCALAPPDATA%\CutPro\CutPro\models\`. Runtime rejects `rvm_*` (GPL-3.0) and `rmbg-1.4*` (non-commercial). Stable Diffusion 1.x derivatives (OpenRAIL-M) must **not** be bundled or offered for download. |
| **Windows TTS / Face / OCR / Share** | OS-provided WinRT APIs (`windowsapp`) | Review Windows redistribution/commercial-use terms for recorded TTS speech output before commercial release. |

---

## 3. Installer & Uninstall Data-Safety Policy

- **Default install layout**: only `CutPro.exe`, runtime `.dll`s, Qt QML plugins, `assets/`, `licenses/`, and `THIRD_PARTY_LICENSES.md` — no source code is packaged.
- **Default uninstall**: removes only `{app}`, shortcuts, and the installer's Add/Remove Programs entry. Never deletes user projects, `Movies`/`Pictures`/`Documents` exports, or `%LOCALAPPDATA%\CutPro\CutPro`.
- **Opt-in cache cleanup** (checkbox unchecked by default, or `/CLEAN_CACHE=1`): deletes **only**:
  - `%LOCALAPPDATA%\CutPro\CutPro\thumbnails`
  - `%LOCALAPPDATA%\CutPro\CutPro\waveforms`
  - `%LOCALAPPDATA%\CutPro\CutPro\proxies`
  - `%LOCALAPPDATA%\CutPro\CutPro\mattes`
  - `%LOCALAPPDATA%\CutPro\CutPro\renders`
  - `%LOCALAPPDATA%\CutPro\CutPro\cache`
  - `qtpipelinecache-*` subdirectories inside `%LOCALAPPDATA%\CutPro\cache` (removing the parent `cache` folder only if empty).
- **Always preserved on uninstall**: `recordings/`, `generated_audio/`, `speech/`, `images/`, `sound_library/`, `stock_library/`, `fonts/`, `templates/`, `text_presets/`, `transitions/`, `color_presets/`, `autosave/`, `models/`, `export_queue.json`, `favorites.json`, `shortcuts.json`, and `performance.json`.

---

## 4. Cross-Platform OS-Abstraction Audit

Engine public headers under `src/*/include/` remain free of Windows SDK headers (`windows.h`, `winrt/*`, `d3d11*`). Windows-specific code is isolated in the following implementation files:

### Dedicated platform source files (clean swap points for macOS / Linux)
- `src/app/platform/system_share_win.cpp` (pair: `system_share_generic.cpp`)
- `src/ai/speech/system_speech_synthesizer_winrt.cpp` (pair: `system_speech_synthesizer_none.cpp`)
- `src/ai/imaging/system_finders_winrt.cpp` (pair: `system_finders_none.cpp`)
- `src/render/rhi/gpu_memory_dxgi.cpp`

### Guarded `#if defined(_WIN32)` sections (with portable fallbacks)
- `src/core/jobs/memory_budget_manager.cpp`, `src/core/jobs/memory_pressure.cpp` (`GlobalMemoryStatusEx`)
- `src/core/serialization/project_serializer.cpp` (UTF-8 path / file helpers)
- `src/ai/runtime/app_data_path.cpp` (`_wdupenv_s("LOCALAPPDATA")`)
- `src/ai/runtime/onnx_session_factory.cpp` (DirectML EP + CPU fallback)
- `src/ai/removal/object_removal_cache.cpp`, `src/ai/segmentation/alpha_matte_cache.cpp` (Windows file helpers)
- `src/audio/engine/audio_output_device.cpp`, `src/audio/engine/voice_recorder.cpp` (`miniaudio` WASAPI/DirectSound/WinMM backend selection)
- `src/media/proxy/proxy_disk_cache.cpp`, `src/media/proxy/proxy_generator.cpp` (Windows path/file helpers)
- `src/export/pipeline/cover_frame_exporter.cpp`, `src/export/pipeline/mux_util.h`, `src/export/queue/export_queue_store.cpp` (Windows path/file helpers)
- `src/render/rhi/rhi_context.cpp`, `src/render/rhi_info.cpp` (D3D11 backend selection)
- `src/app/controllers/project_controller.cpp`, `src/app/controllers/timeline_exchange_controller.cpp`, `src/app/controllers/upscale_controller.cpp` (UTF-8/long-path/Win32 helpers)

### Known follow-up for future macOS / Linux ports
- Add `VideoToolbox` (macOS) / `VAAPI` (Linux) decode & encode backends behind existing `VideoDecoder` and `HwSwEncoderSelector` interfaces.
- Add Metal / Vulkan `QRhi` backend selection in `rhi_context.cpp`.
- Add platform memory-query implementations for `memory_budget_manager.cpp` / `memory_pressure.cpp` and `gpu_memory_dxgi.cpp`.
