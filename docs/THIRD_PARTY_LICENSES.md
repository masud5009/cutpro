# CutPro — Third-Party Licenses & Compliance Inventory

This document records all third-party libraries, tools, and codec dependencies linked or distributed with **CutPro**, along with their open-source licenses, linking models, and pre-commercial compliance requirements.

> **Policy (`AGENTS.md` Rule 4)**: CutPro strictly prohibits GPL, AGPL, and non-free dependencies. All LGPLv2.1+ and LGPLv3 libraries MUST be dynamically linked as shared libraries (`.dll` on Windows) so end users retain the ability to inspect and relink modified versions of those LGPL libraries.

---

## 1. Active Dependencies (Added in Step 1.1)

| Dependency | Version | License | Linking Mode | Provisioning | Usage in CutPro |
| :--- | :--- | :--- | :--- | :--- | :--- |
| **Qt 6** (`Core`, `Gui`, `Qml`, `Quick`, `QuickControls2`, `Svg`, `ShaderTools`) | `6.8.3` LTS | **LGPLv3** | Dynamic (`.dll` + QML plugins; `qsb` build-time tool) | External (`aqtinstall` / Qt Online Installer) | Desktop UI (`cutpro_app`) and `QRhi` GPU rendering (`cutpro_render`). Zero GPL-only Qt add-ons (`QtCharts`, `QtDataVisualization`, `QtLottie`, etc.) are used or installed. |
| **FFmpeg** (`avutil`, `avcodec`, `avformat`, `swscale`, `swresample`) | `9.1` (vcpkg port) | **LGPL v2.1+** | Dynamic (`avcodec-*.dll`, `avformat-*.dll`, `avutil-*.dll`, `swscale-*.dll`, `swresample-*.dll`) | `vcpkg` (`"default-features": false`) | Demuxing, muxing, software/hardware codec wrappers (`d3d11va`, `d3d12va`, `dxva2`, `mediafoundation`), pixel scaling, audio resampling (`cutpro_media`, `cutpro_export`). Built strictly **without** `--enable-gpl` and **without** `--enable-nonfree` (enforced by `ctest`). |
| **AMD AMF Headers** (`amd-amf`) | `1.5.3` | **MIT** | Header-only (loads AMD driver DLL dynamically at runtime) | `vcpkg` (`ffmpeg[amf]`) | Hardware H.264/HEVC/AV1 acceleration on AMD Radeon integrated & discrete GPUs. |
| **Intel oneVPL Dispatcher** (`libvpl`) | `2.17.0` | **MIT** | Dynamic (`vpl.dll`) | `vcpkg` (`ffmpeg[qsv]`) | Intel Quick Sync Video (`QSV`) hardware decode/encode dispatcher on Intel UHD / Iris Xe / Arc GPUs. |
| **zlib** | `1.3.x` (vcpkg) | **Zlib** | Dynamic (`libz.dll`) | `vcpkg` (`ffmpeg[zlib]`) | Lossless stream compression (PNG images, compressed MP4/MOV metadata atoms). |
| **nlohmann/json** (`nlohmann-json`) | `3.12.0` | **MIT** | Header-only | `vcpkg` | Versioned project, template, and autosave JSON serialization in `cutpro_core`. |
| **miniaudio** (`miniaudio.h`) | `0.11.26` | **MIT-0 / Unlicense** | Header-only (compiled privately inside `cutpro_audio` via `MINIAUDIO_IMPLEMENTATION`) | `vcpkg` | Low-latency WASAPI shared-mode audio output & device enumeration (`cutpro_audio`). Built with `MA_NO_DECODING`/`MA_NO_ENCODING` (codec duties stay in LGPL FFmpeg). |
| **whisper.cpp** (`whisper-cpp`) | `1.8.6` | **MIT** | Dynamic (`whisper.dll`) | `vcpkg` (`"default-features": false`) | On-device multilingual speech-to-text & word-level timestamp alignment for Auto Captions (`cutpro_ai`). Loaded ephemerally per job via `EphemeralModelManager` and freed immediately on completion/cancel (`0 MB` idle RAM). |
| **GGML** (`ggml`) | `1.2.0` | **MIT** | Dynamic (`ggml.dll`, `ggml-base.dll`, `ggml-cpu.dll`) | `vcpkg` (dependency of `whisper-cpp`) | Quantized tensor runtime (`Q5_1` / `Q8_0` / `F16`) backing `whisper.cpp` on CPU without Vulkan/CUDA/GPL dependencies. |
| **Whisper GGML Model Weights** (`ggml-tiny-q5_1.bin`, `ggml-base-q5_1.bin`, `ggml-small-q5_1.bin`) | OpenAI Whisper v1–v3 quantized GGML | **MIT** | User-local data files (`%LOCALAPPDATA%/CutPro/CutPro/models/whisper/`) — *not embedded in binary* | User-supplied / on-demand download | Multilingual speech recognition weights (derived from MIT-licensed OpenAI Whisper checkpoints converted to GGML format). |
| **ONNX Runtime (DirectML + CPU)** (`Microsoft.ML.OnnxRuntime.DirectML`) | `1.24.4` | **MIT** | Dynamic (`onnxruntime.dll`, `onnxruntime_providers_shared.dll`) | Official Microsoft NuGet prebuilt (`cmake/OnnxRuntimeDirectML.cmake`, SHA256-pinned) | On-device AI Background Removal (`cutpro_ai`) with `DmlExecutionProvider` GPU acceleration and automatic `CPUExecutionProvider` fallback. Destroyed ephemerally after each job (`0 MB` idle RAM). |
| **Microsoft DirectML** (`Microsoft.AI.DirectML`) | `1.15.4` | **MIT** | Dynamic (`DirectML.dll`) | Official Microsoft NuGet prebuilt (`cmake/OnnxRuntimeDirectML.cmake`, SHA256-pinned) | Hardware-accelerated DirectX 12 ML operator runtime across AMD Radeon, Intel UHD / Iris Xe / Arc, and NVIDIA GPUs on Windows. |
| **GoogleTest** (`gtest`) | `1.18.0` | **BSD-3-Clause** | Linked into test binaries only *(not shipped in end-user installer)* | `vcpkg` | Automated unit & integration testing (`ctest`). |

---

## 2. Planned / Deferred Dependencies (To Be Verified Upon Addition)

| Planned Dependency | Planned Step | License | Status | Notes |
| :--- | :--- | :--- | :--- | :--- |
| **`dav1d`** (`ffmpeg[dav1d]`) | Step 1.8 *(if needed)* | **BSD-2-Clause** | Deferred | High-speed software AV1 decoding fallback (deferred from Step 1.1 to keep initial `vcpkg` build free of Meson build overhead). |
| **`libopenh264`** (`ffmpeg[openh264]`) | Step 1.8 *(optional fallback)* | **BSD-2-Clause** *(source code license)* | Deferred | Software H.264 fallback if OS `Media Foundation` (`h264_mf`) or HW encoders (`QSV`/`AMF`) are unavailable. **See Patent Notice below.** |
| **`RNNoise`** | Step 4.7 | **BSD-3-Clause** | Evaluated — Not Bundled (First-Party C++20 `SpectralDenoiser` + `IDenoiserBackend` used) | `vcpkg` port `rnnoise` (`0.2`) specifies `"supports": "!windows & !arm"` (autotools-only). Step 4.7 implements a zero-allocation first-party C++20 STFT `SpectralDenoiser` (`cutpro_audio`) plus a clean `IDenoiserBackend` / permissive `.onnx` neural denoiser seam with zero external GPL/autotools dependencies. |

---

## 2b. AI Video Matting Model Weights License Policy (Step 3.2)

CutPro strictly permits **commercial-friendly Apache-2.0 / MIT / BSD** ONNX matting models (placed by the user in `%LOCALAPPDATA%/CutPro/CutPro/models/matting/`):

- **Permitted Models**:
  - **`MODNet`** (`modnet_photographic_portrait_matting.onnx`) — **Apache-2.0**
  - **`MediaPipe Selfie Segmentation`** (`selfie_segmentation.onnx`) — **Apache-2.0**
  - **`U2-NetP`** (`u2netp.onnx`) — **Apache-2.0**
- **Strictly Excluded / Prohibited Models**:
  - ❌ **`RobustVideoMatting (RVM)`** — **GPL-3.0** *(copyleft incompatible with CutPro's zero-GPL rule; never bundle, download, or use in CutPro)*
  - ❌ **`RMBG-1.4` (BRIA AI)** — **Non-Commercial Creative Commons / Custom License** *(prohibited for commercial software distribution)*

---

## 2c. Fonts

CutPro ships **no font files**. Built-in text presets refer to fonts installed with Windows by family name. Fonts that a user imports stay in that user's `<appData>/fonts` folder; projects, `.cptpl` templates and `.cptext` presets store only the family name, never the font file or its path. Any font that is bundled later must be verified (e.g. SIL OFL 1.1) and listed here first.

---

## 2d. Music and Sound Effects

CutPro ships **no audio files and no third-party music or samples**. The built-in music and sound effects (`src/audio/library`) are notes and synthesis settings written for CutPro and rendered on the user's computer into `<appData>/sound_library`. Users may use them in personal and commercial videos without credit. Voice isolation, voice enhancement, the voice changer, beat detection and loudness measurement are first-party C++ code without model files. Any recording, sample pack or model that is added later must be verified and listed here first.

Music that a user imports stays the user's responsibility; the project stores an optional license/credit note per media file.

---

## 2e. Speech Voices and Translation Models

- **Text-to-speech** uses the voices installed in the user's Windows through the `Windows.Media.SpeechSynthesis` API (C++/WinRT headers of the Windows SDK, `windowsapp` import library). CutPro ships **no voice data**. The voices stay under the license terms of Windows; review those terms for commercial use of recorded speech before a commercial release.
- **Subtitle translation** runs OPUS-MT / Marian models in ONNX format that the user places in `<appData>/models/translation/<model folder>`. CutPro **ships and downloads none**. The license differs per model (it is stated on each model's page), so only models with a commercial-friendly license (Apache-2.0, MIT, BSD, CC-BY-4.0 with attribution) may be bundled or recommended, and each one must be listed here first.
- The SentencePiece model reader, the translation decoder and the lyrics/speech alignment are first-party C++ code; the SentencePiece and Marian libraries are not linked.

---

## 2f. Picture Editing and Generation

- Enhancing, denoising, upscaling, object and text removal, retouching, cutouts, collages and design templates are **first-party C++ code without model files**. Stock pictures are described in 2g.
- **Faces** are found with `Windows.Media.FaceAnalysis` and **text** with `Windows.Media.Ocr`. Both are part of the user's Windows and run on the computer itself. Auto reframe and the face camera for video use the same face finder; object following, camera paths, flicker removal and video noise reduction are first-party code without a model.
- Optional ONNX models are placed by the user. CutPro **ships and downloads none**. Licenses as stated on the model pages (December 2026); verify again before bundling or recommending one:

| Model | Folder | Used for | Stated license |
| :--- | :--- | :--- | :--- |
| LaMa (`Carve/LaMa-ONNX`) | `<appData>/models/images` | Object and text removal | Apache-2.0 |
| Real-ESRGAN x4 | `<appData>/models/images` | Upscaling | BSD-3-Clause |
| LCM Dreamshaper v7 (ONNX) | `<appData>/models/image-generation/<model>` | Picture generation | Tagged MIT, but derived from Stable Diffusion 1.5 |

- **Stable Diffusion 1.x and models derived from it** carry the CreativeML **OpenRAIL-M** license, which restricts some uses. It is **not** one of the permissive licenses that Rule 4 accepts, so these weights must **not be bundled or offered for download**, whatever tag a converted copy carries, without a legal review. Users who install such a model accept its license themselves.
- The CLIP tokenizer and the LCM/DDIM samplers are first-party C++ code; no diffusion library is linked.

---

## 2g. Templates, Stock Library, Stickers and Previews

CutPro ships **no third-party footage, photos, stickers or templates**, and downloads none.

- **Stock videos and pictures** (`src/core/model/stock_catalog.cpp`, `src/render/shaders/stock`) are scenes drawn by GLSL shaders written for CutPro. They are rendered on the user's computer into `<appData>/stock_library` and are free to use in any video without credit.
- **Stickers** (`assets/stickers`, `src/render/passes/sticker_cache.cpp`) are first-party SVG and QPainter drawings. They contain no brand logos.
- **Video templates** (`src/core/model/video_template_catalog.cpp`) are first-party layouts that use the built-in titles, stickers, filters, transitions and music. Media that a user puts into a template keeps its own licence.
- **Filters, effects and transitions** are first-party GLSL. No third-party LUT files are included.
- **Color presets** (`src/core/model/color_preset.cpp`) are first-party settings of the Color tab. A LUT that a user saves or imports with a preset keeps its own licence.

---

## 2h. Export, Conversion and Sharing

No library was added for these features.

- **H.264, HEVC and AV1** are encoded by the graphics driver (`*_amf`, `*_qsv`) or by the user's Windows (`*_mf`). CutPro contains no software encoder for them and says so when a computer cannot encode a format.
- **ProRes** uses `prores_ks` from the LGPL build of FFmpeg. ProRes is a trademark of Apple Inc.; this encoder is **not certified by Apple**. Do not claim certification, and include ProRes in the review of section 4.
- **MP4 and MOV** files are written by FFmpeg (`avformat`).
- **Sharing** uses the share window of Windows (`Windows.ApplicationModel.DataTransfer`, C++/WinRT headers of the Windows SDK, `windowsapp` import library). For websites CutPro opens the public page in the user's browser. It holds no accounts, keys or platform SDKs, and uploads nothing itself. Names of platforms are used as plain text, without logos.

---

## 3. LGPL Dynamic Relinking Checklist (Step 5.2 Release Gate)

Before distributing any binary build of CutPro:
1. Keep all **Qt 6** (`Qt6*.dll` and plugin `.dll`s) and **FFmpeg** (`av*.dll`, `sw*.dll`) libraries as standalone shared `.dll` files alongside `CutPro.exe` (never statically linked into proprietary executables).
2. Bundle the full text of **LGPL v2.1**, **LGPL v3.0** (plus companion **GPL v3.0** referenced by LGPL v3.0 Section 0 — CutPro uses zero GPL code), **MIT**, **BSD-2-Clause**, **BSD-3-Clause**, and **Zlib** licenses in the installation directory (`licenses/`) and Inno Setup installer.
3. Provide FFmpeg's exact build configuration string (`avcodec_configuration()`) and `vcpkg` version notice in the `Help -> About & Open Source Licenses` dialog and `THIRD_PARTY_LICENSES.md`.

---

## 4. Mandatory Pre-Commercial Codec Patent Audit (H.264 / HEVC / AAC)

> **IMPORTANT LEGAL REMINDER BEFORE COMMERCIAL RELEASE**:
> - Open-source software licenses (LGPLv2.1+, MIT, BSD) cover **copyright** only and do **NOT** automatically grant patent licenses for **AVC/H.264**, **HEVC/H.265**, or **AAC** codecs (administered by Via LA / MPEG LA, Access Advance, Velos Media, etc.).
> - **`libopenh264` source builds via `vcpkg` do NOT include Cisco's patent royalty coverage**: Cisco's MPEG-LA AVC patent pass-through applies **exclusively** when downloading and loading Cisco's official prebuilt `openh264` binary module at runtime in compliance with Cisco's binary license terms—building `openh264` from source ourselves carries zero patent protection.
> - On Windows, CutPro prioritizes OS-provided **Windows Media Foundation** (`h264_mf`, `hevc_mf`, `aac_mf`) and hardware vendor encoders (`QSV`, `AMF`, `D3D11VA`). Before any commercial sale or public distribution, perform an explicit legal review of codec patent obligations across target regions and distribution channels.
