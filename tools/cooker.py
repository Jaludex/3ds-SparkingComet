#!/usr/bin/env python3
"""Offline PC asset cooker and ISO verifier for 3ds-SparkingComet (Python 3 stdlib only)."""

from __future__ import annotations

import argparse
import hashlib
import pathlib
import struct
import sys
import zlib

# Expected SHA-1 hashes for USA PlayStation 2 release (SLUS-21678).
EXPECTED_SLUS_FLAT_SHA1 = "caee6c2269bba89fc51eea9e7beac3adbec9dc52"
EXPECTED_DBZP_SHA1 = "4f910969e05d9b25c83af7642b60da9949a4348b"

ROM_BASE = 0x00100000
ROM_END = 0x002FF180

SC_FORMAT_VERSION = 1
SC_HEADER_STRUCT = struct.Struct("<4sHHII")  # 16 bytes, natural 4-byte alignment


def pack_sc_blob(magic: bytes, payload: bytes, flags: int = 0) -> bytes:
    """Wrap raw payload bytes with a versioned, CRC32-protected 16-byte ScHeader."""
    if len(magic) != 4:
        raise ValueError("magic must be exactly 4 ASCII bytes")
    crc = zlib.crc32(payload) & 0xFFFFFFFF
    header = SC_HEADER_STRUCT.pack(magic, SC_FORMAT_VERSION, flags, len(payload), crc)
    return header + payload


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

    with iso_path.open("rb") as fp:
        fp.seek(16 * 2048)
        pvd = fp.read(2048)
        if len(pvd) < 2048 or pvd[0:6] != b"\x01CD001":
            return False, "Not a valid ISO-9660 image (missing CD001 Primary Volume Descriptor)"

        root_lba = struct.unpack_from("<I", pvd, 156 + 2)[0]
        root_sz = struct.unpack_from("<I", pvd, 156 + 10)[0]
        root = _read_iso_dir(fp, root_lba, root_sz)

        if "SLUS_216.78" not in root or "BIN" not in root or "DATA" not in root:
            return False, "Missing SLUS_216.78, BIN/, or DATA/ (not USA SLUS-21678 release)"

        slus_lba, slus_sz, _ = root["SLUS_216.78"]
        fp.seek(slus_lba * 2048)
        slus_flat = _elf_to_flat_rom(fp.read(slus_sz))
        slus_sha1 = hashlib.sha1(slus_flat).hexdigest()

        bin_lba, bin_sz, _ = root["BIN"]
        bin_entries = _read_iso_dir(fp, bin_lba, bin_sz)
        if "DBZP.BIN" not in bin_entries:
            return False, "Missing BIN/DBZP.BIN"
        dbzp_lba, dbzp_sz, _ = bin_entries["DBZP.BIN"]
        fp.seek(dbzp_lba * 2048)
        dbzp_sha1 = hashlib.sha1(fp.read(dbzp_sz)).hexdigest()

        data_lba, data_sz, _ = root["DATA"]
        data_entries = _read_iso_dir(fp, data_lba, data_sz)
        missing_afs = [name for name in ("PZS3US0.AFS", "PZS3US1.AFS", "PZS3US2.AFS") if name not in data_entries]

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


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="3ds-SparkingComet offline asset cooker & ISO verifier")
    sub = parser.add_subparsers(dest="cmd", required=True)

    p_verify = sub.add_parser("verify-iso", help="Verify user-supplied USA PS2 ISO (SLUS-21678)")
    p_verify.add_argument("iso", type=pathlib.Path, help="Path to SLUS-21678 .iso image")

    p_emit = sub.add_parser("emit-test-blob", help="Write a synthetic ScHeader binary for CI round-trip tests")
    p_emit.add_argument("output", type=pathlib.Path, help="Destination file path")
    p_emit.add_argument("--magic", default="SCPK", help="4-byte ASCII magic (default: SCPK)")

    args = parser.parse_args(argv)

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

    return 2


if __name__ == "__main__":
    raise SystemExit(main())
