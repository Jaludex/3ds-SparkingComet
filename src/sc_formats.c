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
