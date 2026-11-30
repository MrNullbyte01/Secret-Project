# NULL VI Emulator

**Version:** 0.1.0  
**Status:** Early Windows launcher and monitoring prototype — not an Xbox emulator core.

NULL VI is an experimental control panel for monitoring a Windows PC and launching a separately installed, user-selected compatibility runtime. It does not contain GTA VI, Xbox firmware, game keys, or any proprietary game assets.

## Target development system

- CPU: Intel Core i5-12450H
- GPU: NVIDIA GeForce RTX 3050 Ti Laptop GPU (4 GB VRAM)
- RAM: 24 GB
- OS: Windows 11

## Features in v0.1.0

- CPU, RAM and NVIDIA GPU telemetry
- VRAM usage and GPU temperature through `nvidia-smi` when available
- Runtime executable selection and launching
- Editable runtime arguments and working directory
- Saveable local configuration and diagnostic log
- Experimental output-resolution presets

## Install

1. Extract the ZIP archive, or clone this repository.
2. Install Python 3.10 or newer and enable **Add Python to PATH**.
3. Run `INSTALL.bat`.
4. Run `RUN.bat`.

Manual setup:

```powershell
py -m pip install -r requirements.txt
py null_vi_launcher.py
```

## Important limitations

This project is **not an Xbox emulator** and does not currently run GTA VI by itself. The launcher can start a separately installed runtime only after the user supplies its executable path and valid arguments. No performance target is guaranteed. A 40–60 FPS result on the target laptop has not been demonstrated.

The app does not patch game files, bypass DRM, install drivers, edit the registry, or overclock hardware.

## Files

- `null_vi_launcher.py` — Tkinter launcher and monitoring UI
- `README_AZ.md` — Azerbaijani documentation
- `INSTALL.bat` — install Python dependency
- `RUN.bat` — start launcher
- `requirements.txt` — Python dependencies
- `LICENSE.txt` — MIT license
- `NULL_VI_Emulator_v0.1.0.zip` — packaged prototype
