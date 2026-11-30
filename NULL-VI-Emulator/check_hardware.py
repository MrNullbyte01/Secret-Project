"""Command-line readiness snapshot; it does not launch or modify the game."""
from __future__ import annotations

import argparse
import json
from dataclasses import asdict
from pathlib import Path

from hardware import collect_snapshot, is_supported_rtx_family


def main() -> int:
    parser = argparse.ArgumentParser(description="Read-only NULL VI PC readiness check")
    parser.add_argument("--json", action="store_true", help="write a JSON snapshot to stdout")
    parser.add_argument("--report", type=Path, help="save a text report to this path")
    args = parser.parse_args()

    snapshot = collect_snapshot()
    data = asdict(snapshot)

    if args.json:
        print(json.dumps(data, indent=2, ensure_ascii=False))
        return 0

    lines = [
        "NULL VI — READ-ONLY HARDWARE CHECK",
        f"OS: {snapshot.os_description}",
        f"64-bit OS/Python: {snapshot.is_64_bit}",
        f"CPU: {snapshot.cpu_name}",
        f"AVX2: {snapshot.avx2 if snapshot.avx2 is not None else 'unknown'}",
        f"RAM: {snapshot.ram_total_gib:.1f} GiB total" if snapshot.ram_total_gib is not None else "RAM: unavailable (install psutil)",
        f"System-drive free: {snapshot.system_drive_free_gib:.1f} GiB" if snapshot.system_drive_free_gib is not None else "System-drive free: unavailable",
    ]

    gpu = snapshot.nvidia
    if gpu is None:
        lines.append("NVIDIA GPU: not detected through nvidia-smi")
    else:
        lines.extend([
            f"GPU: {gpu.name}",
            f"Driver: {gpu.driver_version or 'unknown'}",
            f"VRAM: {gpu.memory_total_gb:.1f} GiB total" if gpu.memory_total_gb is not None else "VRAM: unavailable",
            f"GPU load: {gpu.utilization_percent}%" if gpu.utilization_percent is not None else "GPU load: unavailable",
            f"GPU temperature: {gpu.temperature_c} C" if gpu.temperature_c is not None else "GPU temperature: unavailable",
        ])
        if is_supported_rtx_family(gpu.name):
            lines.append("GPU family: RTX 20/30/40/50 family detected (feature support still needs upstream validation)")
        if gpu.memory_total_gb is not None and gpu.memory_total_gb < 8:
            lines.append("WARNING: below AnyXboxX's smallest documented 8 GiB preset; no 4 GiB preset is published.")

    if snapshot.ram_total_gib is not None and snapshot.ram_total_gib < 32:
        lines.append("WARNING: below the upstream's 32 GiB RAM recommendation.")
    if snapshot.system_drive_free_gib is not None and snapshot.system_drive_free_gib < 30:
        lines.append("WARNING: keep more than 30 GiB free on the system drive.")

    lines.extend([
        "",
        "This is a hardware hint only. It cannot prove Direct3D feature support, game compatibility, stability or FPS.",
        "NULL VI is not an Xbox emulator and does not include GTA VI, firmware, keys or game files.",
    ])
    report = "\n".join(lines)
    print(report)

    if args.report:
        args.report.write_text(report + "\n", encoding="utf-8")
        print(f"\nSaved report: {args.report}")

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
