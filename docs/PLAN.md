# CutPro — Architecture & Phased Implementation Plan

## 1. Vision & Design Goals

**CutPro** is a native desktop video editor engineered to combine **CapCut's immediate, template-driven ease of use** with **Premiere Pro's precision editing, color, masking, and audio finishing tools**.

- **Platform strategy**: Windows 10/11 (x64) first, architected with clean OS/hardware abstraction seams for macOS and Linux later.
- **Hardware target**: Mainstream laptops and desktops with **8–16 GB shared RAM** and **integrated GPUs** (Intel UHD / Iris Xe, AMD Radeon Graphics — no discrete GPU required).
- **Responsiveness target**: `< 1.5 s` cold launch, zero UI-thread stalls, smooth timeline scrubbing via short-GOP proxies and coalesced decode requests, and strict byte-bounded caches.
- **License posture**: **100% GPL-free and non-free-free** (LGPLv2.1+/LGPLv3 dynamically linked + MIT/BSD/Apache-2.0 permissive libraries and AI weights).

---

## 2. System Architecture

### 2.1 Layered Module Dependency Graph

The video/audio/AI engine is strictly separated from the Qt Quick/QML desktop UI.
- **Compiler & C++ baseline**: **Visual Studio 2022 (MSVC 19.30+)** with `/std:c++20` (required for lock-free `std::atomic<std::shared_ptr<...>>` and modern C++20 support).
- **Qt 6 baseline & provisioning**: **Qt 6.7+ (prefer Qt 6.8 LTS)** installed externally via the **official Qt Online Installer** or `aqtinstall` (never built from source in `vcpkg`). `QQuickRhiItem` requires Qt 6.7+, and public `QRhi` in `Qt6::Gui` requires Qt 6.6+.
- **Engine isolation**: `cutpro_core` is pure C++20 (+ MIT `nlohmann-json`); `cutpro_render` links `Qt6::Gui` (`QRhi`) only, without any `QtQuick` or `QtQml` dependency.

```mermaid
flowchart TD
    UI["cutpro_app (Qt 6 Quick / QML + ViewModels + QQuickRhiItem)"]

    EXPORT["cutpro_export (Offscreen Render + Audio Bounce + HW/SW Mux/Encode)"]
    RENDER["cutpro_render (Qt RHI + GLSL Shaders + Color/LUT/Masks/Scopes)"]
    AUDIO["cutpro_audio (miniaudio WASAPI + Mixer + EQ/Comp/Denoise DSP)"]
    AI["cutpro_ai (whisper.cpp + ONNX Runtime DirectML/CPU)"]
    MEDIA["cutpro_media (FFmpeg LGPL Probe/Decode + HW Accel + NV12 Cache + Proxies)"]
    CORE["cutpro_core (Pure C++20: RationalTime, Data Model, Edit Tools, Undo/Redo, JSON, Jobs)"]

    UI --> EXPORT
    UI --> RENDER
    UI --> AUDIO
    UI --> AI
    UI --> MEDIA
    UI --> CORE

    EXPORT --> RENDER
    EXPORT --> AUDIO
    EXPORT --> MEDIA
    EXPORT --> CORE

    RENDER --> MEDIA
    RENDER --> CORE

    AUDIO --> MEDIA
    AUDIO --> CORE

    AI --> MEDIA
    AI --> CORE

    MEDIA --> CORE
```

### 2.2 Threading & Data-Flow Model

All heavy work runs off the UI thread. Edits on the UI thread mutate the authoritative `Project` via reversible `ICommand` objects and publish an immutable, structurally shared `std::shared_ptr<const SequenceSnapshot>` (`atomic_store` / `std::atomic<std::shared_ptr<...>>`) consumed lock-free by playback, render, and audio workers.

```mermaid
flowchart LR
    subgraph UI_Thread["UI Thread (Qt Main)"]
        QML["QML Timeline / Inspector / Viewport"]
        CMD["CommandStack (Undo/Redo)"]
        QML --> CMD
    end

    SNAP[["Immutable SequenceSnapshot (Shared Const State)"]]
    CMD --> SNAP

    subgraph Audio_Threads["Audio Subsystem"]
        APREF["Audio Decode & Resample Worker"]
        RING[["Lock-Free PCM Ring Buffer"]]
        MA["miniaudio WASAPI Callback (Master Clock)"]
        APREF --> RING --> MA
    end

    subgraph Video_Threads["Video & GPU Subsystem"]
        DEC["Bounded Decode Pool (D3D11VA/QSV/AMF/CPU)"]
        FCACHE[["Byte-Bounded NV12 FrameCache"]]
        RHI["Compositor / QRhi Render Worker"]
        DEC --> FCACHE --> RHI
    end

    subgraph BG_Threads["Throttled Background Workers"]
        PROXY["Proxy & Waveform/Thumb Generator"]
        AIW["AI Worker (Whisper / ONNX DirectML)"]
        EXP["Headless Export Pipeline"]
    end

    SNAP -.-> APREF
    SNAP -.-> DEC
    SNAP -.-> RHI
    SNAP -.-> EXP
    MA -. "Atomic Master Audio Clock" .-> RHI
    RHI -. "Shared QRhiTexture" .-> QML
```

- **Scrubbing responsiveness**: Moving the playhead issues a sequence-numbered frame request; the `ScrubCoalescer` drops superseded intermediate frame requests immediately so decoders only seek/decode the latest playhead position.
- **Playback A/V sync**: `miniaudio`'s WASAPI output sample counter serves as the **master clock**; the video compositor presents the frame matching the current audio clock (dropping decode/composite of late frames smoothly if an integrated GPU spikes).
- **Background throttling**: Proxy transcoding, thumbnail generation, and AI jobs yield thread concurrency automatically whenever playback state transitions to `Playing`.

### 2.3 Architecture Decision: Custom C++20 Engine vs. MLT Framework

CutPro uses a **custom C++20 + FFmpeg + `QRhi` engine** rather than adopting the MLT Framework:
1. **Native Windows & MSVC Toolchain**: Builds cleanly with Visual Studio 2022 (`MSVC 19.30+`) and `vcpkg` without MSYS2/MinGW cross-toolchain friction.
2. **Strict LGPL Safety**: Avoids MLT's plugin ecosystem pitfalls where core transitions, filters, and stabilizers routinely pull in GPLv2/GPLv3 dependencies (`frei0r`, `vid.stab`, GPL `mlt` modules).
3. **Zero-Bottleneck GPU Pipeline & Rich Graph Model**: Feeds `D3D11VA` `NV12` surfaces directly into `QRhi` D3D11 shaders on integrated GPUs (avoiding MLT's historically CPU-oriented frame pipeline) while natively modeling immutable lock-free `SequenceSnapshot` trees, nested sequences, adjustment layers, speed ramps, and cubic Bezier keyframes.

---

## 3. Upfront Data Model (Core + Advanced Ready from Day 1)

Every advanced Premiere Pro capability is represented in `cutpro_core::model` from the initial schema (`schemaVersion = 1`) so later phases activate UI and evaluators without breaking saved projects or rewriting core structures.

| Concept | Day-1 Representation in `cutpro_core` | Enables |
| :--- | :--- | :--- |
| **Frame-Accurate Time & VFR** | `Rational { int64_t num, den }`, `RationalTime`, `TimeRange` + `MediaAsset::isVfr` PTS-driven timestamp mapping | Zero drift on `23.976` / `29.97` / `59.94` fps, `48 kHz` audio cuts, and **Variable Frame Rate (VFR)** phone/screen recordings (never assuming `frameIndex / fps`) |
| **Color Space Metadata** | `ColorSpace { Primaries, TransferFn, Matrix, Range }` (`BT.601` / `BT.709` / `BT.2020`, limited/full range) on `MediaAsset` & decoded frames | Accurate color-managed `NV12`/`P010` $\to$ RGB GPU conversion across legacy SD, HD Rec.709, and HDR/wide-gamut sources |
| **Project & Sequences** | `Project` owns `AssetLibrary` + `SequenceMap` (`SequenceId -> Sequence`), serialized via `nlohmann-json` | Multiple timelines, tabbed editing, and **Nested Sequences** (with DAG cycle check) |
| **Polymorphic Clip Sources** | `ClipSource = std::variant<MediaClipSource, SequenceClipSource, AdjustmentLayerSource, TextClipSource, StickerClipSource, SolidColorSource>` | Media clips, **Nested Sequences**, **Adjustment Layers**, Text/Captions, and Stickers share one unified `Clip` container |
| **Tracks & Sync Rules** | `Track` (`Video`, `Caption`, `Audio`) with `mute`, `solo`, `locked`, `syncLock`, `blendMode`, `AudioChannelStrip` | Multi-track compositing, **Ripple / Roll / Slip / Slide** trim edits respecting track lock & sync-lock |
| **Transitions** | `Transition` (`CutAlignment`: In/Center/Out, `duration`, `shaderId`, `ParameterMap`) | CapCut 1-click transitions & Premiere handle-aware cross-clip transitions |
| **Keyframes & Bezier Easing** | `AnimatableProperty<T>` (`staticValue` fast-path + sorted `std::vector<Keyframe<T>>` with `Hold`, `Linear`, `Bezier` and `Smooth`/`Aligned`/`Broken` 2D tangents) | Zero-overhead static sliders for casual edits + full **Bezier Curve Editor** for advanced motion/effects/audio |
| **Time Remapping** | `TimeRemap` (`Constant` rate + `PiecewiseBezierCurve` mapping clip-local time $\to$ source time, `reverse`, `preservePitch`, `FrameBlendMode`) | Simple `0.5x`–`100x` CapCut speed slider AND smooth Premiere **Speed Ramps** using one `mapToSourceTime()` API |
| **Color Grading** | `ColorGrade` struct on clips & adjustment layers: Basic controls, Lift/Gamma/Gain/Offset **Wheels**, cubic spline **Curves** (RGB + Hue/Sat/Luma), `.cube` **3D LUT** ref + intensity | 1-click filters/LUTs + full Premiere Lumetri-style grading evaluated in one consolidated GLSL color pass |
| **Masks & Tracking** | `std::vector<Mask>` on clips & effects (`Rect`, `Ellipse`, `BezierPath` `AnimatableProperty`, `feather`, `expansion`, `invert`, `MaskCombineMode`, optional `TrackerBinding`) | Shape vignettes, pen-tool Bezier masks, AI matte masks, and **Motion-Tracked** masks/stickers |
| **Compositing & Effects** | `Transform2D`, `BlendMode` (Normal, Multiply, Screen, Overlay, SoftLight, Add, Difference, etc.), ordered `std::vector<EffectInstance>` | Layer blending, stackable shader effects, and **Adjustment Layer** backdrop evaluation |
| **Audio Routing & DSP** | Clip-level `AudioClipSettings` (gain, pan, fade-in/out, denoise) + Track/Master `AudioChannelStrip` (`ParametricEQ` bands, `CompressorSettings`, `LimiterSettings`, meter atomics) | Simple clip volume/fades + full **Audio Mixer** with EQ, dynamics, and AI noise reduction |
| **Captions & Templates** | Word-timed `CaptionSegment` runs + `TemplateManifest` marking `PlaceholderSlot` clip IDs | Auto-captions with word highlight animations + CapCut-style drop-in **Templates** |

---

## 4. Memory, Hardware Acceleration & Licensing Design

### 4.1 Low-RAM & Integrated GPU Optimizations (8–16 GB RAM)
1. **NV12 End-to-End Pipeline**: Decoded frames stay in `NV12` (`1.5 B/px`) in RAM and upload to `R8` + `RG8` `QRhiTexture` planes (or zero-copy/D3D11 shared texture copy when decoded via `D3D11VA`), saving **62.5% RAM and memory bandwidth** vs RGBA8.
2. **Adaptive Memory Profiles**: Startup queries physical memory (`GlobalMemoryStatusEx`) and configures `MemoryBudgetManager`:
   - `<= 8 GB`: `256 MB` FrameCache, `192 MB` RHI TexturePool, `1/2` playback preview resolution auto-suggested for `>1080p` timelines.
   - `16 GB+`: `512 MB` FrameCache, `384 MB` RHI TexturePool (user-adjustable in Preferences).
3. **Consolidated Shader Uber-Pass**: Basic exposure/temp/tint + Color Wheels + Curves (1D LUT texture) + 3D LUT (`32^3` or `64^3` `RGBA16F` 3D texture) execute in a **single fragment pass** per clip to minimize integrated GPU fill-rate bandwidth.
4. **GPU Scopes on Downsampled Target**: Scopes compute from a `320x180` downsampled viewport texture only while the Scopes panel is open.
5. **Ephemeral AI Residency**: `whisper.cpp` (`ggml-base.q5_1` ~60 MB, or `ggml-small.q5_1` ~190 MB) and ONNX matting/denoise sessions are constructed for the job and destroyed on completion, returning all memory immediately.

### 4.2 Codec, Hardware Acceleration & Patent/License Matrix
- **Video Decode Priority**: `D3D11VA` $\to$ Intel `QSV` / AMD `AMF` $\to$ FFmpeg LGPL multi-threaded CPU (`h264`, `hevc`, `vp9`, `dav1d` for AV1). All seeking and frame lookups are **PTS-based** to handle **Variable Frame Rate (VFR)** footage accurately without A/V drift.
- **Video Encode Priority**: Intel `h264_qsv`/`hevc_qsv` or AMD `h264_amf`/`hevc_amf` $\to$ Windows Media Foundation (`h264_mf`, `hevc_mf`) $\to$ `libopenh264` (BSD-2-Clause) / `libvpx` / `libsvtav1` software fallback.
- **Audio Codecs & DSP**: FFmpeg native `aac` / `aac_mf`, `libopus` (BSD), `flac`, `pcm_s16le`/`pcm_f32le`; `RNNoise` (BSD-3-Clause, verified and logged in `docs/THIRD_PARTY_LICENSES.md` when added in Step 4.7).
- **Commercial Patent Licensing Check (H.264 / HEVC / AAC)**:
  - A mandatory **pre-commercial-release legal/patent audit** applies to H.264, HEVC, and AAC distribution.
  - **`libopenh264` source builds via `vcpkg` do NOT carry Cisco's MPEG-LA patent coverage** (Cisco's royalty coverage applies only when downloading/distributing Cisco's official prebuilt binary plugin under Cisco's license terms). Consequently, CutPro prioritizes Windows OS **Media Foundation** (`h264_mf` / `hevc_mf` / `aac_mf`) and hardware vendor encoders (`QSV` / `AMF`) on Windows.
- **LGPL Compliance Enforcement**: CMake/GoogleTest inspects `avcodec_configuration()` at test time to **fail automatically if `--enable-gpl` or `--enable-nonfree` is ever present**.

---

## 5. Repository Folder Structure

```text
d:/cutpro/
├── CMakeLists.txt                  # Root CMake build (C++20, MSVC 19.30+, targets, ctest)
├── CMakePresets.json               # VS 2022 x64 Ninja presets (debug, relwithdebinfo, release)
├── vcpkg.json                      # Non-Qt C++ libs ONLY (ffmpeg LGPL, nlohmann-json, gtest; audio/AI added in later steps)
├── vcpkg-configuration.json        # Optional vcpkg baseline/registries config (no inline triplets)
├── triplets/                       # Custom overlay triplets (VCPKG_OVERLAY_TRIPLETS) if needed for LGPL dynamic builds
├── installer/                      # Inno Setup (.iss) packaging script (Step 5.2)
├── AGENTS.md                       # Authoritative project requirements & engineering rules
├── docs/
│   ├── PLAN.md                     # Architecture, folder layout & phased roadmap (this file)
│   └── THIRD_PARTY_LICENSES.md     # License inventory & LGPL dynamic-linking checklist
├── cmake/
│   ├── CompilerWarnings.cmake      # MSVC /W4 warning flags & optional ASan preset support
│   ├── Dependencies.cmake          # Dependency resolution & LGPL config guards
│   └── ShaderCompile.cmake         # Build-time Qt Shader Baker (qsb) GLSL -> .qsb compilation
├── src/
│   ├── core/                       # Pure C++20 library (NO Qt, NO FFmpeg)
│   │   ├── time/                   # Rational, RationalTime, TimeRange
│   │   ├── math/                   # Vec, Mat4, CubicBezier, CurveSpline, ColorSpaces
│   │   ├── model/                  # Project, Sequence, Track, Clip, Keyframe, TimeRemap, Mask, ColorGrade, Template
│   │   ├── timeline/               # Cut/trim/split, Ripple, Roll, Slip, Slide, Snapping, SyncLock, SequenceSnapshot
│   │   ├── commands/               # ICommand, CommandStack (Undo/Redo), macro commands
│   │   ├── serialization/          # Versioned JSON serializer/deserializer, autosave journal
│   │   └── jobs/                   # PriorityThreadPool, ScrubCoalescer, MemoryBudgetManager
│   ├── media/                      # Media Engine (C++20 + FFmpeg LGPL shared libs)
│   │   ├── probe/                  # MediaProber, stream/color/audio metadata extraction
│   │   ├── decode/                 # VideoDecoder (D3D11VA/QSV/AMF/SW), AudioDecoder, DecoderPool
│   │   ├── cache/                  # NV12 FrameCache (byte-bounded LRU), ThumbnailCache, WaveformPeakBuilder
│   │   └── proxy/                  # ProxyGenerator (540p short-GOP), ProxyDiskCache, MediaSourceResolver
│   ├── render/                     # GPU Compositor (C++20 + Qt6::Gui QRhi + GLSL)
│   │   ├── rhi/                    # RhiContext (D3D11/Offscreen), TexturePool, ReadbackHelper
│   │   ├── graph/                  # RenderGraphCompiler (SequenceSnapshot -> passes, nested seqs, adjustment layers)
│   │   ├── passes/                 # YuvToRgbPass, TransformBlendPass, ColorGradeLutPass, MaskPass, TransitionPass, TextStickerPass
│   │   ├── scopes/                 # ScopeComputePass (Waveform, Parade, Vectorscope, Histogram)
│   │   └── shaders/                # Vulkan-style GLSL (.vert, .frag, .comp)
│   ├── audio/                      # Audio Engine (C++20 + miniaudio + swresample)
│   │   ├── engine/                 # AudioOutputDevice (WASAPI), LockFreeRingBuffer, MasterAudioClock
│   │   ├── mixer/                  # MultiTrackMixer, TimeRemapResampler, ClipFadeEnvelope
│   │   └── dsp/                    # BiquadEQ, DynamicsCompressor, SpectralAndAiDenoiser, LevelMeter
│   ├── ai/                         # AI & Tracking Engine (C++20 + whisper.cpp + ONNX Runtime)
│   │   ├── runtime/                # EphemeralModelManager, DirectML / CPU provider setup
│   │   ├── captions/               # WhisperTranscriber (audio -> word-timed Caption clips + SRT/VTT)
│   │   ├── segmentation/           # VideoBackgroundRemover (ONNX matting -> compressed alpha matte cache)
│   │   └── tracking/               # PlanarPointMotionTracker (tracks region -> Mask/Transform keyframes)
│   ├── export/                     # Export Engine (C++20 + render + audio + FFmpeg mux/encode)
│   │   ├── pipeline/               # ExportSession (offscreen RHI + offline audio bounce + muxer)
│   │   ├── encoders/               # HwSwEncoderSelector (QSV / AMF / Media Foundation / OpenH264 / AAC / Opus)
│   │   └── presets/                # ExportPresetRegistry (YouTube, TikTok/Reels, 1080p, 4K, Draft, Audio)
│   └── app/                        # Desktop UI (Qt 6 Quick / QML)
│       ├── main.cpp                # App bootstrap, crash recovery, RHI setup
│       ├── controllers/            # ProjectController, PlaybackController, TimelineController, ExportController, AIController
│       ├── viewmodels/             # TimelineTrackModel, MediaBinModel, InspectorModel, KeyframeGraphModel, AudioMixerModel
│       ├── viewport/               # VideoViewportItem (QQuickRhiItem) + InteractiveGizmoOverlay
│       └── qml/                    # QML Views, Virtualized Timeline, Color Wheels/Curves, Scopes, Dialogs
├── assets/
│   ├── presets/                    # Export presets, built-in filters, LUTs, text animations
│   ├── stickers/                   # Built-in vector/animated stickers
│   └── templates/                  # Built-in starter project templates
└── tests/                          # Headless GoogleTest suites mirroring src/ modules
    ├── core/
    ├── media/
    ├── render/
    ├── audio/
    ├── ai/
    ├── export/
    └── app/
```

---

## 6. Phased Roadmap (Step-by-Step, Compile & Test Gated)

We build **one step at a time**. Every step must compile cleanly under Visual Studio 2022 (`MSVC 19.30+`), pass 100% of `ctest` (`GoogleTest`), and **wait for explicit user approval** before starting the next step.

---

### Phase 1: Foundation & Playable MVP
*Goal: Deliver a fast, rock-solid, low-RAM desktop editor that imports media, generates proxies, edits on a multi-track timeline (cut/trim/split), plays smoothly with A/V sync via GPU RHI + `miniaudio`, and exports MP4s—built on the full future-proof data model.*

- **Step 1.1 — Toolchain, CMake + `vcpkg` Skeleton & License Guard**
  - Configure `CMakeLists.txt` (enforcing MSVC 19.30+ and external **Qt 6.7+ / 6.8 LTS** via `CMAKE_PREFIX_PATH` / `Qt6_DIR`), `CMakePresets.json`, `triplets/` (`VCPKG_OVERLAY_TRIPLETS` if needed), lean `vcpkg.json` for non-Qt libraries (`ffmpeg` with `"default-features": false` + explicit LGPL features, `nlohmann-json` [MIT], `gtest` — deferring `miniaudio` to Step 1.7), `docs/THIRD_PARTY_LICENSES.md`, stub targets, and minimal Qt Quick shell window.
  - **Test Gate**: Builds cleanly with MSVC `/W4`; `ctest` verifies GoogleTest harness and asserts FFmpeg `avcodec_configuration()` contains neither `--enable-gpl` nor `--enable-nonfree`.

- **Step 1.2 — Core Time, Upfront Data Model, Undo/Redo & Serialization (`cutpro_core`)**
  - Implement `Rational` / `RationalTime` / `TimeRange`, `ColorSpace` metadata (`BT.601`/`BT.709`/`BT.2020`, transfer, full/limited range) & VFR flags on `MediaAsset`, `AnimatableProperty<T>` (Hold/Linear/Bezier), `TimeRemap` (constant + curve), `Project`, `Sequence`, `Track`, `Clip` (Media, Nested Sequence, Adjustment Layer, Text, Sticker), `Mask`, `ColorGrade`, `EffectInstance`, `AudioChannelStrip`, `CommandStack`, and versioned `nlohmann-json` save/load.
  - **Test Gate**: Unit tests for exact rational arithmetic (`23.976`/`29.97`/`48000`), `ColorSpace`/VFR metadata serialization, Bezier evaluation, `TimeRemap` mapping, nested sequence cycle rejection, undo/redo stacks, and lossless JSON round-trip.

- **Step 1.3 — Core Timeline Edit Engine & Lock-Free Snapshots (`cutpro_core::timeline`)**
  - Implement clip insert/overwrite, move, split, trim in/out, delete, magnetic vs free track behavior, linked A/V clip sync, snapping index, and immutable `SequenceSnapshot` publishing (`std::atomic<std::shared_ptr<const SequenceSnapshot>>`).
  - **Test Gate**: Unit tests covering split/trim boundary clamping, overlap resolution, magnetic gap closure, undo/redo invariants, and concurrent snapshot reading.

- **Step 1.4 — Media Probing, VFR PTS-Based HW/SW Decode & Bounded NV12 Cache (`cutpro_media`)**
  - Implement `MediaProber` (extracting streams, VFR detection, and `ColorSpace` matrix/primaries/transfer/range), `VideoDecoder` (`D3D11VA` / `QSV` / `AMF` with CPU fallback) using **PTS-based VFR seek/decode lookup** (never assuming `frameIndex / fps`), `DecoderPool` (bounded open handles), `ScrubCoalescer`, byte-capped `FrameCache` (NV12 + `ColorSpace` tag), and background thumbnail + waveform peak `.pkf` builders.
  - **Test Gate**: Programmatically generate synthetic CFR & **VFR** video/audio fixtures via FFmpeg in test setup; verify PTS-accurate VFR seeking, `ColorSpace` probing, HW-to-SW fallback path, scrub request cancellation, and strict byte-budget LRU eviction.

- **Step 1.5 — Proxy Workflow & Source Resolver (`cutpro_media::proxy`)**
  - Implement low-priority background proxy generator (540p short-GOP H.264), disk quota manager, and `MediaSourceResolver` (returns proxy in preview mode when enabled, original source in export mode).
  - **Test Gate**: Unit/integration tests verifying proxy creation, frame-identical normalized coordinate & timestamp mapping between 4K/VFR source and 540p proxy, and automatic full-res resolution for export.

- **Step 1.6 — GPU RHI Compositor Core (`cutpro_render`)**
  - Implement `RhiContext` (D3D11 primary, offscreen-capable), `TexturePool`, `qsb`-compiled shaders for **`ColorSpace`-aware** (`BT.601` / `BT.709` / `BT.2020`, transfer, limited/full range) NV12/P010 $\to$ RGB conversion, 2D Transform/Crop, Opacity/Alpha compositing, and preview scaling (`1x`, `1/2`, `1/4`).
  - **Test Gate**: Headless offscreen `QRhi` tests rendering multi-layer synthetic NV12 frames across `BT.601`/`BT.709` color spaces with transforms/opacity and verifying readback pixel tolerances.

- **Step 1.7 — Real-Time Audio Engine & Master Clock (`cutpro_audio`)**
  - Add `miniaudio` to `vcpkg.json` and `docs/THIRD_PARTY_LICENSES.md`; implement `miniaudio` WASAPI device wrapper, lock-free SPSC PCM ring buffers, background FFmpeg `swresample` audio prefetch, multi-track mixer (clip gain, pan, fade-in/out, track mute/solo), offline audio bounce, and atomic master audio clock.
  - **Test Gate**: Offline multi-track mix & fade accuracy tests, ring-buffer multi-threaded stress test, and clock progression verification.

- **Step 1.8 — Headless Export Pipeline & Presets (`cutpro_export`)**
  - Implement `ExportSession` combining offscreen `QRhi` video rendering + offline audio rendering + hardware/software encoding (`QSV` / `AMF` / `Media Foundation` / `OpenH264` + `AAC`/`Opus`) + `ExportPresetRegistry` (1080p, 4K, 9:16 Vertical, Draft), progress callbacks, and clean cancellation.
  - **Test Gate**: End-to-end headless export of a multi-track sequence with cuts, transforms, and audio fades into MP4, re-probed and decoded to verify frame count, A/V duration match, and visual content.

- **Step 1.9 — Playable MVP Desktop UI (`cutpro_app`)**
  - Build QML workspace: Media Bin (import, thumbnails, proxy status), `VideoViewportItem` (`QQuickRhiItem`) + playback transport, virtualized Multi-Track Timeline (waveforms, drag-drop, split, trim, snapping, undo/redo), Basic Inspector (Transform, Opacity, Audio Gain/Fades), Export Dialog, and background autosave recovery.
  - **Test Gate**: ViewModel/Controller tests (import $\to$ timeline edit $\to$ playback controller state $\to$ export trigger) + clean full-app build and startup smoke check.

---

### Phase 2: CapCut-Style Core Creative Suite
*Goal: Add fast, expressive CapCut-style creative tools for everyday creators.*

- **Step 2.1 — Rich Text, Animated Titles & Stickers**
  - Implement text layout & GPU rendering (font family, stroke, drop shadow, rounded background box, preset entry/exit/loop animations), static/animated stickers, and interactive viewport transform/edit gizmos.
  - **Test Gate**: Headless text/sticker composite pixel tests + viewport gizmo coordinate-mapping unit tests.

- **Step 2.2 — Transitions & 1-Click Filters**
  - Implement single-track & cross-clip GLSL transitions (cross-dissolve, directional wipes, zoom, slide, blur) and categorized 1-click visual filter presets with intensity control.
  - **Test Gate**: Shader build checks + transition midpoint compositing tests + boundary handle validation.

- **Step 2.3 — Speed Control, Reverse & Freeze Frame**
  - Activate constant-speed UI (`0.1x`–`100x`), pitch-preserving audio time-stretch, reverse clip playback (backed by reverse-friendly proxy caching), and 1-click Freeze Frame insertion.
  - **Test Gate**: Duration recalculation, reverse frame-order accuracy, and pitch-preserved audio length/sync tests.

- **Step 2.4 — Reusable Project Templates**
  - Implement `.cptpl` template export/import, placeholder media slots, and QML Template Browser allowing drag-and-drop media replacement while preserving timing, transitions, effects, and text styles.
  - **Test Gate**: Template packaging, placeholder swap, and full-sequence preservation unit tests.

---

### Phase 3: Lightweight On-Device AI Features
*Goal: Integrate fast, off-thread AI workflows powered by CPU + integrated-GPU DirectML with zero idle RAM footprint.*

- **Step 3.1 — Auto Captions (`whisper.cpp`)**
  - Integrate `whisper.cpp` in `cutpro_ai::captions` with Ephemeral Model Manager, background audio extraction (`16 kHz` mono), word-level timestamp alignment, Caption Track generation, CapCut-style word-highlight animations, Caption Editor panel, and `.srt`/`.vtt` I/O.
  - **Test Gate**: Transcription pipeline test (with tiny test fixture/mock), SRT/VTT round-trip, cancellation responsiveness, and post-job model memory release verification.

- **Step 3.2 — AI Background Removal (`ONNX Runtime` + DirectML/CPU)**
  - Integrate `ONNX Runtime` (`DmlExecutionProvider` with CPU fallback) running permissive portrait/video matting into compressed disk/memory alpha matte caches, wired into clip compositing so playback stays 60 fps after matte generation.
  - **Test Gate**: Matte inference execution, DirectML-to-CPU fallback, cache invalidation on source trim, and memory ceiling tests.

---

### Phase 4: Premiere Pro-Style Precision Editing & Finishing
*Goal: Unlock advanced timeline trimming, Bezier curve animation, speed ramps, pro color grading + scopes, nested sequences, tracked masks, and pro audio mixing.*

- **Step 4.1 — Ripple, Roll, Slip & Slide Trim Tools**
  - Implement multi-track sync-lock-aware Ripple, Roll, Slip, and Slide trim engines, J/L-cut split-edit support, media handle limit indicators, and dual-up (`Out | In`) trim monitor mode in the viewport.
  - **Test Gate**: Comprehensive multi-track trim test matrix (locked tracks, sync-lock shifts, gap collision prevention, linked A/V split trims).

- **Step 4.2 — Keyframe Timeline & Cubic Bezier Curve Editor**
  - Expose keyframe diamonds across Inspector and Timeline clips plus an interactive Value & Speed **Bezier Graph Editor** (`Hold`, `Linear`, `Auto-Smooth`, `Aligned`, `Broken` tangents) for all `AnimatableProperty<T>` channels.
  - **Test Gate**: Tangent handle constraints, multi-keyframe selection/scaling, and curve evaluation tests.

- **Step 4.3 — Time Remapping (Speed Ramps)**
  - Activate variable speed-ramp curve editing on clips, analytic/numerical curve integration keeping timeline clip duration synchronized with speed changes, and continuous variable-rate audio resampling.
  - **Test Gate**: Monotonic curve integration/inversion accuracy tests + A/V sync verification across ease-in/ease-out speed ramps.

- **Step 4.4 — Color Grading Suite & Real-Time GPU Video Scopes**
  - Build consolidated `ColorGradeLutPass` (Basic + Lift/Gamma/Gain/Offset Wheels + RGB & Hue/Sat Curves via 1D LUT texture + `.cube` 3D LUT tetrahedral interpolation) and GPU-computed **Waveform, RGB Parade, Vectorscope, and Histogram** panels.
  - **Test Gate**: `.cube` parser tests, identity color pass bit-accuracy tests, curve spline LUT generation tests, and scope histogram/parade distribution tests on known SMPTE color bars.

- **Step 4.5 — Adjustment Layers, Nested Sequences & Full Blend Modes**
  - Enable "Nest Clips into Sequence..." workflow, tabbed timeline switching, Adjustment Layer track items (compositing against accumulated lower tracks), and the complete Premiere blend mode shader set.
  - **Test Gate**: Multi-depth nested sequence evaluation (including mixed frame rates), adjustment layer isolation, and blend mode math verification against reference formulas.

- **Step 4.6 — Bezier Masks & Motion Tracking**
  - Implement interactive Rectangle, Ellipse, and Pen-tool Bezier masks (feather, expansion, invert, add/subtract/intersect) on clips and effects, plus off-thread planar/feature **Motion Tracker** generating mask/attachment keyframes automatically.
  - **Test Gate**: Feather/Bezier mask rasterization tests + motion tracker accuracy tests on synthetic moving-object sequences.

- **Step 4.7 — Pro Audio Mixer & Real-Time DSP**
  - Build Track & Master Audio Mixer UI with Peak/RMS/LUFS meters, 5-band biquad **Parametric EQ** (with interactive frequency response curve), **Compressor/Limiter** (with gain-reduction meter), and Spectral + AI (`RNNoise` [BSD-3-Clause, verified in `docs/THIRD_PARTY_LICENSES.md`] / ONNX) **Noise Reduction**.
  - **Test Gate**: Biquad filter frequency-response tests, compressor attack/release envelope tests, denoiser SNR improvement test, and zero-allocation check on the real-time audio path.

---

### Phase 5: Optimization, Hardening & Packaging
*Goal: Validate performance on constrained 8 GB integrated-GPU hardware and package a clean LGPL-compliant release.*

- **Step 5.1 — 8 GB RAM / iGPU Profiling, Stress Soak & Recovery Hardening**
  - Run automated soak benchmarks (long multi-track timelines, rapid scrubbing storms, simultaneous proxy/export stress), tune cache watermarks, verify `< 1.5 GB` 8 GB profile ceiling, and harden crash-journal autosave recovery.
  - **Test Gate**: Automated memory-budget enforcement & long-run leak/soak tests pass with zero unbounded growth.

- **Step 5.1a — Idle preview memory reclamation**
  - After 30 seconds without a preview request while paused, release idle video decoders and decoded frame cache entries on the decode worker. Keep the displayed picture available.
  - **Test Gate** Verify timeout, cancellation, paused picture retention and decoding after a seek.

- **Step 5.1b — Smart Effect Bypass**
  - Offer Fast adaptive preview for live playback. Skip motion blur, video cleanup, retouching and relighting before evaluating their passes. Preserve finished preview renders.
  - **Test Gate** Verify fewer frame lookups, restored effects on pause, saved preferences and full effects by default in offline rendering.

- **Step 5.1c — Cache management dashboard**
  - Show process memory, preview RAM cache usage and limits, and the graphics texture retention budget under Edit. Clear preview RAM off the UI thread while paused.
  - **Test Gate** Verify live readings, pressure limits, clearing guards, paused picture retention and decoding after clearing.

- **Step 5.2 — Windows Release Packaging (CMake/CPack + Inno Setup) & Commercial/Cross-Platform Audit**
  - Configure CMake `install`/CPack portable bundle (`CutPro.exe` + dynamically linked Qt/FFmpeg LGPL `.dll`s + `THIRD_PARTY_LICENSES.md` + starter assets) AND an **Inno Setup (`installer/CutPro.iss` / `ISCC`)** Windows desktop installer; complete the pre-commercial **H.264/HEVC/AAC patent & LGPL dynamic-linking audit** and verify clean OS-abstraction headers for future macOS/Linux backends.
  - **Uninstall policy**: Default uninstall removes only the installed application folder, shortcuts, and installer registry entry—never user projects, Videos/Pictures/Documents exports, or `%LOCALAPPDATA%\CutPro\CutPro`. Provide an opt-in cache cleanup checkbox (**unchecked by default**) that deletes only regenerable cache subfolders (`thumbnails`, `waveforms`, `proxies`, `mattes`, `renders`, `cache`), preserving recordings, generated audio, speech, images, libraries, fonts, templates, presets, autosaves, settings JSON, and AI models.
  - **Test Gate**: Automated deployment check verifying standalone folder launch, Inno Setup installer build (when `iscc` is present), dynamic DLL layout, and zero GPL binaries in distribution.
