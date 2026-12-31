#!/usr/bin/env python3
"""Package a self-contained desktop Cooker bundle (PyInstaller + native 3DS tools + payloads).

End users can run the resulting archive without installing Python, devkitPro,
`tex3ds`, `bannertool`, or `makerom`.
"""

from __future__ import annotations

import argparse
import os
import pathlib
import platform
import shutil
import subprocess
import sys

TOOLS_DIR = pathlib.Path(__file__).resolve().parent
REPO_ROOT = TOOLS_DIR.parent
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import cook_cia  # noqa: E402


def _collect_payloads(repo: pathlib.Path) -> list[tuple[pathlib.Path, str]]:
    """Return required (src_path, dst_name) payload files for CIA generation."""
    items = [
        (repo / "build/3ds/3ds-SparkingComet.elf", "3ds-SparkingComet.elf"),
        (repo / "build/3ds/3ds-SparkingComet.smdh", "3ds-SparkingComet.smdh"),
        (repo / "meta/app.rsf", "app.rsf"),
        (repo / "meta/banner.wav", "banner.wav"),
    ]
    missing = [str(src) for src, _ in items if not src.is_file()]
    if missing:
        raise RuntimeError(f"Missing required payloads (run `make` first): {', '.join(missing)}")
    return items


def _find_ffmpeg_for_bundle() -> pathlib.Path | None:
    """Prefer static ffmpeg from imageio-ffmpeg when available, else bundled/PATH ffmpeg."""
    try:
        import imageio_ffmpeg  # type: ignore[import-not-found]

        exe = pathlib.Path(imageio_ffmpeg.get_ffmpeg_exe())
        if exe.is_file():
            return exe
    except Exception:
        pass
    found = cook_cia.find_bundled_tool("ffmpeg")
    return pathlib.Path(found) if found else None


def _collect_tools() -> list[tuple[pathlib.Path, str]]:
    """Locate native helper binaries to embed into `<bundle>/bin/`."""
    tools = []
    for name in ("tex3ds", "bannertool", "makerom"):
        found = cook_cia.find_bundled_tool(name)
        if not found:
            raise RuntimeError(f"Missing required native tool in PATH: {name}")
        p = pathlib.Path(found)
        tools.append((p, p.name))
    ffmpeg = _find_ffmpeg_for_bundle()
    if not ffmpeg:
        raise RuntimeError("Missing required ffmpeg (install imageio-ffmpeg or add ffmpeg to PATH)")
    tools.append((ffmpeg, "ffmpeg.exe" if sys.platform == "win32" else "ffmpeg"))
    return tools


def _find_arm_strip() -> str | None:
    found = shutil.which("arm-none-eabi-strip")
    if found:
        return found
    for cand in (
        pathlib.Path("/opt/devkitpro/devkitARM/bin/arm-none-eabi-strip"),
        pathlib.Path("C:/devkitPro/devkitARM/bin/arm-none-eabi-strip.exe"),
    ):
        if cand.is_file():
            return str(cand)
    return None


def build_bundle(
    out_dir: pathlib.Path,
    entry: pathlib.Path,
    name: str = "SparkingComet-Cooker",
    version: str | None = None,
) -> pathlib.Path:
    """Build a self-contained `--onedir` PyInstaller bundle + `bin/`, `payload/`, and `data/`."""
    payloads = _collect_payloads(REPO_ROOT)
    tools = _collect_tools()
    data_dir = REPO_ROOT / "third_party/bt3/data"
    if not data_dir.is_dir():
        raise RuntimeError(f"Missing skeleton data dir: {data_dir}")

    pyinstaller = shutil.which("pyinstaller")
    if not pyinstaller:
        raise RuntimeError("PyInstaller not found in PATH (install via `pip install pyinstaller`)")

    dist_dir = out_dir / "dist"
    work_dir = out_dir / "work"
    dist_dir.mkdir(parents=True, exist_ok=True)
    work_dir.mkdir(parents=True, exist_ok=True)

    is_gui = entry.name == "cook_gui.py"
    cmd = [
        pyinstaller,
        "--noconfirm",
        "--clean",
        "--onedir",
        "--name", name,
        "--distpath", str(dist_dir),
        "--workpath", str(work_dir),
        "--specpath", str(work_dir),
        "--paths", str(TOOLS_DIR),
        "--hidden-import", "cooker",
        "--hidden-import", "cook_3ds",
        "--hidden-import", "cook_audio",
        "--hidden-import", "cook_scdb",
        "--hidden-import", "cook_cia",
        "--hidden-import", "cook_video",
        "--hidden-import", "gs_tex",
        "--hidden-import", "vif_mesh",
        "--hidden-import", "PIL",
        "--hidden-import", "gltflib",
        "--hidden-import", "dataclasses_json",
    ]
    if is_gui:
        cmd.append("--windowed")
    cmd.append(str(entry))

    subprocess.run(cmd, check=True)

    bundle_root = dist_dir / name
    bin_dst = bundle_root / "bin"
    pay_dst = bundle_root / "payload"
    dat_dst = bundle_root / "data"
    bin_dst.mkdir(parents=True, exist_ok=True)
    pay_dst.mkdir(parents=True, exist_ok=True)
    if dat_dst.exists():
        shutil.rmtree(dat_dst)

    for src, dst_name in tools:
        dst_tool = bin_dst / dst_name
        shutil.copy2(src, dst_tool)
        if sys.platform != "win32":
            os.chmod(dst_tool, 0o755)
    strip_exe = _find_arm_strip()
    for src, dst_name in payloads:
        dst = pay_dst / dst_name
        shutil.copy2(src, dst)
        if dst_name.endswith(".elf") and strip_exe:
            subprocess.run([strip_exe, str(dst)], check=True)
    shutil.copytree(data_dir, dat_dst)

    pycgfx_src = REPO_ROOT / "third_party/pycgfx"
    pycgfx_dst = bundle_root / "third_party/pycgfx"
    if pycgfx_dst.exists():
        shutil.rmtree(pycgfx_dst)
    if pycgfx_src.is_dir():
        shutil.copytree(pycgfx_src, pycgfx_dst)

    btn_src = REPO_ROOT / "assets/buttons_3ds"
    btn_dst = bundle_root / "assets/buttons_3ds"
    if btn_dst.exists():
        shutil.rmtree(btn_dst)
    if btn_src.is_dir():
        shutil.copytree(btn_src, btn_dst)

    sys_name = platform.system().lower()
    arch = platform.machine().lower()
    if arch == "amd64":
        arch = "x64"
    elif arch == "x86_64" and sys_name == "windows":
        arch = "x64"
    ver_tag = f"-{version}" if version else ""
    archive_base = out_dir / f"{name}{ver_tag}-{sys_name}-{arch}"
    archive_fmt = "zip" if sys.platform == "win32" else "gztar"
    archive_path = pathlib.Path(shutil.make_archive(str(archive_base), archive_fmt, root_dir=dist_dir, base_dir=name))
    print(f"Packaged self-contained bundle -> {bundle_root}")
    print(f"Release archive -> {archive_path} ({archive_path.stat().st_size / (1024 * 1024):.2f} MiB)")
    return bundle_root


def main() -> int:
    parser = argparse.ArgumentParser(description="Package SparkingComet desktop Cooker bundle")
    parser.add_argument("--out", type=pathlib.Path, default=REPO_ROOT / "build/cooker_bundle", help="Output build dir")
    parser.add_argument("--entry", type=pathlib.Path, default=None, help="Entry script (default: cook_gui.py if present, else cooker.py)")
    parser.add_argument("--version", type=str, default=None, help="Version label for archive filename (e.g. 0.2.0)")
    args = parser.parse_args()

    entry = args.entry
    if entry is None:
        gui = TOOLS_DIR / "cook_gui.py"
        entry = gui if gui.is_file() else (TOOLS_DIR / "cooker.py")
    build_bundle(args.out, entry, version=args.version)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
