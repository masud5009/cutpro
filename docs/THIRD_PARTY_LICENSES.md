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
| **zlib** | `1.3.x` (vcpkg) | **Zlib** | Dynamic (`zlib1.dll`) | `vcpkg` (`ffmpeg[zlib]`) | Lossless stream compression (PNG images, compressed MP4/MOV metadata atoms). |
| **nlohmann/json** (`nlohmann-json`) | `3.12.0` | **MIT** | Header-only | `vcpkg` | Versioned project, template, and autosave JSON serialization in `cutpro_core`. |
| **miniaudio** (`miniaudio.h`) | `0.11.26` | **MIT-0 / Unlicense** | Header-only (compiled privately inside `cutpro_audio` via `MINIAUDIO_IMPLEMENTATION`) | `vcpkg` | Low-latency WASAPI shared-mode audio output & device enumeration (`cutpro_audio`). Built with `MA_NO_DECODING`/`MA_NO_ENCODING` (codec duties stay in LGPL FFmpeg). |
| **GoogleTest** (`gtest`) | `1.18.0` | **BSD-3-Clause** | Linked into test binaries only *(not shipped in end-user installer)* | `vcpkg` | Automated unit & integration testing (`ctest`). |

---

## 2. Planned / Deferred Dependencies (To Be Verified Upon Addition)

| Planned Dependency | Planned Step | License | Status | Notes |
| :--- | :--- | :--- | :--- | :--- |
| **`dav1d`** (`ffmpeg[dav1d]`) | Step 1.8 *(if needed)* | **BSD-2-Clause** | Deferred | High-speed software AV1 decoding fallback (deferred from Step 1.1 to keep initial `vcpkg` build free of Meson build overhead). |
| **`libopenh264`** (`ffmpeg[openh264]`) | Step 1.8 *(optional fallback)* | **BSD-2-Clause** *(source code license)* | Deferred | Software H.264 fallback if OS `Media Foundation` (`h264_mf`) or HW encoders (`QSV`/`AMF`) are unavailable. **See Patent Notice below.** |
| **`whisper.cpp`** + GGML weights | Step 3.1 | **MIT** | Deferred to Phase 3 | On-device Auto Captions (`cutpro_ai`). |
| **`ONNX Runtime`** (CPU + DirectML) | Step 3.2 | **MIT** | Deferred to Phase 3 | On-device AI Background Removal & Motion Tracking (`cutpro_ai`). Only MIT/Apache-2.0/BSD model weights permitted. |
| **`RNNoise`** | Step 4.7 | **BSD-3-Clause** | Deferred to Phase 4 | Real-time neural audio noise reduction (`cutpro_audio`). Must be verified and moved to Section 1 when added. |

---

## 3. LGPL Dynamic Relinking Checklist (Step 5.2 Release Gate)

Before distributing any binary build of CutPro:
1. Keep all **Qt 6** (`Qt6*.dll` and plugin `.dll`s) and **FFmpeg** (`av*.dll`, `sw*.dll`) libraries as standalone shared `.dll` files alongside `CutPro.exe` (never statically linked into proprietary executables).
2. Bundle the full text of **LGPL v2.1**, **LGPL v3.0**, **MIT**, **BSD-2-Clause**, **BSD-3-Clause**, and **Zlib** licenses in the installation directory (`licenses/`) and Inno Setup installer.
3. Provide FFmpeg's exact build configuration string (`avcodec_configuration()`) and `vcpkg` version notice in the `About -> Open Source Licenses` dialog and `THIRD_PARTY_LICENSES.md`.

---

## 4. Mandatory Pre-Commercial Codec Patent Audit (H.264 / HEVC / AAC)

> **IMPORTANT LEGAL REMINDER BEFORE COMMERCIAL RELEASE**:
> - Open-source software licenses (LGPLv2.1+, MIT, BSD) cover **copyright** only and do **NOT** automatically grant patent licenses for **AVC/H.264**, **HEVC/H.265**, or **AAC** codecs (administered by Via LA / MPEG LA, Access Advance, Velos Media, etc.).
> - **`libopenh264` source builds via `vcpkg` do NOT include Cisco's patent royalty coverage**: Cisco's MPEG-LA AVC patent pass-through applies **exclusively** when downloading and loading Cisco's official prebuilt `openh264` binary module at runtime in compliance with Cisco's binary license terms—building `openh264` from source ourselves carries zero patent protection.
> - On Windows, CutPro prioritizes OS-provided **Windows Media Foundation** (`h264_mf`, `hevc_mf`, `aac_mf`) and hardware vendor encoders (`QSV`, `AMF`, `D3D11VA`). Before any commercial sale or public distribution, perform an explicit legal review of codec patent obligations across target regions and distribution channels.
