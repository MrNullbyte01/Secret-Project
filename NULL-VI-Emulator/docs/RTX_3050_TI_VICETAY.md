# RTX 3050 Ti: low-memory Vice-Tay profile

This helper launches the current public Vice-Tay CLI. It is not an emulator core, a GTA VI port, or a performance patch. It does not alter game binaries, drivers, registry values or GPU clocks.

## Important current-upstream finding (2026-12-01)

The current Vice-Tay source refuses the Series S profile. Its source comment says Series S starts on a white screen and, in a 2026-11-30 test, left the NVIDIA driver stuck until the PC froze. Therefore this profile deliberately does not pass --series-s and uses the Series X compatibility path.

The current source automatically chooses:
- under 8 GiB VRAM: --res 1080to1440 resolves to 1080to1440 and --dlss auto resolves to Performance;
- under 8 GiB VRAM: VICE_TAY_CARD_BUFFERS_MB=256;
- eight physical CPU cores or fewer: VICE_TAY_PIPELINE_WORKERS=3.

On this PC Windows reports 23.6 GiB RAM. Vice-Tay rounds this to 24 GiB, which misses its <24 GiB memory-conservative branch. The wrapper passes --set VICE_TAY_MACHINE_RAM_GB=23, --set VICE_TAY_MACHINE_CARD_GB=4 and --set VICE_TAY_MACHINE_CORES=8 (floor of measured physical GiB), activating the code's under-24-GiB settings: disable card buffer copies from 64 KiB, use in-place buffers, and 64 KiB window/tail settings. This is a conservative profile selector supported by the current source, not a claim that physical RAM has changed.

## Profile

Baseline (frame generation off):
- --res 1080to1440 -> 1080to1440 on a 4 GiB card
- --dlss performance: low-memory upscaling
- --framegen 0 to measure real rendered FPS without the extra 1.5-2 GB frame-generation reservation
- --set VICE_TAY_BVH_BUILDER=0
- --set VICE_TAY_MACHINE_RAM_GB=23, --set VICE_TAY_MACHINE_CARD_GB=4 and --set VICE_TAY_MACHINE_CORES=8
- no additional runtime frame cap (the game's own 30 FPS limit still applies)

Optional later test: add -EnableFrameGeneration. The wrapper fetches official NVIDIA Streamline/DLSS and AMD FidelityFX FSR 3 files, then starts at 2x with --fg-type auto. On RTX 30, current source chooses AMD FSR 3. FSR 3 requires DLSS upscaling to be active; that is why both SDK file sets are fetched. Frame generation consumes more GPU memory and does not increase true rendered FPS or input sampling.

## Build and run

Update the local Vice-Tay clone to its current upstream main first, then run from PowerShell:

    .\RUN_3050TI_VICETAY_EXPERIMENTAL.ps1 -GameExe "D:\YourGame\game_scarlett_master.exe" -ViceTayRoot "D:\Vice-Tay" -Build -DryRun

After reviewing the command, baseline launch:

    .\RUN_3050TI_VICETAY_EXPERIMENTAL.ps1 -GameExe "D:\YourGame\game_scarlett_master.exe" -ViceTayRoot "D:\Vice-Tay" -Build

Later, test generated frames:

    .\RUN_3050TI_VICETAY_EXPERIMENTAL.ps1 -GameExe "D:\YourGame\game_scarlett_master.exe" -ViceTayRoot "D:\Vice-Tay" -Build -EnableFrameGeneration

To preload shaders during the run, add -PreloadShaders. The first preload can be long on an 8-core laptop and is optional.

The script first asks for YES. It backs up %LOCALAPPDATA%\vice-tay\vice-tay-settings.txt with a timestamp, then changes only the saved F1 keys that could override this test profile (console, resolution, DLSS, frame generation, FG type and FPS cap). Other user settings are preserved. No settings are changed in DryRun.

## Memory and expectations

The current Vice-Tay README describes an RTX 4090 test machine and 32 GiB+ RAM; a previous upstream test reached about 27.1 GB of game memory and another source path checks for about 52 GB combined RAM plus pagefile. This laptop has 4 GiB VRAM and 23.6 GiB RAM. Keep Windows' pagefile automatically managed; paging can prevent an allocation failure but can severely reduce performance. VICE_TAY_FILE_BACKED_PAGES is documented for Wine only, not native Windows, so this Windows script does not set it.

There is no published 3050 Ti benchmark. This is a best-effort low-memory profile, not a verified 30 FPS solution. The first goal is stable, measurable rendered FPS. Use F3 to record rendered FPS, presented FPS, memory and frame time separately.

Logs: %LOCALAPPDATA%\vice-tay\logs.

## Upstream sources

- https://github.com/TaynanGT/Vice-Tay
- https://github.com/TaynanGT/Vice-Tay/blob/main/apps/vice-tay/src/play.rs
- https://github.com/TaynanGT/Vice-Tay/blob/main/vice-tay.example.toml
- https://github.com/LooperSalty/AnyXboxX
