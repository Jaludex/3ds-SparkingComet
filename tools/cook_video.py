#!/usr/bin/env python3
"""Offline PS2 .PSS + .ADX -> Old 3DS native SCVD (ETC1 tiled + PCM16) video cooker.

Zero copyrighted disc bytes live in Git: users supply their own legally dumped
SLUS-21678 ISO locally. Requires ffmpeg (to decode PS2 MPEG-2 .PSS & .ADX) and
devkitPro tex3ds (to encode PICA200 ETC1 tiled textures).
"""

from __future__ import annotations

import concurrent.futures
import os
import pathlib
import shutil
import struct
import subprocess
import tempfile
import zlib

import cook_3ds
import cook_cia
import cooker

SC_MAGIC_SCVD = b"SCVD"
SC_SCVD_VERSION = 1
SC_SCVD_AUDIO_NONE = 0
SC_SCVD_AUDIO_PCM16 = 2
SC_SCVD_FLAG_VFLIP = 1 << 0

SCVD_HEADER_FMT = "<4sIHHHHHHIIIIIIHHII"
SCVD_HEADER_SIZE = struct.calcsize(SCVD_HEADER_FMT)
assert SCVD_HEADER_SIZE == 56, f"Unexpected ScScvdHeader size: {SCVD_HEADER_SIZE}"

SCVD_ALIGN = 4096


def _align_up(val: int, align: int = SCVD_ALIGN) -> int:
    return (val + align - 1) & ~(align - 1)


def pack_scvd_header(
    *,
    tex_w: int,
    tex_h: int,
    active_w: int,
    active_h: int,
    fps_num: int,
    fps_den: int,
    frame_count: int,
    frame_bytes: int,
    video_offset: int,
    audio_offset: int,
    audio_bytes: int,
    audio_rate: int,
    audio_channels: int,
    audio_format: int,
    flags: int = 0,
) -> bytes:
    """Pack and CRC32-sign a 56-byte ScScvdHeader matching include/sc_formats.h."""
    head_no_crc = struct.pack(
        "<4sIHHHHHHIIIIIIHHI",
        SC_MAGIC_SCVD,
        SC_SCVD_VERSION,
        tex_w,
        tex_h,
        active_w,
        active_h,
        fps_num,
        fps_den,
        frame_count,
        frame_bytes,
        video_offset,
        audio_offset,
        audio_bytes,
        audio_rate,
        audio_channels,
        audio_format,
        flags,
    )
    crc = zlib.crc32(head_no_crc) & 0xFFFFFFFF
    return head_no_crc + struct.pack("<I", crc)


def write_scvd_file(
    out_path: pathlib.Path,
    etc1_frames: list[bytes],
    pcm16_bytes: bytes = b"",
    *,
    tex_w: int = 256,
    tex_h: int = 256,
    active_w: int = 256,
    active_h: int = 240,
    fps_num: int = 20,
    fps_den: int = 1,
    audio_rate: int = 22050,
    audio_channels: int = 1,
    flags: int = 0,
) -> pathlib.Path:
    """Write a complete, 4 KiB-aligned SCVD video+audio stream file."""
    if not etc1_frames:
        raise ValueError("SCVD requires at least one video frame")
    frame_bytes = (tex_w * tex_h) // 2
    for idx, fb in enumerate(etc1_frames):
        if len(fb) != frame_bytes:
            raise ValueError(f"Frame {idx} size {len(fb)} != expected {frame_bytes}")
    if pcm16_bytes and (len(pcm16_bytes) % (audio_channels * 2)) != 0:
        raise ValueError("PCM16 audio length must be aligned to sample frame size")

    video_offset = SCVD_ALIGN
    video_total = len(etc1_frames) * frame_bytes
    audio_offset = _align_up(video_offset + video_total) if pcm16_bytes else 0
    audio_fmt = SC_SCVD_AUDIO_PCM16 if pcm16_bytes else SC_SCVD_AUDIO_NONE

    header = pack_scvd_header(
        tex_w=tex_w,
        tex_h=tex_h,
        active_w=active_w,
        active_h=active_h,
        fps_num=fps_num,
        fps_den=fps_den,
        frame_count=len(etc1_frames),
        frame_bytes=frame_bytes,
        video_offset=video_offset,
        audio_offset=audio_offset,
        audio_bytes=len(pcm16_bytes),
        audio_rate=audio_rate if pcm16_bytes else 0,
        audio_channels=audio_channels if pcm16_bytes else 0,
        audio_format=audio_fmt,
        flags=flags,
    )

    out_path.parent.mkdir(parents=True, exist_ok=True)
    with out_path.open("wb") as fp:
        fp.write(header)
        fp.write(b"\x00" * (video_offset - len(header)))
        for fb in etc1_frames:
            fp.write(fb)
        if pcm16_bytes:
            pad = audio_offset - (video_offset + video_total)
            if pad > 0:
                fp.write(b"\x00" * pad)
            fp.write(pcm16_bytes)
    return out_path


def _find_ffmpeg() -> str | None:
    return cook_cia.find_bundled_tool("ffmpeg")


def _extract_iso_data_file(iso_path: pathlib.Path, data_name: str, dst: pathlib.Path) -> pathlib.Path:
    with iso_path.open("rb") as fp:
        _, _, data_entries = cooker._read_iso_layout(fp)
        key = data_name.upper()
        if key not in data_entries:
            raise FileNotFoundError(f"Missing DATA/{data_name} in {iso_path}")
        lba, size, _ = data_entries[key]
        fp.seek(lba * 2048)
        dst.parent.mkdir(parents=True, exist_ok=True)
        with dst.open("wb") as out_fp:
            rem = size
            while rem > 0:
                chunk = fp.read(min(rem, 1024 * 1024))
                if not chunk:
                    raise EOFError(f"Unexpected EOF reading DATA/{data_name}")
                out_fp.write(chunk)
                rem -= len(chunk)
    return dst


def _encode_png_to_etc1(tex3ds_exe: str, png_path: pathlib.Path, quality: str, expected_bytes: int) -> bytes:
    bin_path = png_path.with_suffix(".etc1")
    cmd = [tex3ds_exe, "-r", "-z", "none", "-f", "etc1", "-q", quality, "-o", str(bin_path), str(png_path)]
    subprocess.run(
        cmd,
        check=True,
        stdin=subprocess.DEVNULL,
        stdout=subprocess.DEVNULL,
        stderr=subprocess.PIPE,
        env=cooker.clean_subprocess_env(),
        **cooker.subprocess_hidden_kwargs(),
    )
    data = bin_path.read_bytes()
    try:
        bin_path.unlink()
    except OSError:
        pass
    # tex3ds -r -z none prepends a 4-byte fake compression header (type 0x00 + 24-bit LE size).
    if len(data) == expected_bytes + 4 and data[0] == 0x00:
        data = data[4:]
    if len(data) != expected_bytes:
        raise ValueError(f"tex3ds produced {len(data)} bytes for {png_path.name}, expected {expected_bytes}")
    return data


def cook_pss_video(
    iso_path: pathlib.Path,
    out_dir: pathlib.Path,
    *,
    pss_name: str,
    adx_name: str,
    out_name: str,
    fps: int = 20,
    quality: str = "low",
    audio_rate: int = 22050,
    workers: int | None = None,
) -> pathlib.Path:
    """Cook a PS2 DATA/<pss_name> + DATA/<adx_name> pair from SLUS-21678 ISO into out_dir/<out_name>."""
    ffmpeg_exe = _find_ffmpeg()
    if not ffmpeg_exe:
        raise RuntimeError(f"ffmpeg not found in PATH (required to cook {out_name})")
    tex3ds_exe = cook_3ds._find_tex3ds()
    if not tex3ds_exe:
        raise RuntimeError("tex3ds not found (required to encode PICA200 ETC1 frames)")

    tex_w, tex_h = 256, 256
    active_w, active_h = 256, 240
    expected_bytes = (tex_w * tex_h) // 2

    with tempfile.TemporaryDirectory(prefix="sc_vid_") as tmp:
        td = pathlib.Path(tmp)
        pss_path = _extract_iso_data_file(iso_path, pss_name, td / pss_name.lower())
        adx_path = _extract_iso_data_file(iso_path, adx_name, td / adx_name.lower())

        frames_dir = td / "frames"
        frames_dir.mkdir(parents=True, exist_ok=True)
        # Scale video to 256x240 and pad bottom 16 rows black inside 256x256 PICA200 texture.
        vf = f"fps={fps},scale={active_w}:{active_h}:flags=lanczos,pad={tex_w}:{tex_h}:0:0:black"
        subprocess.run(
            [
                ffmpeg_exe,
                "-hide_banner",
                "-loglevel",
                "error",
                "-i",
                str(pss_path),
                "-an",
                "-vf",
                vf,
                "-pix_fmt",
                "rgb24",
                str(frames_dir / "f_%05d.png"),
            ],
            check=True,
            stdin=subprocess.DEVNULL,
            env=cooker.clean_subprocess_env(),
            **cooker.subprocess_hidden_kwargs(),
        )

        pcm_path = td / "audio.pcm"
        subprocess.run(
            [
                ffmpeg_exe,
                "-hide_banner",
                "-loglevel",
                "error",
                "-i",
                str(adx_path),
                "-vn",
                "-ac",
                "1",
                "-ar",
                str(audio_rate),
                "-f",
                "s16le",
                str(pcm_path),
            ],
            check=True,
            stdin=subprocess.DEVNULL,
            env=cooker.clean_subprocess_env(),
            **cooker.subprocess_hidden_kwargs(),
        )

        png_files = sorted(frames_dir.glob("f_*.png"))
        if not png_files:
            raise RuntimeError(f"ffmpeg extracted 0 frames from DATA/{pss_name}")

        max_workers = workers or max(1, min(8, os.cpu_count() or 4))
        print(f"Encoding {len(png_files)} ETC1 frames for {out_name} ({active_w}x{active_h}@{fps}fps, {max_workers} workers)...")
        etc1_frames: list[bytes] = [b""] * len(png_files)
        with concurrent.futures.ThreadPoolExecutor(max_workers=max_workers) as pool:
            futs = {
                pool.submit(_encode_png_to_etc1, tex3ds_exe, png, quality, expected_bytes): idx
                for idx, png in enumerate(png_files)
            }
            done_cnt = 0
            for fut in concurrent.futures.as_completed(futs):
                idx = futs[fut]
                etc1_frames[idx] = fut.result()
                done_cnt += 1
                if done_cnt % 250 == 0 or done_cnt == len(png_files):
                    print(f"  ETC1 frames: {done_cnt}/{len(png_files)}")

        pcm_bytes = pcm_path.read_bytes()
        out_path = out_dir / out_name
        write_scvd_file(
            out_path,
            etc1_frames,
            pcm_bytes,
            tex_w=tex_w,
            tex_h=tex_h,
            active_w=active_w,
            active_h=active_h,
            fps_num=fps,
            fps_den=1,
            audio_rate=audio_rate,
            audio_channels=1,
            flags=0,
        )
        size_mib = out_path.stat().st_size / (1024 * 1024)
        print(f"Cooked {out_path} ({len(etc1_frames)} frames, {size_mib:.1f} MiB)")
        return out_path


def cook_intro_video(
    iso_path: pathlib.Path,
    out_dir: pathlib.Path,
    *,
    fps: int = 20,
    quality: str = "low",
    audio_rate: int = 22050,
    workers: int | None = None,
) -> pathlib.Path:
    """Cook DATA/ZS3USOP.PSS + DATA/ZS3USOP.ADX from SLUS-21678 ISO into out_dir/intro.scvid."""
    return cook_pss_video(
        iso_path,
        out_dir,
        pss_name="ZS3USOP.PSS",
        adx_name="ZS3USOP.ADX",
        out_name="intro.scvid",
        fps=fps,
        quality=quality,
        audio_rate=audio_rate,
        workers=workers,
    )


def cook_ending_video(
    iso_path: pathlib.Path,
    out_dir: pathlib.Path,
    *,
    fps: int = 20,
    quality: str = "low",
    audio_rate: int = 22050,
    workers: int | None = None,
) -> pathlib.Path:
    """Cook DATA/ZS3USED.PSS + DATA/ZS3USED.ADX from SLUS-21678 ISO into out_dir/ending.scvid."""
    return cook_pss_video(
        iso_path,
        out_dir,
        pss_name="ZS3USED.PSS",
        adx_name="ZS3USED.ADX",
        out_name="ending.scvid",
        fps=fps,
        quality=quality,
        audio_rate=audio_rate,
        workers=workers,
    )
