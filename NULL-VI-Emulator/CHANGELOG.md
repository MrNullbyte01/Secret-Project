# Changelog

## 0.2.0 — RTX 3050 Ti readiness milestone

- Reframed NULL VI as experimental companion tools, not an Xbox emulator or GTA VI port.
- Added read-only NVIDIA, VRAM, RAM, free-disk and AVX2 checks.
- Added a command-line hardware report and JSON output.
- Added parser/GPU-family unit tests.
- Added RTX 3050 Ti caveats and a cautious test plan.
- Added a separate PowerShell experiment wrapper for Vice-Tay: Series S render profile, DLSS Performance, automatic 2x frame generation and ray tracing disabled.
- The wrapper checks available RAM/VRAM, warns about unsupported memory levels, supports dry-run and requires explicit confirmation.
- No game files, firmware, keys, proprietary DLLs or emulator core are bundled.
- The 3050 Ti profile is experimental and has not been benchmarked on the target laptop. It does not promise real or generated 60 FPS.

## 0.1.0

- Initial Python/Tkinter launcher and basic PC monitoring prototype.
