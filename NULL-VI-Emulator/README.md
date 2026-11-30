# NULL VI Compatibility Console

**Version:** 0.2.2 — RTX 3050 Ti low-memory profile

NULL VI provides read-only system telemetry, a hardware report and a low-memory launch helper for Vice-Tay. It is not an Xbox emulator core or a GTA VI port.

## Target PC

- Intel Core i5-12450H — 8 cores / 12 threads
- RTX 3050 Ti Laptop GPU — 4 GB VRAM
- 24 GB installed RAM (23.6 GiB visible)
- Windows 11
- 177.7 GB free on C:

## Important upstream finding

Current Vice-Tay source refuses the Series S profile. Its source comment records a 2026-11-30 test where Series S stopped at a white screen and left the NVIDIA driver stuck until the PC froze. The updated wrapper therefore does not use --series-s.

The wrapper explicitly sets 1080to1440, DLSS Performance, 4 GiB card memory and eight CPU cores. Current Vice-Tay then applies its sub-8-GiB card-buffer budget (256 MiB), three pipeline workers for eight cores, and the under-24-GiB memory settings.

Windows reports 23.6 GiB RAM, which Vice-Tay rounds to 24 GiB and therefore misses its <24 GiB conservative-memory branch. The wrapper passes the measured RAM rounded down as --set VICE_TAY_MACHINE_RAM_GB=23, --set VICE_TAY_MACHINE_CARD_GB=4 and --set VICE_TAY_MACHINE_CORES=8, activating the upstream-supported under-24-GiB settings.

## Run

Update the local Vice-Tay clone first, then from PowerShell:

    .\RUN_3050TI_VICETAY_EXPERIMENTAL.ps1 -GameExe "D:\YourGame\game_scarlett_master.exe" -ViceTayRoot "D:\Vice-Tay" -Build -DryRun

Baseline launch (frame generation off while measuring real rendered FPS):

    .\RUN_3050TI_VICETAY_EXPERIMENTAL.ps1 -GameExe "D:\YourGame\game_scarlett_master.exe" -ViceTayRoot "D:\Vice-Tay" -Build

Later, test FSR 3 frame generation:

    .\RUN_3050TI_VICETAY_EXPERIMENTAL.ps1 -GameExe "D:\YourGame\game_scarlett_master.exe" -ViceTayRoot "D:\Vice-Tay" -Build -EnableFrameGeneration

Add -PreloadShaders to prepare shaders before gameplay.

The script asks for YES before making changes. It backs up vice-tay-settings.txt with a timestamp, then updates only the saved F1 keys which can override this test profile. Other settings are preserved. DryRun does not modify settings.

## Profile

- --res 1080to1440 — current upstream selects 1080to1440 under 8 GiB.
- --dlss auto — current upstream selects Performance under 8 GiB.
- --framegen 0 — removes the extra 1.5–2 GB frame-generation memory reservation for the baseline.
- VICE_TAY_BVH_BUILDER=0 — disables the ray-tracing builder.
- Machine overrides: RAM=23 GiB, VRAM=4 GiB, CPU cores=8.
- Three pipeline workers for the eight-core CPU.

-EnableFrameGeneration downloads the official NVIDIA Streamline/DLSS and AMD FSR 3 files, then starts at 2× with automatic backend selection. Current source uses AMD FSR 3 on RTX 30; FSR 3 requires DLSS upscaling to be active. Frame generation does not increase true rendered FPS and consumes additional GPU memory.

## Limitations

Current upstream testing is on RTX 4090 / 32 GB+ RAM. No 30 FPS result is published for this 4 GB / 23.6 GiB laptop. Keep Windows pagefile system-managed; it can prevent allocation failures but paging can make performance much worse. VICE_TAY_FILE_BACKED_PAGES is Wine-only and is not set by this Windows script.

Use F3 to compare rendered FPS, presented FPS and memory. Logs: %LOCALAPPDATA%\vice-tay\logs.
