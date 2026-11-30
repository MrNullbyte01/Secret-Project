# Changelog

## 0.2.1 — current Vice-Tay CLI integration

- Replaced the earlier launch wrapper with the current documented vice-tay.exe play <game.exe> CLI.
- Added an optional rebuild path using cargo build --locked --release -p vice-tay.
- Added the current Series S, 1440p, DLSS Performance, automatic 2x frame generation and ray-tracing-off launch options.
- Added an explicit opt-in -FetchFsr switch for the upstream get-fsr command.
- Updated English and Azerbaijani documentation to distinguish rendered FPS from generated/presented FPS and to state the target PC's memory limits.
- No game files, firmware, keys or proprietary SDK assets are bundled.

## 0.2.0 — RTX 3050 Ti readiness milestone

- Added read-only NVIDIA, VRAM, RAM, free-disk and AVX2 checks.
- Added a command-line hardware report and parser/GPU-family unit tests.
- Added an experimental Vice-Tay wrapper.
- The 3050 Ti profile has not been benchmarked on the target laptop and does not promise 30 rendered FPS or 60 presented FPS.

## 0.1.0

- Initial Python/Tkinter launcher and basic PC monitoring prototype.
