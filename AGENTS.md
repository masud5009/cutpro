# CutPro — Engineering Rules & Agent Guidelines (`AGENTS.md`)

CutPro is a lightweight, high-responsiveness desktop video editor combining **CapCut's speed and approachability** with **selected Premiere Pro precision tools**. It targets **Windows first**, with clean platform boundaries for **macOS and Linux later**.

Every agent or contributor working in this repository MUST follow the requirements, constraints, and workflow defined in this document.

---

## 1. Target Hardware & Resource Budgets

- **Baseline machine**: Average consumer PC / laptop with **8–16 GB system RAM** and **integrated graphics only** (Intel UHD / Iris Xe, AMD Radeon iGPU — **shared CPU/GPU memory**, no dedicated VRAM assumed).
- **Working-set ceiling**:
  - **8 GB RAM profile**: Keep total process RAM + shared GPU allocations **< 1.5 GB** under normal editing load (default decoded frame cache cap: `256 MB`, GPU texture pool cap: `192 MB`, audio/waveform/thumbnail caches: `128 MB` combined).
  - **16 GB RAM profile**: Keep total working set **< 3.0 GB** (default decoded frame cache cap: `512 MB`, GPU texture pool cap: `384 MB`).
- **Mandatory low-spec design practices**:
  - Store decoded video frames in **NV12** (`1.5 bytes/px`) or **P010** where needed—never cache uncompressed RGBA8 (`4 bytes/px`) frames in RAM. Perform YUV-to-RGB conversion on the GPU in GLSL shaders.
  - Pool and recycle `QRhiTexture` buffers by `(width, height, format)` bucket rather than allocating/freeing textures per frame.
  - Support automatic and manual **proxy media** (540p/720p short-GOP H.264) and **preview scaling** (Full / 1/2 / 1/4 resolution during playback, sharpening to full resolution on pause).
  - Load AI models (`whisper.cpp`, `ONNX Runtime`) **on demand** for background jobs and **unload weights from RAM** once idle or finished.
  - Virtualize all QML timeline clip, thumbnail, and waveform items so only visible viewport ranges are instantiated.

---

## 2. Product Feature Scope

### Core Features (CapCut-Style)
- Media import & asset management (video, audio, images, LUTs, stickers, fonts)
- Intuitive timeline with magnetic/free modes and snapping
- Cut, trim, split, delete, linked A/V clips
- Rich text & animated titles
- Static & animated stickers / overlays
- Single-track & cross-clip transitions
- 1-click visual filters & effects
- Audio tracks, volume, fades, mute/solo, voiceover/music workflow
- Constant speed control, reverse playback, freeze frames
- Reusable project templates with replaceable media placeholders
- On-device Auto Captions (speech-to-text with word-level timing)
- On-device AI Background Removal (video matting)
- Export presets (1080p/4K, vertical 9:16 social presets, draft, audio-only)

### Advanced Features (Premiere Pro-Style)
- Multi-track timeline with sync-lock and **Ripple, Roll, Slip, and Slide** trim tools
- Property **Keyframes with cubic Bezier easing** (Hold, Linear, Smooth/Aligned/Broken Bezier tangents) and curve editor
- **Color correction**: Lift/Gamma/Gain/Offset wheels, RGB & Hue/Sat curves, `.cube` 3D LUTs, and real-time GPU scopes (Waveform, RGB Parade, Vectorscope, Histogram)
- **Adjustment layers** and **nested sequences** (compound clips)
- **Bezier/shape masks** with feather/expansion/invert, **motion tracking**, and **blend modes**
- **Audio mixer** with per-track & master buses, parametric EQ, compressor/limiter, and spectral/AI noise reduction
- **Time remapping** (variable speed ramps with smooth speed curves)

---

## 3. Technology Stack

| Layer | Technology | Notes |
| :--- | :--- | :--- |
| **Language & Compiler** | C++20 on **Visual Studio 2022 (MSVC 19.30+)** | Required for `std::atomic<std::shared_ptr<...>>` and full `/std:c++20` (`/W4`, `/permissive-`) |
| **Build & Dependencies** | CMake + `vcpkg` (manifest mode, non-Qt libs only) | `vcpkg.json` manages `ffmpeg` (`"default-features": false` + explicit LGPL features), `nlohmann-json` (MIT), `gtest`, etc.; custom triplets live in `triplets/` (`VCPKG_OVERLAY_TRIPLETS`) |
| **UI Framework** | **Qt 6.7+ (prefer Qt 6.8 LTS)** (`QtQuick` / QML / `QtQuickControls2`) | Installed externally via **Qt Online Installer** or `aqtinstall` (NOT built via `vcpkg`); LGPLv3 modules only; `QQuickRhiItem` requires Qt 6.7+ |
| **GPU Rendering** | Qt RHI (`QRhi` in `Qt6::Gui`, public in Qt 6.6+) + GLSL | Vulkan-style GLSL compiled via `qsb` (Qt Shader Baker) to D3D11/D3D12/Vulkan/Metal/GL |
| **Serialization** | `nlohmann-json` (MIT) | Versioned JSON project, template, and autosave serialization inside pure-C++ `cutpro_core` |
| **Media & Codecs** | FFmpeg libraries (**LGPL v2.1+ shared build**) | `avformat`, `avcodec`, `avutil`, `swscale`, `swresample` (`"default-features": false` in `vcpkg.json`) |
| **HW Acceleration** | `D3D11VA` / Intel Quick Sync (`QSV`) / AMD `AMF` | OS `Media Foundation` (`h264_mf`/`hevc_mf`/`aac_mf`) & `libopenh264` / FFmpeg LGPL / `dav1d` fallbacks |
| **Audio I/O & Denoise** | `miniaudio` (added in Step 1.7) + `RNNoise` (BSD-3-Clause, Phase 4) | WASAPI shared low-latency backend on Windows; cross-platform ready |
| **Speech-to-Text** | `whisper.cpp` (added in Phase 3) | Quantized GGML models, CPU (AVX2) + iGPU acceleration |
| **AI Inference** | `ONNX Runtime` (added in Phase 3) | `DmlExecutionProvider` (DirectML for Intel/AMD/NVIDIA GPUs) + CPU fallback |
| **Unit & Integration Tests** | `GoogleTest` (`gtest` / `ctest`) | Headless tests across all engine modules and ViewModels |
| **Packaging** | CMake `install` / CPack + **Inno Setup** (`ISCC`) | Standalone folder layout & Windows desktop installer (Step 5.2) |

---

## 4. Non-Negotiable Architecture & Licensing Rules

### Rule 1: Strict Engine / UI Separation
- Engine libraries (`cutpro_core`, `cutpro_media`, `cutpro_render`, `cutpro_audio`, `cutpro_ai`, `cutpro_export`) MUST NEVER include or link `QtQuick`, `QtQml`, `QtWidgets`, or any files under `src/app/`.
- `cutpro_core` (time, data model, timeline edit logic, undo/redo commands, JSON serialization, job scheduler) MUST remain **pure C++20** with zero Qt and zero FFmpeg dependencies.
- `cutpro_render` uses `Qt6::Gui` (`QRhi`) only, enabling completely headless offscreen rendering for exports and automated `GoogleTest` frame verification.
- The QML UI (`src/app/`) interacts with the engine exclusively through C++ Controllers/ViewModels, commands, and asynchronous signals/snapshots.

### Rule 2: Off-UI-Thread Execution & Real-Time Audio Safety
- **UI Thread**: Input handling, QML rendering, and lightweight state binding ONLY. Never perform file I/O, media probing, FFmpeg decode/encode, proxy generation, AI inference, or blocking mutex waits on the UI thread.
- **Audio Callback Thread (`miniaudio`)**: Strictly real-time safe—**zero heap allocations (`new`/`malloc`), zero mutex locks, zero disk I/O, zero system calls**. Communicate solely via pre-allocated lock-free ring buffers and atomics.
- **Background Pools**: Decode, audio prefetch, proxy transcoding, thumbnails/waveforms, AI inference, and export run on dedicated, bounded worker threads with cancellation tokens (`std::stop_token`) and automatic throttling during active playback.
- **Lock-Free Read Snapshots**: Timeline edits produce immutable, structurally shared `SequenceSnapshot` objects (`std::shared_ptr<const SequenceSnapshot>`) so playback, render, and audio workers evaluate frames without contending with UI edits.

### Rule 3: Proxy Workflow & Bounded Caches
- Every in-memory and on-disk cache MUST have a hard configurable byte/item ceiling and deterministic eviction policy (LRU / playhead-window distance). Unbounded `std::map`/`std::vector` frame caches are forbidden.
- Proxy resolution must be transparent to timeline coordinates: edits operate on canonical `MediaAsset` IDs and `RationalTime`; the media resolver selects proxy streams during interactive preview (when enabled) and **automatically switches to original full-resolution media during export**.

### Rule 4: Zero GPL / Zero Non-Free Components & Commercial Patent Hygiene
- **Strictly forbidden**: Any GPL, AGPL, or non-free/non-commercial dependency or AI model weight.
  - FFmpeg MUST be built **without** `--enable-gpl` and **without** `--enable-nonfree` (NO `x264`, `x265`, `vidstab`, `frei0r`, `fdk-aac`, GPL `rubberband`).
  - Qt usage is restricted to **LGPLv3** modules (NO Qt Charts, Qt DataVisualization, etc.).
  - Link LGPL libraries (`FFmpeg`, `Qt`) dynamically as shared `.dll` files to preserve clean LGPL dynamic relinking compliance.
  - All bundled or downloadable AI models and DSP libraries (Whisper, matting, tracking, and `RNNoise` [BSD-3-Clause] when added) MUST carry permissive commercial-friendly licenses (MIT, Apache-2.0, BSD).
- **Commercial Codec Patent Check (H.264 / HEVC / AAC)**:
  - Before any commercial distribution, perform an explicit **patent licensing audit for H.264, HEVC, and AAC**.
  - Note that **`libopenh264` compiled from source via `vcpkg` does NOT include Cisco's MPEG-LA patent royalty coverage** (Cisco's patent pass-through applies solely to Cisco's prebuilt binary module downloaded under Cisco's license terms). Prefer Windows OS `Media Foundation` (`h264_mf`, `hevc_mf`, `aac_mf`) and hardware vendor encoders (`QSV`, `AMF`) on Windows where applicable.
- Every newly introduced third-party library or model (including `RNNoise` in Phase 4) MUST be verified and recorded in `docs/THIRD_PARTY_LICENSES.md`.

### Rule 5: Design the Data Model for Advanced Features from Day 1
Never write throwaway MVP shortcuts that require rewriting the project schema later:
- **Time & VFR Media**: Always use exact `RationalTime` / `TimeRange` (never `float`/`double` seconds for timeline cut points or durations) to prevent frame drift at `23.976` / `29.97` / `59.94` fps and `48 kHz` audio. Explicitly support **Variable Frame Rate (VFR)** media via PTS-based decode/seek lookup—never assume constant `frameIndex / fps` when mapping timestamps to decoded frames.
- **Color Space Metadata**: Store explicit `ColorSpace` metadata (`BT.601`, `BT.709`, `BT.2020` matrix/primaries, transfer function, and limited/full YUV range) on `MediaAsset` and decoded frames so GPU `NV12`/`P010`-to-RGB shaders convert accurately from Day 1.
- **Animation**: Represent animatable parameters with `AnimatableProperty<T>` supporting static values AND `Keyframe<T>` lists (Hold, Linear, Cubic Bezier with tangent modes) from the start.
- **Speed**: Represent clip speed with `TimeRemap` supporting both constant rate (`1.0x`, `2.0x`, reverse) and piecewise Bezier speed-ramp curves via a single clip-to-source time mapping API.
- **Sources & Hierarchy**: Represent clip sources polymorphically (`MediaClipSource`, `SequenceClipSource`, `AdjustmentLayerSource`, `GeneratorClipSource`) so nested sequences and adjustment layers fit natively without refactoring `Track` or `Clip`.
- **Compositing & Finishing**: Include `Transform2D`, `BlendMode`, `MaskList` (with tracker keyframe bindings), `ColorGrade` (basic, wheels, curves, LUT), `EffectStack`, and `AudioChannelStrip` in the core schema with versioned JSON serialization (`nlohmann-json`).

### Rule 6: Cross-Platform Portability Boundaries
- Keep Windows-specific APIs (`D3D11VA`, `Media Foundation`, `DirectML`, `ComPtr`, `WASAPI`) isolated behind clean abstract interfaces inside their respective engine subdirectories.
- Use `std::filesystem::path` (UTF-8 conversions handled cleanly on Windows), portable C++20 threading primitives, and `qsb` cross-compiled shaders so macOS (`VideoToolbox` / Metal) and Linux (`VAAPI` / Vulkan) backends drop in cleanly later.

---

## 5. Step-by-Step Build & Verification Workflow

1. **Follow `docs/PLAN.md` sequentially** — implement **one step at a time**.
2. **Do not start the next step** until the current step:
   - Compiles cleanly with zero errors (and clean `/W4` warnings on CutPro targets under Visual Studio 2022 / MSVC 19.30+),
   - Has automated `GoogleTest` coverage for the newly built functionality,
   - Passes **100% of `ctest`** tests, and
   - **Receives explicit user approval** — after every step passes compile + `ctest`, stop, report the results, and wait for user sign-off before beginning the next step.
3. **RAII & Memory Safety**: Wrap all C/COM handles (`AVFormatContext*`, `AVCodecContext*`, `AVFrame*`, `AVPacket*`, `SwsContext*`, `SwrContext*`, `ID3D11Device*`) in custom smart-pointer deleters or `Microsoft::WRL::ComPtr`. Raw `new`/`delete` and manual `av_frame_free` cleanup paths are disallowed outside dedicated RAII wrappers.

---

## 6. Working Rules for Every Task

- Read the existing code of the area first and reuse it. Do not build a second version of something that exists. Do not remove or weaken existing features or tests.
- Implement the task completely: no placeholders, no TODOs, no fake buttons, no simulated results.
- cutpro_core stays pure C++20 without Qt and FFmpeg. Engine libraries never include QtQuick, QtQml or QtWidgets.
- No file access, probing, decoding, AI work or blocking waits on the UI thread. Background workers are bounded, can be cancelled with std::stop_token, and slow down during playback. The audio callback never allocates, locks or does I/O.
- Every project edit can be undone and goes through ProjectController::executeCommand.
- Project JSON stays at schemaVersion 1. New fields are optional, and old projects must still open unchanged.
- Local file paths and per-file analysis data are removed when a .cptpl template is exported.
- Every cache has a hard limit. With the 8 GB profile the whole app (private memory plus GPU memory) stays below 1.5 GB. The last measured peak was 954 MB in a Release build with three 4K layers.
- Export always uses the original files, never proxies.
- Everything is free, offline and deterministic: no paid APIs, no GPL, AGPL or non-commercial code or models. Never download a file or model or add a dependency without asking the user first. Record every new dependency or model in docs/THIRD_PARTY_LICENSES.md.
- User interface: use Theme.qml and the Studio* components, monochrome icons through StudioIcon.qml plus assets/icons/<name>.svg, no emojis, short and plain English texts.
- Windows-only APIs stay behind abstract interfaces.
- Test gate: build without errors, /W4 warnings or QML warnings from CutPro code; 100% of ctest passes; "cutpro_app.exe --smoke-exit" returns 0 with empty stderr; "git diff --check" is clean. Add GoogleTest tests for all new behaviour. Never delete, skip or loosen a test to make it pass.
- Try the new feature in the real running app, not only in tests.
- When the gate passes, commit and push to main. Never force-push. Never commit build output, models, media files or secrets.
- Then stop and report: what was added, files changed, real test results, manual check steps, and honest limits, including everything that was not tested. Never claim a check that was not run. Wait for the user before starting other work.

### Build Commands (run from `D:\cutpro` in `cmd`)

```bat
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
cmake --build --preset local-debug
ctest --preset local-debug --output-on-failure -j 6
```

- Running `build\debug\cutpro_app.exe` needs `D:\dev\Qt\6.8.3\msvc2022_64\bin` on `PATH`.
- `CMakeUserPresets.json` is local and not in git.
