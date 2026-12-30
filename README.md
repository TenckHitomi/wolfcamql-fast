# WolfcamQL-Fast

A performance-focused fork of [brugal/wolfcamql](https://github.com/brugal/wolfcamql) designed for **fast, headless, single-pass Quake Live demo clip rendering** with minimal disk I/O and clean 48 kHz audio.

All changes are opt-in via cvars/commands — normal interactive demo playback and legacy `/video avi` capture continue working unchanged.

---

## Why This Fork Exists

Standard WolfcamQL clip rendering has four major bottlenecks:
1. **Multi-GB intermediate `.avi` files + 2-pass encoding:** Frames are read synchronously (`glReadPixels`), stripped of alpha on the CPU, compressed to a 2–16 GB HuffYUV/MJPEG `.avi`, and then re-read by FFmpeg for H.264 encoding.
2. **Legacy 44.1 kHz SDL DirectSound audio:** OpenAL recording is blocked, forcing fallback to SDL DirectSound (which sounds harsh on rail/rocket audio).
3. **Windowed rendering overhead:** Visible window swaps, backbuffer blits, `glFinish` stalls, and `com_maxfps` frame pacing cap capture throughput.
4. **Slow cold startup:** Demos trigger a double `R_Init` renderer boot, failed `steamcmd` lookups for already-installed Steam Workshop maps, ~100 loading-screen redraws, and eager loading of 6 fallback `.ttf` fonts.

---

## What Changed

| Area | Change | Files |
|---|---|---|
| **Direct FFmpeg Pipe** | Added `/video pipe [name <base>]` streaming raw frames straight to FFmpeg (`h264_amf`, `h264_nvenc`, `h264_qsv`, or `libx264`), then stream-copy muxing the `.wav` into a `+faststart` `.mp4`. Supports live Lanczos scaling (`cl_pipeScale`), VBR bitrate caps (`cl_pipeBitrateKbps`), and motion blur (`bgr24`). | `code/client/cl_pipe.{c,h}`, `cl_main.c`, `cl_avi.c` |
| **Async GPU Readback** | Triple-buffered OpenGL `GL_PIXEL_PACK_BUFFER` ring (`GL_BGRA` → `bgr0`) eliminates `glReadPixels` GPU stalls and per-pixel CPU conversion loops while preserving `R_GammaCorrect` parity. | `code/renderercommon/tr_pbo.{c,h}`, `inc_tr_init.c` |
| **48 kHz OpenAL Loopback** | Added `s_alLoopback 1` using OpenAL Soft's `ALC_SOFT_loopback` (`alcRenderSamplesSOFT`) for deterministic 48 kHz stereo audio at unlocked offline render speeds with no speaker output. | `code/client/snd_openal.c` |
| **Headless Offscreen FBO** | Added `r_headless 1`: hidden SDL window, no mouse/focus grab, skips backbuffer blit / `glFinish` / `SDL_GL_SwapWindow`, and uncaps `Com_Frame` (`minMsec = 0`). | `code/sdl/sdl_glimp.c`, `sdl_input.c`, `tr_init.c`, `tr_backend.c`, `common.c` |
| **Fast Cold Startup** | Added `cl_demoFastLoad 1`: skips redundant initial `R_Init` on `+demo`, checks Steam's `workshop/content/282440` before spawning `steamcmd`, skips/throttles loading redraws, and lazy-loads fallback `.ttf` fonts. | `code/qcommon/common.c`, `files.c`, `cl_main.c`, `cl_scrn.c`, `tr_font.c` |

---

## Benchmarks (RX 9070 XT, 60 fps, 4× MSAA FBO, `h264_amf`)

Compared against untouched WolfcamQL HuffYUV AVI + 2nd-pass FFmpeg (`QL-Highlights` pipeline):

| Clip | Preset | Original | WolfcamQL-Fast | Speedup | Temp Disk |
|---|---|---:|---:|---:|---:|
| Short (`11s`, `overkill`) | 1080p Sharing | `17.96s` | **`8.12s`** | **2.21×** | `2,018 MB` → **`37 MB`** |
| Medium (`26s`, `countermeasure`) | 1080p Sharing | `29.66s` | **`11.29s`** | **2.63×** | `4,020 MB` → **`130 MB`** |
| Long (`47s`, `asylumplus`) | 1080p Sharing | `54.15s` | **`15.12s`** | **3.58×** | `9,124 MB` → **`505 MB`** |
| Long (`47s`, `asylumplus`) | 1440p Sharing | `88.96s` | **`21.55s`** | **4.13×** | `15,910 MB` → **`760 MB`** |
| Medium (`26s`, `countermeasure`) | 1440p → 1080p | `42.32s` | **`12.70s`** | **3.33×** | `7,009 MB` → **`124 MB`** |
| Medium (`26s`, `countermeasure`) | Discord 20 MB (x264) | `39.65s` | **`15.89s`** | **2.50×** | `4,020 MB` → **`36 MB`** |
| Medium (`26s`, `countermeasure`) | 1080p Motion Blur 4× | `42.61s` | **`23.10s`** | **1.84×** | `4,012 MB` → **`126 MB`** |

---

## Key Cvars & Usage Example

```text
+set r_headless 1
+set r_useFbo 1 +set r_fboAntiAlias 4
+set cl_demoFastLoad 1
+set s_useOpenAL 1 +set s_alDriver OpenAL64.dll
+set s_alLoopback 1 +set s_alLoopbackRate 48000
+set cl_aviFrameRate 60
+set cl_ffmpegPath "C:\path\to\ffmpeg.exe"
+set cl_pipeEncoder h264_amf   // h264_amf | h264_nvenc | h264_qsv | libx264
+set cl_pipeQp 18              // CQP/CRF quality (ignored when cl_pipeBitrateKbps > 0)
+set cl_pipeBitrateKbps 0      // optional VBR bitrate cap (e.g. for Discord size limits)
+set cl_pipeScale ""           // optional Lanczos scale (e.g. "1920x1080")
```

In `cgamepostinit.cfg`:
```text
unbindall
video pipe name myclip
at <end_servertime_ms> stopvideo
at <end_servertime_ms + 10> quit
```

---

## License

GPL-2.0, matching upstream [brugal/wolfcamql](https://github.com/brugal/wolfcamql). See [COPYING.txt](COPYING.txt).
