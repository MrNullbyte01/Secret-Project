from __future__ import annotations

import csv
import json
import os
import platform
import shlex
import shutil
import subprocess
import sys
import threading
import time
from pathlib import Path
from tkinter import BOTH, END, LEFT, RIGHT, X, Y, filedialog, messagebox
import tkinter as tk
from tkinter import ttk

try:
    import psutil
except ImportError:  # The launcher can still open and show the dependency hint.
    psutil = None

APP_NAME = "NULL VI Launcher"
APP_VERSION = "0.1.0"
BASE_DIR = Path(__file__).resolve().parent
CONFIG_PATH = BASE_DIR / "config.json"
LOG_PATH = BASE_DIR / "null_vi.log"

PROFILES = {
    "Conservative — 720p output (experimental)": {
        "args": "run --override VICTORY_OUTPUT=1280x720",
        "description": "Aşağı çıxış ölçüsü. Bu profil sənin GPU-da sınaqdan keçirilməyib.",
    },
    "Upstream documented — 1080p output": {
        "args": "run --override VICTORY_OUTPUT=1920x1080",
        "description": "AnyXboxX README-də göstərilən parametr. Mühərrikin daxili render ölçüsü ayrıca idarə olunur.",
    },
    "Manual": {
        "args": "run",
        "description": "Arqumentləri özün daxil et.",
    },
}

DEFAULT_CONFIG = {
    "runtime_path": "",
    "runtime_args": PROFILES["Conservative — 720p output (experimental)"]["args"],
    "profile": "Conservative — 720p output (experimental)",
    "working_dir": "",
}


class NullVILauncher:
    def __init__(self, root: tk.Tk) -> None:
        self.root = root
        self.root.title(f"{APP_NAME} v{APP_VERSION}")
        self.root.geometry("1000x720")
        self.root.minsize(860, 640)
        self.root.configure(bg="#0b1220")
        self.proc: subprocess.Popen | None = None
        self.runtime_log_handle = None
        self.config = self.load_config()
        self.last_gpu = None
        self._build_styles()
        self._build_ui()
        self.refresh_system_info()
        self.root.after(1000, self.update_live_stats)
        self.root.protocol("WM_DELETE_WINDOW", self.on_close)
        self.log("NULL VI Launcher started. This is a launcher/monitor prototype, not an Xbox emulator core.")

    def load_config(self) -> dict:
        if CONFIG_PATH.exists():
            try:
                loaded = json.loads(CONFIG_PATH.read_text(encoding="utf-8"))
                return {**DEFAULT_CONFIG, **loaded}
            except (OSError, json.JSONDecodeError):
                pass
        return DEFAULT_CONFIG.copy()

    def save_config(self) -> None:
        self.config.update({
            "runtime_path": self.runtime_var.get().strip(),
            "runtime_args": self.args_var.get().strip(),
            "profile": self.profile_var.get(),
            "working_dir": self.working_var.get().strip(),
        })
        try:
            CONFIG_PATH.write_text(json.dumps(self.config, indent=2, ensure_ascii=False), encoding="utf-8")
            self.set_status("Parametrlər yadda saxlanıldı.", "#65d6a5")
        except OSError as exc:
            messagebox.showerror(APP_NAME, f"Parametrlər yadda saxlanmadı:\n{exc}")

    def _build_styles(self) -> None:
        style = ttk.Style()
        try:
            style.theme_use("clam")
        except tk.TclError:
            pass
        style.configure("TFrame", background="#0b1220")
        style.configure("Panel.TFrame", background="#111c2e")
        style.configure("TLabel", background="#0b1220", foreground="#e5edf8", font=("Segoe UI", 10))
        style.configure("Muted.TLabel", background="#111c2e", foreground="#91a4bf", font=("Segoe UI", 9))
        style.configure("PanelTitle.TLabel", background="#111c2e", foreground="#f3f7ff", font=("Segoe UI Semibold", 11))
        style.configure("Value.TLabel", background="#111c2e", foreground="#eaf2ff", font=("Segoe UI Semibold", 12))
        style.configure("TButton", font=("Segoe UI Semibold", 10), padding=(10, 7))
        style.configure("Accent.TButton", background="#2463eb", foreground="#ffffff")
        style.map("Accent.TButton", background=[("active", "#3478ff"), ("disabled", "#334155")])
        style.configure("TEntry", fieldbackground="#0a1424", foreground="#e5edf8", insertcolor="#ffffff", padding=7)
        style.configure("TCombobox", fieldbackground="#0a1424", background="#0a1424", foreground="#e5edf8", arrowcolor="#e5edf8", padding=6)
        style.map("TCombobox", fieldbackground=[("readonly", "#0a1424")], foreground=[("readonly", "#e5edf8")])
        style.configure("Horizontal.TProgressbar", troughcolor="#243247", background="#38bdf8", bordercolor="#243247", lightcolor="#38bdf8", darkcolor="#38bdf8")

    def _build_ui(self) -> None:
        outer = ttk.Frame(self.root, padding=18)
        outer.pack(fill=BOTH, expand=True)

        header = tk.Frame(outer, bg="#0b1220")
        header.pack(fill=X, pady=(0, 14))
        title_block = tk.Frame(header, bg="#0b1220")
        title_block.pack(side=LEFT, anchor="w")
        tk.Label(title_block, text="NULL VI", bg="#0b1220", fg="#f8fafc", font=("Segoe UI Semibold", 25)).pack(anchor="w")
        tk.Label(title_block, text="COMPATIBILITY & PERFORMANCE CONSOLE  •  MILESTONE 01", bg="#0b1220", fg="#7f93af", font=("Segoe UI", 9)).pack(anchor="w")
        tk.Label(header, text=f"v{APP_VERSION}  |  PROTOTYPE", bg="#15243a", fg="#7dd3fc", font=("Segoe UI Semibold", 9), padx=12, pady=8).pack(side=RIGHT, anchor="n")

        warning = tk.Frame(outer, bg="#332712", highlightbackground="#8a6425", highlightthickness=1)
        warning.pack(fill=X, pady=(0, 14))
        tk.Label(warning, text="QEYD: Bu proqram hazırda emulator nüvəsi deyil.", bg="#332712", fg="#facc78", font=("Segoe UI Semibold", 10)).pack(anchor="w", padx=12, pady=(8, 2))
        tk.Label(warning, text="Sistem monitorinqi, profil parametrləri və mövcud AnyXboxX runtime-ını işə salmaq üçün ilkin idarəetmə qatıdır.", bg="#332712", fg="#ead8b5", font=("Segoe UI", 9), wraplength=900, justify=LEFT).pack(anchor="w", padx=12, pady=(0, 8))

        self.status_var = tk.StringVar(value="Hazırlanır...")
        status = tk.Frame(outer, bg="#111c2e")
        status.pack(fill=X, pady=(0, 14))
        self.status_label = tk.Label(status, textvariable=self.status_var, bg="#111c2e", fg="#65d6a5", font=("Segoe UI", 9), padx=12, pady=8)
        self.status_label.pack(anchor="w")

        body = ttk.Frame(outer)
        body.pack(fill=BOTH, expand=True)
        left = ttk.Frame(body)
        left.pack(side=LEFT, fill=BOTH, expand=True, padx=(0, 8))
        right = ttk.Frame(body)
        right.pack(side=RIGHT, fill=BOTH, expand=True, padx=(8, 0))

        self.system_panel = self.panel(left, "SİSTEM VƏ MONİTORİNQ")
        self.cpu_value = self.metric(self.system_panel, "CPU", "Aşkarlanır...")
        self.gpu_value = self.metric(self.system_panel, "GPU", "Aşkarlanır...")
        self.cpu_usage_value = self.metric(self.system_panel, "CPU istifadə", "—")
        self.gpu_usage_value = self.metric(self.system_panel, "GPU / VRAM", "—")
        self.ram_value = self.metric(self.system_panel, "RAM", "—")
        self.gpu_temp_value = self.metric(self.system_panel, "GPU temperaturu", "—")
        self.diag_text = tk.Text(self.system_panel, height=5, wrap="word", bg="#0a1424", fg="#cbd5e1", insertbackground="white", relief="flat", font=("Segoe UI", 9), padx=9, pady=8)
        self.diag_text.pack(fill=X, pady=(10, 4))
        self.diag_text.configure(state="disabled")

        self.runtime_panel = self.panel(right, "RUNTIME / EMULATOR BAĞLANTISI")
        self.runtime_var = tk.StringVar(value=self.config.get("runtime_path", ""))
        self.args_var = tk.StringVar(value=self.config.get("runtime_args", "run"))
        self.working_var = tk.StringVar(value=self.config.get("working_dir", ""))
        self.profile_var = tk.StringVar(value=self.config.get("profile", "Manual"))

        self.field(self.runtime_panel, "AnyXboxX executable (.exe)", self.runtime_var, browse=True, directory=False)
        self.field(self.runtime_panel, "Working directory (optional)", self.working_var, browse=True, directory=True)
        tk.Label(self.runtime_panel, text="Performance profile", bg="#111c2e", fg="#91a4bf", font=("Segoe UI", 9)).pack(anchor="w", pady=(10, 4))
        profile = ttk.Combobox(self.runtime_panel, textvariable=self.profile_var, values=list(PROFILES.keys()), state="readonly")
        profile.pack(fill=X)
        profile.bind("<<ComboboxSelected>>", self.on_profile_change)
        tk.Label(self.runtime_panel, text="Command-line arguments", bg="#111c2e", fg="#91a4bf", font=("Segoe UI", 9)).pack(anchor="w", pady=(10, 4))
        ttk.Entry(self.runtime_panel, textvariable=self.args_var).pack(fill=X)
        self.profile_desc = tk.Label(self.runtime_panel, text=PROFILES.get(self.profile_var.get(), PROFILES["Manual"])["description"], bg="#111c2e", fg="#91a4bf", font=("Segoe UI", 8), wraplength=390, justify=LEFT)
        self.profile_desc.pack(anchor="w", pady=(6, 10))

        buttons = tk.Frame(self.runtime_panel, bg="#111c2e")
        buttons.pack(fill=X, pady=(3, 0))
        ttk.Button(buttons, text="Parametrləri yadda saxla", command=self.save_config).pack(fill=X, pady=3)
        ttk.Button(buttons, text="Runtime-ı işə sal", style="Accent.TButton", command=self.launch_runtime).pack(fill=X, pady=3)
        ttk.Button(buttons, text="Runtime-ı dayandır", command=self.stop_runtime).pack(fill=X, pady=3)

        log_panel = self.panel(outer, "SON HADİSƏLƏR")
        self.log_text = tk.Text(log_panel, height=7, wrap="word", bg="#0a1424", fg="#a9bdd6", insertbackground="white", relief="flat", font=("Consolas", 9), padx=9, pady=8)
        self.log_text.pack(fill=BOTH, expand=True)
        self.log_text.configure(state="disabled")

        footer = tk.Frame(outer, bg="#0b1220")
        footer.pack(fill=X, pady=(8, 0))
        tk.Label(footer, text="Tövsiyə: oyun fayllarının ehtiyat nüsxəsini saxla; bu launcher oyun fayllarını dəyişmir.", bg="#0b1220", fg="#71839c", font=("Segoe UI", 8)).pack(anchor="w")

    def panel(self, parent, title: str) -> tk.Frame:
        frame = tk.Frame(parent, bg="#111c2e", padx=14, pady=12, highlightbackground="#243247", highlightthickness=1)
        frame.pack(fill=BOTH, expand=True, pady=(0, 12))
        tk.Label(frame, text=title, bg="#111c2e", fg="#7dd3fc", font=("Segoe UI Semibold", 9)).pack(anchor="w", pady=(0, 10))
        return frame

    def metric(self, parent: tk.Frame, label: str, value: str) -> tk.StringVar:
        row = tk.Frame(parent, bg="#111c2e")
        row.pack(fill=X, pady=4)
        tk.Label(row, text=label, bg="#111c2e", fg="#91a4bf", font=("Segoe UI", 9)).pack(side=LEFT)
        var = tk.StringVar(value=value)
        tk.Label(row, textvariable=var, bg="#111c2e", fg="#eaf2ff", font=("Segoe UI Semibold", 9)).pack(side=RIGHT)
        return var

    def field(self, parent: tk.Frame, label: str, variable: tk.StringVar, browse: bool = False, directory: bool = False) -> None:
        tk.Label(parent, text=label, bg="#111c2e", fg="#91a4bf", font=("Segoe UI", 9)).pack(anchor="w", pady=(4, 4))
        row = tk.Frame(parent, bg="#111c2e")
        row.pack(fill=X)
        ttk.Entry(row, textvariable=variable).pack(side=LEFT, fill=X, expand=True)
        if browse:
            ttk.Button(row, text="...", width=4, command=lambda: self.browse(variable, directory)).pack(side=RIGHT, padx=(5, 0))

    def browse(self, variable: tk.StringVar, directory: bool) -> None:
        if directory:
            selected = filedialog.askdirectory(title="Working directory seç")
        else:
            selected = filedialog.askopenfilename(title="AnyXboxX executable seç", filetypes=[("Windows executable", "*.exe"), ("All files", "*.*")])
        if selected:
            variable.set(selected)

    def on_profile_change(self, _event=None) -> None:
        profile = self.profile_var.get()
        if profile in PROFILES:
            self.args_var.set(PROFILES[profile]["args"])
            self.profile_desc.configure(text=PROFILES[profile]["description"])

    def set_status(self, message: str, color: str = "#65d6a5") -> None:
        self.status_var.set(message)
        if hasattr(self, "status_label"):
            self.status_label.configure(fg=color)

    def log(self, message: str) -> None:
        stamp = time.strftime("%H:%M:%S")
        line = f"[{stamp}] {message}"
        try:
            with LOG_PATH.open("a", encoding="utf-8") as handle:
                handle.write(line + "\n")
        except OSError:
            pass
        if hasattr(self, "log_text"):
            self.log_text.configure(state="normal")
            self.log_text.insert(END, line + "\n")
            self.log_text.see(END)
            self.log_text.configure(state="disabled")

    def get_cpu_name(self) -> str:
        if os.name == "nt":
            try:
                result = subprocess.run(
                    ["powershell.exe", "-NoProfile", "-Command", "(Get-CimInstance Win32_Processor | Select-Object -First 1 -ExpandProperty Name)"],
                    capture_output=True, text=True, timeout=5, check=False,
                )
                if result.returncode == 0 and result.stdout.strip():
                    return result.stdout.strip()
            except (OSError, subprocess.TimeoutExpired):
                pass
        return platform.processor() or "CPU adı aşkarlanmadı"

    def get_nvidia_data(self) -> dict | None:
        exe = shutil.which("nvidia-smi")
        if not exe:
            return None
        query = [
            exe,
            "--query-gpu=name,utilization.gpu,memory.used,memory.total,temperature.gpu",
            "--format=csv,noheader,nounits",
        ]
        try:
            result = subprocess.run(query, capture_output=True, text=True, timeout=4, check=False)
            if result.returncode != 0 or not result.stdout.strip():
                return None
            row = next(csv.reader([result.stdout.strip()]))
            if len(row) < 5:
                return None
            return {
                "name": row[0].strip(),
                "util": int(row[1].strip()),
                "vram_used": int(row[2].strip()),
                "vram_total": int(row[3].strip()),
                "temp": int(row[4].strip()),
            }
        except (OSError, subprocess.TimeoutExpired, ValueError, StopIteration):
            return None

    def refresh_system_info(self) -> None:
        cpu = self.get_cpu_name()
        self.cpu_value.set(cpu)
        gpu = self.get_nvidia_data()
        if gpu:
            self.gpu_value.set(gpu["name"])
            self.last_gpu = gpu
        else:
            self.gpu_value.set("NVIDIA GPU aşkarlanmadı (nvidia-smi yoxlanılsın)")
        if psutil:
            physical = psutil.cpu_count(logical=False) or "?"
            logical = psutil.cpu_count(logical=True) or "?"
            self.log(f"CPU: {cpu}; cores: {physical}; threads: {logical}")
            self.log(f"RAM total: {psutil.virtual_memory().total / (1024**3):.1f} GB")
        else:
            self.log("psutil tapılmadı. requirements.txt quraşdırılmalıdır.")

    def update_live_stats(self) -> None:
        if psutil:
            try:
                self.cpu_usage_value.set(f"{psutil.cpu_percent(interval=None):.0f}%")
                mem = psutil.virtual_memory()
                self.ram_value.set(f"{mem.used / (1024**3):.1f} / {mem.total / (1024**3):.1f} GB ({mem.percent:.0f}%)")
            except Exception as exc:  # Keep the UI alive if a sensor fails.
                self.log(f"Monitorinq xətası: {exc}")
        gpu = self.get_nvidia_data()
        if gpu:
            self.gpu_usage_value.set(f"{gpu['util']}%  |  {gpu['vram_used']} / {gpu['vram_total']} MB")
            self.gpu_temp_value.set(f"{gpu['temp']} °C")
            self.last_gpu = gpu
        else:
            self.gpu_usage_value.set("Məlumat yoxdur")
            self.gpu_temp_value.set("Məlumat yoxdur")
        self._update_diagnostics()
        if self.proc is not None:
            code = self.proc.poll()
            if code is None:
                self.set_status("Runtime işləyir.")
            else:
                self.log(f"Runtime prosesi dayandı. Exit code: {code}")
                self.proc = None
                if self.runtime_log_handle is not None:
                    try:
                        self.runtime_log_handle.close()
                    except OSError:
                        pass
                    self.runtime_log_handle = None
                self.set_status(f"Runtime dayandı (exit code: {code}).", "#f0b86e")
        self.root.after(1500, self.update_live_stats)

    def _update_diagnostics(self) -> None:
        notes = []
        if psutil:
            ram_gb = psutil.virtual_memory().total / (1024**3)
            if ram_gb < 32:
                notes.append("RAM: 24 GB konfiqurasiya 32 GB tövsiyəsindən aşağıdır; 20–25 GB istifadə edən build-də paging/crash riski var.")
        else:
            notes.append("Monitorinq üçün: pip install -r requirements.txt")
        if self.last_gpu:
            if self.last_gpu["vram_total"] <= 5120:
                notes.append("VRAM: 4 GB sinfi yaddaş sıxlığı yarada bilər; tekstura/rezolyusiya ayarları aşağı saxlanmalıdır.")
            if self.last_gpu["temp"] >= 85:
                notes.append("GPU temperaturu yüksəkdir (85°C+). Soyutma və fanları yoxla.")
        else:
            notes.append("GPU telemetriyası yoxdur: NVIDIA driver və nvidia-smi mövcudluğunu yoxla.")
        if not notes:
            notes.append("Əsas monitorinq normaldır. Bu, oyun uyğunluğunu və FPS-i təsdiqləmir.")
        self.diag_text.configure(state="normal")
        self.diag_text.delete("1.0", END)
        self.diag_text.insert("1.0", "\n".join("• " + note for note in notes))
        self.diag_text.configure(state="disabled")

    def launch_runtime(self) -> None:
        runtime_text = self.runtime_var.get().strip()
        if not runtime_text:
            messagebox.showwarning(APP_NAME, "Əvvəlcə AnyXboxX executable (.exe) yolunu seç.")
            return
        runtime = Path(runtime_text)
        if not runtime.is_file():
            messagebox.showerror(APP_NAME, f"Executable tapılmadı:\n{runtime}")
            return
        if self.proc is not None and self.proc.poll() is None:
            messagebox.showinfo(APP_NAME, "Runtime artıq işləyir.")
            return
        try:
            args = shlex.split(self.args_var.get().strip(), posix=(os.name != "nt"))
        except ValueError as exc:
            messagebox.showerror(APP_NAME, f"Arqumentlər düzgün deyil:\n{exc}")
            return
        working = self.working_var.get().strip()
        cwd = Path(working) if working else runtime.parent
        if not cwd.is_dir():
            messagebox.showerror(APP_NAME, f"Working directory tapılmadı:\n{cwd}")
            return
        self.save_config()
        command = [str(runtime), *args]
        try:
            self.runtime_log_handle = LOG_PATH.open("a", encoding="utf-8")
            self.proc = subprocess.Popen(
                command,
                cwd=str(cwd),
                stdout=self.runtime_log_handle,
                stderr=subprocess.STDOUT,
                creationflags=subprocess.CREATE_NEW_PROCESS_GROUP if os.name == "nt" else 0,
            )
            self.log("Runtime başladıldı: " + subprocess.list2cmdline(command))
            self.set_status(f"Runtime başladı. PID: {self.proc.pid}")
        except OSError as exc:
            self.proc = None
            if self.runtime_log_handle is not None:
                try:
                    self.runtime_log_handle.close()
                except OSError:
                    pass
                self.runtime_log_handle = None
            self.log(f"Runtime başlatma xətası: {exc}")
            messagebox.showerror(APP_NAME, f"Runtime başladılmadı:\n{exc}")

    def stop_runtime(self) -> None:
        if self.proc is None or self.proc.poll() is not None:
            self.set_status("Dayandırılacaq aktiv runtime yoxdur.", "#f0b86e")
            return
        try:
            self.proc.terminate()
            self.log("Runtime üçün terminate siqnalı göndərildi.")
            self.set_status("Runtime dayandırılır...", "#f0b86e")
        except OSError as exc:
            self.log(f"Runtime dayandırma xətası: {exc}")
            messagebox.showerror(APP_NAME, str(exc))

    def on_close(self) -> None:
        self.save_config_quiet()
        if self.runtime_log_handle is not None:
            try:
                self.runtime_log_handle.close()
            except OSError:
                pass
        self.root.destroy()

    def save_config_quiet(self) -> None:
        self.config.update({
            "runtime_path": self.runtime_var.get().strip(),
            "runtime_args": self.args_var.get().strip(),
            "profile": self.profile_var.get(),
            "working_dir": self.working_var.get().strip(),
        })
        try:
            CONFIG_PATH.write_text(json.dumps(self.config, indent=2, ensure_ascii=False), encoding="utf-8")
        except OSError:
            pass


def main() -> int:
    root = tk.Tk()
    app = NullVILauncher(root)
    if psutil is None:
        messagebox.showwarning(APP_NAME, "psutil quraşdırılmayıb. Monitorinq üçün qovluqdakı INSTALL.bat faylını işə sal.")
    root.mainloop()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
