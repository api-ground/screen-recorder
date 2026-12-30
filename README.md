# Screen Recorder

Lightweight native Windows screen recorder (C++20 / Win32, zero external dependencies).

- **Output**: MP4 — H.264 High + AAC 192 kbps (Windows Media Foundation `IMFSinkWriter`)
- **Capture**: full screen (monitor selector), region (translucent drag overlay), window area
- **Audio**: system audio (WASAPI loopback) + microphone (WASAPI capture), mixed to one AAC track
- **Video**: 30 / 60 / 120 / 144 FPS, Standard / High quality preset, optional cursor overlay
- **Controls**: F9 start/stop, F10 pause/resume, compact always-on-top recording bar (excluded from capture)
- **Saving**: `Videos\Recordings\Recording_YYYY-MM-DD_HH-mm-ss.mp4` (configurable)

## Download

GitHub Releases: https://github.com/api-ground/screen-recorder/releases/latest

`ScreenRecorder.exe` is a single file — no Python, no FFmpeg, no installer.

## Build

```powershell
cmake -S . -B build -A x64
cmake --build build --config Release
```

Requires Visual Studio 2022 (MSVC) + Windows 10/11 SDK. CI: GitHub Actions `windows-latest`
(`.github/workflows/build.yml`) builds, runs `ScreenRecorder.exe --selftest <dir>` (real MP4
encode + Media Foundation probe + ffprobe cross-check, plus an orientation regression test that
decodes the MP4 and asserts red stays on top and blue at the bottom for synthetic frames, DXGI
Desktop Duplication capture and GDI BitBlt capture alike), renders UI preview screenshots with
`--preview <dir>`, verifies streams + orientation independently with ffprobe/ffmpeg, and publishes
the release.

## Architecture

| File | Role |
| --- | --- |
| `src/screen_capture.cpp` | DXGI Desktop Duplication with GDI BitBlt fallback, cursor compositing |
| `src/audio_capture.cpp` | WASAPI loopback / capture, conversion + resampling to 48 kHz stereo PCM ring |
| `src/encoder.cpp` | `IMFSinkWriter` H.264 + AAC muxer, level/bitrate selection (up to 144 FPS) |
| `src/recorder.cpp` | Frame pacing (high-resolution timer), pause/resume timeline, A/V mixing |
| `src/main_window.cpp` | Dark minimal custom-drawn Win32 UI |
| `src/region_overlay.cpp` | Per-pixel alpha layered drag-selection overlay |
| `src/recording_bar.cpp` | Floating recording bar (timer, pause, stop) |
| `src/selftest.cpp` | Automated encode/probe verification + UI preview screenshots |

## Notes & limitations

- Video frames are encoded top-down: RGB32 (`MFVideoFormat_RGB32`) with positive
  `MF_MT_DEFAULT_STRIDE` (= `width * 4`), and both capture paths (DXGI Desktop Duplication, GDI
  BitBlt) produce top-down BGRA buffers (row 0 = top of the image).
- Actual recorded frame rate for high-FPS modes depends on desktop compositor updates and the
  CPU/GPU budget available to the software H.264 encoder: frames are duplicated to keep the
  requested constant frame rate when the desktop does not change faster.
- System audio loopback receives silence when nothing is playing; the recorder pads silence so
  audio and video stay aligned.
- Window capture records the on-screen content inside the window's rectangle (overlapping windows
  are included); it does not render occluded windows off-screen.
- `WDA_EXCLUDEFROMCAPTURE` requires Windows 10 2004+; on older builds the bar may be visible.
