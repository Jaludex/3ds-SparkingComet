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
