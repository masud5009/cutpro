# Audio & Captions

[Back to Table of Contents](index.md)

## Audio Browser (Left Rail → `Audio`)

Open the second icon on the left rail to access four tabs:

1. **Music:** Built-in procedural background music generated locally on your computer. Free to use in any video with no credit needed. Hover to preview, click the **+** button to add at the playhead, or use the background-music button to place it across the full video (with an option to lower background music under speech).
2. **Effects:** Built-in procedural sound effects (impacts, swooshes, UI ticks, etc.) synthesized offline.
3. **Project:** Manage imported audio files, click **Import** to add your own audio, click **From video** to extract only the audio track from a video file, enter license/credit notes, and click **Copy credits** to copy all credits for your video description.
4. **Record (Voiceover):**
   1. Select your microphone (click the refresh icon if you just plugged one in).
   2. Optionally toggle **Play the timeline while recording** (use headphones so the microphone does not pick up speakers).
   3. Position the playhead where you want to start.
   4. Click **Record** — the recording goes onto its own Voiceover track. Click **Stop** when done, or discard the take if needed.

*Current limit:* There is no audio **output** device selector inside CutPro (CutPro uses your Windows default playback device). VST3 / AU audio plugins are not supported.

---

## Audio Mixer & DSP (`Alt+M`)

Click the **Mixer** icon in the top bar or press `Alt+M` to open the docked Audio Mixer & DSP rack beside the timeline.

![Audio Mixer and DSP rack](screenshots/audio-mixer.png)

### Channel Strips (Left)
- Displays one strip per audio track plus the **Master** bus.
- Live **Peak / RMS** meters and **Master Momentary (`M`) / Short-Term (`S`) LUFS** readout in the header.
- Click **Reset Peaks** (or **CLIP Reset** when clipped) to clear peak/clip indicators.
- Each strip provides Mute (`M`), Solo (`S`, tracks only), pan, and gain fader.

### DSP Rack (Right)
Select any audio track or the Master bus to configure its real-time effects (all audio callback processing is lock-free and zero-allocation):
- **Bus Presets:** Apply ready-made presets (e.g., `Voice Clarity`, `Broadcast -14 LUFS`, `Flat / Reset`).
- **5-Band Parametric EQ:** Interactive frequency response graph with draggable nodes, filter type, frequency, gain, and Q.
- **Compressor & Limiter:** Threshold, ratio, attack, release, makeup gain, ceiling, and gain-reduction metering.
- **Noise Reduction:**
  - Modes: **Off** and **Spectral Noise Reduction**.
  - Slider: **Strength** (`0%–100%`).
  - *Honest note:* CutPro uses its **built-in spectral noise reducer** (zero-allocation STFT Wiener denoiser). No AI audio denoise model is installed or downloaded. If you open an older project that stored the legacy `ai_onnx` or `ai_rnnoise` setting, CutPro maps it to **Spectral Noise Reduction** and displays a clear note.

---

## Captions Panel (Left Rail → `Captions`)

Open the eighth icon on the left rail to access five tabs:

1. **Create:**
   - **Auto Captions (Whisper):** Requires a **local** Whisper GGML `.bin` model file supplied by you (none are bundled or downloaded automatically). Choose whole timeline or selected clip, select your local `.bin` file, and generate word-timed captions on a background thread.
   - **Type a Caption:** Manually type and insert captions at the playhead.
   - **Song Lyrics:** Paste lyrics to create timed caption cues.
   - **Subtitle Files:** Import `.srt` or `.vtt` subtitles (including a second-language track), or export `.srt`, `.vtt` (optional word times), or plain-text `.txt` transcripts. Choose **Both**, **Original**, or **Translation** on export.
2. **Edit:** Switch between **Captions** (cue list with time fields) and **Transcript** view. Use **Timing** controls to shift captions (with an option to shift only captions after the playhead).
3. **Style:** Customize font, size, color, stroke/background, position (**Top**, **Middle**, **Bottom**), and reusable caption templates that restyle the whole track.
4. **Translate:** Optional local offline translation using a user-supplied Marian ONNX model (**no model is bundled or downloaded**).
5. **Voice:** Text-to-speech narration using built-in Windows OS voices (WinRT) when available on your system.

---

Next: [Export, Convert, Upscale & Interchange](export-and-interchange.md)
