# Inspector, Color Grading, FX & Keyframes

[Back to Table of Contents](index.md)

The right-hand **Inspector** panel updates automatically based on what you select on the timeline.

## Sequence Details (Nothing Selected)

- **Canvas Format:** Quick presets for `16:9 HD` (`1920×1080`), `9:16 Reels` (`1080×1920`), `1:1 Square` (`1080×1080`), and `4:5 Social` (`1080×1350`).
- **Blurred Canvas Backdrop:** Toggle blurred fill for mismatched aspect ratios.
- **Quick Shortcuts:** Reference list of common keys.

## Inspector Tabs by Clip Type

| Selection | Available Tabs |
| :--- | :--- |
| **Video / Image** | `Basic`, `Anim`, `Color`, `FX`, `Mask`, `Speed`, `Audio` (if clip has sound) |
| **Audio** | `Audio`, `Speed` |
| **Text / Caption** | `Text`, `Anim`, `Basic`, `FX`, `Mask` |
| **Sticker** | `Basic`, `Anim`, `FX`, `Mask` |
| **Adjustment Layer** | `Color`, `FX`, `Mask`, `Basic` |
| **Transition** | Dedicated **Transition Inspector** |

---

## Basic Tab

- **Transform & Compositing:** Scale, Position X/Y, Rotation, Opacity, Flip H/V, and **26 Blend Modes** (Normal, Multiply, Screen, Overlay, Soft Light, Add, Difference, and more).
- **Motion Blur:** Shutter angle and multi-sample quality (`Fast` preview bypasses motion blur during playback; paused/export renders full quality).
- **Stabilization:** Video stabilization controls and cancel/reset.
- **Auto Reframe:** Smart crop/reframe to fit target aspect ratios.
- **Video Cleanup:** Video noise reduction and deflicker (`Fast` preview bypasses during playback).
- **Face & Body Retouch:** GPU skin smoothing, face/body adjustments, and multi-face tracking (`Fast` preview bypasses during playback).
- **Relight:** Virtual GPU lighting with keyframes and optional matte subject boost (off by default; `Fast` preview bypasses during playback).
- **Object Removal:** Mark a box or paint brush strokes over an unwanted object, optionally follow it across frames, preview a short clip, and remove it using CutPro's model-free temporal cache.

## Anim Tab

- **In / Out / Combo:** Entry, exit, and continuous combo/camera motion presets with duration, cycle/pace, and intensity controls.
- **3D Camera & Perspective:** Pitch (`Rotate X`), Yaw (`Rotate Y`), Perspective FOV, and Z Depth.
- **Custom Motion Path:** Toggle **Show Motion Path on Viewport** to drag spatial waypoints directly on the preview canvas.
- **Sticker Playback:** Loop toggle and playback rate for animated stickers.

## Color Tab

All color grading runs in a single consolidated GPU fragment pass (`color_grade.frag`) with tetrahedral 3D LUT interpolation:
- **Input Color (Log conversion):** Choose automatic metadata or explicit log camera input color profiles; toggle on/off to compare before/after.
- **Auto Color & Match Color:** Automatic color balance and side-by-side Reference | Current clip color matching.
- **Basic:** Exposure, contrast, highlights, shadows, whites, blacks, temperature, tint, vibrance, saturation, and sharpen.
- **Color Wheels:** Lift, Gamma, Gain, and Offset wheels with luminance sliders.
- **Curves:** Primary RGB and secondary Hue/Sat/Luma spline curves.
- **3D LUT (`.cube`):** Load custom `.cube` 3D LUT files with intensity slider.
- **HSL Secondary:** 8-band selective adjustment (Red, Orange, Yellow, Green, Cyan, Blue, Purple, Magenta) for Hue shift, Saturation, and Lightness.

*Current limits:* No DaVinci-style node graph, no dedicated color-tab Power Windows / tracked HSL Qualifiers (use **Mask** tab on clips instead), and no ACES/OCIO or 10-bit HDR10/HLG mastering export pipeline.

## FX Tab

- **Chroma Key:** Green/blue-screen removal with interactive **viewport eyedropper** (`Esc` cancels), tolerance, softness, and spill suppression.
- **Filter Intensity:** Adjust the strength of any applied 1-click filter.
- **Stacked Video FX:** Reorder, bypass, tune, or delete effects added from the **Effects** rail.

## Mask Tab

- **Shapes:** Rectangle, Ellipse, and freeform **Pen Bezier** tool (`Enter` closes path, `Esc` cancels).
- **Controls:** Feather, expansion, invert, lock, and combine modes (Add, Subtract, Intersect).
- **Motion Tracker:** Track a feature inside a Region of Interest (ROI) on a background worker and bind tracking keyframes to a mask or attached overlay.

## Speed Tab

- **Constant speed:** Change clip speed (with optional pitch preservation for audio).
- **Reverse:** Reverse clip playback cleanly.
- **Freeze Frame:** Hold a frame in place.
- **Speed Ramps:** Apply preset or custom variable speed-ramp curves (synced with the **Speed** view in the Keyframe Curve Editor).

## Audio Tab

- **Clip Audio:** Mute, Volume (Gain), Stereo Pan, Fade In, and Fade Out.
- **Voice and Noise:** **Reduce noise** toggle + **Spectral Noise Reduction** slider (built-in spectral reducer, no AI model required), **Enhance voice**, and **Full sound / Voice only / No voice** separation.
- **Voice Changer:** Pitch and effect amount.
- **Tone and Loudness:** Bass, Mid, Treble, and loudness normalization targets (`Online video -14 LUFS`, `Podcast -16 LUFS`, `Broadcast -23 LUFS`).
- **Beats:** Beat detection and marker spacing (`Every beat`, `Every 2/4/8 beats`).
- **Clip Actions:** Detach/merge audio helpers.

## Text Tab

- Font picker (including custom imported fonts), size, alignment, color, opacity, stroke/outline, drop shadow, and rounded background box.

---

## Video Scopes (`Alt+S`)

Click the **Scopes** button in the top bar or press `Alt+S` to dock real-time video scopes beside the preview stage.

![Video Scopes panel](screenshots/scopes-panel.png)

- Switch between **`2x2`**, **`Wave`** (Waveform IRE), **`Parade`** (RGB Parade), **`Vec`** (Vectorscope with SMPTE 75% targets and skin-tone line), and **`Hist`** (Histogram RGB + Luma).
- *Technical note:* To stay light on integrated GPUs, scopes sample a `320×180` downsampled readback only while the Scopes panel is open.

---

## Keyframe Cubic Bezier Curve Editor (`Shift+K`)

Click the curve icon in the timeline toolbar or press `Shift+K` to open the docked Curve Editor beside the timeline.

![Keyframe Curve Editor](screenshots/keyframe-graph.png)

- **Mode:** Switch between **Value** curves and **Speed** curves.
- **Tangent modes:** `Hold`, `Linear`, `Smooth`, `Aligned`, and `Broken`.
- **Quick easing presets:** `Ease In`, `Ease Out`, `Ease I/O`, `0.5x`, `2x`.
- **Selection:** Drag a marquee box inside the graph to select multiple keyframes together, or click keyframe diamonds along the bottom edge of a clip on the timeline to focus them in the graph.

---

Next: [Audio & Captions](audio-and-captions.md)
