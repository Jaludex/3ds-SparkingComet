#include "sc_formats.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint8_t *build_scpk_blob(const ScPackEntry *entries, uint32_t count, size_t *out_len) {
    size_t payload_sz = sizeof(ScPackHeader) + (size_t)count * sizeof(ScPackEntry);
    size_t total_sz = sizeof(ScHeader) + payload_sz;
    uint8_t *buf = (uint8_t *)calloc(1u, total_sz);
    assert(buf != NULL);

    ScPackHeader pack = {
        .entry_count = count,
        .reserved = { 0u, 0u, 0u },
    };
    memcpy(buf + sizeof(ScHeader), &pack, sizeof(pack));
    if (count > 0u) {
        memcpy(buf + sizeof(ScHeader) + sizeof(pack), entries, (size_t)count * sizeof(ScPackEntry));
    }

    ScHeader hdr = {
        .magic = SC_MAGIC_SCPK,
        .version = SC_FORMAT_VERSION,
        .flags = 0u,
        .payload_size = (uint32_t)payload_sz,
        .crc32 = sc_crc32(buf + sizeof(ScHeader), payload_sz),
    };
    memcpy(buf, &hdr, sizeof(hdr));
    *out_len = total_sz;
    return buf;
}

static void test_in_memory_roundtrip(void) {
    const uint8_t payload[12] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12 };
    uint8_t buf[sizeof(ScHeader) + sizeof(payload)];

    ScHeader hdr = {
        .magic = SC_MAGIC_SCMD,
        .version = SC_FORMAT_VERSION,
        .flags = 0x0005u,
        .payload_size = (uint32_t)sizeof(payload),
        .crc32 = sc_crc32(payload, sizeof(payload)),
    };
    memcpy(buf, &hdr, sizeof(hdr));
    memcpy(buf + sizeof(hdr), payload, sizeof(payload));

    ScHeader out;
    assert(sc_header_parse(buf, sizeof(buf), SC_MAGIC_SCMD, &out) == SC_OK);
    assert(out.magic == SC_MAGIC_SCMD);
    assert(out.version == SC_FORMAT_VERSION);
    assert(out.flags == 0x0005u);
    assert(out.payload_size == sizeof(payload));

    // Corrupt a payload byte -> CRC failure.
    buf[sizeof(ScHeader) + 3] ^= 0xFFu;
    assert(sc_header_parse(buf, sizeof(buf), SC_MAGIC_SCMD, &out) == SC_ERR_BAD_CRC);
    buf[sizeof(ScHeader) + 3] ^= 0xFFu;

    // Wrong magic -> magic failure.
    assert(sc_header_parse(buf, sizeof(buf), SC_MAGIC_SCST, &out) == SC_ERR_BAD_MAGIC);

    // Truncated buffer -> size failure.
    assert(sc_header_parse(buf, sizeof(buf) - 1u, SC_MAGIC_SCMD, &out) == SC_ERR_BAD_SIZE);
    assert(sc_header_parse(buf, 8u, SC_MAGIC_SCMD, &out) == SC_ERR_TOO_SMALL);
}

static void test_scpk_validate_and_find(void) {
    static const ScPackEntry sorted_entries[3] = {
        { 0x0002u, 0u, 100u, SC_KIND_RAW, 0u },
        { 0x0171u, 0u, 200u, SC_KIND_PAK, 25u },
        { 0x0590u, 0u, 300u, SC_KIND_BPE, 0u },
    };

    size_t len = 0u;
    uint8_t *blob = build_scpk_blob(sorted_entries, 3u, &len);
    ScPackHeader pack;
    ScPackEntry found;

    assert(sc_pack_validate(blob, len, &pack) == SC_OK);
    assert(pack.entry_count == 3u);

    assert(sc_pack_find(blob, len, 0x0171u, &found) == SC_OK);
    assert(found.size == 200u && found.kind == SC_KIND_PAK && found.flags == 25u);
    assert(sc_pack_find(blob, len, 0x0590u, &found) == SC_OK);
    assert(found.kind == SC_KIND_BPE);
    assert(sc_pack_find(blob, len, 0x9999u, &found) == SC_ERR_NOT_FOUND);

    // Corrupt a payload byte -> CRC rejection.
    blob[sizeof(ScHeader) + sizeof(ScPackHeader)] ^= 0x01u;
    assert(sc_pack_validate(blob, len, &pack) == SC_ERR_BAD_CRC);
    free(blob);

    // Unsorted entries -> SC_ERR_BAD_ORDER.
    static const ScPackEntry unsorted_entries[2] = {
        { 0x0590u, 0u, 300u, SC_KIND_PAK, 0u },
        { 0x0171u, 0u, 200u, SC_KIND_PAK, 0u },
    };
    blob = build_scpk_blob(unsorted_entries, 2u, &len);
    assert(sc_pack_validate(blob, len, &pack) == SC_ERR_BAD_ORDER);
    free(blob);

    // Mismatched entry_count in ScPackHeader -> SC_ERR_BAD_SIZE.
    blob = build_scpk_blob(sorted_entries, 3u, &len);
    ScPackHeader bad_pack = { .entry_count = 4u, .reserved = { 0u, 0u, 0u } };
    memcpy(blob + sizeof(ScHeader), &bad_pack, sizeof(bad_pack));
    ScHeader hdr;
    memcpy(&hdr, blob, sizeof(hdr));
    hdr.crc32 = sc_crc32(blob + sizeof(ScHeader), hdr.payload_size);
    memcpy(blob, &hdr, sizeof(hdr));
    assert(sc_pack_validate(blob, len, &pack) == SC_ERR_BAD_SIZE);
    free(blob);
}

static void test_scdb_roundtrip_and_errors(void) {
    static const uint8_t part0[8] = { 'S', 'P', 'A', 'R', 'K', 'I', 'N', 'G' };
    static const uint8_t part1[6] = { 'C', 'O', 'M', 'E', 'T', '!' };
    const uint64_t hash = 0x123456789ABCDEF0ull;

    uint8_t payload[sizeof(ScDbHeader) + sizeof(part0) + sizeof(part1)];
    ScDbHeader db = {
        .run_count = 2u,
        .data_bytes = (uint32_t)(sizeof(part0) + sizeof(part1)),
        .manifest_hash = hash,
    };
    memcpy(payload, &db, sizeof(db));
    memcpy(payload + sizeof(db), part0, sizeof(part0));
    memcpy(payload + sizeof(db) + sizeof(part0), part1, sizeof(part1));

    uint8_t blob[sizeof(ScHeader) + sizeof(payload)];
    ScHeader hdr = {
        .magic = SC_MAGIC_SCDB,
        .version = SC_FORMAT_VERSION,
        .flags = 0u,
        .payload_size = (uint32_t)sizeof(payload),
        .crc32 = sc_crc32(payload, sizeof(payload)),
    };
    memcpy(blob, &hdr, sizeof(hdr));
    memcpy(blob + sizeof(hdr), payload, sizeof(payload));

    uint8_t dst0[8] = { 0 };
    uint8_t dst1[6] = { 0 };
    ScDataRun runs[2] = {
        { dst0, 0x100u, (uint32_t)sizeof(dst0) },
        { dst1, 0x200u, (uint32_t)sizeof(dst1) },
    };

    ScDbHeader out_db;
    assert(sc_scdb_validate(blob, sizeof(blob), &out_db) == SC_OK);
    assert(out_db.run_count == 2u && out_db.data_bytes == 14u && out_db.manifest_hash == hash);

    assert(sc_scdb_apply_runs(blob, sizeof(blob), runs, 2u, hash) == SC_OK);
    assert(memcmp(dst0, part0, sizeof(part0)) == 0);
    assert(memcmp(dst1, part1, sizeof(part1)) == 0);

    // Wrong manifest hash -> SC_ERR_BAD_CRC.
    assert(sc_scdb_apply_runs(blob, sizeof(blob), runs, 2u, hash ^ 1ull) == SC_ERR_BAD_CRC);
    // Mismatched run count -> SC_ERR_BAD_SIZE.
    assert(sc_scdb_apply_runs(blob, sizeof(blob), runs, 1u, hash) == SC_ERR_BAD_SIZE);
    // Mismatched total run length -> SC_ERR_BAD_SIZE.
    ScDataRun bad_runs[2] = {
        { dst0, 0x100u, 7u },
        { dst1, 0x200u, 6u },
    };
    assert(sc_scdb_apply_runs(blob, sizeof(blob), bad_runs, 2u, hash) == SC_ERR_BAD_SIZE);
    // Truncated buffer -> SC_ERR_BAD_SIZE.
    assert(sc_scdb_validate(blob, sizeof(blob) - 1u, &out_db) == SC_ERR_BAD_SIZE);
}

static void test_scad_roundtrip_and_errors(void) {
    static const int16_t pcm0[4] = { 0, 12000, -12000, 4000 };     // 4 mono samples = 8 B
    static const int16_t pcm1[4] = { 100, -100, 200, -200 };       // 2 stereo frames = 8 B

    const uint32_t data_ofs = (uint32_t)(sizeof(ScAudioHeader) + 2u * sizeof(ScAudioEntry));
    const size_t payload_sz = (size_t)data_ofs + sizeof(pcm0) + sizeof(pcm1);
    uint8_t *blob = (uint8_t *)calloc(1u, sizeof(ScHeader) + payload_sz);
    assert(blob != NULL);

    uint8_t *payload = blob + sizeof(ScHeader);
    ScAudioHeader aud = {
        .entry_count = 2u,
        .sample_rate = SC_AUDIO_DEFAULT_RATE,
        .data_offset = data_ofs,
        .reserved = 0u,
    };
    ScAudioEntry ents[2] = {
        { 10u, data_ofs, sizeof(pcm0), 4u, 0u, 4u, 1u, SC_AUDIO_FLAG_LOOP, SC_AUDIO_DEFAULT_RATE },
        { 25u, data_ofs + (uint32_t)sizeof(pcm0), sizeof(pcm1), 2u, 0u, 2u, 2u, SC_AUDIO_FLAG_STREAM, SC_AUDIO_DEFAULT_RATE },
    };
    memcpy(payload, &aud, sizeof(aud));
    memcpy(payload + sizeof(aud), ents, sizeof(ents));
    memcpy(payload + data_ofs, pcm0, sizeof(pcm0));
    memcpy(payload + data_ofs + sizeof(pcm0), pcm1, sizeof(pcm1));

    ScHeader hdr = {
        .magic = SC_MAGIC_SCAD,
        .version = SC_FORMAT_VERSION,
        .flags = 0u,
        .payload_size = (uint32_t)payload_sz,
        .crc32 = sc_crc32(payload, payload_sz),
    };
    memcpy(blob, &hdr, sizeof(hdr));

    ScAudioHeader out_aud;
    ScAudioEntry found;
    assert(sc_scad_validate(blob, sizeof(ScHeader) + payload_sz, &out_aud) == SC_OK);
    assert(out_aud.entry_count == 2u && out_aud.sample_rate == SC_AUDIO_DEFAULT_RATE);
    assert(sc_scad_find(blob, sizeof(ScHeader) + payload_sz, 25u, &found) == SC_OK);
    assert(found.channels == 2u && found.sample_count == 2u && (found.flags & SC_AUDIO_FLAG_STREAM));
    assert(sc_scad_find(blob, sizeof(ScHeader) + payload_sz, 99u, &found) == SC_ERR_NOT_FOUND);

    // Unsorted IDs -> SC_ERR_BAD_ORDER.
    ents[1].sound_id = 5u;
    memcpy(payload + sizeof(aud), ents, sizeof(ents));
    hdr.crc32 = sc_crc32(payload, payload_sz);
    memcpy(blob, &hdr, sizeof(hdr));
    assert(sc_scad_validate(blob, sizeof(ScHeader) + payload_sz, &out_aud) == SC_ERR_BAD_ORDER);

    // Invalid channels -> SC_ERR_BAD_SIZE.
    ents[1].sound_id = 25u;
    ents[1].channels = 3u;
    memcpy(payload + sizeof(aud), ents, sizeof(ents));
    hdr.crc32 = sc_crc32(payload, payload_sz);
    memcpy(blob, &hdr, sizeof(hdr));
    assert(sc_scad_validate(blob, sizeof(ScHeader) + payload_sz, &out_aud) == SC_ERR_BAD_SIZE);

    free(blob);
}

static void test_scvd_roundtrip_and_errors(void) {
    ScScvdHeader h;
    memset(&h, 0, sizeof(h));
    h.magic = SC_MAGIC_SCVD;
    h.version = SC_SCVD_VERSION;
    h.tex_w = 256u;
    h.tex_h = 256u;
    h.active_w = 256u;
    h.active_h = 240u;
    h.fps_num = 20u;
    h.fps_den = 1u;
    h.frame_count = 10u;
    h.frame_bytes = 256u * 256u / 2u;
    h.video_offset = 4096u;
    h.audio_offset = 4096u + 10u * h.frame_bytes;
    h.audio_bytes = 44100u;
    h.audio_rate = 22050u;
    h.audio_channels = 1u;
    h.audio_format = SC_SCVD_AUDIO_PCM16;
    h.flags = SC_SCVD_FLAG_VFLIP;
    h.crc32 = sc_crc32((const uint8_t *)&h, offsetof(ScScvdHeader, crc32));

    uint64_t total_sz = (uint64_t)h.audio_offset + h.audio_bytes;
    ScScvdHeader out;
    assert(sc_scvd_validate((const uint8_t *)&h, sizeof(h), total_sz, &out) == SC_OK);
    assert(out.frame_count == 10u && out.audio_rate == 22050u);

    // Truncated file -> SC_ERR_BAD_SIZE.
    assert(sc_scvd_validate((const uint8_t *)&h, sizeof(h), total_sz - 1u, &out) == SC_ERR_BAD_SIZE);

    // Corrupted byte -> SC_ERR_BAD_CRC.
    ScScvdHeader bad = h;
    bad.fps_num = 24u;
    assert(sc_scvd_validate((const uint8_t *)&bad, sizeof(bad), total_sz, &out) == SC_ERR_BAD_CRC);

    // Bad magic / version.
    bad = h;
    bad.magic = SC_MAGIC_SCAD;
    assert(sc_scvd_validate((const uint8_t *)&bad, sizeof(bad), total_sz, &out) == SC_ERR_BAD_MAGIC);
    bad = h;
    bad.version = 99u;
    assert(sc_scvd_validate((const uint8_t *)&bad, sizeof(bad), total_sz, &out) == SC_ERR_BAD_VERSION);

    // Non-pow2 tex_w -> SC_ERR_BAD_SIZE.
    bad = h;
    bad.tex_w = 300u;
    bad.crc32 = sc_crc32((const uint8_t *)&bad, offsetof(ScScvdHeader, crc32));
    assert(sc_scvd_validate((const uint8_t *)&bad, sizeof(bad), total_sz, &out) == SC_ERR_BAD_SIZE);

    // Overlapping audio/video -> SC_ERR_BAD_SIZE.
    bad = h;
    bad.audio_offset = 4096u + h.frame_bytes;
    bad.crc32 = sc_crc32((const uint8_t *)&bad, offsetof(ScScvdHeader, crc32));
    assert(sc_scvd_validate((const uint8_t *)&bad, sizeof(bad), total_sz, &out) == SC_ERR_BAD_SIZE);

    // Invalid channels -> SC_ERR_BAD_SIZE.
    bad = h;
    bad.audio_channels = 3u;
    bad.crc32 = sc_crc32((const uint8_t *)&bad, offsetof(ScScvdHeader, crc32));
    assert(sc_scvd_validate((const uint8_t *)&bad, sizeof(bad), total_sz, &out) == SC_ERR_BAD_SIZE);
}

static uint8_t *read_whole_file(const char *path, size_t *out_len) {
    FILE *fp = fopen(path, "rb");
    if (fp == NULL) {
        fprintf(stderr, "Failed to open %s\n", path);
        return NULL;
    }
    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return NULL;
    }
    long sz = ftell(fp);
    if (sz <= 0 || fseek(fp, 0, SEEK_SET) != 0) {
        fclose(fp);
        return NULL;
    }

    uint8_t *buf = (uint8_t *)malloc((size_t)sz);
    if (buf == NULL) {
        fclose(fp);
        return NULL;
    }
    size_t nread = fread(buf, 1, (size_t)sz, fp);
    fclose(fp);
    if (nread != (size_t)sz) {
        free(buf);
        return NULL;
    }
    *out_len = nread;
    return buf;
}

static int verify_file(const char *path, uint32_t expected_magic) {
    size_t nread = 0u;
    uint8_t *buf = read_whole_file(path, &nread);
    if (buf == NULL) {
        return 1;
    }

    ScHeader hdr;
    ScStatus st = sc_header_parse(buf, nread, expected_magic, &hdr);
    free(buf);
    if (st != SC_OK) {
        fprintf(stderr, "sc_header_parse failed with status %d\n", (int)st);
        return 1;
    }
    return 0;
}

static int verify_scpk_lookup(const char *path, const char *id_str) {
    size_t nread = 0u;
    uint8_t *buf = read_whole_file(path, &nread);
    if (buf == NULL) {
        return 1;
    }

    char *endptr = NULL;
    unsigned long target_id = strtoul(id_str, &endptr, 0);
    if (endptr == id_str || *endptr != '\0') {
        free(buf);
        fprintf(stderr, "Invalid file_id argument: %s\n", id_str);
        return 2;
    }

    ScPackEntry entry;
    ScStatus st = sc_pack_find(buf, nread, (uint32_t)target_id, &entry);
    free(buf);
    if (st != SC_OK) {
        fprintf(stderr, "sc_pack_find(0x%lx) failed with status %d\n", target_id, (int)st);
        return 1;
    }
    printf("FOUND id=0x%lx size=%u kind=%u flags=%u\n",
           target_id, entry.size, (unsigned)entry.kind, (unsigned)entry.flags);
    return 0;
}

static int verify_cooked_asset(const char *mode, const char *path) {
    size_t nread = 0u;
    uint8_t *buf = read_whole_file(path, &nread);
    if (buf == NULL) {
        return 1;
    }

    ScStatus st = SC_ERR_NULL;
    if (strcmp(mode, "--sctx") == 0) {
        ScTexHeader tex;
        st = sc_tex_validate(buf, nread, &tex);
        if (st == SC_OK) {
            printf("SCTX OK count=%u\n", tex.tex_count);
        }
    } else if (strcmp(mode, "--scmd") == 0) {
        ScFighterHeader f;
        st = sc_fighter_validate(buf, nread, &f);
        if (st == SC_OK) {
            printf("SCMD OK bones=%u parts=%u verts=%u indices=%u\n",
                   f.bone_count, f.part_count, f.vertex_count, f.index_count);
        }
    } else if (strcmp(mode, "--scst") == 0) {
        ScStageHeader s;
        st = sc_stage_validate(buf, nread, &s);
        if (st == SC_OK) {
            printf("SCST OK groups=%u meshes=%u verts=%u indices=%u\n",
                   s.group_count, s.mesh_count, s.vertex_count, s.index_count);
        }
    } else if (strcmp(mode, "--scdb") == 0) {
        ScDbHeader db;
        st = sc_scdb_validate(buf, nread, &db);
        if (st == SC_OK) {
            printf("SCDB OK runs=%u bytes=%u hash=0x%016llx\n",
                   db.run_count, db.data_bytes, (unsigned long long)db.manifest_hash);
        }
    } else if (strcmp(mode, "--scad") == 0) {
        ScAudioHeader aud;
        st = sc_scad_validate(buf, nread, &aud);
        if (st == SC_OK) {
            printf("SCAD OK count=%u rate=%u\n", aud.entry_count, aud.sample_rate);
        }
    } else if (strcmp(mode, "--scvd") == 0) {
        ScScvdHeader vid;
        st = sc_scvd_validate(buf, nread, (uint64_t)nread, &vid);
        if (st == SC_OK) {
            printf("SCVD OK frames=%u %ux%u fps=%u/%u audio=%u\n",
                   vid.frame_count, (unsigned)vid.active_w, (unsigned)vid.active_h,
                   (unsigned)vid.fps_num, (unsigned)vid.fps_den, vid.audio_bytes);
        }
    } else {
        free(buf);
        return 2;
    }

    free(buf);
    if (st != SC_OK) {
        fprintf(stderr, "%s failed with status %d\n", mode, (int)st);
        return 1;
    }
    return 0;
}

int main(int argc, char **argv) {
    if (argc == 4 && strcmp(argv[1], "--scpk") == 0) {
        return verify_scpk_lookup(argv[2], argv[3]);
    }
    if (argc == 3 &&
        (strcmp(argv[1], "--sctx") == 0 || strcmp(argv[1], "--scmd") == 0 ||
         strcmp(argv[1], "--scst") == 0 || strcmp(argv[1], "--scdb") == 0 ||
         strcmp(argv[1], "--scad") == 0 || strcmp(argv[1], "--scvd") == 0)) {
        return verify_cooked_asset(argv[1], argv[2]);
    }
    if (argc == 3) {
        if (strlen(argv[2]) != 4) {
            fprintf(stderr, "Expected 4-char magic argument\n");
            return 2;
        }
        uint32_t magic = SC_MAKE_MAGIC(argv[2][0], argv[2][1], argv[2][2], argv[2][3]);
        return verify_file(argv[1], magic);
    }

    test_in_memory_roundtrip();
    test_scpk_validate_and_find();
    test_scdb_roundtrip_and_errors();
    test_scad_roundtrip_and_errors();
    test_scvd_roundtrip_and_errors();
    printf("test_formats: PASS\n");
    return 0;
}
