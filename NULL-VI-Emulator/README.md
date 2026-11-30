# NULL VI Compatibility Console

**Version:** 0.2.0  
**Status:** Experimental Windows companion tools — **not an Xbox emulator and not a GTA VI port**.

NULL VI contains a basic generic runtime launcher, read-only PC telemetry, a command-line hardware report and an experimental PowerShell wrapper for the public Vice-Tay runtime. It does not contain GTA VI, Xbox firmware, keys or proprietary game assets. It does not patch game files or modify Windows registry values, drivers, power settings or GPU clocks.

## Target PC
- Intel Core i5-12450H
- NVIDIA GeForce RTX 3050 Ti Laptop GPU (4 GB VRAM)
- 24 GB RAM
- Windows 11 x64

## Reality check

The current Vice-Tay README describes an NVIDIA build tested on an RTX 4090 and 32 GB or more RAM. It documents the Series S 720p internal-render profile, DLSS Super Resolution, and 2x frame generation. DLSS Frame Generation needs RTX 40 or newer; automatic backend selection may use AMD FSR 3 on an RTX 30 card. This is an unverified experiment on RTX 3050 Ti, not a tested compatibility claim.

The current AnyXboxX documentation recommends 32 GB RAM and more than 30 GB free on the system drive; its low-memory GPU presets are 8 GB and 12 GB, with no published 4 GB preset. Published AnyXboxX performance figures were measured on an RTX 4070 SUPER and Core i7-13700KF, not on this laptop.

With 4 GB VRAM and 24 GB RAM, this system is **experimental and below the documented memory recommendations**. NULL VI does not promise that GTA VI will start or reach a target FPS. Generated/displayed FPS is not the same as true rendered FPS.

## Install and run

    py -m pip install -r requirements.txt
    py null_vi_launcher.py

For a read-only hardware report:

    py check_hardware.py
    py check_hardware.py --json
    py check_hardware.py --report hardware-report.txt

Run INSTALL.bat, then RUN.bat for the basic generic launcher UI.

## Experimental Vice-Tay profile

1. Build Vice-Tay from its own official source using the instructions at https://github.com/TaynanGT/Vice-Tay.
2. Keep your own game files outside this repository. The game folder must contain game_scarlett_master.exe.
3. Open PowerShell in NULL-VI-Emulator and first run a dry run:

    .\RUN_3050TI_VICETAY_EXPERIMENTAL.ps1 -GameExe "D:\YourGame\game_scarlett_master.exe" -ViceTayExe "D:\Vice-Tay\target\release\vice-tay.exe" -DryRun

4. Review the selected options. To launch the experiment, repeat without -DryRun; the script asks you to type YES.

The experiment selects Series S (720p internal render), 1440p output, DLSS Performance, 2x frame generation with automatic backend selection, and disables the ray-tracing BVH builder. On RTX 30 this is expected to use FSR 3 frame generation, but it has not been validated on this laptop. It can produce generated frames, not guaranteed real 60 FPS.

Detailed notes: [RTX 3050 Ti / Vice-Tay experiment](docs/RTX_3050_TI_VICETAY.md).

## Tests

    py -m unittest discover -s tests -v

## Project layout
- null_vi_launcher.py — legacy generic Tkinter runtime launcher and basic telemetry
- hardware.py — read-only system telemetry
- check_hardware.py — command-line hardware report
- RUN_3050TI_VICETAY_EXPERIMENTAL.ps1 — explicit-confirmation test wrapper
- tests/ — unit tests
- docs/ — hardware limitations and experiment notes

The old NULL_VI_Emulator_v0.1.0.zip is a legacy prototype and is not the 0.2.0 source bundle.

## Upstream projects
- [Vice-Tay](https://github.com/TaynanGT/Vice-Tay) — VIctory-derived NVIDIA build
- [AnyXboxX](https://github.com/LooperSalty/AnyXboxX) — Xbox Series compatibility prototype

Use only game files you are legally entitled to use. Never upload game files, firmware, keys, Streamline SDK DLLs or private dumps to this repository.
