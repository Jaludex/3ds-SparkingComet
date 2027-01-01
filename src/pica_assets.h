#ifndef PICA_ASSETS_H
#define PICA_ASSETS_H

#include <3ds.h>
#include <citro3d.h>
#include <stdint.h>

#include "sc_formats.h"

typedef struct ScTexPack {
    uint32_t count;
    uint32_t vram_bytes;
    uint32_t fcram_bytes;
    C3D_Tex *textures;
    uint8_t *valid;
    uint16_t *src_indices;
    int16_t lut[256]; /* O(1) lookup for src_index < 256 (-1 = absent) */
} ScTexPack;

typedef struct ScFighterAsset {
    uint32_t bone_count;
    uint32_t part_count;
    uint32_t vertex_count;
    uint32_t index_count;
    ScFighterBone *bones;
    ScFighterPart *parts;
    void *vbo;
    uint16_t *ibo;
    ScTexPack tex_pack;
    uint16_t mouth_mask; /* bit (s) set when mouthA[s] swap parts (flags == s+1) exist */
    uint8_t ibo_baked;   /* 1 when part->vertex_base was pre-added into ibo (single BufInfo) */
} ScFighterAsset;

typedef struct ScStageBounds {
    float cx, cy, cz, radius;
} ScStageBounds;

typedef struct ScStageAsset {
    uint32_t mesh_count;
    uint32_t vertex_count;
    uint32_t index_count;
    ScStageMesh *meshes;
    ScStageBounds *bounds;
    void *vbo;
    uint16_t *ibo;
    ScTexPack tex_pack;
} ScStageAsset;

int sc_tex_pack_load(const char *path, ScTexPack *out);
int sc_tex_pack_load_mem(const uint8_t *buf, size_t len, ScTexPack *out);
void sc_tex_pack_free(ScTexPack *pack);
void sc_tex_pack_set_wrap(ScTexPack *pack, GPU_TEXTURE_WRAP_PARAM wrap_s, GPU_TEXTURE_WRAP_PARAM wrap_t);
C3D_Tex *sc_tex_pack_find(ScTexPack *pack, uint16_t src_index);
C3D_Tex *sc_tex_pack_find_exact(ScTexPack *pack, uint16_t src_index);
int sc_tex_pack_is_alpha(const ScTexPack *pack, uint16_t src_index);

int sc_fighter_load(const char *mdl_path, const char *tex_path, ScFighterAsset *out);
int sc_fighter_load_mem(const uint8_t *mdl_buf, size_t mdl_len,
                        const uint8_t *tex_buf, size_t tex_len, ScFighterAsset *out);
void sc_fighter_free(ScFighterAsset *asset);

int sc_stage_load(const char *stg_path, const char *tex_path, ScStageAsset *out);
void sc_stage_free(ScStageAsset *asset);

#endif /* PICA_ASSETS_H */
