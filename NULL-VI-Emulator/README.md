# NULL VI Compatibility Console

**Version:** 0.2.1  
**Status:** Experimental Windows companion tools — not an Xbox emulator core or a GTA VI port.

NULL VI provides system telemetry, a hardware report and a launch helper for the current public Vice-Tay CLI. It does not contain game files, firmware, keys or proprietary SDK assets.

## Target PC

- Intel Core i5-12450H — 8 cores / 12 logical processors
- NVIDIA GeForce RTX 3050 Ti Laptop GPU — 4 GB VRAM
- 24 GB RAM
- Windows 11
- 177.7 GB free on C:

## Reality check

The current Vice-Tay README describes an RTX 4090 test system and recommends 32 GB or more RAM. Your 4 GB VRAM and 24 GB RAM are below that test baseline. One upstream playtest used about 27 GB of game memory. There is no verified RTX 3050 Ti benchmark, so 30 rendered FPS or 60 presented FPS cannot be promised.

## Install and hardware report

    py -m pip install -r requirements.txt
    py null_vi_launcher.py
    py check_hardware.py
    py -m unittest discover -s tests -v

## Updated Vice-Tay launcher

Version 0.2.1 uses the current upstream CLI:

    vice-tay.exe play "game_scarlett_master.exe" --series-s --res 1440 --dlss performance --framegen 2 --fg-type auto --fps 1000 --set VICE_TAY_BVH_BUILDER=0

On an RTX 3050 Ti, --fg-type auto is expected to select AMD FSR 3 frame generation. DLSS Frame Generation requires RTX 40 or newer.

### Dry run

    .\RUN_3050TI_VICETAY_EXPERIMENTAL.ps1 -GameExe "D:\YourGame\game_scarlett_master.exe" -ViceTayExe "D:\Vice-Tay\target\release\vice-tay.exe" -DryRun

### Rebuild Vice-Tay and launch

    .\RUN_3050TI_VICETAY_EXPERIMENTAL.ps1 -GameExe "D:\YourGame\game_scarlett_master.exe" -ViceTayRoot "D:\Vice-Tay" -Build

Add -FetchFsr to fetch the official AMD FSR 3 files before launching. The script only fetches them when that switch is explicitly supplied.

### Profile

- Series S — 1280×720 internal render
- 1440p output
- DLSS Performance
- 2× frame generation, automatic backend
- Ray-tracing BVH builder disabled
- No additional runtime FPS cap

Open the F3 stats panel. Evaluate RENDER FPS separately from generated/presented FPS.

## Limitations

The goal is to measure whether this PC can approach 30 real rendered FPS. 2× frame generation can increase the displayed frame count, but it does not double true rendering speed or input response.

The first launch may stutter while shaders are translated. Logs:

    %LOCALAPPDATA%\vice-tay\logs

Use only game files you are legally entitled to use. Never commit game dumps, firmware, keys or proprietary DLLs.
