#!/usr/bin/env python3
"""Selective importer for BT3 battle/sys core sources into third_party/bt3/ (stdlib only)."""

from __future__ import annotations

import argparse
import pathlib
import re
import shutil

EXCLUDE_SYS = {
    "movie.c",
    "mcflow_a.c",
    "dialog.c",
    "vu0_a_c.c",
    "vu0_a_c_b.c",
    "vu0_a_c_c.c",
    "vu0_b_c.c",
}


def enable_attempts(text: str) -> tuple[str, list[str], list[str]]:
    """Flip enclosing `#if 0` guards around C attempts matching INCLUDE_ASM lines to `#if 1`."""
    lines = text.split("\n")
    done: list[str] = []
    missing: list[str] = []
    for name in re.findall(r"^INCLUDE_ASM\([^,]+, (\w+)\);", text, re.M):
        pat = re.compile(r"^[A-Za-z_][\w \*]*\b" + name + r"\(.*[,{(]\s*$|^[A-Za-z_][\w \*]*\b" + name + r"\(.*\) \{")
        defs = [i for i, ln in enumerate(lines) if pat.match(ln) and not ln.rstrip().endswith(";")]
        if not defs:
            missing.append(name)
            continue
        depth = 0
        opener = None
        for i in range(defs[-1], -1, -1):
            ln = lines[i]
            if ln.startswith("#endif"):
                depth += 1
            elif ln.startswith("#if"):
                if depth == 0:
                    opener = i
                    break
                depth -= 1
        if opener is not None and re.match(r"#if 0\b", lines[opener]):
            lines[opener] = "#if 1" + lines[opener][5:]
        done.append(name)
    return "\n".join(lines), done, missing


def import_bt3_core(src_root: pathlib.Path, dst_root: pathlib.Path) -> tuple[int, int, int]:
    """Copy headers and selected battle/sys sources (zero DBZP.BIN, zero menu/movie/memcard)."""
    inc_src = src_root / "include"
    inc_dst = dst_root / "include"
    inc_dst.mkdir(parents=True, exist_ok=True)

    hdr_count = 0
    for sub in ("", "sys", "battle"):
        sdir = inc_src / sub if sub else inc_src
        ddir = inc_dst / sub if sub else inc_dst
        ddir.mkdir(parents=True, exist_ok=True)
        for h in sorted(sdir.glob("*.h")):
            shutil.copy2(h, ddir / h.name)
            hdr_count += 1

    src_dst = dst_root / "src"
    if src_dst.exists():
        shutil.rmtree(src_dst)

    c_count = 0
    enabled_total = 0
    missing_all: list[tuple[str, list[str]]] = []

    for sub in ("sys", "battle"):
        sdir = src_root / "src" / sub
        ddir = src_dst / sub
        ddir.mkdir(parents=True, exist_ok=True)
        for c_file in sorted(sdir.glob("*.c")):
            if sub == "sys" and c_file.name in EXCLUDE_SYS:
                continue
            text = c_file.read_text(encoding="utf-8")
            if "INCLUDE_ASM(" in text:
                text, done, missing = enable_attempts(text)
                enabled_total += len(done)
                if missing:
                    missing_all.append((f"{sub}/{c_file.name}", missing))
            (ddir / c_file.name).write_text(text, encoding="utf-8")
            c_count += 1

    if missing_all:
        raise ValueError(f"INCLUDE_ASM entries missing C attempts: {missing_all}")

    print(f"Imported {hdr_count} headers and {c_count} C sources ({enabled_total} INCLUDE_ASM C attempts enabled)")
    return hdr_count, c_count, enabled_total


def main() -> int:
    parser = argparse.ArgumentParser(description="Import selective BT3 combat core into third_party/bt3/")
    parser.add_argument(
        "--src",
        type=pathlib.Path,
        default=pathlib.Path(__file__).resolve().parents[2] / "_refs" / "Tenkaichi3Decomp",
        help="Path to Tenkaichi3Decomp reference clone",
    )
    parser.add_argument(
        "--dst",
        type=pathlib.Path,
        default=pathlib.Path(__file__).resolve().parents[1] / "third_party" / "bt3",
        help="Destination third_party/bt3 directory",
    )
    args = parser.parse_args()
    import_bt3_core(args.src, args.dst)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
