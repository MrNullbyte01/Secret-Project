# RTX 3050 Ti 4 GB: compatibility notes

## What upstream documentation says

The current AnyXboxX Windows launcher documents these baseline requirements:

- Windows 10 or 11, x64, with an AVX2 processor.
- Direct3D 12, Shader Model 6.6 and mesh shader support; NVIDIA RTX 20 series or newer is the documented NVIDIA family baseline.
- 32 GB RAM recommended and more than 30 GB free on the system drive.
- A legally obtained local Xbox Series 1.0.2.1 game build with game_scarlett_master.exe.
- Git, Rust and Visual Studio Build Tools with the C++ workload, because the VIctory graphics component is built locally.

The upstream launcher documents 8 GB and 12 GB lower-memory GPU presets. It does not document a 4 GB preset. The upstream's reported 24 FPS median was measured on an RTX 4070 SUPER with an i7-13700KF after the shader cache had warmed; it is not a 3050 Ti benchmark.

The separate Vice-Tay project describes an RTX 4090 test configuration and 32 GB or more RAM. That is not evidence that a 4 GB laptop GPU will work.

## What this means for the target laptop

The RTX 3050 Ti is an RTX 30-family GPU, so it matches the published NVIDIA family baseline. This does **not** prove that the full Direct3D feature check, driver path, game build or memory allocation will pass.

Four GB of dedicated VRAM is below the upstream's smallest documented 8 GB preset. The project's 24 GB system RAM is also below the 32 GB recommendation. The game/runtime may use roughly 20–25 GB of RAM in AnyXboxX reports; memory pressure, paging, long stalls or out-of-memory errors are realistic risks.

**Status: experimental and unsupported by a published 4 GB profile.** Do not treat RTX 4070 SUPER results as predictions for this laptop. No FPS estimate is provided.

## Conservative test order

1. First pass the official AnyXboxX Setup checks. Keep more than 30 GB free on the system drive, use a current NVIDIA driver, Git, Rust and the MSVC C++ workload.
2. Use the upstream Full HD output / 720p internal-render path as a first low-resolution test. This is not a guarantee that every internal game setting is low.
3. Start with ray tracing disabled where the selected build exposes that option. Try DLSS Super Resolution Performance only if the upstream launcher confirms that Streamline files are correctly installed.
4. Do not enable NVIDIA DLSS Frame Generation 2x on an RTX 3050 Ti: the upstream documentation limits that feature to RTX 40/50 cards. A separate FSR option may be available in some builds, but check the selected build; no improvement is guaranteed.
5. Close memory-heavy applications before testing. Keep the Windows page file system-managed; do not disable it. If the runtime reports out-of-memory or Windows error 1455, stop and address memory pressure rather than repeatedly forcing launches.
6. Compare a cold first run separately from a second run after shader/pipeline caches have warmed. Record rendered FPS, displayed FPS, frame time and VRAM separately. Generated frames are not rendered frames.

## Streamline folder prompt

If the official launcher asks for the folder containing sl.interposer.dll, it is asking for the bin/x64 folder from the NVIDIA Streamline SDK. Obtain the SDK from NVIDIA's official releases page and keep its DLLs together. Do not select a random bin/x64 directory. If you are not configuring optional DLSS features, leave them off.

## References

- AnyXboxX README: https://github.com/LooperSalty/AnyXboxX
- AnyXboxX graphical launcher guide: https://github.com/LooperSalty/AnyXboxX/blob/main/docs/launcher.md
- AnyXboxX DLSS guide: https://github.com/LooperSalty/AnyXboxX/blob/main/docs/dlss.md
- Vice-Tay README: https://github.com/TaynanGT/Vice-Tay
- NVIDIA Streamline releases: https://github.com/NVIDIA-RTX/Streamline/releases
