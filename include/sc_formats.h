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
#define SC_MAGIC_SCVD SC_MAKE_MAGIC('S', 'C', 'V', 'D') /* Cooked PICA200 ETC1 + PCM16 video stream */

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

typedef enum ScGpuTexFmt {
    SC_TEX_ETC1 = 0,
    SC_TEX_ETC1A4 = 1,
    SC_TEX_RGBA4444 = 2,
    SC_TEX_RGBA5551 = 3,
    SC_TEX_RGBA8 = 4
} ScGpuTexFmt;

typedef enum ScStageLayer {
    SC_LAYER_SKY = 0,
    SC_LAYER_OPAQUE = 1,
    SC_LAYER_ALPHATEST = 2,
    SC_LAYER_BLEND = 3
} ScStageLayer;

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

typedef struct ScTexHeader {
    uint32_t tex_count;
    uint32_t reserved[3];
} ScTexHeader;

typedef struct ScTexEntry {
    uint16_t src_index;
    uint16_t width;
    uint16_t height;
    uint16_t fmt;
    uint32_t data_offset;
    uint32_t data_size;
    uint32_t flags; /* bit 0: has_alpha */
    uint32_t reserved;
} ScTexEntry;

typedef struct ScFighterHeader {
    uint32_t bone_count;
    uint32_t part_count;
    uint32_t vertex_count;
    uint32_t index_count;
    uint32_t bones_offset;
    uint32_t parts_offset;
    uint32_t verts_offset;
    uint32_t indices_offset;
} ScFighterHeader;

typedef struct ScFighterBone {
    int16_t node_id;
    int16_t parent_id;
    uint16_t pop;
    uint16_t flags;
    float ofs_a[4];
    float ofs_b[4];
    uint32_t reserved[2];
} ScFighterBone;

typedef struct ScFighterPart {
    uint16_t bone_index;
    uint16_t tex_index;
    uint16_t flags;
    uint16_t _pad;
    uint32_t index_offset;
    uint32_t index_count;
    uint32_t vertex_base;
    uint32_t reserved;
} ScFighterPart;

typedef struct ScFighterVertex {
    float px, py, pz;
    float u, v;
    int8_t nx, ny, nz;
    uint8_t weight_a;
} ScFighterVertex;

#define SC_STG_FLAG_DESTRUCT_TAGS (1u << 0) /* ScHeader.flags: ScStageMesh.flags carries obj_idx tags */

typedef struct ScStageHeader {
    uint32_t group_count;
    uint32_t mesh_count;
    uint32_t vertex_count;
    uint32_t index_count;
    uint32_t meshes_offset;
    uint32_t verts_offset;
    uint32_t indices_offset;
    uint32_t reserved;
} ScStageHeader;

typedef struct ScStageMesh {
    uint16_t group_id;
    uint16_t tex_index;
    uint16_t layer;
    uint16_t flags;        /* 0 = static; nonzero = ((obj_idx + 1) << 1) | is_broken */
    uint32_t index_offset;
    uint32_t index_count;
    uint32_t vertex_base;
    uint32_t reserved;
} ScStageMesh;

typedef struct ScStageVertex {
    float px, py, pz;
    float u, v;
    uint8_t r, g, b, a;
} ScStageVertex;

typedef struct ScDbHeader {
    uint32_t run_count;
    uint32_t data_bytes;
    uint64_t manifest_hash;
} ScDbHeader;

typedef struct ScDataRun {
    uint8_t *dst;
    uint32_t src_off;
    uint32_t len;
} ScDataRun;

#define SC_AUDIO_DEFAULT_RATE 22050u
#define SC_AUDIO_MIN_RATE     8000u
#define SC_AUDIO_MAX_RATE     48000u
#define SC_AUDIO_FLAG_LOOP    (1u << 0)
#define SC_AUDIO_FLAG_STREAM  (1u << 1)

typedef struct ScAudioHeader {
    uint32_t entry_count;
    uint32_t sample_rate;  /* Default bank rate (typically 22050 Hz PCM16) */
    uint32_t data_offset;  /* Payload-relative offset to PCM16 section (4-byte aligned) */
    uint32_t reserved;
} ScAudioHeader;

typedef struct ScAudioEntry {
    uint32_t sound_id;     /* Sorted strictly ascending for binary lookup */
    uint32_t pcm_offset;   /* Payload-relative byte offset (4-byte aligned) */
    uint32_t pcm_size;     /* Byte length of interleaved signed PCM16 samples */
    uint32_t sample_count; /* Sample frames per channel */
    uint32_t loop_start;   /* Loop start frame (<= loop_end) */
    uint32_t loop_end;     /* Loop end frame (<= sample_count) */
    uint16_t channels;     /* 1 = mono, 2 = stereo */
    uint16_t flags;        /* SC_AUDIO_FLAG_* */
    uint32_t sample_rate;  /* Per-entry rate (Hz) */
} ScAudioEntry;

#define SC_SCVD_VERSION      1u
#define SC_SCVD_AUDIO_NONE   0u
#define SC_SCVD_AUDIO_PCM16  2u
#define SC_SCVD_FLAG_VFLIP   (1u << 0) /* Texels are stored bottom-up (tex3ds PICA200 default) */

typedef struct ScScvdHeader {
    uint32_t magic;          /* SC_MAGIC_SCVD */
    uint32_t version;        /* SC_SCVD_VERSION */
    uint16_t tex_w;          /* Power-of-two PICA200 texture width (e.g. 256) */
    uint16_t tex_h;          /* Power-of-two PICA200 texture height (e.g. 256) */
    uint16_t active_w;       /* Active pixel width (<= tex_w, multiple of 8) */
    uint16_t active_h;       /* Active pixel height (<= tex_h, multiple of 8) */
    uint16_t fps_num;        /* Frame rate numerator (e.g. 20) */
    uint16_t fps_den;        /* Frame rate denominator (e.g. 1) */
    uint32_t frame_count;    /* Total video frames */
    uint32_t frame_bytes;    /* Bytes per frame: tex_w * tex_h / 2 (full ETC1 4bpp texture) */
    uint32_t video_offset;   /* File offset to first ETC1 frame (4-byte aligned) */
    uint32_t audio_offset;   /* File offset to PCM16 audio stream (4-byte aligned) */
    uint32_t audio_bytes;    /* Total PCM16 audio bytes (0 = silent) */
    uint32_t audio_rate;     /* Audio sample rate in Hz (e.g. 22050) */
    uint16_t audio_channels; /* 1 = mono, 2 = stereo */
    uint16_t audio_format;   /* SC_SCVD_AUDIO_* */
    uint32_t flags;          /* SC_SCVD_FLAG_* */
    uint32_t crc32;          /* CRC32 of header bytes [0 .. offsetof(crc32)) */
} ScScvdHeader;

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

_Static_assert(sizeof(ScTexHeader) == 16u, "ScTexHeader must be exactly 16 bytes");
_Static_assert(sizeof(ScTexEntry) == 24u, "ScTexEntry must be exactly 24 bytes");
_Static_assert(offsetof(ScTexEntry, data_offset) == 8u, "ScTexEntry.data_offset offset mismatch");
_Static_assert(offsetof(ScTexEntry, data_size) == 12u, "ScTexEntry.data_size offset mismatch");

_Static_assert(sizeof(ScFighterHeader) == 32u, "ScFighterHeader must be exactly 32 bytes");
_Static_assert(sizeof(ScFighterBone) == 48u, "ScFighterBone must be exactly 48 bytes");
_Static_assert(offsetof(ScFighterBone, ofs_a) == 8u, "ScFighterBone.ofs_a offset mismatch");
_Static_assert(offsetof(ScFighterBone, ofs_b) == 24u, "ScFighterBone.ofs_b offset mismatch");
_Static_assert(sizeof(ScFighterPart) == 24u, "ScFighterPart must be exactly 24 bytes");
_Static_assert(offsetof(ScFighterPart, index_offset) == 8u, "ScFighterPart.index_offset offset mismatch");
_Static_assert(sizeof(ScFighterVertex) == 24u, "ScFighterVertex must be exactly 24 bytes");
_Static_assert(offsetof(ScFighterVertex, u) == 12u, "ScFighterVertex.u offset mismatch");
_Static_assert(offsetof(ScFighterVertex, nx) == 20u, "ScFighterVertex.nx offset mismatch");
_Static_assert(offsetof(ScFighterVertex, weight_a) == 23u, "ScFighterVertex.weight_a offset mismatch");

_Static_assert(sizeof(ScStageHeader) == 32u, "ScStageHeader must be exactly 32 bytes");
_Static_assert(sizeof(ScStageMesh) == 24u, "ScStageMesh must be exactly 24 bytes");
_Static_assert(offsetof(ScStageMesh, index_offset) == 8u, "ScStageMesh.index_offset offset mismatch");
_Static_assert(sizeof(ScStageVertex) == 24u, "ScStageVertex must be exactly 24 bytes");
_Static_assert(offsetof(ScStageVertex, u) == 12u, "ScStageVertex.u offset mismatch");
_Static_assert(offsetof(ScStageVertex, r) == 20u, "ScStageVertex.r offset mismatch");

_Static_assert(sizeof(ScDbHeader) == 16u, "ScDbHeader must be exactly 16 bytes");
_Static_assert(offsetof(ScDbHeader, manifest_hash) == 8u, "ScDbHeader.manifest_hash offset mismatch");

_Static_assert(sizeof(ScAudioHeader) == 16u, "ScAudioHeader must be exactly 16 bytes");
_Static_assert(offsetof(ScAudioHeader, data_offset) == 8u, "ScAudioHeader.data_offset offset mismatch");
_Static_assert(sizeof(ScAudioEntry) == 32u, "ScAudioEntry must be exactly 32 bytes");
_Static_assert(offsetof(ScAudioEntry, pcm_offset) == 4u, "ScAudioEntry.pcm_offset offset mismatch");
_Static_assert(offsetof(ScAudioEntry, channels) == 24u, "ScAudioEntry.channels offset mismatch");
_Static_assert(offsetof(ScAudioEntry, sample_rate) == 28u, "ScAudioEntry.sample_rate offset mismatch");

_Static_assert(sizeof(ScScvdHeader) == 56u, "ScScvdHeader must be exactly 56 bytes");
_Static_assert(offsetof(ScScvdHeader, tex_w) == 8u, "ScScvdHeader.tex_w offset mismatch");
_Static_assert(offsetof(ScScvdHeader, frame_count) == 20u, "ScScvdHeader.frame_count offset mismatch");
_Static_assert(offsetof(ScScvdHeader, video_offset) == 28u, "ScScvdHeader.video_offset offset mismatch");
_Static_assert(offsetof(ScScvdHeader, audio_offset) == 32u, "ScScvdHeader.audio_offset offset mismatch");
_Static_assert(offsetof(ScScvdHeader, flags) == 48u, "ScScvdHeader.flags offset mismatch");
_Static_assert(offsetof(ScScvdHeader, crc32) == 52u, "ScScvdHeader.crc32 offset mismatch");

uint32_t sc_crc32(const uint8_t *data, size_t len);
ScStatus sc_header_parse(const uint8_t *buf, size_t buf_len, uint32_t expected_magic, ScHeader *out_hdr);
ScStatus sc_pack_validate(const uint8_t *buf, size_t buf_len, ScPackHeader *out_pack);
ScStatus sc_pack_find(const uint8_t *buf, size_t buf_len, uint32_t file_id, ScPackEntry *out_entry);
ScStatus sc_tex_validate(const uint8_t *buf, size_t buf_len, ScTexHeader *out_tex);
ScStatus sc_fighter_validate(const uint8_t *buf, size_t buf_len, ScFighterHeader *out_f);
ScStatus sc_stage_validate(const uint8_t *buf, size_t buf_len, ScStageHeader *out_s);
ScStatus sc_scdb_validate(const uint8_t *buf, size_t buf_len, ScDbHeader *out_db);
ScStatus sc_scdb_apply_runs(const uint8_t *buf, size_t buf_len,
                            const ScDataRun *runs, uint32_t run_count,
                            uint64_t expected_manifest_hash);
ScStatus sc_scad_validate(const uint8_t *buf, size_t buf_len, ScAudioHeader *out_aud);
ScStatus sc_scad_find(const uint8_t *buf, size_t buf_len, uint32_t sound_id, ScAudioEntry *out_entry);
ScStatus sc_scvd_validate(const uint8_t *hdr_buf, size_t hdr_len, uint64_t file_size, ScScvdHeader *out_hdr);

#endif /* SC_FORMATS_H */
