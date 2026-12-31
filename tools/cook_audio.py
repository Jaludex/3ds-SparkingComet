"""Offline PS2 SPU2 ADPCM (VAG) + CRI ADX -> 3DS ndsp PCM16 (22050 Hz) SCAD audio cooker.

Pure Python 3 standard library only (zero third-party PyPI dependencies).
Decodes:
- Sony SPU2 ADPCM (16-byte / 28-sample VAG blocks) and BT3 SndBankFile + SCEI/Vagi banks
- CRI ADX (type 3/4, 18-byte / 32-sample frames, mono & stereo)
And packs 4-byte-aligned PCM16 entries into versioned SCAD blobs validated by sc_scad_validate().
"""

from __future__ import annotations

import array
from dataclasses import dataclass
import math
import pathlib
import struct
import sys

import cooker

SC_AUDIO_DEFAULT_RATE = 22050
SC_AUDIO_FLAG_LOOP = 1 << 0
SC_AUDIO_FLAG_STREAM = 1 << 1

SC_AUDIO_HEADER = struct.Struct("<4I")         # 16 B: entry_count, sample_rate, data_offset, reserved
SC_AUDIO_ENTRY = struct.Struct("<6IHHI")       # 32 B: id, ofs, size, samples, lstart, lend, ch, flags, rate

# Standard PSX / PS2 SPU2 ADPCM predictor coefficients (scaled by 64).
_SPU_PREDICTORS: tuple[tuple[int, int], ...] = (
    (0, 0),
    (60, 0),
    (115, -52),
    (98, -55),
    (122, -60),
)


@dataclass(frozen=True)
class CookedAudioEntry:
    sound_id: int
    pcm16: bytes
    sample_count: int
    channels: int
    sample_rate: int
    loop_start: int = 0
    loop_end: int = 0
    flags: int = 0


def _clamp_s16(val: int) -> int:
    if val < -32768:
        return -32768
    if val > 32767:
        return 32767
    return val


def _align_up(val: int, align: int) -> int:
    return (val + (align - 1)) & ~(align - 1)


def _pcm_to_bytes(samples: list[int]) -> bytes:
    arr = array.array("h", samples)
    if sys.byteorder != "little":
        arr.byteswap()
    return arr.tobytes()


# ---- PS2 SPU2 ADPCM (VAG) decoder ----

def decode_vag_adpcm(data: bytes) -> tuple[list[int], int, int, bool]:
    """Decode PS2 SPU2 ADPCM stream (16-byte blocks -> 28 mono PCM16 samples/block).

    Returns (samples, loop_start_sample, loop_end_sample, has_loop).
    """
    samples: list[int] = []
    hist1 = 0
    hist2 = 0
    loop_start = 0
    loop_end = 0
    has_loop = False

    nblocks = len(data) // 16
    for blk in range(nblocks):
        base = blk * 16
        pred_shift = data[base]
        flags = data[base + 1]

        pred = (pred_shift >> 4) & 0x0F
        shift = pred_shift & 0x0F
        if pred >= len(_SPU_PREDICTORS):
            pred = 0
        if shift > 12:
            shift = 9

        # SPU2 loop markers: bit 2 (0x04) = loop start, bit 1 (0x02) = loop enabled, bit 0 (0x01) = end
        if flags & 0x04:
            loop_start = len(samples)
        if flags & 0x02:
            has_loop = True

        # Flag 0x07 signals end-of-sample mute block in Sony VAG banks.
        if flags == 0x07:
            break

        f0, f1 = _SPU_PREDICTORS[pred]
        for byte_idx in range(2, 16):
            b = data[base + byte_idx]
            for nib in (b & 0x0F, (b >> 4) & 0x0F):
                s = nib << 12
                if s & 0x8000:
                    s -= 0x10000
                delta = s >> shift
                pred_val = (hist1 * f0 + hist2 * f1 + 32) >> 6
                out = _clamp_s16(delta + pred_val)
                samples.append(out)
                hist2 = hist1
                hist1 = out

        if flags & 0x01:
            if has_loop:
                loop_end = len(samples)
            break

    if has_loop and loop_end == 0:
        loop_end = len(samples)
    if not has_loop:
        loop_start = 0
        loop_end = len(samples)
    return samples, loop_start, loop_end, has_loop


def parse_snd_bank_vag_entries(bank_bytes: bytes) -> list[tuple[int, int, int, bool, bytes]]:
    """Parse BT3 SndBankFile (third_party/bt3/include/sys/snd.h) + Sony SCEI/Vagi chunk.

    Returns list of (sample_index, sample_rate, vag_offset, loop_flag, raw_vag_bytes).
    """
    if len(bank_bytes) < 20:
        raise ValueError("SndBankFile truncated (< 20 bytes)")
    _, body_ofs, hd_ofs, seq_ofs, end_ofs = struct.unpack_from("<5I", bank_bytes, 0)
    if end_ofs == 0 or end_ofs > len(bank_bytes):
        end_ofs = len(bank_bytes)
    if body_ofs >= end_ofs or hd_ofs >= end_ofs:
        raise ValueError("Invalid SndBankFile section offsets")

    body_end = hd_ofs if hd_ofs > body_ofs else (seq_ofs if seq_ofs > body_ofs else end_ofs)
    hd_end = seq_ofs if (seq_ofs > hd_ofs and seq_ofs <= end_ofs) else end_ofs
    hd = bank_bytes[hd_ofs:hd_end]

    # Locate Sony 'SCEI' + 'Vagi' chunk inside HD section (little-endian or reversed FourCC).
    vagi_pos = hd.find(b"SCEIVagi")
    if vagi_pos < 0:
        vagi_pos = hd.find(b"IECSigaV")
    if vagi_pos < 0:
        raise ValueError("Missing SCEI/Vagi chunk in SndBankFile HD section")
    if vagi_pos + 16 > len(hd):
        raise ValueError("Truncated Vagi chunk header")

    _, _, chunk_size, max_num = struct.unpack_from("<4I", hd, vagi_pos)
    count = max_num + 1
    if count <= 0 or count > 512:
        raise ValueError(f"Unreasonable Vagi sample count: {count}")
    if vagi_pos + 16 + count * 4 > len(hd):
        raise ValueError("Truncated Vagi offset table")

    params: list[tuple[int, int, int, bool]] = []
    for idx in range(count):
        rel = struct.unpack_from("<I", hd, vagi_pos + 16 + idx * 4)[0]
        if rel == 0xFFFFFFFF or vagi_pos + rel + 8 > len(hd):
            continue
        vag_ofs, rate, loop_flag = struct.unpack_from("<IHB", hd, vagi_pos + rel)
        if rate == 0:
            rate = SC_AUDIO_DEFAULT_RATE
        params.append((idx, rate, vag_ofs, bool(loop_flag)))

    # Sort by vag_ofs to infer slice boundaries inside body section.
    sorted_by_ofs = sorted(params, key=lambda p: p[2])
    body = bank_bytes[body_ofs:body_end]
    out: list[tuple[int, int, int, bool, bytes]] = []
    for i, (idx, rate, vag_ofs, loop_flag) in enumerate(sorted_by_ofs):
        if vag_ofs >= len(body):
            continue
        nxt_ofs = sorted_by_ofs[i + 1][2] if (i + 1 < len(sorted_by_ofs)) else len(body)
        if nxt_ofs <= vag_ofs or nxt_ofs > len(body):
            nxt_ofs = len(body)
        out.append((idx, rate, vag_ofs, loop_flag, body[vag_ofs:nxt_ofs]))

    out.sort(key=lambda item: item[0])
    return out


# ---- CRI ADX decoder (type 3/4, 4-bit ADPCM, mono & stereo) ----

def decode_adx(data: bytes) -> tuple[list[int], int, int, int, int, bool]:
    """Decode CRI ADX stream to interleaved PCM16 samples.

    Returns (interleaved_samples, channels, sample_rate, loop_start, loop_end, has_loop).
    """
    if len(data) < 24:
        raise ValueError("ADX stream too small (< 24 bytes)")
    magic, copyright_ofs = struct.unpack_from(">HH", data, 0)
    if magic != 0x8000:
        raise ValueError(f"Invalid ADX magic: 0x{magic:04X}")

    encoding = data[4]
    block_size = data[5]
    bit_depth = data[6]
    channels = data[7]
    sample_rate, total_samples = struct.unpack_from(">II", data, 8)
    highpass_freq = struct.unpack_from(">H", data, 16)[0]
    version = data[18]

    if encoding != 3 or bit_depth != 4 or block_size != 18:
        raise ValueError(
            f"Unsupported ADX encoding={encoding} bit_depth={bit_depth} block_size={block_size}"
        )
    if channels not in (1, 2):
        raise ValueError(f"Unsupported ADX channel count: {channels}")
    if sample_rate < 4000 or sample_rate > 96000:
        raise ValueError(f"Invalid ADX sample rate: {sample_rate}")

    data_offset = copyright_ofs + 4
    if data_offset > len(data):
        raise ValueError("ADX data offset exceeds file size")

    has_loop = False
    loop_start = 0
    loop_end = total_samples
    if version == 3 and data_offset >= 40:
        loop_flag = struct.unpack_from(">I", data, 24)[0]
        if loop_flag:
            has_loop = True
            loop_start = struct.unpack_from(">I", data, 28)[0]
            loop_end = struct.unpack_from(">I", data, 36)[0]
    elif version == 4 and data_offset >= 52:
        loop_flag = struct.unpack_from(">I", data, 36)[0]
        if loop_flag:
            has_loop = True
            loop_start = struct.unpack_from(">I", data, 40)[0]
            loop_end = struct.unpack_from(">I", data, 48)[0]

    # Compute CRI ADX 2nd-order IIR predictor coefficients from highpass cutoff.
    a = math.sqrt(2.0) - math.cos(2.0 * math.pi * float(highpass_freq) / float(sample_rate))
    b = math.sqrt(2.0) - 1.0
    c = (a - math.sqrt((a + b) * (a - b))) / b
    coef1 = int(math.floor(c * 8192.0))
    coef2 = int(math.floor(-(c * c) * 4096.0))

    samples_per_block = (block_size - 2) * 2  # 32 samples per 18-byte channel block
    hist1 = [0] * channels
    hist2 = [0] * channels
    ch_bufs: list[list[int]] = [[] for _ in range(channels)]

    pos = data_offset
    stride = block_size * channels
    frames_decoded = 0
    while pos + stride <= len(data) and frames_decoded < total_samples:
        for ch in range(channels):
            blk_pos = pos + ch * block_size
            scale_raw = struct.unpack_from(">H", data, blk_pos)[0]
            scale = (scale_raw & 0x1FFF) + 1
            h1 = hist1[ch]
            h2 = hist2[ch]
            out_ch = ch_bufs[ch]
            for j in range(2, block_size):
                bval = data[blk_pos + j]
                for nib in ((bval >> 4) & 0x0F, bval & 0x0F):
                    s = nib - 16 if nib >= 8 else nib
                    pred = (coef1 * h1 + coef2 * h2) >> 12
                    val = _clamp_s16(s * scale + pred)
                    out_ch.append(val)
                    h2 = h1
                    h1 = val
            hist1[ch] = h1
            hist2[ch] = h2
        pos += stride
        frames_decoded += samples_per_block

    actual_frames = min(total_samples, len(ch_bufs[0]))
    if channels == 1:
        interleaved = ch_bufs[0][:actual_frames]
    else:
        interleaved = [0] * (actual_frames * 2)
        c0 = ch_bufs[0]
        c1 = ch_bufs[1]
        for i in range(actual_frames):
            interleaved[i * 2] = c0[i]
            interleaved[i * 2 + 1] = c1[i]

    loop_start = min(loop_start, actual_frames)
    loop_end = min(loop_end, actual_frames) if has_loop else actual_frames
    if loop_end < loop_start:
        loop_end = actual_frames
    return interleaved, channels, sample_rate, loop_start, loop_end, has_loop


# ---- Deterministic linear resampler + optional gentle high-pass for 3DS speakers ----

def resample_pcm16(
    samples: list[int],
    channels: int,
    src_rate: int,
    dst_rate: int = SC_AUDIO_DEFAULT_RATE,
    highpass_hz: float = 0.0,
) -> tuple[list[int], int]:
    """Resample interleaved PCM16 from src_rate to dst_rate and optionally apply 1st-order HPF."""
    if channels not in (1, 2):
        raise ValueError(f"Unsupported channel count: {channels}")
    src_frames = len(samples) // channels
    if src_frames == 0:
        return [], 0

    if src_rate == dst_rate:
        out = list(samples[: src_frames * channels])
        dst_frames = src_frames
    else:
        dst_frames = max(1, int(round(src_frames * (float(dst_rate) / float(src_rate)))))
        ratio = float(src_rate) / float(dst_rate)
        out = [0] * (dst_frames * channels)
        for i in range(dst_frames):
            src_pos = i * ratio
            idx0 = int(src_pos)
            frac = src_pos - idx0
            if idx0 >= src_frames - 1:
                idx0 = src_frames - 1
                idx1 = idx0
                frac = 0.0
            else:
                idx1 = idx0 + 1
            for ch in range(channels):
                s0 = samples[idx0 * channels + ch]
                s1 = samples[idx1 * channels + ch]
                out[i * channels + ch] = _clamp_s16(int(round(s0 + (s1 - s0) * frac)))

    if highpass_hz > 0.0 and dst_frames > 1:
        rc = 1.0 / (2.0 * math.pi * highpass_hz)
        dt = 1.0 / float(dst_rate)
        alpha = rc / (rc + dt)
        prev_in = [0.0] * channels
        prev_out = [0.0] * channels
        for i in range(dst_frames):
            for ch in range(channels):
                x = float(out[i * channels + ch])
                y = alpha * (prev_out[ch] + x - prev_in[ch])
                prev_in[ch] = x
                prev_out[ch] = y
                out[i * channels + ch] = _clamp_s16(int(round(y)))

    return out, dst_frames


def cook_vag_entry(
    sound_id: int,
    vag_bytes: bytes,
    src_rate: int = SC_AUDIO_DEFAULT_RATE,
    dst_rate: int = SC_AUDIO_DEFAULT_RATE,
    highpass_hz: float = 0.0,
) -> CookedAudioEntry:
    samples, lstart, lend, has_loop = decode_vag_adpcm(vag_bytes)
    resampled, frames = resample_pcm16(samples, 1, src_rate, dst_rate, highpass_hz=highpass_hz)
    scale = float(dst_rate) / float(src_rate) if src_rate > 0 else 1.0
    ls = min(int(round(lstart * scale)), frames)
    le = min(int(round(lend * scale)), frames) if has_loop else frames
    if le < ls:
        le = frames
    flags = SC_AUDIO_FLAG_LOOP if has_loop else 0
    return CookedAudioEntry(
        sound_id=sound_id,
        pcm16=_pcm_to_bytes(resampled),
        sample_count=frames,
        channels=1,
        sample_rate=dst_rate,
        loop_start=ls,
        loop_end=le,
        flags=flags,
    )


def cook_adx_entry(
    sound_id: int,
    adx_bytes: bytes,
    dst_rate: int = SC_AUDIO_DEFAULT_RATE,
    highpass_hz: float = 0.0,
) -> CookedAudioEntry:
    samples, channels, src_rate, lstart, lend, has_loop = decode_adx(adx_bytes)
    resampled, frames = resample_pcm16(samples, channels, src_rate, dst_rate, highpass_hz=highpass_hz)
    scale = float(dst_rate) / float(src_rate)
    ls = min(int(round(lstart * scale)), frames)
    le = min(int(round(lend * scale)), frames) if has_loop else frames
    if le < ls:
        le = frames
    flags = SC_AUDIO_FLAG_STREAM | (SC_AUDIO_FLAG_LOOP if has_loop else 0)
    return CookedAudioEntry(
        sound_id=sound_id,
        pcm16=_pcm_to_bytes(resampled),
        sample_count=frames,
        channels=channels,
        sample_rate=dst_rate,
        loop_start=ls,
        loop_end=le,
        flags=flags,
    )


def pack_scad(entries: list[CookedAudioEntry], default_rate: int = SC_AUDIO_DEFAULT_RATE) -> bytes:
    """Pack CookedAudioEntry items into an ARMv6K-safe, CRC32-verified SCAD binary."""
    sorted_entries = sorted(entries, key=lambda e: e.sound_id)
    for i in range(1, len(sorted_entries)):
        if sorted_entries[i].sound_id <= sorted_entries[i - 1].sound_id:
            raise ValueError(f"Duplicate sound_id in SCAD: {sorted_entries[i].sound_id}")

    table_end = SC_AUDIO_HEADER.size + len(sorted_entries) * SC_AUDIO_ENTRY.size
    data_offset = _align_up(table_end, 4)

    table_parts = [SC_AUDIO_HEADER.pack(len(sorted_entries), default_rate, data_offset, 0)]
    pcm_parts = bytearray()
    cur_ofs = data_offset

    for ent in sorted_entries:
        if ent.channels not in (1, 2):
            raise ValueError(f"Invalid channel count for sound_id={ent.sound_id}: {ent.channels}")
        expected_sz = ent.sample_count * ent.channels * 2
        if len(ent.pcm16) != expected_sz:
            raise ValueError(f"PCM size mismatch for sound_id={ent.sound_id}: {len(ent.pcm16)} != {expected_sz}")

        table_parts.append(
            SC_AUDIO_ENTRY.pack(
                ent.sound_id,
                cur_ofs,
                len(ent.pcm16),
                ent.sample_count,
                ent.loop_start,
                ent.loop_end,
                ent.channels,
                ent.flags,
                ent.sample_rate,
            )
        )
        pcm_parts.extend(ent.pcm16)
        aligned_len = _align_up(len(ent.pcm16), 4)
        if aligned_len > len(ent.pcm16):
            pcm_parts.extend(b"\x00" * (aligned_len - len(ent.pcm16)))
        cur_ofs += aligned_len

    payload = b"".join(table_parts)
    if len(payload) < data_offset:
        payload += b"\x00" * (data_offset - len(payload))
    payload += bytes(pcm_parts)
    return cooker.pack_sc_blob(b"SCAD", payload)


def build_synthetic_adx(channels: int = 1, sample_rate: int = 44100, blocks: int = 4) -> bytes:
    """Build a minimal valid CRI ADX v3 byte stream for unit & CI round-trip tests."""
    header_size = 44  # copyright_ofs = 40 -> data_offset = 44
    total_samples = blocks * 32
    hdr = bytearray(header_size)
    struct.pack_into(">HH", hdr, 0, 0x8000, header_size - 4)
    hdr[4] = 3          # standard ADX encoding
    hdr[5] = 18         # block_size
    hdr[6] = 4          # bit_depth
    hdr[7] = channels
    struct.pack_into(">II", hdr, 8, sample_rate, total_samples)
    struct.pack_into(">H", hdr, 16, 500)  # highpass_freq
    hdr[18] = 3         # version 3
    hdr[19] = 0
    struct.pack_into(">I", hdr, 24, 1)    # loop enabled
    struct.pack_into(">I", hdr, 28, 0)    # loop_start
    struct.pack_into(">I", hdr, 36, total_samples)  # loop_end
    hdr[header_size - 6 : header_size] = b"(c)CRI"

    body = bytearray()
    for blk in range(blocks):
        for ch in range(channels):
            scale = 200 + (blk * 25) + ch * 10
            body.extend(struct.pack(">H", scale))
            # Alternating small signed nibbles (+2, -2) to create a clean oscillating wave.
            body.extend(bytes([0x2E] * 16))
    return bytes(hdr) + bytes(body)


def build_synthetic_vag_bank(sample_rate: int = 22050) -> bytes:
    """Build a minimal valid BT3 SndBankFile + SCEI/Vagi bank for unit & CI tests."""
    # One 2-block VAG sample (56 samples), ending on block 1 (flag 0x01).
    vag_blk0 = bytes([0x10, 0x04]) + bytes([0x2E] * 14)  # filter=1, shift=0, loop start
    vag_blk1 = bytes([0x10, 0x03]) + bytes([0x1F] * 14)  # loop + end
    body = vag_blk0 + vag_blk1

    # HD section containing SCEI/Vagi chunk with 1 sample (maxNumber=0).
    hd = bytearray()
    hd.extend(b"SCEIVagi")
    hd.extend(struct.pack("<II", 28, 0))  # chunk_size, maxNumber=0
    hd.extend(struct.pack("<I", 20))      # offset[0] = 20 (right after header+offset)
    hd.extend(struct.pack("<IHBB", 0, sample_rate, 1, 0))  # SndVagParam

    body_ofs = 32
    hd_ofs = _align_up(body_ofs + len(body), 16)
    seq_ofs = _align_up(hd_ofs + len(hd), 16)
    end_ofs = seq_ofs

    out = bytearray(end_ofs)
    struct.pack_into("<5I", out, 0, 0, body_ofs, hd_ofs, seq_ofs, end_ofs)
    out[body_ofs : body_ofs + len(body)] = body
    out[hd_ofs : hd_ofs + len(hd)] = hd
    return bytes(out)


def cook_audio_sources(
    sources: list[pathlib.Path],
    out_path: pathlib.Path,
    dst_rate: int = SC_AUDIO_DEFAULT_RATE,
    highpass_hz: float = 0.0,
) -> tuple[int, int]:
    """Cook raw .adx, .vag, or BT3 SndBankFile files into a single .scaud archive."""
    entries: list[CookedAudioEntry] = []
    next_id = 0

    for src in sources:
        raw = src.read_bytes()
        if len(raw) >= 2 and struct.unpack_from(">H", raw, 0)[0] == 0x8000:
            entries.append(cook_adx_entry(next_id, raw, dst_rate=dst_rate, highpass_hz=highpass_hz))
            next_id += 1
        elif b"SCEIVagi" in raw or b"IECSigaV" in raw:
            for idx, rate, _, _, vag_data in parse_snd_bank_vag_entries(raw):
                entries.append(
                    cook_vag_entry(
                        next_id + idx,
                        vag_data,
                        src_rate=rate,
                        dst_rate=dst_rate,
                        highpass_hz=highpass_hz,
                    )
                )
            next_id += 256
        else:
            entries.append(cook_vag_entry(next_id, raw, src_rate=dst_rate, dst_rate=dst_rate, highpass_hz=highpass_hz))
            next_id += 1

    blob = pack_scad(entries, default_rate=dst_rate)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_bytes(blob)
    return len(entries), len(blob)


SCVP_MAGIC = b"SCVP"
SCVP_VERSION = 1


def _write_scvpk(items: list[tuple[int, bytes]], out_path: pathlib.Path, deduplicate: bool = True) -> tuple[int, int]:
    """Pack sorted (fid, raw_adx) items into an indexed SCVP file with optional SHA-1 deduplication."""
    if not items:
        return 0, 0
    import hashlib

    header_size = 16 + len(items) * 12
    data_ofs = _align_up(header_size, 16)
    index_buf = bytearray()
    data_buf = bytearray()
    seen: dict[bytes, tuple[int, int]] = {}
    cur = data_ofs
    for fid, raw in items:
        if deduplicate:
            digest = hashlib.sha1(raw).digest()
            hit = seen.get(digest)
            if hit is not None:
                index_buf.extend(struct.pack("<III", fid, hit[0], hit[1]))
                continue
            seen[digest] = (cur, len(raw))
        index_buf.extend(struct.pack("<III", fid, cur, len(raw)))
        data_buf.extend(raw)
        pad = _align_up(len(raw), 4) - len(raw)
        if pad:
            data_buf.extend(b"\x00" * pad)
        cur += len(raw) + pad

    out = bytearray(data_ofs)
    struct.pack_into("<4sIII", out, 0, SCVP_MAGIC, SCVP_VERSION, len(items), 0)
    out[16 : 16 + len(index_buf)] = index_buf
    out.extend(data_buf)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_bytes(bytes(out))
    return len(items), len(out)


def cook_adx_voice_pack(
    reader,
    out_path: pathlib.Path,
    fighter_ids: list[int] | tuple[int, ...],
    include_menu_and_stream_se: bool = True,
    voice_base: int = 0xCC32,
) -> tuple[int, int]:
    """Pack raw CRI ADX streams (English USA voices + menu voices + StreamSe/announcer) into one indexed .scvpk file.

    Format (little-endian):
      Header (16 bytes): magic='SCVP', version=1 (u32), count (u32), reserved (u32)
      Index  (count * 12 bytes, sorted by fid): (u32 fid, u32 offset, u32 size)
      Data   (4-byte aligned raw CRI ADX streams)
    """
    fids: set[int] = set()
    if include_menu_and_stream_se:
        # USA default language (SaveData.flags bit 0 = 1 -> English = base + VOICE_LANG2_OFFSET 0x55C).
        # Covers Ultimate Training guides (0x8278..0x83B3), Character Reference Chi-Chi (0x82B7..0x8397),
        # Dragon History guides/narrator (0x83B4..0x85B6), Shenron (0x85B7), DuelMenu (0x85C7),
        # World Tournament / Entry / Bracket (0x85D3), Title Screen (0x86F9), Ultimate Battle guides,
        # plus StreamSe battle/cinematic SE (0x8C00..0x8D4D).
        fids.update(range(0x8278 + 0x55C, 0x8C00))          # EN menu/guide/title voices (0x87D4..0x8BFF)
        fids.update(range(0x8C00, 0x8D4E))                  # StreamSe (battle explosions / cinematic SE)
        fids.update(range(0x10B6C, 0x10BA4))                # Announcer EN ("FIGHT!", "K.O.!", "YOU WIN!")
        fids.update(range(0x10BC4, 0x10BE8))                # Story/menu StreamSe (jingles, ambient wind)
    for cid in fighter_ids:
        base = voice_base + cid * 100
        fids.update(range(base, base + 100))

    items: list[tuple[int, bytes]] = []
    for fid in sorted(fids):
        try:
            raw, _ = reader.read_file_id(fid)
        except Exception:
            continue
        if len(raw) >= 20 and raw[0:2] == b"\x80\x00":
            items.append((fid, raw))

    return _write_scvpk(items, out_path, deduplicate=True)


def cook_adx_voice_pack_jp(
    reader,
    out_path: pathlib.Path,
    fighter_ids: list[int] | tuple[int, ...],
    include_menu_and_announcer: bool = True,
    voice_base: int = 0x8D4E,
) -> tuple[int, int]:
    """Pack raw CRI ADX streams for Japanese voice mode (SaveData.flags bit 0 = 0) into voices_jp.scvpk."""
    fids: set[int] = set()
    if include_menu_and_announcer:
        fids.update(range(0x8278, 0x8278 + 0x55C))          # JP menu/guide/title/Chi-Chi voices (0x8278..0x87D3)
        fids.update(range(0x10B34, 0x10B6C))                # Announcer JP (hud_e.c:144)
    for cid in fighter_ids:
        base = voice_base + cid * 100
        fids.update(range(base, base + 100))

    items: list[tuple[int, bytes]] = []
    for fid in sorted(fids):
        try:
            raw, _ = reader.read_file_id(fid)
        except Exception:
            continue
        if len(raw) >= 20 and raw[0:2] == b"\x80\x00":
            items.append((fid, raw))

    return _write_scvpk(items, out_path, deduplicate=True)


def cook_adx_bgm_pack(
    reader,
    out_path: pathlib.Path,
) -> tuple[int, int]:
    """Pack all BT3 BGM tracks (0x10B00..0x10B33) and stage ambience (0x10BA4..0x10BC3) into bgm.scvpk."""
    fids = list(range(0x10B00, 0x10B34)) + list(range(0x10BA4, 0x10BC4))
    items: list[tuple[int, bytes]] = []
    for fid in sorted(set(fids)):
        try:
            raw, _ = reader.read_file_id(fid)
        except Exception:
            continue
        if len(raw) >= 24 and raw[0:2] == b"\x80\x00":
            items.append((fid, raw))

    header_size = 16 + len(items) * 12
    data_ofs = _align_up(header_size, 16)
    index_buf = bytearray()
    data_buf = bytearray()
    cur = data_ofs
    for fid, raw in items:
        index_buf.extend(struct.pack("<III", fid, cur, len(raw)))
        data_buf.extend(raw)
        pad = _align_up(len(raw), 4) - len(raw)
        if pad:
            data_buf.extend(b"\x00" * pad)
        cur += len(raw) + pad

    out = bytearray(data_ofs)
    struct.pack_into("<4sIII", out, 0, SCVP_MAGIC, SCVP_VERSION, len(items), 0)
    out[16 : 16 + len(index_buf)] = index_buf
    out.extend(data_buf)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_bytes(bytes(out))
    return len(items), len(out)


def cook_story_battle_voice_pack(
    reader,
    out_path: pathlib.Path,
    voice_base: int = 0x47E0,
    story_count: int = 48,
    lines_per_story: int = 300,
) -> tuple[int, int]:
    """Pack deduplicated Dragon History in-battle dialogue ADX streams into voices_story_btl_en.scvpk."""
    import hashlib

    items: list[tuple[int, bytes]] = []
    for fid in range(voice_base, voice_base + story_count * lines_per_story):
        try:
            raw, _ = reader.read_file_id(fid)
        except Exception:
            continue
        if len(raw) >= 20 and raw[0:2] == b"\x80\x00":
            items.append((fid, raw))
    if not items:
        return 0, 0

    header_size = 16 + len(items) * 12
    data_ofs = _align_up(header_size, 16)
    index_buf = bytearray()
    data_buf = bytearray()
    seen: dict[bytes, tuple[int, int]] = {}
    cur = data_ofs
    for fid, raw in items:
        digest = hashlib.sha1(raw).digest()
        if digest in seen:
            ofs, sz = seen[digest]
        else:
            ofs = cur
            sz = len(raw)
            seen[digest] = (ofs, sz)
            data_buf.extend(raw)
            pad = _align_up(sz, 4) - sz
            if pad:
                data_buf.extend(b"\x00" * pad)
            cur += sz + pad
        index_buf.extend(struct.pack("<III", fid, ofs, sz))

    out = bytearray(data_ofs)
    struct.pack_into("<4sIII", out, 0, SCVP_MAGIC, SCVP_VERSION, len(items), 0)
    out[16 : 16 + len(index_buf)] = index_buf
    out.extend(data_buf)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_bytes(bytes(out))
    return len(items), len(out)
