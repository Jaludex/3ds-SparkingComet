#ifndef SC_FORMATS_H
#define SC_FORMATS_H

#include <stddef.h>
#include <stdint.h>

/*
 * Shared binary contract between the offline Python cooker and ARMv6K / host C loaders.
 * Rules: little-endian, natural 4-byte alignment, explicit padding, NEVER __attribute__((packed)).
 */

#define SC_FORMAT_VERSION 1u

#define SC_MAKE_MAGIC(a, b, c, d) \
    ((uint32_t)(a) | ((uint32_t)(b) << 8) | ((uint32_t)(c) << 16) | ((uint32_t)(d) << 24))

#define SC_MAGIC_SCDB SC_MAKE_MAGIC('S', 'C', 'D', 'B') /* SLUS_216.78 relocated data tables */
#define SC_MAGIC_SCPK SC_MAKE_MAGIC('S', 'C', 'P', 'K') /* Global file_id asset index */
#define SC_MAGIC_SCMD SC_MAKE_MAGIC('S', 'C', 'M', 'D') /* Cooked fighter meshes + seams */
#define SC_MAGIC_SCST SC_MAKE_MAGIC('S', 'C', 'S', 'T') /* Cooked stage geometry */
#define SC_MAGIC_SCTX SC_MAKE_MAGIC('S', 'C', 'T', 'X') /* Cooked PICA200 ETC1/RGBA textures */
#define SC_MAGIC_SCAD SC_MAKE_MAGIC('S', 'C', 'A', 'D') /* Cooked ndsp PCM16 audio */

typedef enum ScStatus {
    SC_OK = 0,
    SC_ERR_NULL = 1,
    SC_ERR_TOO_SMALL = 2,
    SC_ERR_BAD_MAGIC = 3,
    SC_ERR_BAD_VERSION = 4,
    SC_ERR_BAD_SIZE = 5,
    SC_ERR_BAD_CRC = 6,
    SC_ERR_BAD_ORDER = 7,
    SC_ERR_NOT_FOUND = 8
} ScStatus;

typedef enum ScPackKind {
    SC_KIND_RAW = 0,
    SC_KIND_PAK = 1,
    SC_KIND_BPE = 2
} ScPackKind;

typedef struct ScHeader {
    uint32_t magic;
    uint16_t version;
    uint16_t flags;
    uint32_t payload_size;
    uint32_t crc32;
} ScHeader;

typedef struct ScPackHeader {
    uint32_t entry_count;
    uint32_t reserved[3];
} ScPackHeader;

typedef struct ScPackEntry {
    uint32_t file_id;
    uint32_t offset;
    uint32_t size;
    uint16_t kind;
    uint16_t flags;
} ScPackEntry;

_Static_assert(sizeof(ScHeader) == 16u, "ScHeader must be exactly 16 bytes");
_Static_assert(offsetof(ScHeader, magic) == 0u, "ScHeader.magic offset mismatch");
_Static_assert(offsetof(ScHeader, version) == 4u, "ScHeader.version offset mismatch");
_Static_assert(offsetof(ScHeader, flags) == 6u, "ScHeader.flags offset mismatch");
_Static_assert(offsetof(ScHeader, payload_size) == 8u, "ScHeader.payload_size offset mismatch");
_Static_assert(offsetof(ScHeader, crc32) == 12u, "ScHeader.crc32 offset mismatch");

_Static_assert(sizeof(ScPackHeader) == 16u, "ScPackHeader must be exactly 16 bytes");
_Static_assert(offsetof(ScPackHeader, entry_count) == 0u, "ScPackHeader.entry_count offset mismatch");
_Static_assert(offsetof(ScPackHeader, reserved) == 4u, "ScPackHeader.reserved offset mismatch");

_Static_assert(sizeof(ScPackEntry) == 16u, "ScPackEntry must be exactly 16 bytes");
_Static_assert(offsetof(ScPackEntry, file_id) == 0u, "ScPackEntry.file_id offset mismatch");
_Static_assert(offsetof(ScPackEntry, offset) == 4u, "ScPackEntry.offset offset mismatch");
_Static_assert(offsetof(ScPackEntry, size) == 8u, "ScPackEntry.size offset mismatch");
_Static_assert(offsetof(ScPackEntry, kind) == 12u, "ScPackEntry.kind offset mismatch");
_Static_assert(offsetof(ScPackEntry, flags) == 14u, "ScPackEntry.flags offset mismatch");

uint32_t sc_crc32(const uint8_t *data, size_t len);
ScStatus sc_header_parse(const uint8_t *buf, size_t buf_len, uint32_t expected_magic, ScHeader *out_hdr);
ScStatus sc_pack_validate(const uint8_t *buf, size_t buf_len, ScPackHeader *out_pack);
ScStatus sc_pack_find(const uint8_t *buf, size_t buf_len, uint32_t file_id, ScPackEntry *out_entry);

#endif /* SC_FORMATS_H */
