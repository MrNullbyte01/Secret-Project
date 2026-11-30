# NULL VI — AnyXboxX Engine Experiment

**Version:** 0.3.0-alpha — 4 GB VRAM source experiment

NULL VI is an experimental Windows-side adaptation for running AnyXboxX on an RTX 3050 Ti 4 GB laptop. It is not a new Xbox emulator or an official GTA VI PC port.

## Target hardware

- Intel Core i5-12450H — 8 cores / 12 threads
- NVIDIA RTX 3050 Ti Laptop GPU — 4 GB dedicated VRAM
- 24 GB installed RAM — 23.6 GiB visible
- Windows 11

## What is different from 0.2.2

The earlier 0.2.2 work only adjusted the public Vice-Tay launch path. This branch switches to AnyXboxX and adds a source-level change to the VIctory GPU texture residency code.

The new patch:
- Reads dedicated VRAM from the D3D12 adapter actually selected by the runtime.
- When no explicit texture cap is set, applies a 512-texel cap on adapters with at most 5 GiB dedicated VRAM.
- Preserves explicit user overrides; setting `VICTORY_TEXTURE_MAX_SIZE=0` disables the automatic cap. The 3050 Ti runner leaves it unset so the adapter-aware engine path is actually exercised.
- Includes unit tests for 4 GiB, the 5 GiB boundary, and unknown / 6 GiB adapters.

The runner also enables ordered asynchronous GPU submission (`VICTORY_ASYNC_SUBMIT=1`) and experimental parallel relay merging (`VICTORY_RELAY_WIDE_MERGE=1`). These target CPU-side submission/merge overhead, while the mip cap targets VRAM pressure. They do **not** solve all unified-memory readbacks, render-target allocations, or the game's overall memory demand.

## Run

From PowerShell:

```powershell
Set-ExecutionPolicy -Scope Process Bypass -Force
& "C:\Users\muham\Secret-Project\NULL-VI-Emulator\RUN_ANYXBOXX_3050TI.ps1" -GameExe "C:\Users\muham\Downloads\MediaGet Downloads\GTA6.Xbox.v1.0.2.1-CYBERLEEK\game_scarlett_master.exe"
```

The script clones AnyXboxX into `Secret-Project\AnyXboxX-3050Ti`, applies the guarded source transformation, builds the CLI and launches the user's own game executable. It does not copy, modify or redistribute the game files.

The first launch builds the VIctory dependency and can spend a long time translating shaders. Add `-WarmPipelines` on later runs to warm pipelines recorded in previous sessions.

## Initial low-memory profile

| Setting | Value |
|---|---:|
| Render output | 1920 × 1080 output (1280 × 720 internal render) |
| Card windows | 256 MiB |
| Card buffers | 256 MiB |
| Minimum card buffer floor | unset |
| Texture room | 80% |
| Host texture mip cap | adapter-detected: 512 texels |
| Frame generation | off for baseline |

The Full HD output (with a 720p internal scene) and adapter-detected texture mip cap trade image detail for memory headroom. Frame generation remains off for the baseline so F10's rendered FPS can be distinguished from generated/presented frames.

## Acceptance target and limitations

The target is **30 rendered FPS in the open world**, with stable frame pacing and correct visuals. This target has not been achieved or verified on the RTX 3050 Ti.

AnyXboxX's published open-world measurement is around 24 rendered FPS median on an RTX 4070 SUPER / i7-13700KF; heavy scenes drop lower. Its documented smallest preset is for 8 GB VRAM and it recommends 32 GB system RAM. This laptop is below both the measured GPU-memory tier and recommended system RAM.

The current change is a targeted memory experiment, not a Rockstar-level port and not a 30 FPS guarantee. Use F10 and the frame-time CSV to measure actual rendered FPS. Do not treat interpolated frame generation FPS as a pass.
