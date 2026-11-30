"""Read-only hardware checks for the NULL VI companion launcher.

This module does not change drivers, registry values, power settings, game files,
or GPU clocks. It only reads operating-system and NVIDIA telemetry.
"""
from __future__ import annotations

import csv
import os
import platform
import re
import shutil
import subprocess
import sys
from dataclasses import dataclass
from pathlib import Path
from typing import Optional

try:
    import psutil
except ImportError:
    psutil = None


@dataclass(frozen=True)
class NvidiaInfo:
    name: str
    driver_version: str
    memory_total_mb: Optional[int]
    memory_used_mb: Optional[int]
    utilization_percent: Optional[int]
    temperature_c: Optional[int]

    @property
    def memory_total_gb(self) -> Optional[float]:
        return None if self.memory_total_mb is None else self.memory_total_mb / 1024.0

    @property
    def memory_used_gb(self) -> Optional[float]:
        return None if self.memory_used_mb is None else self.memory_used_mb / 1024.0


def _optional_int(value: str) -> Optional[int]:
    value = value.strip()
    if not value or value.upper() in {"N/A", "NA", "[N/A]", "NOT SUPPORTED"}:
        return None
    try:
        return int(float(value))
    except ValueError:
        return None


def parse_nvidia_smi_csv(output: str) -> Optional[NvidiaInfo]:
    """Parse a row from nvidia-smi --format=csv,noheader,nounits."""
    if not output.strip():
        return None
    try:
        row = next(csv.reader([output.strip()]))
    except (csv.Error, StopIteration):
        return None
    if len(row) < 6:
        return None
    name, driver, total, used, utilization, temperature = [part.strip() for part in row[:6]]
    if not name:
        return None
    return NvidiaInfo(
        name=name,
        driver_version=driver,
        memory_total_mb=_optional_int(total),
        memory_used_mb=_optional_int(used),
        utilization_percent=_optional_int(utilization),
        temperature_c=_optional_int(temperature),
    )


def query_nvidia() -> Optional[NvidiaInfo]:
    executable = shutil.which("nvidia-smi")
    if not executable:
        return None
    command = [
        executable,
        "--query-gpu=name,driver_version,memory.total,memory.used,utilization.gpu,temperature.gpu",
        "--format=csv,noheader,nounits",
    ]
    try:
        result = subprocess.run(command, capture_output=True, text=True, timeout=5, check=False)
    except (OSError, subprocess.TimeoutExpired):
        return None
    if result.returncode != 0:
        return None
    return parse_nvidia_smi_csv(result.stdout)


def get_cpu_name() -> str:
    if os.name == "nt":
        command = [
            "powershell.exe", "-NoProfile", "-NonInteractive", "-Command",
            "(Get-CimInstance Win32_Processor | Select-Object -First 1 -ExpandProperty Name)",
        ]
        try:
            result = subprocess.run(command, capture_output=True, text=True, timeout=6, check=False)
            if result.returncode == 0 and result.stdout.strip():
                return result.stdout.strip()
        except (OSError, subprocess.TimeoutExpired):
            pass
    return platform.processor() or platform.machine() or "CPU name unavailable"


def has_avx2() -> Optional[bool]:
    """Return AVX2 availability where it can be read without extra packages."""
    if os.name == "nt":
        try:
            import ctypes
            kernel32 = ctypes.windll.kernel32
            kernel32.IsProcessorFeaturePresent.argtypes = [ctypes.c_uint]
            kernel32.IsProcessorFeaturePresent.restype = ctypes.c_bool
            return bool(kernel32.IsProcessorFeaturePresent(40))
        except (AttributeError, OSError):
            return None
    if sys.platform.startswith("linux"):
        try:
            cpuinfo = Path("/proc/cpuinfo").read_text(encoding="utf-8", errors="ignore").lower()
            return bool(re.search(r"\bavx2\b", cpuinfo))
        except OSError:
            return None
    if sys.platform == "darwin":
        try:
            result = subprocess.run(
                ["sysctl", "-n", "machdep.cpu.features"],
                capture_output=True, text=True, timeout=3, check=False,
            )
            if result.returncode == 0:
                return "avx2" in result.stdout.lower().split()
        except (OSError, subprocess.TimeoutExpired):
            return None
    return None


def get_ram_usage() -> tuple[Optional[float], Optional[float], Optional[float]]:
    if psutil is None:
        return None, None, None
    try:
        memory = psutil.virtual_memory()
        gib = 1024 ** 3
        return memory.used / gib, memory.total / gib, float(memory.percent)
    except (OSError, RuntimeError):
        return None, None, None


def get_system_drive_free_gib() -> Optional[float]:
    try:
        drive = os.environ.get("SystemDrive", "C:") + "\\" if os.name == "nt" else "/"
        return shutil.disk_usage(drive).free / (1024 ** 3)
    except OSError:
        return None


def is_supported_rtx_family(gpu_name: str) -> bool:
    """Family-level hint only; it does not validate D3D12 feature support."""
    return bool(re.search(r"\bRTX\s*(20|30|40|50)\d{2}", gpu_name, flags=re.IGNORECASE))


@dataclass(frozen=True)
class MachineSnapshot:
    cpu_name: str
    os_description: str
    is_64_bit: bool
    avx2: Optional[bool]
    ram_total_gib: Optional[float]
    ram_used_gib: Optional[float]
    ram_percent: Optional[float]
    system_drive_free_gib: Optional[float]
    nvidia: Optional[NvidiaInfo]


def collect_snapshot() -> MachineSnapshot:
    used, total, percent = get_ram_usage()
    return MachineSnapshot(
        cpu_name=get_cpu_name(),
        os_description=f"{platform.system()} {platform.release()} ({platform.version()})",
        is_64_bit=sys.maxsize > 2 ** 32,
        avx2=has_avx2(),
        ram_total_gib=total,
        ram_used_gib=used,
        ram_percent=percent,
        system_drive_free_gib=get_system_drive_free_gib(),
        nvidia=query_nvidia(),
    )
