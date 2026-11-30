# Secret Project

**NULL VI — AnyXboxX / VIctory 4 GB engine experiment**

This branch moves the GTA VI Xbox-build experiment away from a parameter-only Vice-Tay wrapper and onto **AnyXboxX**, whose own source contains a more advanced VIctory runtime and published open-world measurements.

## Target laptop

- Intel Core i5-12450H
- NVIDIA RTX 3050 Ti Laptop GPU — 4 GB dedicated VRAM
- 24 GB system RAM (23.6 GiB visible)
- Windows 11

## Project files

- [AnyXboxX 3050 Ti runner](./NULL-VI-Emulator/RUN_ANYXBOXX_3050TI.ps1)
- [Engine patcher](./NULL-VI-Emulator/scripts/apply_4gb_engine_patch.py)
- [4 GB engine experiment notes](./NULL-VI-Emulator/docs/ANYXBOXX_4GB_ENGINE_PROFILE.md)
- [Previous Vice-Tay-only launcher](./NULL-VI-Emulator/RUN_3050TI_VICETAY_EXPERIMENTAL.ps1)

The engine patch adds a conservative, adapter-aware texture mip cap for GPUs with at most 5 GiB of dedicated VRAM. The test runner uses 1920x1080 output (1280x720 internal rendering), reduced card memory pools and an experimental parallel relay-merge path. These changes target VRAM and CPU submission pressure; they do not yet solve the full CPU-side unified-memory copy/readback bottleneck.

**30 rendered FPS remains the acceptance target, not a verified result.** The published AnyXboxX measurements are from a substantially faster RTX 4070 SUPER / i7-13700KF machine. No 3050 Ti benchmark has been completed.

This project contains no GTA game files, firmware, keys, proprietary runtime assets or game executable. It uses only the user's own game folder and public source repositories.
