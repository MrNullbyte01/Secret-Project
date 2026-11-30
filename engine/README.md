# NULL-VI Engine

NULL-VI is a hardware-aware Windows runtime integration for Xbox Series X title compatibility. It is deliberately not presented as a clean-room emulator written from scratch. The real title loader, Xbox HLE layer, D3D12 translation layer and shader translator come from the pinned Vice-Tay upstream engine, itself based on VIctory. NULL-VI adds its own device selection, 4 GB-class profile policy, build/run orchestration, shader-preload commands and per-second memory telemetry.

The upstream engine is pinned as a recursive Git submodule at commit \`cf15675e544645fe566e57f946ae4771a6378755\`. Its GPL-3.0-or-later license and upstream history remain with that code.

## What NULL-VI owns

- Native Windows physical RAM and commit-limit probe using \`GlobalMemoryStatusEx\`.
- DXGI adapter selection that prefers NVIDIA hardware and queries the local video-memory budget where \`IDXGIAdapter3\` is available.
- A tested 4 GB profile: 1080-to-1440 output path, DLSS Performance, frame generation disabled for real-FPS measurement, 75% texture room below 5 GiB, 256 MiB title-buffer copy ceiling below 8 GiB, and three pipeline workers on an eight-physical-core CPU.
- A command-line runtime manager that builds the pinned engine, translates shaders, preloads previously observed D3D12 pipelines, runs PE import census and launches the game.
- A CSV telemetry stream for free RAM, available system commit, dedicated VRAM, DXGI local budget and local usage.

## Build on Windows

~~~powershell
git clone --recurse-submodules -b null-vi-engine-3050ti https://github.com/MrNullbyte01/Secret-Project.git NULL-VI
Set-Location NULL-VI
cargo build --release --manifest-path .\engine\nullvi\Cargo.toml
.\engine\nullvi\target\release\nullvi.exe probe
.\engine\nullvi\target\release\nullvi.exe build
~~~

The first runtime build compiles the full pinned Vice-Tay Rust workspace and its D3D12 shader translator. It is not a prebuilt 1 MB launcher. Windows requires Rust stable, the MSVC target and Visual Studio C++ Build Tools.

## Run and prepare shaders

~~~powershell
.\engine\nullvi\target\release\nullvi.exe profile
.\engine\nullvi\target\release\nullvi.exe preload --game "C:\path\to\game_scarlett_master.exe"
.\engine\nullvi\target\release\nullvi.exe run --game "C:\path\to\game_scarlett_master.exe"
~~~

Use \`run --preload-shaders\` to execute the upstream shader translation and pipeline warm-up first. Shader translation is also available separately with \`shaders --game <exe-or-folder>\`. The translated-shader cache is kept by Vice-Tay outside the source checkout. The title's own runtime pipeline creation can still compile new pipelines at first use.

For the supplied machine, the 4 GB policy turns frame generation off, so the F3 Render FPS remains a real rendered-frame metric. F3's Render FPS and frame time must be used for the gameplay result; the CSV records system/GPU memory only.

## Important hardware limit

The upstream Vice-Tay documentation says its Series X test machine committed about 48 GiB across RAM and page file. NULL-VI reports the actual Windows commit limit and warns when it is lower. A larger page file can increase the commit limit, but paging can be extremely slow and does not create physical RAM or VRAM. The upstream project also records a lost-device failure on one 4 GB card. The RTX 3050 Ti 4 GB has not been validated by this project, and 30 sustained rendered FPS is not claimed.

The profile is conservative and measurable, not a promise. It does not alter the game executable, driver, registry, account, DRM, licensing or platform protections. Only the user's own game files are read.

## CI

The Windows workflow tests the standalone policy crate, compiles NULL-VI, then builds the actual pinned Vice-Tay runtime. The cloud runner cannot measure the user's laptop GPU or validate sustained in-game FPS.
