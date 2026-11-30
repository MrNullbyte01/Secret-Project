# Secret Project

This repository contains the NULL VI Compatibility Console, an experimental Windows companion for hardware checks and a low-memory launch profile for the public Vice-Tay runtime.

- [NULL VI documentation](./NULL-VI-Emulator/README.md)
- [RTX 3050 Ti low-memory launch guide](./NULL-VI-Emulator/docs/RTX_3050_TI_VICETAY.md)
- [Hardware-check CLI](./NULL-VI-Emulator/check_hardware.py)

NULL VI is not an Xbox emulator core or a GTA VI port. The launcher uses current public Vice-Tay source and only the user's own game files. It does not include game dumps, firmware, keys or proprietary assets.

The target laptop has an i5-12450H, RTX 3050 Ti 4 GB and 23.6 GiB RAM. The profile disables the unstable Series S mode, uses Vice-Tay's automatic sub-8-GiB resolution/DLSS settings, disables frame generation for the first real-FPS test and activates the upstream conservative under-24-GiB memory path. No 30 FPS result has been verified on this laptop.
