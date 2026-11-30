# Secret Project

This repository contains the **NULL VI Compatibility Console**, an experimental Windows companion for hardware checks and launching the current public Vice-Tay compatibility runtime.

- [NULL VI project documentation](./NULL-VI-Emulator/README.md)
- [RTX 3050 Ti / Vice-Tay launch guide](./NULL-VI-Emulator/docs/RTX_3050_TI_VICETAY.md)
- [NULL VI hardware-check CLI](./NULL-VI-Emulator/check_hardware.py)

## Important scope

NULL VI is **not** an Xbox emulator and does not contain or port GTA VI. It builds and launches the separate [Vice-Tay](https://github.com/TaynanGT/Vice-Tay) runtime using the current documented CLI. The runtime and game files remain separate from this repository.

The target laptop (i5-12450H, RTX 3050 Ti 4 GB, 24 GB RAM) is below Vice-Tay's documented 32 GB+ test baseline and has not been benchmarked by the upstream project. The launcher uses a low-resolution Series S profile and FSR 3 frame generation fallback, but cannot promise 30 rendered FPS or 60 presented FPS.

Use only game files you are legally entitled to use. Never commit game dumps, firmware, keys, private SDK files or proprietary DLLs.
