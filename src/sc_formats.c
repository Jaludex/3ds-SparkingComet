#include "sc_formats.h"

#include <string.h>

// ---- CRC32 (IEEE 802.3, matches Python zlib.crc32) ----

uint32_t sc_crc32(const uint8_t *data, size_t len) {
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i) {
        crc ^= (uint32_t)data[i];
        for (int b = 0; b < 8; ++b) {
            uint32_t mask = -(crc & 1u);
            crc = (crc >> 1) ^ (0xEDB88320u & mask);
        }
    }
    return ~crc;
}

// ---- Header parsing & validation ----

ScStatus sc_header_parse(const uint8_t *buf, size_t buf_len, uint32_t expected_magic, ScHeader *out_hdr) {
    if (buf == NULL || out_hdr == NULL) {
        return SC_ERR_NULL;
    }
    if (buf_len < sizeof(ScHeader)) {
        return SC_ERR_TOO_SMALL;
    }

    // Copy through memcpy to remain safe even if caller hands an unaligned buffer on ARMv6K.
    ScHeader hdr;
    memcpy(&hdr, buf, sizeof(hdr));

    if (expected_magic != 0u && hdr.magic != expected_magic) {
        return SC_ERR_BAD_MAGIC;
    }
    if (hdr.version != SC_FORMAT_VERSION) {
        return SC_ERR_BAD_VERSION;
    }
    if ((size_t)hdr.payload_size != buf_len - sizeof(ScHeader)) {
        return SC_ERR_BAD_SIZE;
    }

    uint32_t computed = sc_crc32(buf + sizeof(ScHeader), (size_t)hdr.payload_size);
    if (computed != hdr.crc32) {
        return SC_ERR_BAD_CRC;
    }

    *out_hdr = hdr;
    return SC_OK;
}

// ---- SCPK index validation & lookup ----

ScStatus sc_pack_validate(const uint8_t *buf, size_t buf_len, ScPackHeader *out_pack) {
    ScHeader hdr;
    ScStatus st = sc_header_parse(buf, buf_len, SC_MAGIC_SCPK, &hdr);
    if (st != SC_OK) {
        return st;
    }
    if ((size_t)hdr.payload_size < sizeof(ScPackHeader)) {
        return SC_ERR_BAD_SIZE;
    }

    const uint8_t *payload = buf + sizeof(ScHeader);
    ScPackHeader pack;
    memcpy(&pack, payload, sizeof(pack));

    size_t entries_bytes = (size_t)hdr.payload_size - sizeof(ScPackHeader);
    if ((entries_bytes % sizeof(ScPackEntry)) != 0u ||
        (size_t)pack.entry_count != entries_bytes / sizeof(ScPackEntry)) {
        return SC_ERR_BAD_SIZE;
    }

    const uint8_t *entries = payload + sizeof(ScPackHeader);
    uint32_t prev_id = 0u;
    for (uint32_t i = 0u; i < pack.entry_count; ++i) {
        ScPackEntry entry;
        memcpy(&entry, entries + (size_t)i * sizeof(ScPackEntry), sizeof(entry));
        if (i > 0u && entry.file_id <= prev_id) {
            return SC_ERR_BAD_ORDER;
        }
        prev_id = entry.file_id;
    }

    if (out_pack != NULL) {
        *out_pack = pack;
    }
    return SC_OK;
}

ScStatus sc_pack_find(const uint8_t *buf, size_t buf_len, uint32_t file_id, ScPackEntry *out_entry) {
    if (out_entry == NULL) {
        return SC_ERR_NULL;
    }

    ScPackHeader pack;
    ScStatus st = sc_pack_validate(buf, buf_len, &pack);
    if (st != SC_OK) {
        return st;
    }

    const uint8_t *entries = buf + sizeof(ScHeader) + sizeof(ScPackHeader);
    uint32_t lo = 0u;
    uint32_t hi = pack.entry_count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2u;
        ScPackEntry entry;
        memcpy(&entry, entries + (size_t)mid * sizeof(ScPackEntry), sizeof(entry));
        if (entry.file_id < file_id) {
            lo = mid + 1u;
        } else if (entry.file_id > file_id) {
            hi = mid;
        } else {
            *out_entry = entry;
            return SC_OK;
        }
    }

    return SC_ERR_NOT_FOUND;
}

// ---- Overflow-safe span helper ----

static int sc_span_ok(size_t offset, size_t count, size_t elem_size, size_t total_size) {
    if (offset > total_size) {
        return 0;
    }
    if (elem_size != 0u && count > (total_size - offset) / elem_size) {
        return 0;
    }
    return 1;
}

static int sc_is_pow2_dim(uint16_t dim) {
    return dim >= 8u && dim <= 512u && (dim & (dim - 1u)) == 0u;
}

// ---- SCTX texture pack validation ----

ScStatus sc_tex_validate(const uint8_t *buf, size_t buf_len, ScTexHeader *out_tex) {
    ScHeader hdr;
    ScStatus st = sc_header_parse(buf, buf_len, SC_MAGIC_SCTX, &hdr);
    if (st != SC_OK) {
        return st;
    }
    size_t payload_sz = (size_t)hdr.payload_size;
    if (payload_sz < sizeof(ScTexHeader)) {
        return SC_ERR_BAD_SIZE;
    }

    const uint8_t *payload = buf + sizeof(ScHeader);
    ScTexHeader tex;
    memcpy(&tex, payload, sizeof(tex));
    if (!sc_span_ok(sizeof(ScTexHeader), tex.tex_count, sizeof(ScTexEntry), payload_sz)) {
        return SC_ERR_BAD_SIZE;
    }

    const uint8_t *entries = payload + sizeof(ScTexHeader);
    for (uint32_t i = 0u; i < tex.tex_count; ++i) {
        ScTexEntry ent;
        memcpy(&ent, entries + (size_t)i * sizeof(ScTexEntry), sizeof(ent));
        if (ent.fmt > (uint16_t)SC_TEX_RGBA8 || !sc_is_pow2_dim(ent.width) || !sc_is_pow2_dim(ent.height)) {
            return SC_ERR_BAD_SIZE;
        }
        if ((ent.data_offset & 15u) != 0u || !sc_span_ok(ent.data_offset, ent.data_size, 1u, payload_sz)) {
            return SC_ERR_BAD_SIZE;
        }
    }

    if (out_tex != NULL) {
        *out_tex = tex;
    }
    return SC_OK;
}

// ---- SCMD fighter model validation ----

ScStatus sc_fighter_validate(const uint8_t *buf, size_t buf_len, ScFighterHeader *out_f) {
    ScHeader hdr;
    ScStatus st = sc_header_parse(buf, buf_len, SC_MAGIC_SCMD, &hdr);
    if (st != SC_OK) {
        return st;
    }
    size_t payload_sz = (size_t)hdr.payload_size;
    if (payload_sz < sizeof(ScFighterHeader)) {
        return SC_ERR_BAD_SIZE;
    }

    const uint8_t *payload = buf + sizeof(ScHeader);
    ScFighterHeader f;
    memcpy(&f, payload, sizeof(f));

    if ((f.bones_offset & 3u) != 0u || (f.parts_offset & 3u) != 0u ||
        (f.verts_offset & 3u) != 0u || (f.indices_offset & 3u) != 0u) {
        return SC_ERR_BAD_SIZE;
    }
    if (!sc_span_ok(f.bones_offset, f.bone_count, sizeof(ScFighterBone), payload_sz) ||
        !sc_span_ok(f.parts_offset, f.part_count, sizeof(ScFighterPart), payload_sz) ||
        !sc_span_ok(f.verts_offset, f.vertex_count, sizeof(ScFighterVertex), payload_sz) ||
        !sc_span_ok(f.indices_offset, f.index_count, sizeof(uint16_t), payload_sz)) {
        return SC_ERR_BAD_SIZE;
    }

    const uint8_t *parts = payload + f.parts_offset;
    for (uint32_t i = 0u; i < f.part_count; ++i) {
        ScFighterPart part;
        memcpy(&part, parts + (size_t)i * sizeof(ScFighterPart), sizeof(part));
        if (f.bone_count > 0u && part.bone_index >= f.bone_count) {
            return SC_ERR_BAD_SIZE;
        }
        if (part.vertex_base > f.vertex_count ||
            !sc_span_ok(part.index_offset, part.index_count, 1u, f.index_count)) {
            return SC_ERR_BAD_SIZE;
        }
    }

    if (out_f != NULL) {
        *out_f = f;
    }
    return SC_OK;
}

// ---- SCST stage model validation ----

ScStatus sc_stage_validate(const uint8_t *buf, size_t buf_len, ScStageHeader *out_s) {
    ScHeader hdr;
    ScStatus st = sc_header_parse(buf, buf_len, SC_MAGIC_SCST, &hdr);
    if (st != SC_OK) {
        return st;
    }
    size_t payload_sz = (size_t)hdr.payload_size;
    if (payload_sz < sizeof(ScStageHeader)) {
        return SC_ERR_BAD_SIZE;
    }

    const uint8_t *payload = buf + sizeof(ScHeader);
    ScStageHeader s;
    memcpy(&s, payload, sizeof(s));

    if ((s.meshes_offset & 3u) != 0u || (s.verts_offset & 3u) != 0u || (s.indices_offset & 3u) != 0u) {
        return SC_ERR_BAD_SIZE;
    }
    if (!sc_span_ok(s.meshes_offset, s.mesh_count, sizeof(ScStageMesh), payload_sz) ||
        !sc_span_ok(s.verts_offset, s.vertex_count, sizeof(ScStageVertex), payload_sz) ||
        !sc_span_ok(s.indices_offset, s.index_count, sizeof(uint16_t), payload_sz)) {
        return SC_ERR_BAD_SIZE;
    }

    const uint8_t *meshes = payload + s.meshes_offset;
    for (uint32_t i = 0u; i < s.mesh_count; ++i) {
        ScStageMesh m;
        memcpy(&m, meshes + (size_t)i * sizeof(ScStageMesh), sizeof(m));
        if (m.layer > (uint16_t)SC_LAYER_BLEND || m.vertex_base > s.vertex_count ||
            !sc_span_ok(m.index_offset, m.index_count, 1u, s.index_count)) {
            return SC_ERR_BAD_SIZE;
        }
    }

    if (out_s != NULL) {
        *out_s = s;
    }
    return SC_OK;
}

// ---- SCDB data-table blob validation & sequential run hydration ----

ScStatus sc_scdb_validate(const uint8_t *buf, size_t buf_len, ScDbHeader *out_db) {
    ScHeader hdr;
    ScStatus st = sc_header_parse(buf, buf_len, SC_MAGIC_SCDB, &hdr);
    if (st != SC_OK) {
        return st;
    }
    size_t payload_sz = (size_t)hdr.payload_size;
    if (payload_sz < sizeof(ScDbHeader)) {
        return SC_ERR_BAD_SIZE;
    }

    ScDbHeader db;
    memcpy(&db, buf + sizeof(ScHeader), sizeof(db));
    if (!sc_span_ok(sizeof(ScDbHeader), db.data_bytes, 1u, payload_sz) ||
        sizeof(ScDbHeader) + (size_t)db.data_bytes != payload_sz) {
        return SC_ERR_BAD_SIZE;
    }

    if (out_db != NULL) {
        *out_db = db;
    }
    return SC_OK;
}

ScStatus sc_scdb_apply_runs(const uint8_t *buf, size_t buf_len,
                            const ScDataRun *runs, uint32_t run_count,
                            uint64_t expected_manifest_hash) {
    if (runs == NULL && run_count > 0u) {
        return SC_ERR_NULL;
    }

    ScDbHeader db;
    ScStatus st = sc_scdb_validate(buf, buf_len, &db);
    if (st != SC_OK) {
        return st;
    }
    if (db.run_count != run_count) {
        return SC_ERR_BAD_SIZE;
    }
    if (db.manifest_hash != expected_manifest_hash) {
        return SC_ERR_BAD_CRC;
    }

    size_t total = 0u;
    for (uint32_t i = 0u; i < run_count; ++i) {
        if (runs[i].len > 0u && runs[i].dst == NULL) {
            return SC_ERR_NULL;
        }
        if ((size_t)runs[i].len > (size_t)db.data_bytes - total) {
            return SC_ERR_BAD_SIZE;
        }
        total += (size_t)runs[i].len;
    }
    if (total != (size_t)db.data_bytes) {
        return SC_ERR_BAD_SIZE;
    }

    const uint8_t *src = buf + sizeof(ScHeader) + sizeof(ScDbHeader);
    size_t pos = 0u;
    for (uint32_t i = 0u; i < run_count; ++i) {
        if (runs[i].len > 0u) {
            memcpy(runs[i].dst, src + pos, (size_t)runs[i].len);
            pos += (size_t)runs[i].len;
        }
    }
    return SC_OK;
}

// ---- SCAD audio bank validation & binary lookup ----

ScStatus sc_scad_validate(const uint8_t *buf, size_t buf_len, ScAudioHeader *out_aud) {
    ScHeader hdr;
    ScStatus st = sc_header_parse(buf, buf_len, SC_MAGIC_SCAD, &hdr);
    if (st != SC_OK) {
        return st;
    }
    size_t payload_sz = (size_t)hdr.payload_size;
    if (payload_sz < sizeof(ScAudioHeader)) {
        return SC_ERR_BAD_SIZE;
    }

    const uint8_t *payload = buf + sizeof(ScHeader);
    ScAudioHeader aud;
    memcpy(&aud, payload, sizeof(aud));

    if (aud.sample_rate < SC_AUDIO_MIN_RATE || aud.sample_rate > SC_AUDIO_MAX_RATE) {
        return SC_ERR_BAD_SIZE;
    }
    if ((aud.data_offset & 3u) != 0u || (size_t)aud.data_offset > payload_sz) {
        return SC_ERR_BAD_SIZE;
    }
    if (!sc_span_ok(sizeof(ScAudioHeader), aud.entry_count, sizeof(ScAudioEntry), (size_t)aud.data_offset)) {
        return SC_ERR_BAD_SIZE;
    }

    const uint8_t *entries = payload + sizeof(ScAudioHeader);
    uint32_t prev_id = 0u;
    for (uint32_t i = 0u; i < aud.entry_count; ++i) {
        ScAudioEntry ent;
        memcpy(&ent, entries + (size_t)i * sizeof(ScAudioEntry), sizeof(ent));
        if (i > 0u && ent.sound_id <= prev_id) {
            return SC_ERR_BAD_ORDER;
        }
        prev_id = ent.sound_id;

        if (ent.channels != 1u && ent.channels != 2u) {
            return SC_ERR_BAD_SIZE;
        }
        if (ent.sample_rate < SC_AUDIO_MIN_RATE || ent.sample_rate > SC_AUDIO_MAX_RATE) {
            return SC_ERR_BAD_SIZE;
        }
        if ((ent.pcm_offset & 3u) != 0u || ent.pcm_offset < aud.data_offset) {
            return SC_ERR_BAD_SIZE;
        }
        if (ent.loop_start > ent.loop_end || ent.loop_end > ent.sample_count) {
            return SC_ERR_BAD_SIZE;
        }
        size_t frame_bytes = (size_t)ent.channels * sizeof(int16_t);
        if (ent.sample_count > (UINT32_MAX / (uint32_t)frame_bytes)) {
            return SC_ERR_BAD_SIZE;
        }
        size_t expected_bytes = (size_t)ent.sample_count * frame_bytes;
        if ((size_t)ent.pcm_size != expected_bytes ||
            !sc_span_ok(ent.pcm_offset, ent.pcm_size, 1u, payload_sz)) {
            return SC_ERR_BAD_SIZE;
        }
    }

    if (out_aud != NULL) {
        *out_aud = aud;
    }
    return SC_OK;
}

ScStatus sc_scad_find(const uint8_t *buf, size_t buf_len, uint32_t sound_id, ScAudioEntry *out_entry) {
    if (out_entry == NULL) {
        return SC_ERR_NULL;
    }

    ScAudioHeader aud;
    ScStatus st = sc_scad_validate(buf, buf_len, &aud);
    if (st != SC_OK) {
        return st;
    }

    const uint8_t *entries = buf + sizeof(ScHeader) + sizeof(ScAudioHeader);
    uint32_t lo = 0u;
    uint32_t hi = aud.entry_count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2u;
        ScAudioEntry ent;
        memcpy(&ent, entries + (size_t)mid * sizeof(ScAudioEntry), sizeof(ent));
        if (ent.sound_id < sound_id) {
            lo = mid + 1u;
        } else if (ent.sound_id > sound_id) {
            hi = mid;
        } else {
            *out_entry = ent;
            return SC_OK;
        }
    }

    return SC_ERR_NOT_FOUND;
}

// ---- SCVD native 3DS ETC1 + PCM16 video stream header validation ----

static int sc_is_pow2_u16(uint16_t v) {
    return (v >= 64u && v <= 512u && (v & (uint16_t)(v - 1u)) == 0u);
}

ScStatus sc_scvd_validate(const uint8_t *hdr_buf, size_t hdr_len, uint64_t file_size, ScScvdHeader *out_hdr) {
    if (hdr_buf == NULL) {
        return SC_ERR_NULL;
    }
    if (hdr_len < sizeof(ScScvdHeader) || file_size < sizeof(ScScvdHeader)) {
        return SC_ERR_TOO_SMALL;
    }

    ScScvdHeader h;
    memcpy(&h, hdr_buf, sizeof(h));

    if (h.magic != SC_MAGIC_SCVD) {
        return SC_ERR_BAD_MAGIC;
    }
    if (h.version != SC_SCVD_VERSION) {
        return SC_ERR_BAD_VERSION;
    }

    uint32_t expect_crc = sc_crc32(hdr_buf, offsetof(ScScvdHeader, crc32));
    if (h.crc32 != expect_crc) {
        return SC_ERR_BAD_CRC;
    }

    if (!sc_is_pow2_u16(h.tex_w) || !sc_is_pow2_u16(h.tex_h)) {
        return SC_ERR_BAD_SIZE;
    }
    if (h.active_w == 0u || h.active_h == 0u ||
        h.active_w > h.tex_w || h.active_h > h.tex_h ||
        (h.active_w & 7u) != 0u || (h.active_h & 7u) != 0u) {
        return SC_ERR_BAD_SIZE;
    }
    if (h.fps_num == 0u || h.fps_den == 0u || h.frame_count == 0u) {
        return SC_ERR_BAD_SIZE;
    }

    uint32_t expect_fb = ((uint32_t)h.tex_w * (uint32_t)h.active_h) / 2u;
    if (h.frame_bytes != expect_fb || (h.video_offset & 3u) != 0u ||
        h.video_offset < sizeof(ScScvdHeader)) {
        return SC_ERR_BAD_SIZE;
    }

    uint64_t video_bytes = (uint64_t)h.frame_count * (uint64_t)h.frame_bytes;
    if ((uint64_t)h.video_offset > file_size || video_bytes > file_size - (uint64_t)h.video_offset) {
        return SC_ERR_BAD_SIZE;
    }

    if (h.audio_bytes > 0u) {
        if (h.audio_format != SC_SCVD_AUDIO_PCM16 ||
            (h.audio_channels != 1u && h.audio_channels != 2u) ||
            h.audio_rate < SC_AUDIO_MIN_RATE || h.audio_rate > SC_AUDIO_MAX_RATE ||
            (h.audio_offset & 3u) != 0u || h.audio_offset < sizeof(ScScvdHeader)) {
            return SC_ERR_BAD_SIZE;
        }
        uint32_t sample_frame = (uint32_t)h.audio_channels * 2u;
        if ((h.audio_bytes % sample_frame) != 0u) {
            return SC_ERR_BAD_SIZE;
        }
        if ((uint64_t)h.audio_offset > file_size ||
            (uint64_t)h.audio_bytes > file_size - (uint64_t)h.audio_offset) {
            return SC_ERR_BAD_SIZE;
        }
        uint64_t v_end = (uint64_t)h.video_offset + video_bytes;
        uint64_t a_end = (uint64_t)h.audio_offset + (uint64_t)h.audio_bytes;
        if (!((uint64_t)h.audio_offset >= v_end || a_end <= (uint64_t)h.video_offset)) {
            return SC_ERR_BAD_SIZE;
        }
    }

    if (out_hdr != NULL) {
        *out_hdr = h;
    }
    return SC_OK;
}
