#include "sc_formats.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

static int verify_file(const char *path, uint32_t expected_magic) {
    FILE *fp = fopen(path, "rb");
    if (fp == NULL) {
        fprintf(stderr, "Failed to open %s\n", path);
        return 1;
    }
    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return 1;
    }
    long sz = ftell(fp);
    if (sz <= 0 || fseek(fp, 0, SEEK_SET) != 0) {
        fclose(fp);
        return 1;
    }

    uint8_t *buf = (uint8_t *)malloc((size_t)sz);
    if (buf == NULL) {
        fclose(fp);
        return 1;
    }
    size_t nread = fread(buf, 1, (size_t)sz, fp);
    fclose(fp);

    ScHeader hdr;
    ScStatus st = sc_header_parse(buf, nread, expected_magic, &hdr);
    free(buf);
    if (st != SC_OK) {
        fprintf(stderr, "sc_header_parse failed with status %d\n", (int)st);
        return 1;
    }
    return 0;
}

int main(int argc, char **argv) {
    if (argc == 3) {
        if (strlen(argv[2]) != 4) {
            fprintf(stderr, "Expected 4-char magic argument\n");
            return 2;
        }
        uint32_t magic = SC_MAKE_MAGIC(argv[2][0], argv[2][1], argv[2][2], argv[2][3]);
        return verify_file(argv[1], magic);
    }

    test_in_memory_roundtrip();
    printf("test_formats: PASS\n");
    return 0;
}
