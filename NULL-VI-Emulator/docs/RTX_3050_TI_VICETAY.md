# RTX 3050 Ti: experimental Vice-Tay profile

This NULL VI helper launches the current public Vice-Tay CLI. It is not an emulator core, a GTA VI port, or a performance patch. It does not modify game files, drivers, registry values or GPU clocks.

## Current upstream interface

The current Vice-Tay README (checked 2026-11-30) documents:

- Build: cargo build --locked --release -p vice-tay
- Launch: vice-tay.exe play <game_scarlett_master.exe> [options]
- Series S: --series-s
- 1440p output: --res 1440
- DLSS Super Resolution: --dlss performance
- Frame generation: --framegen 2 --fg-type auto
- Disable ray tracing: --set VICE_TAY_BVH_BUILDER=0
- Remove an extra runtime cap: --fps 1000
- Fetch AMD FSR 3 files on a card without DLSS frame generation: vice-tay.exe get-fsr

The wrapper uses these current CLI options.

## Build the current upstream checkout

Follow the official instructions at https://github.com/TaynanGT/Vice-Tay. From the Vice-Tay source folder:

    cargo build --locked --release -p vice-tay

The executable should be at target/release/vice-tay.exe.

## Run from NULL VI

First do a dry run:

    .\RUN_3050TI_VICETAY_EXPERIMENTAL.ps1 -GameExe "D:\YourGame\game_scarlett_master.exe" -ViceTayExe "D:\Vice-Tay\target\release\vice-tay.exe" -DryRun

To rebuild the current local Vice-Tay checkout and then launch:

    .\RUN_3050TI_VICETAY_EXPERIMENTAL.ps1 -GameExe "D:\YourGame\game_scarlett_master.exe" -ViceTayRoot "D:\Vice-Tay" -Build

On an RTX 3050 Ti, --fg-type auto is expected to select AMD FSR 3 frame generation rather than DLSS Frame Generation. To fetch the official FSR files first, use -FetchFsr:

    .\RUN_3050TI_VICETAY_EXPERIMENTAL.ps1 -GameExe "D:\YourGame\game_scarlett_master.exe" -ViceTayRoot "D:\Vice-Tay" -Build -FetchFsr

The script asks for explicit confirmation before starting the game. It never fetches FSR files unless -FetchFsr is supplied.

## What the profile means

- Series S renders internally at 1280×720.
- --res 1440 selects 2560×1440 output.
- DLSS Performance is used for PC upscaling.
- 2× frame generation with auto uses DLSS FG on RTX 40+ and AMD FSR 3 on older RTX cards.
- VICE_TAY_BVH_BUILDER=0 disables the optional ray-tracing builder.
- --fps 1000 removes an extra runtime cap; it does not remove the game's own 30 FPS limit.

F3 opens the stats panel. Judge RENDER FPS separately from generated/presented FPS.

## Hardware limits and honest target

Target laptop: Intel Core i5-12450H (8 cores / 12 threads), RTX 3050 Ti Laptop GPU (4 GiB dedicated VRAM), 24 GiB RAM, Windows 11. The current upstream README documents an RTX 4090 test PC and 32 GiB or more RAM. Its measured runs were on that much faster system; no verified 3050 Ti benchmark is published.

The upstream reports memory use peaking around 27 GiB in one playtest. This laptop has 24 GiB installed, so memory pressure and paging are likely. The GPU has only 4 GiB VRAM; no 4 GiB preset is documented. Keep the Windows page file enabled and system-managed, close other applications, and stop if Windows reports out-of-memory errors.

The goal is to test whether the laptop can approach 30 rendered FPS and whether 2× frame generation can raise the displayed frame count. It does not promise 30 rendered FPS, 60 presented FPS, or stable gameplay.

## Troubleshooting

- If the game reaches the menu but fails at world load, verify the game files against a trusted manifest for the exact build you own.
- The first run stutters while shaders are translated. The upstream preload command can prepare shaders before gameplay.
- Logs are under %LOCALAPPDATA%\vice-tay\logs.
- Record the F3 stats panel and distinguish rendered FPS from generated/presented FPS.

## Upstream

- Vice-Tay: https://github.com/TaynanGT/Vice-Tay
- Current upstream README: https://github.com/TaynanGT/Vice-Tay/blob/main/README.md
- Use only game files and dependencies you are legally entitled to use. Do not commit game files, firmware, keys or proprietary SDK assets.
