# NULL VI Compatibility Console

**Version:** 0.2.0  
**Status:** Windows companion launcher and hardware-readiness checker — **not an Xbox emulator and not a GTA VI port**.

NULL VI reads PC telemetry, validates selected paths, exports a hardware report, and opens the official AnyXboxX launcher. It does not include GTA VI, Xbox firmware, keys, or proprietary game assets. It does not patch game files or modify Windows registry values, drivers, power settings, or GPU clocks.

## Target PC
- Intel Core i5-12450H
- NVIDIA GeForce RTX 3050 Ti Laptop GPU (4 GB VRAM)
- 24 GB RAM
- Windows 11 x64

## Reality check

The current AnyXboxX documentation requires Windows 10/11 x64 and an AVX2 CPU, with a Direct3D 12 GPU supporting Shader Model 6.6 and mesh shaders. It recommends 32 GB RAM and more than 30 GB free on the system drive. Its documented low-memory GPU presets are 8 GB and 12 GB; it does **not** document a 4 GB preset. Published performance figures were measured on an RTX 4070 SUPER and Core i7-13700KF, not on an RTX 3050 Ti.

The RTX 3050 Ti is in the RTX 30 family, but its 4 GB VRAM and this system's 24 GB RAM make the setup **experimental and unsupported by a documented 4 GB profile**. NULL VI does not invent such a profile or promise that the game will start or reach a target FPS.

## Install and run

    py -m pip install -r requirements.txt
    py null_vi_launcher.py

For a quick read-only hardware report (no GUI):

    py check_hardware.py
    py check_hardware.py --json
    py check_hardware.py --report hardware-report.txt

Or run INSTALL.bat, then RUN.bat for the GUI.

## Use the companion launcher

1. Download the official anyxboxx-launcher.exe from the AnyXboxX launcher releases page and verify its SHA-256 using the accompanying .sha256 file.
2. Clone the official AnyXboxX repository. Follow its current setup instructions, including initializing submodules if required by the selected release.
3. In NULL VI, choose the official launcher executable, the AnyXboxX clone folder (it must contain third_party/victory/Cargo.toml), and your own game folder (it must contain game_scarlett_master.exe).
4. Press **Open AnyXboxX launcher**. NULL VI copies your selected game-folder path to the clipboard; select that folder on the upstream launcher's Game folder page.
5. Let the upstream Setup page validate Rust, MSVC, GPU features, free disk space and the game folder. NULL VI's report does not replace these checks.

Use only a game copy you are legally entitled to use. Never upload or commit game files, firmware, keys, Streamline SDK DLLs, or private dumps to this repository.

## Tests

    py -m unittest discover -s tests -v

## Project layout
- null_vi_launcher.py — GUI companion
- hardware.py — read-only system telemetry and hardware hints
- check_hardware.py — read-only command-line report
- tests/ — parser and detection tests
- docs/RTX_3050_TI.md — target-hardware caveats and conservative test plan
- CHANGELOG.md — version history

The old NULL_VI_Emulator_v0.1.0.zip is a legacy prototype and is not the 0.2.0 bundle.

## Upstream projects
- [AnyXboxX](https://github.com/LooperSalty/AnyXboxX) — Xbox Series compatibility prototype
- [Vice-Tay](https://github.com/TaynanGT/Vice-Tay) — separate VIctory-derived NVIDIA build; its published README describes an RTX 4090 test system and 32 GB+ memory
