#!/usr/bin/env python3
"""Offline PC asset cooker and ISO/AFS/PAK/BPE tool for 3ds-SparkingComet (Python 3 stdlib only)."""

from __future__ import annotations

import argparse
import hashlib
import os
import pathlib
import struct
import subprocess
import sys
import zlib

# Expected SHA-1 hashes for USA PlayStation 2 release (SLUS-21678).
EXPECTED_SLUS_FLAT_SHA1 = "caee6c2269bba89fc51eea9e7beac3adbec9dc52"
EXPECTED_DBZP_SHA1 = "4f910969e05d9b25c83af7642b60da9949a4348b"

ROM_BASE = 0x00100000
ROM_END = 0x002FF180

FILE_PT1_FIRST_ID = 1
FILE_PT2_FIRST_ID = 0xD48  # 3400
AFS_NAMES = ("PZS3US0.AFS", "PZS3US1.AFS", "PZS3US2.AFS")
MAX_BPE_RAW_SIZE = 64 * 1024 * 1024

SC_FORMAT_VERSION = 1
SC_KIND_RAW = 0
SC_KIND_PAK = 1
SC_KIND_BPE = 2

SC_HEADER_STRUCT = struct.Struct("<4sHHII")  # 16 bytes, natural 4-byte alignment
SC_PACK_HEADER_STRUCT = struct.Struct("<4I")  # 16 bytes: entry_count + reserved[3]
SC_PACK_ENTRY_STRUCT = struct.Struct("<IIIHH")  # 16 bytes: file_id, offset, size, kind, flags


def clean_subprocess_env() -> dict[str, str]:
    """Return os.environ without PyInstaller's bundled library path overrides."""
    env = os.environ.copy()
    if getattr(sys, "frozen", False):
        lp_orig = env.get("LD_LIBRARY_PATH_ORIG")
        if lp_orig is not None:
            env["LD_LIBRARY_PATH"] = lp_orig
        else:
            env.pop("LD_LIBRARY_PATH", None)
    return env


def subprocess_hidden_kwargs() -> dict[str, object]:
    """Return subprocess kwargs that hide console windows on Windows GUI builds.

    Without CREATE_NO_WINDOW, PyInstaller ``--windowed`` builds on Windows flash a
    console window per child tool invocation (tex3ds/bannertool/makerom) and fail
    with 0xC000013A (STATUS_CONTROL_C_EXIT) if any console window is closed.
    """
    if sys.platform == "win32":
        flags = getattr(subprocess, "CREATE_NO_WINDOW", 0)
        if flags:
            return {"creationflags": flags}
    return {}


def parse_id(text: str) -> int:
    """Parse a decimal or hexadecimal (0x...) file ID."""
    value = int(text.strip(), 0)
    if value < 0:
        raise ValueError(f"file_id must be non-negative: {text!r}")
    return value


def map_file_id(file_id: int) -> tuple[int, int]:
    """Map a global BT3 file_id to (afs_partition, local_index), matching src/sys/file.c."""
    if file_id < 0:
        raise ValueError(f"Negative file_id is invalid: {file_id}")
    if file_id == 0:
        return 0, 0
    if file_id < FILE_PT2_FIRST_ID:
        return 1, file_id - FILE_PT1_FIRST_ID
    return 2, file_id - FILE_PT2_FIRST_ID


def pack_sc_blob(magic: bytes, payload: bytes, flags: int = 0) -> bytes:
    """Wrap raw payload bytes with a versioned, CRC32-protected 16-byte ScHeader."""
    if len(magic) != 4:
        raise ValueError("magic must be exactly 4 ASCII bytes")
    crc = zlib.crc32(payload) & 0xFFFFFFFF
    header = SC_HEADER_STRUCT.pack(magic, SC_FORMAT_VERSION, flags, len(payload), crc)
    return header + payload


def pack_scpk(entries: list[tuple[int, int, int, int, int]]) -> bytes:
    """Build an SCPK binary index from (file_id, offset, size, kind, flags) tuples."""
    sorted_entries = sorted(entries, key=lambda item: item[0])
    for i in range(1, len(sorted_entries)):
        if sorted_entries[i][0] <= sorted_entries[i - 1][0]:
            raise ValueError(f"Duplicate file_id in SCPK: 0x{sorted_entries[i][0]:x}")

    parts = [SC_PACK_HEADER_STRUCT.pack(len(sorted_entries), 0, 0, 0)]
    for file_id, offset, size, kind, flags in sorted_entries:
        parts.append(SC_PACK_ENTRY_STRUCT.pack(file_id, offset, size, kind, flags))
    return pack_sc_blob(b"SCPK", b"".join(parts))


def _read_iso_dir(fp, lba: int, size: int) -> dict[str, tuple[int, int, int]]:
    fp.seek(lba * 2048)
    data = fp.read(size)
    entries: dict[str, tuple[int, int, int]] = {}
    pos = 0
    while pos < len(data):
        rlen = data[pos]
        if rlen == 0:
            next_sector = ((pos // 2048) + 1) * 2048
            if next_sector >= len(data):
                break
            pos = next_sector
            continue
        entry_lba = struct.unpack_from("<I", data, pos + 2)[0]
        entry_len = struct.unpack_from("<I", data, pos + 10)[0]
        flags = data[pos + 25]
        name_len = data[pos + 32]
        raw_name = data[pos + 33 : pos + 33 + name_len].decode("ascii", "replace")
        if raw_name not in ("\x00", "\x01"):
            clean_name = raw_name.split(";")[0].upper()
            entries[clean_name] = (entry_lba, entry_len, flags)
        pos += rlen
    return entries


def _read_iso_layout(
    fp,
) -> tuple[dict[str, tuple[int, int, int]], dict[str, tuple[int, int, int]], dict[str, tuple[int, int, int]]]:
    fp.seek(16 * 2048)
    pvd = fp.read(2048)
    if len(pvd) < 2048 or pvd[0:6] != b"\x01CD001":
        raise ValueError("Not a valid ISO-9660 image (missing CD001 Primary Volume Descriptor)")

    root_lba = struct.unpack_from("<I", pvd, 156 + 2)[0]
    root_sz = struct.unpack_from("<I", pvd, 156 + 10)[0]
    root = _read_iso_dir(fp, root_lba, root_sz)
    if "SLUS_216.78" not in root or "BIN" not in root or "DATA" not in root:
        raise ValueError("Missing SLUS_216.78, BIN/, or DATA/ (not USA SLUS-21678 release)")

    bin_lba, bin_sz, _ = root["BIN"]
    data_lba, data_sz, _ = root["DATA"]
    return root, _read_iso_dir(fp, bin_lba, bin_sz), _read_iso_dir(fp, data_lba, data_sz)


def _elf_to_flat_rom(elf_bytes: bytes) -> bytes:
    """Flatten ALLOC non-NOBITS ELF sections in [ROM_BASE, ROM_END) matching BT3-Decompiled."""
    if elf_bytes[:4] != b"\x7fELF":
        raise ValueError("SLUS_216.78 is not a valid ELF executable")
    shoff = struct.unpack_from("<I", elf_bytes, 0x20)[0]
    shentsize, shnum = struct.unpack_from("<HH", elf_bytes, 0x2E)
    out = bytearray(ROM_END - ROM_BASE)
    for i in range(shnum):
        _, sh_type, sh_flags, sh_addr, sh_off, sh_size = struct.unpack_from(
            "<6I", elf_bytes, shoff + i * shentsize
        )
        # SHF_ALLOC (2) and not SHT_NOBITS (8)
        if (sh_flags & 2) and sh_type != 8 and sh_size and ROM_BASE <= sh_addr and sh_addr + sh_size <= ROM_END:
            out[sh_addr - ROM_BASE : sh_addr - ROM_BASE + sh_size] = elf_bytes[sh_off : sh_off + sh_size]
    return bytes(out)


def verify_iso(iso_path: pathlib.Path) -> tuple[bool, str]:
    """Validate that a user-supplied ISO is the unmodified USA SLUS-21678 release."""
    if not iso_path.is_file():
        return False, f"ISO file not found: {iso_path}"

    try:
        with iso_path.open("rb") as fp:
            root, bin_entries, data_entries = _read_iso_layout(fp)

            slus_lba, slus_sz, _ = root["SLUS_216.78"]
            fp.seek(slus_lba * 2048)
            slus_flat = _elf_to_flat_rom(fp.read(slus_sz))
            slus_sha1 = hashlib.sha1(slus_flat).hexdigest()

            if "DBZP.BIN" not in bin_entries:
                return False, "Missing BIN/DBZP.BIN"
            dbzp_lba, dbzp_sz, _ = bin_entries["DBZP.BIN"]
            fp.seek(dbzp_lba * 2048)
            dbzp_sha1 = hashlib.sha1(fp.read(dbzp_sz)).hexdigest()

            missing_afs = [name for name in AFS_NAMES if name not in data_entries]
    except ValueError as exc:
        return False, str(exc)

    if slus_sha1 != EXPECTED_SLUS_FLAT_SHA1:
        return False, f"SLUS_216.78 SHA-1 mismatch: got {slus_sha1}, expected {EXPECTED_SLUS_FLAT_SHA1}"
    if dbzp_sha1 != EXPECTED_DBZP_SHA1:
        return False, f"BIN/DBZP.BIN SHA-1 mismatch: got {dbzp_sha1}, expected {EXPECTED_DBZP_SHA1}"
    if missing_afs:
        return False, f"Missing required AFS archives in DATA/: {', '.join(missing_afs)}"

    return True, (
        "OK: verified USA SLUS-21678 disc image\n"
        f"  SLUS_216.78 flat SHA-1 : {slus_sha1}\n"
        f"  BIN/DBZP.BIN SHA-1     : {dbzp_sha1}\n"
        "  DATA/PZS3US{0,1,2}.AFS : present"
    )


class AfsArchive:
    """Reader for CRI AFS archives embedded inside an ISO or standalone stream."""

    def __init__(self, fp, base_offset: int, archive_size: int | None = None) -> None:
        self.base_offset = base_offset
        self.archive_size = archive_size

        fp.seek(base_offset)
        header = fp.read(8)
        if len(header) != 8:
            raise ValueError("Truncated AFS header")
        magic, count = struct.unpack("<4sI", header)
        if magic != b"AFS\x00":
            raise ValueError(f"Invalid AFS magic: {magic!r}")
        if archive_size is not None and 8 + count * 8 > archive_size:
            raise ValueError("AFS TOC exceeds archive size")

        self.count = count
        toc_raw = fp.read(count * 8)
        if len(toc_raw) != count * 8:
            raise ValueError("Truncated AFS TOC")
        self.entries = [struct.unpack_from("<II", toc_raw, i * 8) for i in range(count)]

        self.dir_offset = 0
        self.dir_size = 0
        if archive_size is None or 8 + (count + 1) * 8 <= archive_size:
            dir_raw = fp.read(8)
            if len(dir_raw) == 8:
                dir_ofs, dir_sz = struct.unpack("<II", dir_raw)
                if dir_ofs > 0 and dir_sz >= count * 48:
                    if archive_size is None or dir_ofs + dir_sz <= archive_size:
                        self.dir_offset = dir_ofs
                        self.dir_size = dir_sz

    @property
    def entry_count(self) -> int:
        return self.count

    def entry_info(self, fp, index: int) -> tuple[int, int, str]:
        if index < 0 or index >= self.count:
            raise IndexError(f"AFS index {index} out of range [0, {self.count})")
        ofs, size = self.entries[index]
        name = ""
        if self.dir_offset:
            fp.seek(self.base_offset + self.dir_offset + index * 48)
            rec = fp.read(32)
            if len(rec) == 32:
                name = rec.split(b"\x00", 1)[0].decode("shift_jis", "replace")
        return ofs, size, name

    def read_entry(self, fp, index: int) -> bytes:
        if index < 0 or index >= self.count:
            raise IndexError(f"AFS index {index} out of range [0, {self.count})")
        ofs, size = self.entries[index]
        if self.archive_size is not None and ofs + size > self.archive_size:
            raise ValueError(f"AFS entry {index} exceeds archive bounds")
        fp.seek(self.base_offset + ofs)
        data = fp.read(size)
        if len(data) != size:
            raise ValueError(f"Truncated read for AFS entry {index}: got {len(data)}, expected {size}")
        return data


class DiscReader:
    """Lazy ISO-9660 + PZS3US{0,1,2}.AFS reader with optional extracted-dir cache."""

    def __init__(
        self,
        iso_path: pathlib.Path | None,
        extracted_dir: pathlib.Path | None = None,
        force: bool = False,
    ) -> None:
        self.iso_path = iso_path
        self.extracted_dir = extracted_dir
        self.force = force
        self._fp = None
        self._afs_spans: dict[int, tuple[int, int]] = {}
        self._archives: dict[int, AfsArchive] = {}

    def __enter__(self) -> DiscReader:
        return self

    def __exit__(self, exc_type, exc, tb) -> None:
        if self._fp is not None:
            self._fp.close()
            self._fp = None

    def _ensure_iso(self) -> None:
        if self._fp is not None:
            return
        if self.iso_path is None or not self.iso_path.is_file():
            raise ValueError(f"ISO file not found: {self.iso_path}")
        fp = self.iso_path.open("rb")
        try:
            _, _, data_entries = _read_iso_layout(fp)
            for part, name in enumerate(AFS_NAMES):
                if name not in data_entries:
                    raise ValueError(f"Missing DATA/{name} in ISO")
                lba, size, _ = data_entries[name]
                self._afs_spans[part] = (lba * 2048, size)
        except Exception:
            fp.close()
            raise
        self._fp = fp

    def _ensure_afs(self, part: int) -> AfsArchive:
        self._ensure_iso()
        if part not in self._archives:
            base_ofs, size = self._afs_spans[part]
            self._archives[part] = AfsArchive(self._fp, base_ofs, size)
        return self._archives[part]

    def _cache_path(self, part: int, index: int) -> pathlib.Path | None:
        if self.extracted_dir is None:
            return None
        return self.extracted_dir / f"pzs3us{part}" / f"{index:05d}.bin"

    def partition_summary(self) -> list[tuple[int, str, int, int, int]]:
        """Return (part, afs_name, count, first_id, last_id) for all 3 AFS partitions."""
        id_bases = (0, FILE_PT1_FIRST_ID, FILE_PT2_FIRST_ID)
        out = []
        for part, name in enumerate(AFS_NAMES):
            arc = self._ensure_afs(part)
            first_id = id_bases[part]
            last_id = first_id + arc.entry_count - 1
            out.append((part, name, arc.entry_count, first_id, last_id))
        return out

    def file_info(self, file_id: int) -> dict[str, int | str]:
        part, index = map_file_id(file_id)
        arc = self._ensure_afs(part)
        ofs, size, name = arc.entry_info(self._fp, index)
        return {
            "file_id": file_id,
            "partition": part,
            "index": index,
            "offset": ofs,
            "size": size,
            "name": name,
        }

    def read_file_id(self, file_id: int) -> tuple[bytes, bool]:
        part, index = map_file_id(file_id)
        cpath = self._cache_path(part, index)
        if cpath is not None and not self.force and cpath.is_file():
            return cpath.read_bytes(), True

        arc = self._ensure_afs(part)
        data = arc.read_entry(self._fp, index)
        if cpath is not None:
            cpath.parent.mkdir(parents=True, exist_ok=True)
            cpath.write_bytes(data)
        return data, False


def parse_pak(data: bytes) -> list[tuple[int, int]]:
    """Parse a Spike .PAK container into (offset, size) pairs for each subfile."""
    if len(data) < 8:
        raise ValueError("PAK buffer too small")
    count = struct.unpack_from("<I", data, 0)[0]
    table_end = 4 + (count + 1) * 4
    if count == 0 or table_end > len(data):
        raise ValueError(f"Invalid PAK subfile count {count} for size {len(data)}")

    offsets = struct.unpack_from(f"<{count + 1}I", data, 4)
    if offsets[0] < table_end or offsets[-1] > len(data):
        raise ValueError("PAK subfile table out of bounds")

    spans: list[tuple[int, int]] = []
    for i in range(count):
        s0, s1 = offsets[i], offsets[i + 1]
        if s1 < s0:
            raise ValueError(f"Non-monotonic PAK offsets at index {i}: {s0} > {s1}")
        spans.append((s0, s1 - s0))
    return spans


def bpe_decode(src: bytes) -> bytes:
    """Decode byte-pair-encoded data matching BT3-Decompiled src/sys/bpe.c."""
    if len(src) < 8:
        raise ValueError("BPE buffer too small")
    raw_size, pack_size = struct.unpack_from("<II", src, 0)
    if raw_size > MAX_BPE_RAW_SIZE:
        raise ValueError(f"BPE raw_size exceeds safety cap: {raw_size}")
    if 8 + pack_size > len(src):
        raise ValueError(f"Truncated BPE payload: need {8 + pack_size}, have {len(src)}")

    # Note: pack_size MAY exceed raw_size on incompressible BT3 animation blocks.
    data = src[8 : 8 + pack_size]
    out = bytearray()
    pos = 0
    while pos < pack_size:
        left = list(range(256))
        right = [0] * 256
        c = 0
        count = data[pos]
        pos += 1
        while True:
            if count > 127:
                c += count - 127
                count = 0
            if c > 256:
                raise ValueError("BPE dictionary index overflow")
            if c == 256:
                break
            for _ in range(count + 1):
                if c >= 256:
                    raise ValueError("BPE dictionary index overflow")
                if pos >= pack_size:
                    raise ValueError("Truncated BPE dictionary")
                val = data[pos]
                pos += 1
                left[c] = val
                if c != val:
                    if pos >= pack_size:
                        raise ValueError("Truncated BPE dictionary pair")
                    right[c] = data[pos]
                    pos += 1
                c += 1
            if c == 256:
                break
            if pos >= pack_size:
                raise ValueError("Truncated BPE dictionary count")
            count = data[pos]
            pos += 1

        if pos + 2 > pack_size:
            raise ValueError("Truncated BPE block size")
        block_size = (data[pos] << 8) | data[pos + 1]
        pos += 2

        stack: list[int] = []
        while True:
            if stack:
                ch = stack.pop()
            else:
                if block_size == 0:
                    break
                block_size -= 1
                if pos >= pack_size:
                    raise ValueError("Truncated BPE block data")
                ch = data[pos]
                pos += 1

            if ch == left[ch]:
                if len(out) >= raw_size:
                    raise ValueError("BPE output exceeds declared raw_size")
                out.append(ch)
            else:
                if len(stack) + 2 > 256:
                    raise ValueError("BPE expansion stack overflow")
                stack.append(right[ch])
                stack.append(left[ch])

    if len(out) != raw_size:
        raise ValueError(f"BPE output size mismatch: got {len(out)}, expected {raw_size}")
    return bytes(out)


def is_likely_bpe(data: bytes) -> bool:
    """Heuristic matching BT3's padded AFS/PAK BPE entries without misclassifying PAK headers."""
    if len(data) < 8:
        return False
    raw_size, pack_size = struct.unpack_from("<II", data, 0)
    if raw_size == 0 or raw_size > MAX_BPE_RAW_SIZE or pack_size == 0:
        return False
    if 8 + pack_size > len(data):
        return False
    return (len(data) - (8 + pack_size)) < 128


def _try_decode_bpe(data: bytes) -> bytes | None:
    if not is_likely_bpe(data):
        return None
    try:
        return bpe_decode(data)
    except ValueError:
        return None


def _cmd_inspect_afs(args: argparse.Namespace) -> int:
    with DiscReader(args.iso) as reader:
        print("AFS partitions:")
        for part, name, count, first_id, last_id in reader.partition_summary():
            print(f"  pt{part} ({name}): count={count}, id_range=[0x{first_id:04x}..0x{last_id:04x}]")

        for raw_id in args.ids:
            file_id = parse_id(raw_id)
            info = reader.file_info(file_id)
            data, _ = reader.read_file_id(file_id)
            print(
                f"\nfile_id=0x{file_id:04x} (pt{info['partition']}[{info['index']}]) "
                f"ofs=0x{info['offset']:08x} size={info['size']} name={info['name']!r}"
            )
            print(f"  head: {data[:16].hex()}")
            if is_likely_bpe(data):
                r_sz, p_sz = struct.unpack_from("<II", data, 0)
                print(f"  bpe_candidate: raw_size={r_sz}, pack_size={p_sz}")
            if args.pak:
                try:
                    spans = parse_pak(data)
                except ValueError as exc:
                    print(f"  pak: not a PAK ({exc})")
                    continue
                non_empty = [(i, o, s) for i, (o, s) in enumerate(spans) if s > 0]
                print(f"  pak: {len(spans)} slots ({len(non_empty)} non-empty)")
                shown = non_empty if args.all else non_empty[:20]
                for i, o, s in shown:
                    sub = data[o : o + s]
                    tag = " [bpe?]" if is_likely_bpe(sub) else ""
                    print(f"    [{i:3d}] ofs=0x{o:06x} size={s:7d} head={sub[:12].hex()}{tag}")
                if len(non_empty) > len(shown):
                    print(f"    ... ({len(non_empty) - len(shown)} more non-empty subfiles)")
    return 0


def _cmd_extract(args: argparse.Namespace) -> int:
    ids = [parse_id(tok) for tok in args.ids.split(",") if tok.strip()]
    if not ids:
        raise ValueError("No valid IDs supplied to --ids")

    scpk_entries: list[tuple[int, int, int, int, int]] = []
    with DiscReader(args.iso, extracted_dir=args.extracted_dir, force=args.force) as reader:
        for file_id in ids:
            data, from_cache = reader.read_file_id(file_id)
            src_label = "cache hit" if from_cache else "extracted"
            kind = SC_KIND_RAW
            entry_size = len(data)
            entry_flags = 0

            decoded = _try_decode_bpe(data) if args.decode_bpe else None
            if decoded is not None:
                out_dec = args.extracted_dir / f"id_0x{file_id:04x}.dec"
                out_dec.parent.mkdir(parents=True, exist_ok=True)
                out_dec.write_bytes(decoded)
                kind = SC_KIND_BPE
                entry_size = len(decoded)
                print(f"0x{file_id:04x}: {src_label}, BPE decoded {len(data)} -> {len(decoded)} bytes")
            elif args.unpack_pak:
                try:
                    spans = parse_pak(data)
                except ValueError as exc:
                    print(f"0x{file_id:04x}: {src_label}, {len(data)} bytes (raw; not PAK: {exc})")
                else:
                    pak_dir = args.extracted_dir / f"id_0x{file_id:04x}_pak"
                    pak_dir.mkdir(parents=True, exist_ok=True)
                    written = 0
                    bpe_count = 0
                    for sub_idx, (ofs, sz) in enumerate(spans):
                        if sz == 0:
                            continue
                        sub = data[ofs : ofs + sz]
                        sub_dec = _try_decode_bpe(sub) if args.decode_bpe else None
                        if sub_dec is not None:
                            (pak_dir / f"{sub_idx:03d}.bin").write_bytes(sub_dec)
                            bpe_count += 1
                        else:
                            (pak_dir / f"{sub_idx:03d}.bin").write_bytes(sub)
                        written += 1
                    kind = SC_KIND_PAK
                    entry_flags = min(len(spans), 0xFFFF)
                    print(
                        f"0x{file_id:04x}: {src_label}, PAK unpacked {written}/{len(spans)} non-empty subfiles "
                        f"({bpe_count} BPE decoded)"
                    )
            else:
                print(f"0x{file_id:04x}: {src_label}, {len(data)} bytes")

            scpk_entries.append((file_id, 0, entry_size, kind, entry_flags))

    if args.index_out is not None:
        blob = pack_scpk(scpk_entries)
        args.index_out.parent.mkdir(parents=True, exist_ok=True)
        args.index_out.write_bytes(blob)
        print(f"Wrote SCPK index: {args.index_out} ({len(scpk_entries)} entries, {len(blob)} bytes)")
    return 0


def _cmd_cook_obj(args: argparse.Namespace) -> int:
    # Lazy import keeps basic ISO/SCPK tooling minimal when mesh export is unused.
    from vif_mesh import export_model_to_obj, parse_fighter_pmdl, parse_stage_model

    if (args.fighter is None) == (args.stage is None):
        raise ValueError("Specify exactly one of --fighter or --stage")

    with DiscReader(args.iso, extracted_dir=args.extracted_dir, force=args.force) as reader:
        if args.fighter is not None:
            file_id = 0x0590 + args.fighter * 10 + args.costume
            pak, from_cache = reader.read_file_id(file_id)
            spans = parse_pak(pak)
            if len(spans) <= 11 or spans[2][1] == 0:
                raise ValueError(f"Fighter file_id 0x{file_id:04x} missing pmdl subfile [2]")
            pmdl = pak[spans[2][0] : spans[2][0] + spans[2][1]]
            tex_bytes = pak[spans[11][0] : spans[11][0] + spans[11][1]] if spans[11][1] > 0 else None
            model = parse_fighter_pmdl(pmdl, tex_bytes)
            stem = f"fighter_{args.fighter:03d}_c{args.costume}"
        else:
            file_id = 0x0171 + args.stage
            pak, from_cache = reader.read_file_id(file_id)
            spans = parse_pak(pak)
            if not spans or spans[0][1] == 0:
                raise ValueError(f"Stage file_id 0x{file_id:04x} missing model subfile [0]")
            stg_bytes = pak[spans[0][0] : spans[0][0] + spans[0][1]]
            model = parse_stage_model(stg_bytes)
            stem = f"stage_{args.stage:02d}"

    obj_path, mtl_path = export_model_to_obj(model, args.out, stem)
    total_verts = sum(len(ch.vertices) for ch in model.chunks)
    total_tris = sum(len(ch.indices) // 3 for ch in model.chunks)
    src_label = "cache hit" if from_cache else "extracted"
    print(f"Cooked {stem} (file_id=0x{file_id:04x}, {src_label}):")
    print(f"  chunks={len(model.chunks)} bones={len(model.bones)} textures={len(model.textures)}")
    print(f"  vertices={total_verts} triangles={total_tris} skipped_batches={model.skipped_batches} nan_verts={model.nan_count}")
    print(
        f"  bbox_min=({model.bbox_min[0]:.2f}, {model.bbox_min[1]:.2f}, {model.bbox_min[2]:.2f}) "
        f"bbox_max=({model.bbox_max[0]:.2f}, {model.bbox_max[1]:.2f}, {model.bbox_max[2]:.2f})"
    )
    print(f"  obj={obj_path} mtl={mtl_path}")
    return 0


def _cmd_cook_slice(args: argparse.Namespace) -> int:
    import cook_3ds

    fighters = [parse_id(tok) for tok in args.fighters.split(",") if tok.strip()]
    if not fighters:
        raise ValueError("Provide at least one fighter ID in --fighters")
    cook_3ds.cook_vertical_slice(
        args.iso,
        args.out,
        stage_id=args.stage,
        fighter_ids=fighters,
        extracted_dir=args.extracted_dir,
        force=args.force,
        prune_unused=not args.no_prune_unused,
        stage_tex_budget_kb=args.stage_tex_budget_kb,
        fighter_tex_budget_kb=args.fighter_tex_budget_kb,
    )
    return 0


def _cmd_cook_roster(args: argparse.Namespace) -> int:
    import cook_3ds

    if args.stages:
        stages = [parse_id(tok) for tok in args.stages.split(",") if tok.strip()]
    elif args.full_roster:
        stages = list(cook_3ds.FULL_STAGES)
    else:
        stages = list(cook_3ds.CURATED_STAGES)
    if args.fighters:
        fighters = [parse_id(tok) for tok in args.fighters.split(",") if tok.strip()]
    elif args.full_roster:
        fighters = list(cook_3ds.FULL_FIGHTERS)
    else:
        fighters = list(cook_3ds.CURATED_FIGHTERS)
    if not stages and not fighters:
        raise ValueError("Provide at least one stage or fighter ID")
    cook_3ds.cook_roster(
        args.iso,
        args.out,
        stage_ids=stages,
        fighter_ids=fighters,
        extracted_dir=args.extracted_dir,
        force=args.force,
        prune_unused=not args.no_prune_unused,
        stage_tex_budget_kb=args.stage_tex_budget_kb,
        fighter_tex_budget_kb=args.fighter_tex_budget_kb,
    )
    cook_3ds.cook_hud_sheets(
        args.iso,
        args.out,
        extracted_dir=args.extracted_dir,
        force=args.force,
    )
    cook_3ds.cook_vfx_assets(
        args.iso,
        args.out,
        extracted_dir=args.extracted_dir,
        force=args.force,
    )
    cook_3ds.cook_btl_objects(
        args.iso,
        args.out,
        extracted_dir=args.extracted_dir,
        force=args.force,
    )
    return 0


def _cmd_emit_test_3ds(args: argparse.Namespace) -> int:
    import cook_3ds
    import gs_tex
    import vif_mesh

    args.out_dir.mkdir(parents=True, exist_ok=True)
    # 1. Synthetic SCTX (16x16 RGBA4 fallback so CI runs without tex3ds).
    info = gs_tex.TexEntryInfo(0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 16, 16, 1, 0, 0, 0)
    tex = gs_tex.DecodedTexture(info=info, width=16, height=16, rgba=bytes([255, 128, 32, 255]) * 256)
    sctx, _ = cook_3ds.cook_sctx([tex], use_tex3ds=False)
    (args.out_dir / "test.sctex").write_bytes(sctx)

    # 2. Synthetic SCMD (1 bone, 1 triangle).
    f_model = vif_mesh.ParsedModel(
        kind="fighter",
        bones=[vif_mesh.BoneInfo(0, -1, 0, 1, (0.0, 0.0, 0.0, 1.0), (0.0, 0.0, 0.0, 1.0))],
        chunks=[
            vif_mesh.MeshChunk(
                name="part0",
                tex_index=0,
                bone_id=0,
                vertices=[
                    vif_mesh.MeshVertex(0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, weight_a=1.0),
                    vif_mesh.MeshVertex(1.0, 0.0, 0.0, 1.0, 0.0, 0.0, 1.0, 0.0, weight_a=0.5),
                    vif_mesh.MeshVertex(0.0, -1.0, 0.0, 0.0, -1.0, 0.0, 1.0, 0.0, weight_a=0.0),
                ],
                indices=[0, 1, 2],
            )
        ],
    )
    (args.out_dir / "test.scmdl").write_bytes(cook_3ds.cook_scmd(f_model))

    # 3. Synthetic SCST (1 opaque mesh, 1 triangle).
    s_model = vif_mesh.ParsedModel(
        kind="stage",
        chunks=[
            vif_mesh.MeshChunk(
                name="grp2_t00",
                tex_index=0,
                bone_id=2,
                vertices=[
                    vif_mesh.MeshVertex(-10.0, 0.0, -10.0, 0.0, 0.0, r=255, g=255, b=255, a=255),
                    vif_mesh.MeshVertex(10.0, 0.0, -10.0, 1.0, 0.0, r=200, g=220, b=255, a=255),
                    vif_mesh.MeshVertex(0.0, 0.0, 10.0, 0.5, -1.0, r=180, g=255, b=180, a=255),
                ],
                indices=[0, 1, 2],
            )
        ],
    )
    (args.out_dir / "test.scstg").write_bytes(cook_3ds.cook_scst(s_model))
    return 0


def _cmd_cook_scdb(args: argparse.Namespace) -> int:
    import cook_scdb

    cook_scdb.cook_scdb(args.iso, args.out, args.data_dir, extracted_dir=args.extracted_dir)
    return 0


def sim_roster_file_ids(stages: list[int] | tuple[int, ...], charas: list[int] | tuple[int, ...]) -> list[int]:
    """Return the sorted global AFS file_id list needed for battle & menu simulation across stages & fighters."""
    ids = {
        2, 3, 4, 5, 6, 0x14A, 0x14B, 0x14C,
        0x3C0, 0x3C1, 0x3C2, 0x3C3,
        0x1BF, 0x1C0, 0x1C1, 0x1C2, 0x1DA,  # Menu archives (gMenuArc1=0x1C2 Title, gMenuArc0=0x1DA boot logos)
        0x1C3,                       # gMenuArc4 = baseFile + 2 (World Tournament menu & EntrySel)
        0x1C4, 0x1DB, 0x1DC, 0x1DD,  # Ultimate Battle archives (gMenuArc3, SimDay, UbRank, UbzSel)
        0x1C5,                       # gMenuArc7 = baseFile + 4 (Evolution Z / Item Shop)
        0x1C6,                       # gMenuArc10 = baseFile + 5 (Options menu)
        0x1CC,                       # gMenuArc8 = baseFile + 11 (Data Center / Replays)
        0x1CD,                       # gMenuArc2 = baseFile + 12 (Dragon History menu)
        0x1CE,                       # gMenuArc6 = baseFile + 13 (Ultimate Training menu)
        0x1D0, 0x197,                # gMenuArc9 = baseFile + 15 (Character Reference) & ChrView 3D backdrop stage
        *range(0x1D1, 0x1D9),        # Dragon History 8 saga packs (baseFile + 0x10 + subMenu 0..7)
        0x1D9,                       # gMenuArc12 = baseFile + 0x18 (Shenron wish screen)
        0x194, 0x195, 0x196,         # Shenron / Porunga / Red Shenron 3D summoning backdrop stages
        *range(0x1C7, 0x1CC),        # baseFile + 6..10 (World Tournament 5 bracket packs)
        *range(0x1FF, 0x2F9),        # BTL_FILE_SCRIPT (Dragon History, Attract Demos, Ultimate Training battle scripts)
        *range(0x3C4, 0x3CE),        # World Tournament invites (0x3C4..0x3C8) & rosters (0x3C9..0x3CD)
        *range(0x3CE, 0x402),        # Dragon History episode thumbnails (0x3CE..0x3FD) & result backdrops (0x3FE..0x401)
        *range(0x402, 0x590),        # Ultimate Training lesson explanation images (0x402 + page_id)
        0x39A, 0x39B, 0x39C,  # 0x2F9 + 0xA1..0xA3 (Random / Locked / Special CharSel portraits)
        *range(0x39D, 0x3C1),  # All Map Select stage previews (including day/evening/night variants & Random)
        *range(0x0D1C, 0x0D48),  # Auxiliary BtlObj props/effects/summons (loaded on-demand by BtlObj_Load)
    }
    for stage in stages:
        ids.update((0x14E + stage, 0x171 + stage, 0x198 + stage, 0x39D + stage))
    chara_set = set(charas)
    if 1 in chara_set:
        chara_set.add(2)  # SSJ Goku (Mid) backup in case CPU transforms.
    for c in chara_set:
        ids.update((
            8 + c * 2, 8 + c * 2 + 1,
            0x2F9 + c,  # CharSel large portrait bust
            0x590 + c * 10, 0x591 + c * 10, 0x592 + c * 10, 0x593 + c * 10,
            0x594 + c * 10, 0x595 + c * 10, 0x596 + c * 10, 0x597 + c * 10,
            0x598 + c * 10, 0x599 + c * 10,
            0xBDA + c, 0xC7B + c,
        ))
    return sorted(ids)


def sim_slice_file_ids(stage: int = 0, charas: tuple[int, int] = (0, 1)) -> list[int]:
    """Return the minimal sorted global AFS file_id list for a headless CPU vs CPU battle."""
    return sim_roster_file_ids((stage,), charas)


def cook_roster_sim(
    iso_path: pathlib.Path | None,
    sim_out_dir: pathlib.Path,
    stage_ids: list[int],
    fighter_ids: list[int],
    data_dir: pathlib.Path,
    extracted_dir: pathlib.Path | None = None,
    force: bool = False,
) -> tuple[int, int]:
    """Extract slus_data.scdb + all simulation AFS binaries for the selected stages and fighters."""
    import cook_scdb

    sim_out_dir.mkdir(parents=True, exist_ok=True)
    cook_scdb.cook_scdb(iso_path, sim_out_dir / "slus_data.scdb", data_dir, extracted_dir=extracted_dir)
    ids = sim_roster_file_ids(stage_ids, fighter_ids)
    total_bytes = 0
    with DiscReader(iso_path=iso_path, extracted_dir=extracted_dir, force=force) as reader:
        for fid in ids:
            part, idx = map_file_id(fid)
            data, _ = reader.read_file_id(fid)
            dst = sim_out_dir / f"pzs3us{part}" / f"{idx:05d}.bin"
            dst.parent.mkdir(parents=True, exist_ok=True)
            dst.write_bytes(data)
            total_bytes += len(data)
    print(f"Extracted {len(ids)} sim files ({total_bytes / (1024 * 1024):.2f} MiB) -> {sim_out_dir}")
    return len(ids), total_bytes


def cook_roster_audio(
    sim_dir: pathlib.Path,
    out_dir: pathlib.Path,
    stage_ids: list[int],
    fighter_ids: list[int],
    dst_rate: int = 22050,
    highpass_hz: float = 120.0,
    include_jp_voices: bool = True,
) -> tuple[int, int]:
    """Batch-cook 4-slot BT3 SFX/voice banks (common, per-stage, per-fighter EN & optional JP) from extracted sim/pzs3us1."""
    import cook_audio

    out_dir.mkdir(parents=True, exist_ok=True)
    jobs: list[tuple[int, pathlib.Path]] = [
        (0x14A, out_dir / "sfx_common.scaud"),
        (0x14B, out_dir / "sfx_sys.scaud"),
        (0x14C, out_dir / "sfx_menu.scaud"),
    ]
    for stage in stage_ids:
        jobs.append((0x14E + stage, out_dir / f"sfx_stage_{stage:02d}.scaud"))
    for cid in fighter_ids:
        # 0xC7B + cid = BTL_FILE_VOICE_ALT (English USA default, matching Save_SetDefaults bit 0 = 1).
        jobs.append((0xC7B + cid, out_dir / f"sfx_voice_{cid:03d}.scaud"))
        if include_jp_voices:
            # 0xBDA + cid = BTL_FILE_VOICE (Japanese voice bank, SaveData.flags bit 0 = 0).
            jobs.append((0xBDA + cid, out_dir / f"sfx_voice_jp_{cid:03d}.scaud"))

    banks_cooked = 0
    total_bytes = 0
    for fid, dst_path in jobs:
        part, idx = map_file_id(fid)
        src_path = sim_dir / f"pzs3us{part}" / f"{idx:05d}.bin"
        if not src_path.is_file():
            print(f"Warning: skipping audio bank {dst_path.name} (missing {src_path})")
            continue
        try:
            count, nbytes = cook_audio.cook_audio_sources(
                [src_path], dst_path, dst_rate=dst_rate, highpass_hz=highpass_hz
            )
            banks_cooked += 1
            total_bytes += nbytes
            print(f"  {dst_path.name}: {count} entries ({nbytes // 1024} KiB)")
        except ValueError as exc:
            print(f"Warning: skipping audio bank {dst_path.name} ({exc})")
    print(f"Cooked {banks_cooked} audio banks ({total_bytes / (1024 * 1024):.2f} MiB) -> {out_dir}")
    return banks_cooked, total_bytes


def _cmd_cook_all(args: argparse.Namespace) -> int:
    import cook_3ds

    use_curated = getattr(args, "curated", False) and not getattr(args, "full_roster", False)
    stages = (
        [parse_id(tok) for tok in args.stages.split(",") if tok.strip()]
        if args.stages
        else list(cook_3ds.CURATED_STAGES if use_curated else cook_3ds.FULL_STAGES)
    )
    fighters = (
        [parse_id(tok) for tok in args.fighters.split(",") if tok.strip()]
        if args.fighters
        else list(cook_3ds.CURATED_FIGHTERS if use_curated else cook_3ds.FULL_FIGHTERS)
    )
    if not stages and not fighters:
        raise ValueError("Provide at least one stage or fighter ID")

    include_jp = not getattr(args, "no_jp_voices", False)

    cook_3ds.cook_roster(
        args.iso,
        args.out,
        stage_ids=stages,
        fighter_ids=fighters,
        extracted_dir=args.extracted_dir,
        force=args.force,
        prune_unused=not args.no_prune_unused,
        stage_tex_budget_kb=args.stage_tex_budget_kb,
        fighter_tex_budget_kb=args.fighter_tex_budget_kb,
    )
    cook_3ds.cook_hud_sheets(
        args.iso,
        args.out,
        extracted_dir=args.extracted_dir,
        force=args.force,
    )
    cook_3ds.cook_vfx_assets(
        args.iso,
        args.out,
        extracted_dir=args.extracted_dir,
        force=args.force,
    )
    cook_3ds.cook_btl_objects(
        args.iso,
        args.out,
        extracted_dir=args.extracted_dir,
        force=args.force,
    )
    sim_dir = args.out / "sim"
    cook_roster_sim(
        args.iso,
        sim_dir,
        stage_ids=stages,
        fighter_ids=fighters,
        data_dir=args.data_dir,
        extracted_dir=args.extracted_dir,
        force=args.force,
    )
    cook_roster_audio(
        sim_dir,
        args.out,
        stage_ids=stages,
        fighter_ids=fighters,
        dst_rate=args.rate,
        highpass_hz=args.highpass_hz,
        include_jp_voices=include_jp,
    )
    import cook_audio
    with DiscReader(iso_path=args.iso, extracted_dir=args.extracted_dir, force=args.force) as reader:
        v_cnt, v_bytes = cook_audio.cook_adx_voice_pack(reader, args.out / "voices_en.scvpk", fighters)
        print(f"  voices_en.scvpk: {v_cnt} ADX streams ({v_bytes / (1024 * 1024):.2f} MiB)")
        b_cnt, b_bytes = cook_audio.cook_adx_bgm_pack(reader, args.out / "bgm.scvpk")
        print(f"  bgm.scvpk: {b_cnt} ADX tracks ({b_bytes / (1024 * 1024):.2f} MiB)")
        sb_cnt, sb_bytes = cook_audio.cook_story_battle_voice_pack(
            reader, args.out / "voices_story_btl_en.scvpk", voice_base=0x47E0
        )
        if sb_cnt > 0:
            print(f"  voices_story_btl_en.scvpk: {sb_cnt} ADX lines ({sb_bytes / (1024 * 1024):.2f} MiB)")
        if include_jp:
            vj_cnt, vj_bytes = cook_audio.cook_adx_voice_pack_jp(reader, args.out / "voices_jp.scvpk", fighters)
            if vj_cnt > 0:
                print(f"  voices_jp.scvpk: {vj_cnt} ADX streams ({vj_bytes / (1024 * 1024):.2f} MiB)")
            sbj_cnt, sbj_bytes = cook_audio.cook_story_battle_voice_pack(
                reader, args.out / "voices_story_btl_jp.scvpk", voice_base=0x0D48
            )
            if sbj_cnt > 0:
                print(f"  voices_story_btl_jp.scvpk: {sbj_cnt} ADX lines ({sbj_bytes / (1024 * 1024):.2f} MiB)")
    if not getattr(args, "no_video", False):
        import cook_video

        try:
            cook_video.cook_intro_video(args.iso, args.out)
        except (RuntimeError, FileNotFoundError, OSError, subprocess.SubprocessError) as exc:
            print(f"Warning: skipping opening movie intro.scvid ({exc})")
        try:
            cook_video.cook_ending_video(args.iso, args.out)
        except (RuntimeError, FileNotFoundError, OSError, subprocess.SubprocessError) as exc:
            print(f"Warning: skipping ending movie ending.scvid ({exc})")
    if not getattr(args, "no_cia", False):
        import cook_cia

        cia_out = args.cia_out if args.cia_out is not None else (args.out / "3ds-SparkingComet.cia")
        if getattr(args, "build_cia", False) or (
            cook_cia.find_bundled_tool("bannertool") and cook_cia.find_bundled_tool("makerom")
            and cook_cia.find_payload_file("3ds-SparkingComet.elf", pathlib.Path(__file__).resolve().parent.parent / "build/3ds/3ds-SparkingComet.elf")
        ):
            cook_cia.build_user_cia(args.iso, cia_out, extracted_dir=args.extracted_dir, force=args.force)
            print(f"  CIA built with 3D BT3 ISO banner: {cia_out} ({cia_out.stat().st_size // 1024} KiB)")
    return 0


def _cmd_cook_cia(args: argparse.Namespace) -> int:
    import cook_cia

    cia_path = cook_cia.build_user_cia(args.iso, args.out, extracted_dir=args.extracted_dir, force=args.force)
    print(f"Built personalized 3DS CIA: {cia_path} ({cia_path.stat().st_size // 1024} KiB)")
    return 0


def _cmd_cook_sim_slice(args: argparse.Namespace) -> int:
    if args.iso is None and args.extracted_dir is None:
        raise ValueError("Provide --iso and/or --extracted-dir")
    cook_roster_sim(
        args.iso,
        args.out,
        stage_ids=[args.stage],
        fighter_ids=[args.chara0, args.chara1],
        data_dir=args.data_dir,
        extracted_dir=args.extracted_dir,
        force=args.force,
    )
    return 0


def _cmd_emit_test_scdb(args: argparse.Namespace) -> int:
    import cook_scdb

    cook_scdb.emit_test_scdb(args.output)
    return 0


def _default_data_dir() -> pathlib.Path:
    if getattr(sys, "frozen", False):
        bundled = pathlib.Path(sys.executable).resolve().parent / "data"
        if bundled.is_dir():
            return bundled
    return pathlib.Path(__file__).resolve().parent.parent / "third_party" / "bt3" / "data"


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="3ds-SparkingComet offline asset cooker & ISO verifier")
    sub = parser.add_subparsers(dest="cmd", required=True)

    p_verify = sub.add_parser("verify-iso", help="Verify user-supplied USA PS2 ISO (SLUS-21678)")
    p_verify.add_argument("iso", type=pathlib.Path, help="Path to SLUS-21678 .iso image")

    p_emit = sub.add_parser("emit-test-blob", help="Write a synthetic ScHeader binary for CI round-trip tests")
    p_emit.add_argument("output", type=pathlib.Path, help="Destination file path")
    p_emit.add_argument("--magic", default="SCPK", help="4-byte ASCII magic (default: SCPK)")

    p_scpk = sub.add_parser("emit-test-scpk", help="Write a synthetic SCPK index binary for CI round-trip tests")
    p_scpk.add_argument("output", type=pathlib.Path, help="Destination .scpk path")

    p_insp = sub.add_parser("inspect-afs", help="Inspect AFS partitions and specific file IDs inside the ISO")
    p_insp.add_argument("iso", type=pathlib.Path, help="Path to SLUS-21678 .iso image")
    p_insp.add_argument("--id", dest="ids", action="append", default=[], help="file_id (decimal or 0x...) to inspect")
    p_insp.add_argument("--pak", action="store_true", help="Attempt to parse inspected entries as Spike .PAK")
    p_insp.add_argument("--all", action="store_true", help="Show all non-empty PAK subfiles")

    p_ext = sub.add_parser("extract", help="Extract/cache specific file IDs with optional PAK unpack & BPE decode")
    p_ext.add_argument("iso", type=pathlib.Path, help="Path to SLUS-21678 .iso image")
    p_ext.add_argument("--extracted-dir", type=pathlib.Path, required=True, help="Cache directory for extracted files")
    p_ext.add_argument("--ids", required=True, help="Comma-separated list of file_ids (decimal or 0x...)")
    p_ext.add_argument("--unpack-pak", action="store_true", help="Unpack Spike .PAK subfiles into id_0xXXXX_pak/")
    p_ext.add_argument("--decode-bpe", action="store_true", help="Decode BPE-compressed files/subfiles")
    p_ext.add_argument("--index-out", type=pathlib.Path, default=None, help="Optional output path for SCPK index")
    p_ext.add_argument("--force", action="store_true", help="Ignore existing cache files and re-read from ISO")

    p_obj = sub.add_parser("cook-obj", help="Decode a fighter or stage from ISO to .obj/.mtl/.png for PC inspection")
    p_obj.add_argument("iso", type=pathlib.Path, help="Path to SLUS-21678 .iso image")
    p_obj.add_argument("--fighter", type=int, default=None, help="Character index (0-based, file_id 0x590 + idx*10)")
    p_obj.add_argument("--costume", type=int, default=0, help="Costume variant offset (default: 0)")
    p_obj.add_argument("--stage", type=int, default=None, help="Stage index (0-based, file_id 0x171 + idx)")
    p_obj.add_argument("--out", type=pathlib.Path, required=True, help="Output directory for .obj/.mtl/.png")
    p_obj.add_argument("--extracted-dir", type=pathlib.Path, default=None, help="Optional AFS extraction cache dir")
    p_obj.add_argument("--force", action="store_true", help="Ignore existing cache files and re-read from ISO")

    p_slice = sub.add_parser("cook-slice", help="Cook a stage and fighters into 3DS .scstg/.scmdl/.sctex files")
    p_slice.add_argument("iso", type=pathlib.Path, help="Path to SLUS-21678 .iso image")
    p_slice.add_argument("--out", type=pathlib.Path, required=True, help="Output directory (e.g. sdmc:/3ds/SparkingComet)")
    p_slice.add_argument("--stage", type=int, default=0, help="Stage index (default: 0)")
    p_slice.add_argument("--fighters", default="0,1", help="Comma-separated fighter indices (default: 0,1)")
    p_slice.add_argument("--stage-tex-budget-kb", type=int, default=1536, help="Max stage texture VRAM KiB (0=unlimited)")
    p_slice.add_argument("--fighter-tex-budget-kb", type=int, default=256, help="Max fighter texture VRAM KiB (0=unlimited)")
    p_slice.add_argument("--no-prune-unused", action="store_true", help="Keep textures unreferenced by active mesh chunks")
    p_slice.add_argument("--extracted-dir", type=pathlib.Path, default=None, help="Optional AFS extraction cache dir")
    p_slice.add_argument("--force", action="store_true", help="Ignore existing cache files and re-read from ISO")

    p_roster = sub.add_parser("cook-roster", help="Cook curated multi-stage & multi-fighter roster with VRAM budgets")
    p_roster.add_argument("iso", type=pathlib.Path, help="Path to SLUS-21678 .iso image")
    p_roster.add_argument("--out", type=pathlib.Path, required=True, help="Output directory (e.g. sdmc:/3ds/SparkingComet)")
    p_roster.add_argument("--stages", default="", help="Comma-separated stage IDs (default: curated 7 menu stages)")
    p_roster.add_argument("--fighters", default="", help="Comma-separated fighter IDs (default: curated 17 fighters+transforms)")
    p_roster.add_argument("--full-roster", action="store_true", help="Cook all 35 BT3 stages (0..34) and all 161 fighters (0..160)")
    p_roster.add_argument("--stage-tex-budget-kb", type=int, default=1536, help="Max stage texture VRAM KiB (0=unlimited)")
    p_roster.add_argument("--fighter-tex-budget-kb", type=int, default=256, help="Max fighter texture VRAM KiB (0=unlimited)")
    p_roster.add_argument("--no-prune-unused", action="store_true", help="Keep textures unreferenced by active mesh chunks")
    p_roster.add_argument("--extracted-dir", type=pathlib.Path, default=None, help="Optional AFS extraction cache dir")
    p_roster.add_argument("--force", action="store_true", help="Ignore existing cache files and re-read from ISO")

    p_all = sub.add_parser("cook-all", help="One-shot full cook of all 3D stages/fighters/props + sim/ + EN/JP audio + videos + CIA")
    p_all.add_argument("iso", type=pathlib.Path, help="Path to SLUS-21678 .iso image")
    p_all.add_argument("--out", type=pathlib.Path, required=True, help="Output directory (e.g. sdmc:/3ds/SparkingComet)")
    p_all.add_argument("--stages", default="", help="Comma-separated stage IDs (default: all 35 BT3 stages)")
    p_all.add_argument("--fighters", default="", help="Comma-separated fighter IDs (default: all 161 BT3 fighters)")
    p_all.add_argument("--full-roster", action="store_true", help="Cook all 35 BT3 stages and all 161 fighters (default)")
    p_all.add_argument("--curated", action="store_true", help="Cook only the fast curated slice (7 stages, 17 fighters)")
    p_all.add_argument("--stage-tex-budget-kb", type=int, default=1536, help="Max stage texture VRAM KiB (0=unlimited)")
    p_all.add_argument("--fighter-tex-budget-kb", type=int, default=256, help="Max fighter texture VRAM KiB (0=unlimited)")
    p_all.add_argument("--no-prune-unused", action="store_true", help="Keep textures unreferenced by active mesh chunks")
    p_all.add_argument("--rate", type=int, default=22050, help="Target PCM16 sample rate in Hz (default: 22050)")
    p_all.add_argument("--highpass-hz", type=float, default=120.0, help="High-pass filter cutoff for 3DS speakers (default: 120)")
    p_all.add_argument(
        "--data-dir",
        type=pathlib.Path,
        default=_default_data_dir(),
        help="Skeleton table directory (default: third_party/bt3/data)",
    )
    p_all.add_argument("--extracted-dir", type=pathlib.Path, default=None, help="Optional AFS extraction cache dir")
    p_all.add_argument("--force", action="store_true", help="Ignore existing cache files and re-read from ISO")
    p_all.add_argument("--build-cia", action="store_true", help="Require building the personalized .cia with the 3D BT3 ISO banner")
    p_all.add_argument("--no-cia", action="store_true", help="Skip building the personalized .cia")
    p_all.add_argument("--no-video", action="store_true", help="Skip cooking opening & ending movies (intro.scvid / ending.scvid)")
    p_all.add_argument("--no-jp-voices", action="store_true", help="Skip cooking Japanese voice banks & ADX packs (saves ~400 MiB)")
    p_all.add_argument("--cia-out", type=pathlib.Path, default=None, help="Output .cia path (default: <out>/3ds-SparkingComet.cia)")

    p_cia = sub.add_parser("cook-cia", help="Build a personalized 3DS .cia with the BT3 Title Screen banner from your ISO")
    p_cia.add_argument("iso", type=pathlib.Path, help="Path to SLUS-21678 .iso image")
    p_cia.add_argument("--out", type=pathlib.Path, required=True, help="Output .cia path")
    p_cia.add_argument("--extracted-dir", type=pathlib.Path, default=None, help="Optional AFS extraction cache dir")
    p_cia.add_argument("--force", action="store_true", help="Ignore existing cache files and re-read from ISO")

    p_hud = sub.add_parser("cook-hud", help="Cook original BT3 HUD sprite sheets (0x0006 -> hud_res{0,1,2}.sctex)")
    p_hud.add_argument("iso", type=pathlib.Path, help="Path to SLUS-21678 .iso image")
    p_hud.add_argument("--out", type=pathlib.Path, required=True, help="Output directory (e.g. sdmc:/3ds/SparkingComet)")
    p_hud.add_argument("--extracted-dir", type=pathlib.Path, default=None, help="Optional AFS extraction cache dir")
    p_hud.add_argument("--force", action="store_true", help="Ignore existing cache files and re-read from ISO")

    p_intro = sub.add_parser("cook-intro", help="Cook PS2 Opening Movie (ZS3USOP.PSS + ADX -> intro.scvid)")
    p_intro.add_argument("iso", type=pathlib.Path, help="Path to SLUS-21678 .iso image")
    p_intro.add_argument("--out", type=pathlib.Path, required=True, help="Output directory (e.g. sdmc:/3ds/SparkingComet)")
    p_intro.add_argument("--fps", type=int, default=20, help="Target video FPS (default: 20)")
    p_intro.add_argument("--quality", default="low", choices=("low", "medium", "high"), help="ETC1 quality (default: low)")

    p_t3ds = sub.add_parser("emit-test-3ds", help="Emit synthetic SCTX/SCMD/SCST binaries for CI round-trip tests")
    p_t3ds.add_argument("out_dir", type=pathlib.Path, help="Destination directory")

    p_scdb = sub.add_parser("cook-scdb", help="Extract SLUS_216.78 data-table runs into an SCDB binary")
    p_scdb.add_argument("iso", type=pathlib.Path, help="Path to SLUS-21678 .iso image")
    p_scdb.add_argument("--out", type=pathlib.Path, required=True, help="Output .scdb path")
    p_scdb.add_argument(
        "--data-dir",
        type=pathlib.Path,
        default=_default_data_dir(),
        help="Skeleton table directory (default: third_party/bt3/data)",
    )
    p_scdb.add_argument("--extracted-dir", type=pathlib.Path, default=None, help="Optional cache dir for SLUS_216.78")

    p_tscdb = sub.add_parser("emit-test-scdb", help="Emit synthetic 2-run SCDB binary for CI round-trip tests")
    p_tscdb.add_argument("output", type=pathlib.Path, help="Destination .scdb path")

    p_sim = sub.add_parser("cook-sim-slice", help="Cook slus_data.scdb + minimal AFS files for headless battle sim")
    p_sim.add_argument("--iso", type=pathlib.Path, default=None, help="Path to SLUS-21678 .iso image")
    p_sim.add_argument("--extracted-dir", type=pathlib.Path, default=None, help="Optional AFS extraction cache dir")
    p_sim.add_argument("--out", type=pathlib.Path, required=True, help="Output directory (outside Git)")
    p_sim.add_argument("--stage", type=int, default=0, help="Stage index (default: 0)")
    p_sim.add_argument("--chara0", type=int, default=0, help="Side 0 character index (default: 0)")
    p_sim.add_argument("--chara1", type=int, default=1, help="Side 1 character index (default: 1)")
    p_sim.add_argument(
        "--data-dir",
        type=pathlib.Path,
        default=_default_data_dir(),
        help="Skeleton table directory (default: third_party/bt3/data)",
    )
    p_sim.add_argument("--force", action="store_true", help="Ignore existing cache files and re-read from ISO")

    p_aud = sub.add_parser("cook-audio", help="Cook PS2 VAG/SndBankFile or CRI ADX inputs into 22050 Hz PCM16 .scaud")
    p_aud.add_argument("inputs", type=pathlib.Path, nargs="+", help="Input .adx / .vag / SndBankFile paths")
    p_aud.add_argument("--out", type=pathlib.Path, required=True, help="Output .scaud path")
    p_aud.add_argument("--rate", type=int, default=22050, help="Target PCM16 sample rate in Hz (default: 22050)")
    p_aud.add_argument("--highpass-hz", type=float, default=0.0, help="Optional gentle HPF cutoff for 3DS speakers")

    p_taud = sub.add_parser("emit-test-scad", help="Emit synthetic VAG+ADX cooked SCAD binary for CI round-trip tests")
    p_taud.add_argument("output", type=pathlib.Path, help="Destination .scaud path")

    args = parser.parse_args(argv)

    try:
        if args.cmd == "verify-iso":
            ok, msg = verify_iso(args.iso)
            print(msg, file=sys.stdout if ok else sys.stderr)
            return 0 if ok else 1

        if args.cmd == "emit-test-blob":
            magic = args.magic.encode("ascii")
            payload = struct.pack("<4I", 0x00000001, 0x11223344, 0x55667788, 0xCAFEBABE)
            blob = pack_sc_blob(magic, payload, flags=0x0003)
            args.output.parent.mkdir(parents=True, exist_ok=True)
            args.output.write_bytes(blob)
            return 0

        if args.cmd == "emit-test-scpk":
            entries = [
                (0x0002, 0, 88832, SC_KIND_PAK, 213),
                (0x0171, 0, 6231936, SC_KIND_PAK, 25),
                (0x0590, 0, 742592, SC_KIND_PAK, 252),
                (0x0598, 0, 1043392, SC_KIND_PAK, 440),
            ]
            blob = pack_scpk(entries)
            args.output.parent.mkdir(parents=True, exist_ok=True)
            args.output.write_bytes(blob)
            return 0

        if args.cmd == "inspect-afs":
            return _cmd_inspect_afs(args)

        if args.cmd == "extract":
            return _cmd_extract(args)

        if args.cmd == "cook-obj":
            return _cmd_cook_obj(args)

        if args.cmd == "cook-slice":
            return _cmd_cook_slice(args)

        if args.cmd == "cook-roster":
            return _cmd_cook_roster(args)

        if args.cmd == "cook-all":
            return _cmd_cook_all(args)
        if args.cmd == "cook-cia":
            return _cmd_cook_cia(args)

        if args.cmd == "cook-hud":
            import cook_3ds

            cook_3ds.cook_hud_sheets(args.iso, args.out, extracted_dir=args.extracted_dir, force=args.force)
            return 0

        if args.cmd == "cook-intro":
            import cook_video

            cook_video.cook_intro_video(args.iso, args.out, fps=args.fps, quality=args.quality)
            return 0

        if args.cmd == "emit-test-3ds":
            return _cmd_emit_test_3ds(args)

        if args.cmd == "cook-scdb":
            return _cmd_cook_scdb(args)

        if args.cmd == "emit-test-scdb":
            return _cmd_emit_test_scdb(args)

        if args.cmd == "cook-sim-slice":
            return _cmd_cook_sim_slice(args)

        if args.cmd == "cook-audio":
            import cook_audio

            count, nbytes = cook_audio.cook_audio_sources(
                args.inputs,
                args.out,
                dst_rate=args.rate,
                highpass_hz=args.highpass_hz,
            )
            print(f"OK: cooked {count} audio entries ({nbytes} bytes) -> {args.out}")
            return 0

        if args.cmd == "emit-test-scad":
            import cook_audio

            bank_raw = cook_audio.build_synthetic_vag_bank(sample_rate=22050)
            vag_items = cook_audio.parse_snd_bank_vag_entries(bank_raw)
            adx_raw = cook_audio.build_synthetic_adx(channels=2, sample_rate=44100, blocks=4)
            entries = [
                cook_audio.cook_vag_entry(1, vag_items[0][4], src_rate=vag_items[0][1], dst_rate=22050),
                cook_audio.cook_adx_entry(2, adx_raw, dst_rate=22050, highpass_hz=120.0),
            ]
            blob = cook_audio.pack_scad(entries, default_rate=22050)
            args.output.parent.mkdir(parents=True, exist_ok=True)
            args.output.write_bytes(blob)
            return 0
    except (ValueError, IndexError) as exc:
        print(f"Error: {exc}", file=sys.stderr)
        return 1

    return 2


if __name__ == "__main__":
    raise SystemExit(main())
