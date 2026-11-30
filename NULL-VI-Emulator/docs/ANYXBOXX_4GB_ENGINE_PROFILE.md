# AnyXboxX: 4 GB RTX 3050 Ti engine experiment

**Status:** experimental source patch, not a measured performance result.

This project now tests AnyXboxX rather than the earlier Vice-Tay-only wrapper. AnyXboxX contains its own working path through VIctory and has the stronger published open-world result among the candidates inspected: about 24 rendered FPS median on an RTX 4070 SUPER / i7-13700KF, with heavier scenes still below that. The published requirements recommend 32 GB RAM and the launcher has 8 GB as its smallest VRAM preset. This laptop has 4 GB VRAM and 23.6 GiB RAM, so it is outside the measured range.

## What the patch changes inside VIctory

The patcher in `scripts/apply_4gb_engine_patch.py` applies guarded, source-anchored changes to the cloned AnyXboxX source before building. It refuses to modify a source revision whose expected code anchors do not match.

- If no `VICTORY_TEXTURE_MAX_SIZE` override is supplied, VIctory reads the dedicated VRAM size of the D3D12 adapter it actually selected.
- On adapters with 5 GiB or less dedicated memory, the engine automatically caps host texture copies at 512 texels.
- An explicit `VICTORY_TEXTURE_MAX_SIZE=0` disables the automatic cap; any explicit positive value wins.
- Unit tests cover the 4 GiB case, the 5 GiB boundary, and unknown/6 GiB adapters.

This is an engine-side texture-memory fallback. It does **not** make the game's assets smaller, remove the title's CPU-side unified-memory work, or guarantee a specific frame rate.

## RTX 3050 Ti launch profile

The runner applies these values after AnyXboxX's measured Windows/NVIDIA profile. It deliberately leaves `VICTORY_TEXTURE_MAX_SIZE` unset so the new VIctory code performs adapter detection itself:

| Setting | Value |
|---|---:|
| `VICTORY_OUTPUT` | `1920x1080` output (`1280x720` internal render) |
| `VICTORY_CARD_WINDOWS_MB` | `256` |
| `VICTORY_CARD_BUFFERS_MB` | `256` |
| `VICTORY_CARD_BUFFERS_MIN_KB` | unset |
| `VICTORY_TEXTURE_ROOM_PERCENT` | `80` |
| `VICTORY_TEXTURE_MAX_SIZE` | auto (`512` texels at 4 GiB) |

The low output resolution and automatically detected mip cap trade image detail for memory headroom. Frame generation is off for the baseline so the overlay measures rendered frames instead of generated frames.

## Run

From PowerShell, with the user's existing Xbox game folder:

```powershell
Set-ExecutionPolicy -Scope Process Bypass -Force
& "C:\Users\muham\Secret-Project\NULL-VI-Emulator\RUN_ANYXBOXX_3050TI.ps1" -GameExe "C:\Users\muham\Downloads\MediaGet Downloads\GTA6.Xbox.v1.0.2.1-CYBERLEEK\game_scarlett_master.exe"
```

The script clones AnyXboxX into `Secret-Project\AnyXboxX-3050Ti`, runs the source patcher, builds the CLI, then asks AnyXboxX to build VIctory and run the game. It does not modify the game directory. Add `-WarmPipelines` on later runs to warm pipelines already recorded by earlier sessions.

## Honest target

The target remains **30 rendered FPS**, not a 30 FPS overlay created by frame generation. There is no published 4 GB RTX 3050 Ti benchmark, and neither the AnyXboxX maintainer nor this patch has measured 30 FPS on this laptop. The 4 GB card and 24 GB system RAM are below the published smallest/ recommended configuration. The patch is intended to reduce VRAM pressure enough to make a real test possible; it cannot guarantee 30 FPS without a run on the actual machine.

Use F10 in the AnyXboxX window for its telemetry. Keep the full log and the generated frame-time CSV for any later optimization.


## Additional CPU-side experiment

The runner enables `VICTORY_ASYNC_SUBMIT=1` to move ordered queue submission work onto Vice-Tay's background lane (the measured NVIDIA profile also has relay mode and split waits active), and `VICTORY_RELAY_WIDE_MERGE=1`, which moves relay landing merges onto several worker threads. Vice-Tay documents this switch as off by default and not measured on its current NVIDIA profile. A prior AnyXboxX test on an RTX 5060 8 GB / i5-12400F (6 cores / 12 threads), using the earlier Neptune base, reported 4.8 FPS without the multi-core option and 6.6–7.0 FPS with it; that old-base result is a reason to test the switch, not a prediction for this laptop. F10 and the frametime log remain the acceptance measure.
