# Changelog

## 0.2.2 — conservative RTX 3050 Ti profile

- Removed the Series S flag after verifying that current Vice-Tay source refuses that profile because it can stop at a white screen and hang the NVIDIA driver.
- Uses current hardware auto-detection: 1080to1440 and DLSS Performance under 8 GiB VRAM.
- Explicitly disables frame generation for the baseline, avoiding the additional 1.5-2 GB texture-memory reservation.
- Passes measured RAM rounded down (23 GiB) to activate current upstream's conservative under-24-GiB memory policy.
- Preserves and backs up user F1 settings, replacing only saved settings that override the test profile.
- Adds an opt-in 2x FSR 3 test that fetches both Streamline/DLSS and AMD FSR 3 files.
- Documents that file-backed physical pages are Wine-only and not a Windows switch.

## 0.2.1 — current Vice-Tay CLI integration
- Replaced the earlier launch wrapper with the current documented vice-tay.exe play <game.exe> CLI.
- Added an optional rebuild path and opt-in FSR downloads.

## 0.2.0 — RTX 3050 Ti readiness milestone
- Added read-only NVIDIA, VRAM, RAM, free-disk and AVX2 checks.
- Added hardware report and parser/GPU-family unit tests.

## 0.1.0
- Initial Python/Tkinter launcher and basic PC monitoring prototype.
