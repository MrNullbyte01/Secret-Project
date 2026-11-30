# Changelog

## 0.3.0-alpha — AnyXboxX / 4 GB VIctory engine experiment

- Switches the test target from the Vice-Tay-only wrapper to AnyXboxX.
- Adds a guarded source transformation to VIctory's GPU texture residency code.
- Automatically applies a 512-texel host texture mip cap when the selected D3D12 adapter has at most 5 GiB dedicated VRAM and no explicit cap is set.
- Adds unit tests for 4 GiB, the 5 GiB boundary, and unknown / 6 GiB adapters.
- Adds an AnyXboxX 3050 Ti runner with 1920x1080 output (1280x720 internal rendering), smaller card windows/buffers, adapter auto-detection, ordered asynchronous GPU submission, experimental parallel relay merging, and frame generation disabled for the rendered-FPS baseline.
- Adds Windows CI to apply the source change, test the VIctory GPU crate, build AnyXboxX and parse the PowerShell runner.

**Verification:** the VIctory GPU crate tests passed in Windows CI (647 passed, 0 failed, 51 ignored). A first full AnyXboxX build stopped because its TomBox git submodule was not checked out; recursive submodule checkout has been added and the full build is being re-run. The patch has not been run against the user's game. No 30 FPS result is claimed.

## 0.2.2 — conservative RTX 3050 Ti Vice-Tay profile

- Adjusted the public Vice-Tay launch wrapper for the RTX 3050 Ti memory tier.
- Removed the unstable Series S launch flag, disabled frame generation for baseline measurement and added a conservative memory profile.
- This version changed launch behavior only; it did not modify the emulator engine.

## 0.2.1 — current Vice-Tay CLI integration

- Replaced the earlier launch wrapper with the current documented Vice-Tay CLI.
- Added an optional rebuild path and opt-in FSR downloads.

## 0.2.0 — RTX 3050 Ti readiness milestone

- Added read-only NVIDIA, VRAM, RAM, free-disk and AVX2 checks.
- Added hardware report and parser/GPU-family unit tests.

## 0.1.0

- Initial Python/Tkinter launcher and basic PC monitoring prototype.
