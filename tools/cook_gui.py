#!/usr/bin/env python3
"""Visual GUI for the 3ds-SparkingComet offline asset cooker (tkinter / ttk)."""

from __future__ import annotations

import os
import pathlib
import queue
import re
import subprocess
import sys
import threading
import traceback
try:
    import tkinter as tk
    from tkinter import filedialog, messagebox, ttk
except ModuleNotFoundError:  # Headless CI / Linux environments without python3-tk
    tk = None  # type: ignore[assignment]
    filedialog = messagebox = ttk = None  # type: ignore[assignment]

TOOLS_DIR = pathlib.Path(__file__).resolve().parent
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import cook_3ds  # noqa: E402
import cooker  # noqa: E402

FULL_STAGE_COUNT = 35
FULL_FIGHTER_COUNT = 161

# Dark BT3-inspired palette matching the 3DS Combat Pad.
BG = "#12161F"
CARD_BG = "#1B2230"
FIELD_BG = "#0E121A"
FG = "#E8EEF7"
MUTED = "#94A3B8"
ACCENT = "#F59E0B"
ACCENT_HOVER = "#FBBF24"
OK_GREEN = "#22C55E"
ERR_RED = "#EF4444"
BORDER = "#2B364B"


def default_azahar_sdmc() -> pathlib.Path:
    """Return the default Azahar SDMC SparkingComet folder for the current OS."""
    home = pathlib.Path.home()
    candidates = [
        home / ".var/app/org.azahar_emu.Azahar/data/azahar-emu/sdmc/3ds/SparkingComet",
        home / ".local/share/azahar-emu/sdmc/3ds/SparkingComet",
        home / "AppData/Roaming/Azahar/sdmc/3ds/SparkingComet",
    ]
    for path in candidates:
        if path.parent.parent.exists():
            return path
    return candidates[0]


def resolve_output_dir(out_dir: pathlib.Path) -> pathlib.Path:
    """Ensure cooked files always land inside a `SparkingComet` subfolder (prevents loose files on Desktop)."""
    if out_dir.name.lower() == "sparkingcomet":
        return out_dir
    return out_dir / "SparkingComet"


def build_cook_command(
    iso_path: pathlib.Path,
    out_dir: pathlib.Path,
    build_cia: bool = True,
    force: bool = False,
    include_jp_voices: bool = True,
) -> list[str]:
    """Build the full `cook-all` argv list (dispatches `--run-cooker` when frozen by PyInstaller)."""
    target_dir = resolve_output_dir(out_dir)
    if getattr(sys, "frozen", False):
        cmd = [sys.executable, "--run-cooker", "cook-all", str(iso_path), "--out", str(target_dir)]
    else:
        cmd = [
            sys.executable,
            "-u",
            str(TOOLS_DIR / "cooker.py"),
            "cook-all",
            str(iso_path),
            "--out",
            str(target_dir),
        ]
    cmd.extend(["--stages", ",".join(str(i) for i in range(FULL_STAGE_COUNT))])
    cmd.extend(["--fighters", ",".join(str(i) for i in range(FULL_FIGHTER_COUNT))])
    if not build_cia:
        cmd.append("--no-cia")
    if not include_jp_voices:
        cmd.append("--no-jp-voices")
    if force:
        cmd.append("--force")
    return cmd


def estimate_progress(line: str) -> tuple[float | None, str | None]:
    """Map a cooker stdout line to (percent 0..100, short status label) when recognizable."""
    m_stg = re.match(r"^(stage_(\d+)):", line)
    if m_stg:
        idx = min(int(m_stg.group(2)), FULL_STAGE_COUNT)
        pct = 2.0 + 16.0 * (idx + 1) / FULL_STAGE_COUNT
        return pct, f"Cooking {m_stg.group(1)}..."

    if line.startswith("stage_chrview:"):
        return 18.0, "Cooked 3D viewer backdrop"
    m_fgt = re.match(r"^(fighter_(\d+)):", line)
    if m_fgt:
        idx = min(int(m_fgt.group(2)), FULL_FIGHTER_COUNT)
        pct = 18.0 + 36.0 * (idx + 1) / FULL_FIGHTER_COUNT
        return pct, f"Cooking {m_fgt.group(1)}..."

    if line.startswith("Cooked ") and "HUD" in line:
        return 56.0, "HUD sheets cooked"
    if line.startswith("Cooked ") and "VFX" in line:
        return 59.0, "VFX assets cooked"
    if (line.startswith("Cooked ") and "battle object" in line) or line.lstrip().startswith("btlobj_"):
        return 63.0, "Cooked 44 3D battle props"
    if line.startswith("Extracted ") and "sim files" in line:
        return 70.0, "Extracted sim/ files"
    if "sfx_voice_" in line or "sfx_stage_" in line or "sfx_common" in line:
        return 78.0, f"Audio: {line.strip().split(':')[0]}"
    if "voices_en.scvpk:" in line:
        return 82.0, "Packed voices_en.scvpk"
    if "voices_story_btl_en.scvpk:" in line:
        return 84.0, "Packed voices_story_btl_en.scvpk"
    if "voices_jp.scvpk:" in line:
        return 86.0, "Packed voices_jp.scvpk"
    if "voices_story_btl_jp.scvpk:" in line:
        return 87.0, "Packed voices_story_btl_jp.scvpk"
    if "bgm.scvpk:" in line:
        return 88.0, "Packed bgm.scvpk"
    if line.startswith("Encoding ") and "ETC1 frames" in line:
        label = "Encoding ending.scvid..." if "ending.scvid" in line else "Encoding intro.scvid..."
        return 89.0, label
    m_vid = re.match(r"^\s*ETC1 frames:\s*(\d+)/(\d+)", line)
    if m_vid:
        done_f, total_f = int(m_vid.group(1)), max(1, int(m_vid.group(2)))
        return 89.0 + 7.0 * min(done_f, total_f) / total_f, f"Video frames: {done_f}/{total_f}"
    if "intro.scvid" in line:
        return 96.0, "Cooked intro.scvid"
    if "ending.scvid" in line:
        return 98.0, "Cooked ending.scvid"
    if "CIA built" in line:
        return 99.0, "Built 3D-banner .cia"
    return None, None


class CookerApp:
    """Tkinter application driving ISO verification and guided `cook-all` execution."""

    def __init__(self, root: tk.Tk) -> None:
        self.root = root
        self.root.title("3ds-SparkingComet — Offline Asset Cooker")
        self.root.configure(bg=BG)
        self.root.minsize(720, 560)

        self.iso_var = tk.StringVar()
        self.out_var = tk.StringVar(value=str(default_azahar_sdmc()))
        self.build_cia_var = tk.BooleanVar(value=True)
        self.jp_voices_var = tk.BooleanVar(value=True)
        self.force_var = tk.BooleanVar(value=False)
        self.verify_var = tk.StringVar(value="Not verified yet — select your legal USA SLUS-21678 ISO.")
        self.status_var = tk.StringVar(value="Ready.")

        self._proc: subprocess.Popen[str] | None = None
        self._msg_queue: queue.Queue[tuple[str, object]] = queue.Queue()
        self._cooking = False

        self._setup_styles()
        self._build_ui()
        self.root.protocol("WM_DELETE_WINDOW", self._on_close)
        self.root.after(80, self._poll_queue)

    def _setup_styles(self) -> None:
        style = ttk.Style(self.root)
        style.theme_use("clam")
        style.configure("TFrame", background=BG)
        style.configure("Card.TFrame", background=CARD_BG, relief="flat")
        style.configure("TLabel", background=BG, foreground=FG, font=("Sans", 10))
        style.configure("Card.TLabel", background=CARD_BG, foreground=FG, font=("Sans", 10))
        style.configure("Muted.TLabel", background=CARD_BG, foreground=MUTED, font=("Sans", 9))
        style.configure("Title.TLabel", background=BG, foreground=ACCENT, font=("Sans", 15, "bold"))
        style.configure("Subtitle.TLabel", background=BG, foreground=MUTED, font=("Sans", 9))
        style.configure("Section.TLabel", background=CARD_BG, foreground=ACCENT, font=("Sans", 10, "bold"))
        style.configure("TRadiobutton", background=CARD_BG, foreground=FG, font=("Sans", 10))
        style.map("TRadiobutton", background=[("active", CARD_BG)])
        style.configure("TCheckbutton", background=CARD_BG, foreground=FG, font=("Sans", 10))
        style.map("TCheckbutton", background=[("active", CARD_BG)])
        style.configure("TButton", background="#2A3447", foreground=FG, borderwidth=0, padding=(12, 6), font=("Sans", 9, "bold"))
        style.map("TButton", background=[("active", "#384660"), ("disabled", "#1D2432")], foreground=[("disabled", "#64748B")])
        style.configure("Primary.TButton", background=ACCENT, foreground="#111827", borderwidth=0, padding=(16, 8), font=("Sans", 10, "bold"))
        style.map("Primary.TButton", background=[("active", ACCENT_HOVER), ("disabled", "#5A4520")], foreground=[("disabled", "#94A3B8")])
        style.configure("Horizontal.TProgressbar", troughcolor=FIELD_BG, background=ACCENT, thickness=14, borderwidth=0)

    def _build_ui(self) -> None:
        outer = ttk.Frame(self.root, padding=16)
        outer.pack(fill="both", expand=True)

        # Header
        ttk.Label(outer, text="3DS-SPARKINGCOMET  //  ASSET COOKER", style="Title.TLabel").pack(anchor="w")
        ttk.Label(
            outer,
            text="Convert your legal Dragon Ball Z: Budokai Tenkaichi 3 USA ISO (SLUS-21678) into Nintendo 3DS assets.",
            style="Subtitle.TLabel",
        ).pack(anchor="w", pady=(2, 12))

        # Step 1: ISO
        card1 = ttk.Frame(outer, style="Card.TFrame", padding=12)
        card1.pack(fill="x", pady=(0, 10))
        ttk.Label(card1, text="1. Source PS2 ISO (USA SLUS-21678)", style="Section.TLabel").pack(anchor="w", pady=(0, 6))
        row1 = ttk.Frame(card1, style="Card.TFrame")
        row1.pack(fill="x")
        self.iso_entry = tk.Entry(
            row1, textvariable=self.iso_var, bg=FIELD_BG, fg=FG, insertbackground=FG,
            relief="flat", highlightthickness=1, highlightbackground=BORDER, highlightcolor=ACCENT, font=("Monospace", 9)
        )
        self.iso_entry.pack(side="left", fill="x", expand=True, ipady=6, padx=(0, 8))
        ttk.Button(row1, text="Browse...", command=self._browse_iso).pack(side="left", padx=(0, 6))
        self.verify_btn = ttk.Button(row1, text="Verify ISO", command=self._verify_iso)
        self.verify_btn.pack(side="left")
        self.verify_label = tk.Label(
            card1, textvariable=self.verify_var, bg=CARD_BG, fg=MUTED, anchor="w", font=("Sans", 9)
        )
        self.verify_label.pack(fill="x", pady=(6, 0))

        # Step 2: Output SDMC
        card2 = ttk.Frame(outer, style="Card.TFrame", padding=12)
        card2.pack(fill="x", pady=(0, 10))
        ttk.Label(card2, text="2. Output Folder (3DS SDMC / Azahar)", style="Section.TLabel").pack(anchor="w", pady=(0, 6))
        row2 = ttk.Frame(card2, style="Card.TFrame")
        row2.pack(fill="x")
        self.out_entry = tk.Entry(
            row2, textvariable=self.out_var, bg=FIELD_BG, fg=FG, insertbackground=FG,
            relief="flat", highlightthickness=1, highlightbackground=BORDER, highlightcolor=ACCENT, font=("Monospace", 9)
        )
        self.out_entry.pack(side="left", fill="x", expand=True, ipady=6, padx=(0, 8))
        ttk.Button(row2, text="Browse...", command=self._browse_out).pack(side="left", padx=(0, 6))
        ttk.Button(row2, text="Azahar SDMC", command=lambda: self.out_var.set(str(default_azahar_sdmc()))).pack(side="left")

        # Step 3: Options
        card3 = ttk.Frame(outer, style="Card.TFrame", padding=12)
        card3.pack(fill="x", pady=(0, 10))
        ttk.Label(card3, text="3. Options (Full BT3 Cook)", style="Section.TLabel").pack(anchor="w", pady=(0, 6))
        ttk.Label(
            card3,
            text="Full cook: 35 stages + ChrView, 161 fighters + costumes, 44 3D props, intro/ending videos, EN+JP voices & BGM (~2.4 GiB).",
            style="Muted.TLabel",
        ).pack(anchor="w", pady=(0, 6))
        ttk.Checkbutton(
            card3,
            text="Build personalized 3D-banner .cia",
            variable=self.build_cia_var,
        ).pack(anchor="w", pady=2)
        ttk.Checkbutton(
            card3,
            text="Include Japanese voices (Options → Voice: Japanese)",
            variable=self.jp_voices_var,
        ).pack(anchor="w", pady=2)
        ttk.Checkbutton(
            card3,
            text="Force re-read from ISO (--force)",
            variable=self.force_var,
        ).pack(anchor="w", pady=(4, 0))

        # Step 4: Actions + Progress + Log
        card4 = ttk.Frame(outer, style="Card.TFrame", padding=12)
        card4.pack(fill="both", expand=True)
        act_row = ttk.Frame(card4, style="Card.TFrame")
        act_row.pack(fill="x", pady=(0, 8))
        self.cook_btn = ttk.Button(act_row, text="Start Cook", style="Primary.TButton", command=self._start_cook)
        self.cook_btn.pack(side="left", padx=(0, 8))
        self.cancel_btn = ttk.Button(act_row, text="Cancel", command=self._cancel_cook, state="disabled")
        self.cancel_btn.pack(side="left")
        ttk.Label(act_row, textvariable=self.status_var, style="Muted.TLabel").pack(side="right")

        self.progress = ttk.Progressbar(card4, mode="determinate", maximum=100.0)
        self.progress.pack(fill="x", pady=(0, 8))

        log_frame = ttk.Frame(card4, style="Card.TFrame")
        log_frame.pack(fill="both", expand=True)
        self.log_text = tk.Text(
            log_frame, height=10, bg=FIELD_BG, fg="#CBD5E1", insertbackground=FG,
            relief="flat", highlightthickness=1, highlightbackground=BORDER, font=("Monospace", 8), state="disabled"
        )
        scroll = ttk.Scrollbar(log_frame, orient="vertical", command=self.log_text.yview)
        self.log_text.configure(yscrollcommand=scroll.set)
        self.log_text.pack(side="left", fill="both", expand=True)
        scroll.pack(side="right", fill="y")

    def _append_log(self, text: str) -> None:
        self.log_text.configure(state="normal")
        self.log_text.insert("end", text)
        self.log_text.see("end")
        self.log_text.configure(state="disabled")

    def _browse_iso(self) -> None:
        chosen = filedialog.askopenfilename(
            title="Select USA BT3 ISO (SLUS-21678)",
            filetypes=[("PS2 ISO images", "*.iso *.ISO"), ("All files", "*.*")],
        )
        if chosen:
            self.iso_var.set(chosen)
            self.verify_var.set("ISO selected — click Verify ISO or Start Cook.")
            self.verify_label.configure(fg=MUTED)

    def _browse_out(self) -> None:
        chosen = filedialog.askdirectory(title="Select Output Folder (a SparkingComet subfolder will be created)")
        if chosen:
            self.out_var.set(str(resolve_output_dir(pathlib.Path(chosen))))

    def _verify_iso(self) -> None:
        iso = pathlib.Path(self.iso_var.get().strip())
        if not iso.is_file():
            self.verify_var.set("Error: select an existing .iso file first.")
            self.verify_label.configure(fg=ERR_RED)
            return
        self.verify_btn.configure(state="disabled")
        self.verify_var.set("Verifying SLUS_216.78 & DBZP.BIN SHA-1...")
        self.verify_label.configure(fg=ACCENT)

        def worker() -> None:
            ok, msg = cooker.verify_iso(iso)
            self._msg_queue.put(("verify", (ok, msg)))

        threading.Thread(target=worker, daemon=True).start()

    def _set_cooking(self, active: bool) -> None:
        self._cooking = active
        self.cook_btn.configure(state="disabled" if active else "normal")
        self.verify_btn.configure(state="disabled" if active else "normal")
        self.cancel_btn.configure(state="normal" if active else "disabled")

    def _start_cook(self) -> None:
        if self._cooking:
            return
        iso = pathlib.Path(self.iso_var.get().strip())
        raw_out = self.out_var.get().strip()
        if not iso.is_file():
            messagebox.showerror("Missing ISO", "Please select a valid USA SLUS-21678 .iso file.")
            return
        if not raw_out:
            messagebox.showerror("Missing Output", "Please specify an output directory.")
            return
        out_dir = resolve_output_dir(pathlib.Path(raw_out))
        self.out_var.set(str(out_dir))

        cmd = build_cook_command(
            iso,
            out_dir,
            build_cia=self.build_cia_var.get(),
            force=self.force_var.get(),
            include_jp_voices=self.jp_voices_var.get(),
        )
        self.progress["value"] = 0.0
        self.status_var.set("Verifying ISO...")
        self._append_log(f"$ {' '.join(cmd)}\n")
        self._set_cooking(True)

        def worker() -> None:
            ok, msg = cooker.verify_iso(iso)
            self._msg_queue.put(("verify", (ok, msg)))
            if not ok:
                self._msg_queue.put(("done", (1, "ISO verification failed.")))
                return
            self._msg_queue.put(("status", (2.0, "Starting cooker...")))
            env = os.environ.copy()
            env["PYTHONUNBUFFERED"] = "1"
            try:
                proc = subprocess.Popen(
                    cmd,
                    stdin=subprocess.DEVNULL,
                    stdout=subprocess.PIPE,
                    stderr=subprocess.STDOUT,
                    text=True,
                    bufsize=1,
                    env=env,
                    **cooker.subprocess_hidden_kwargs(),
                )
            except OSError as exc:
                self._msg_queue.put(("done", (1, f"Failed to launch cooker: {exc}")))
                return
            self._proc = proc
            assert proc.stdout is not None
            for line in proc.stdout:
                self._msg_queue.put(("log", line))
                pct, st = estimate_progress(line)
                if pct is not None:
                    self._msg_queue.put(("status", (pct, st)))
            rc = proc.wait()
            self._proc = None
            self._msg_queue.put(("done", (rc, "Cook finished successfully!" if rc == 0 else f"Cook exited with code {rc}.")))

        threading.Thread(target=worker, daemon=True).start()

    def _cancel_cook(self) -> None:
        if self._proc is not None and self._proc.poll() is None:
            self._proc.terminate()
            self.status_var.set("Cancelling...")

    def _poll_queue(self) -> None:
        try:
            while True:
                kind, payload = self._msg_queue.get_nowait()
                if kind == "verify":
                    ok, msg = payload  # type: ignore[misc]
                    first_line = str(msg).splitlines()[0]
                    self.verify_var.set(first_line)
                    self.verify_label.configure(fg=OK_GREEN if ok else ERR_RED)
                    self._append_log(f"{msg}\n")
                    if not self._cooking:
                        self.verify_btn.configure(state="normal")
                elif kind == "log":
                    self._append_log(str(payload))
                elif kind == "status":
                    pct, st = payload  # type: ignore[misc]
                    self.progress["value"] = float(pct)
                    if st:
                        self.status_var.set(str(st))
                elif kind == "done":
                    rc, msg = payload  # type: ignore[misc]
                    if rc == 0:
                        self.progress["value"] = 100.0
                    self.status_var.set(str(msg))
                    self._set_cooking(False)
        except queue.Empty:
            pass
        self.root.after(80, self._poll_queue)

    def _on_close(self) -> None:
        proc = self._proc
        if proc is not None and proc.poll() is None:
            proc.terminate()
            try:
                proc.wait(timeout=3.0)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait(timeout=2.0)
        self.root.destroy()


def main() -> int:
    if len(sys.argv) >= 2 and sys.argv[1] == "--run-cooker":
        # Frozen PyInstaller bundles invoke themselves with --run-cooker instead of spawning a second GUI.
        if sys.stdout is not None and hasattr(sys.stdout, "reconfigure"):
            sys.stdout.reconfigure(line_buffering=True)
        if sys.stderr is not None and hasattr(sys.stderr, "reconfigure"):
            sys.stderr.reconfigure(line_buffering=True)
        try:
            return cooker.main(sys.argv[2:])
        except Exception:
            # Avoid PyInstaller's modal unhandled-exception dialog in --windowed child processes.
            if sys.stderr is not None:
                traceback.print_exc(file=sys.stderr)
                sys.stderr.flush()
            return 1
    if tk is None:
        print("Error: tkinter is required to run cook_gui.py (install python3-tk).", file=sys.stderr)
        return 1
    root = tk.Tk()
    CookerApp(root)
    root.mainloop()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
