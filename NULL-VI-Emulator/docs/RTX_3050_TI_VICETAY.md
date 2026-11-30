# RTX 3050 Ti: experimental Vice-Tay launch profile

This profile is a test harness for the public Vice-Tay project. It is not a port, does not modify the emulator core and does not guarantee 60 FPS.

## Why test Vice-Tay?

The current Vice-Tay README says it is an NVIDIA-focused VIctory build and is tested on an RTX 4090-class machine with 32 GB or more RAM. Its documented command-line options include a Series S low-resolution profile, DLSS Super Resolution, 2x frame generation and automatic frame-generation backend selection. The README says DLSS frame generation needs RTX 40 or newer; on cards without it, the project can offer AMD FSR 3 instead. The current main branch does not publish a benchmark for RTX 3050 Ti.

This gives RTX 3050 Ti a possible experiment: DLSS Super Resolution Performance plus automatic 2x frame generation, expected to select FSR 3 on RTX 30. This is not a verified test on this laptop.

## What the script sets

RUN_3050TI_VICETAY_EXPERIMENTAL.ps1 runs these documented options:

- Series S profile (1280x720 internal render)
- 1440p output
- DLSS Super Resolution Performance
- 2x frame generation with automatic backend selection
- VICE_TAY_BVH_BUILDER=0 to disable the ray-tracing BVH builder

It checks RAM and NVIDIA VRAM where nvidia-smi is available, warns about memory below 32 GiB and VRAM below 8 GiB, and asks for explicit confirmation before launching. It does not edit the registry, driver profile, power plan, clocks or game files. Dry-run mode displays the proposed command without launching it.

## Build Vice-Tay first

Follow the latest upstream instructions: https://github.com/TaynanGT/Vice-Tay

The current README documents installing Git, Rust and Visual Studio Build Tools with the C++ workload, then:

    git clone https://github.com/TaynanGT/Vice-Tay.git
    Set-Location Vice-Tay
    cargo build --locked --release -p vice-tay

The executable is normally at target/release/vice-tay.exe. Use the executable produced by your own build.

## Run the experiment

Open PowerShell in this folder:

    .\RUN_3050TI_VICETAY_EXPERIMENTAL.ps1 -GameExe "D:\YourGame\game_scarlett_master.exe" -ViceTayExe "D:\Vice-Tay\target\release\vice-tay.exe" -DryRun

Review the command. To launch, remove -DryRun:

    .\RUN_3050TI_VICETAY_EXPERIMENTAL.ps1 -GameExe "D:\YourGame\game_scarlett_master.exe" -ViceTayExe "D:\Vice-Tay\target\release\vice-tay.exe"

Use only a game copy you are legally entitled to use. Do not upload game files, firmware, keys or proprietary SDK files to GitHub.

## What counts as 60 FPS?

Report both:

- **Rendered FPS:** frames the game/runtime actually renders and samples input for.
- **Presented FPS:** displayed frames, including generated interpolated frames.

2x frame generation may turn 30 rendered FPS into about 60 presented FPS, but it does not turn 20 rendered FPS into 60 real FPS. It can add latency and artifacts, and generated frames do not make controls respond faster. If the base rendering rate is too low or unstable, frame generation will not make the game truly smooth.

## Target-machine limitations

The user's target profile is an i5-12450H, RTX 3050 Ti Laptop GPU with 4 GiB VRAM and 24 GiB RAM. Current Vice-Tay documents 32 GiB+ RAM and an RTX 4090 test PC; no 3050 Ti benchmark is published. The 4 GiB VRAM and 24 GiB RAM configuration is experimental and may fail during shader compilation, loading or gameplay. Keep the Windows page file enabled and system-managed; stop if the system reports out-of-memory failures.

## Upstream documentation

- Vice-Tay: https://github.com/TaynanGT/Vice-Tay
- AnyXboxX: https://github.com/LooperSalty/AnyXboxX
- NVIDIA Streamline: https://github.com/NVIDIA-RTX/Streamline/releases
