#include "pica_assets.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ---- SDMC buffered file reader (64 KiB buffer avoids 1 KiB stdio stalls on 3DS) ----

static uint8_t *read_file_sdmc(const char *path, size_t *out_size) {
    FILE *fp = fopen(path, "rb");
    if (fp == NULL) {
        return NULL;
    }
    setvbuf(fp, NULL, _IOFBF, 64u << 10);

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
    *out_size = nread;
    return buf;
}

static GPU_TEXCOLOR map_tex_fmt(uint16_t fmt) {
    switch (fmt) {
    case SC_TEX_ETC1:
        return GPU_ETC1;
    case SC_TEX_ETC1A4:
        return GPU_ETC1A4;
    case SC_TEX_RGBA4444:
        return GPU_RGBA4;
    case SC_TEX_RGBA5551:
        return GPU_RGBA5551;
    case SC_TEX_RGBA8:
    default:
        return GPU_RGBA8;
    }
}

// ---- SCTX texture pack ----

int sc_tex_pack_load_mem(const uint8_t *buf, size_t file_sz, ScTexPack *out) {
    memset(out, 0, sizeof(*out));
    for (uint32_t i = 0u; i < 256u; ++i) {
        out->lut[i] = -1;
    }
    if (buf == NULL || file_sz == 0u) {
        return 0;
    }

    ScTexHeader tex_hdr;
    if (sc_tex_validate(buf, file_sz, &tex_hdr) != SC_OK) {
        return 0;
    }

    out->count = tex_hdr.tex_count;
    if (out->count == 0u) {
        return 1;
    }

    out->textures = (C3D_Tex *)calloc(out->count, sizeof(C3D_Tex));
    out->valid = (uint8_t *)calloc(out->count, sizeof(uint8_t));
    out->src_indices = (uint16_t *)calloc(out->count, sizeof(uint16_t));
    if (out->textures == NULL || out->valid == NULL || out->src_indices == NULL) {
        sc_tex_pack_free(out);
        return 0;
    }

    const uint8_t *payload = buf + sizeof(ScHeader);
    const uint8_t *entries = payload + sizeof(ScTexHeader);
    size_t max_blob = 0;
    for (uint32_t i = 0; i < out->count; ++i) {
        ScTexEntry ent;
        memcpy(&ent, entries + (size_t)i * sizeof(ScTexEntry), sizeof(ent));
        if (ent.data_size > max_blob) {
            max_blob = ent.data_size;
        }
    }

    void *staging = max_blob > 0 ? linearAlloc(max_blob) : NULL;
    if (max_blob > 0 && staging == NULL) {
        sc_tex_pack_free(out);
        return 0;
    }

    for (uint32_t i = 0; i < out->count; ++i) {
        ScTexEntry ent;
        memcpy(&ent, entries + (size_t)i * sizeof(ScTexEntry), sizeof(ent));
        out->src_indices[i] = ent.src_index;

        GPU_TEXCOLOR gpu_fmt = map_tex_fmt(ent.fmt);
        bool in_vram = C3D_TexInitVRAM(&out->textures[i], ent.width, ent.height, gpu_fmt);
        bool ok = in_vram;
        if (!ok) {
            ok = C3D_TexInit(&out->textures[i], ent.width, ent.height, gpu_fmt);
        }
        if (!ok || staging == NULL) {
            continue;
        }

        memcpy(staging, payload + ent.data_offset, ent.data_size);
        GSPGPU_FlushDataCache(staging, ent.data_size);
        // C3D_TexLoadImage calls C3D_SyncTextureCopy for VRAM or memcpy for FCRAM.
        C3D_TexLoadImage(&out->textures[i], staging, GPU_TEXFACE_2D, 0);
        if (!in_vram) {
            C3D_TexFlush(&out->textures[i]);
        }
        C3D_TexSetFilter(&out->textures[i], GPU_LINEAR, GPU_LINEAR);
        C3D_TexSetWrap(&out->textures[i], GPU_REPEAT, GPU_REPEAT);
        out->valid[i] = (uint8_t)(1u | ((ent.flags & 1u) ? 2u : 0u));
        if (ent.src_index < 256u && out->lut[ent.src_index] < 0 && i < 32767u) {
            out->lut[ent.src_index] = (int16_t)i;
        }

        if (in_vram) {
            out->vram_bytes += ent.data_size;
        } else {
            out->fcram_bytes += ent.data_size;
        }
    }

    if (staging != NULL) {
        linearFree(staging);
    }
    return 1;
}

int sc_tex_pack_load(const char *path, ScTexPack *out) {
    memset(out, 0, sizeof(*out));
    for (uint32_t i = 0u; i < 256u; ++i) {
        out->lut[i] = -1;
    }
    size_t file_sz = 0;
    uint8_t *buf = read_file_sdmc(path, &file_sz);
    if (buf == NULL) {
        return 0;
    }
    int ok = sc_tex_pack_load_mem(buf, file_sz, out);
    free(buf);
    return ok;
}

void sc_tex_pack_free(ScTexPack *pack) {
    if (pack->textures != NULL && pack->valid != NULL) {
        for (uint32_t i = 0; i < pack->count; ++i) {
            if (pack->valid[i]) {
                C3D_TexDelete(&pack->textures[i]);
            }
        }
    }
    free(pack->textures);
    free(pack->valid);
    free(pack->src_indices);
    memset(pack, 0, sizeof(*pack));
}

void sc_tex_pack_set_wrap(ScTexPack *pack, GPU_TEXTURE_WRAP_PARAM wrap_s, GPU_TEXTURE_WRAP_PARAM wrap_t) {
    if (pack == NULL || pack->textures == NULL || pack->valid == NULL) {
        return;
    }
    for (uint32_t i = 0; i < pack->count; ++i) {
        if (pack->valid[i]) {
            C3D_TexSetWrap(&pack->textures[i], wrap_s, wrap_t);
        }
    }
}

C3D_Tex *sc_tex_pack_find_exact(ScTexPack *pack, uint16_t src_index) {
    if (pack->count == 0u || pack->textures == NULL || pack->valid == NULL) {
        return NULL;
    }
    if (src_index < 256u) {
        int16_t idx = pack->lut[src_index];
        return (idx >= 0 && (uint32_t)idx < pack->count && pack->valid[idx])
                   ? &pack->textures[idx]
                   : NULL;
    }
    for (uint32_t i = 0; i < pack->count; ++i) {
        if (pack->src_indices[i] == src_index && pack->valid[i]) {
            return &pack->textures[i];
        }
    }
    return NULL;
}

C3D_Tex *sc_tex_pack_find(ScTexPack *pack, uint16_t src_index) {
    C3D_Tex *exact = sc_tex_pack_find_exact(pack, src_index);
    if (exact != NULL) {
        return exact;
    }
    if (pack->count > 0u && pack->valid[0]) {
        return &pack->textures[0];
    }
    return NULL;
}

int sc_tex_pack_is_alpha(const ScTexPack *pack, uint16_t src_index) {
    if (pack == NULL || pack->count == 0u || pack->valid == NULL) {
        return 0;
    }
    if (src_index < 256u) {
        int16_t idx = pack->lut[src_index];
        return (idx >= 0 && (uint32_t)idx < pack->count && (pack->valid[idx] & 2u) != 0u) ? 1 : 0;
    }
    for (uint32_t i = 0; i < pack->count; ++i) {
        if (pack->src_indices[i] == src_index) {
            return (pack->valid[i] & 2u) != 0u ? 1 : 0;
        }
    }
    return 0;
}

// ---- SCMD fighter asset ----

int sc_fighter_load_mem(const uint8_t *buf, size_t file_sz,
                        const uint8_t *tex_buf, size_t tex_len, ScFighterAsset *out) {
    memset(out, 0, sizeof(*out));
    if (buf == NULL || file_sz == 0u || tex_buf == NULL || tex_len == 0u) {
        return 0;
    }

    ScFighterHeader hdr;
    if (sc_fighter_validate(buf, file_sz, &hdr) != SC_OK) {
        return 0;
    }

    const uint8_t *payload = buf + sizeof(ScHeader);
    size_t bones_sz = (size_t)hdr.bone_count * sizeof(ScFighterBone);
    size_t parts_sz = (size_t)hdr.part_count * sizeof(ScFighterPart);
    size_t verts_sz = (size_t)hdr.vertex_count * sizeof(ScFighterVertex);
    size_t idx_sz = (size_t)hdr.index_count * sizeof(uint16_t);

    out->bone_count = hdr.bone_count;
    out->part_count = hdr.part_count;
    out->vertex_count = hdr.vertex_count;
    out->index_count = hdr.index_count;

    out->bones = (ScFighterBone *)malloc(bones_sz ? bones_sz : 1u);
    out->parts = (ScFighterPart *)malloc(parts_sz ? parts_sz : 1u);
    out->vbo = linearAlloc(verts_sz ? verts_sz : 16u);
    out->ibo = (uint16_t *)linearAlloc(idx_sz ? idx_sz : 16u);
    if (out->bones == NULL || out->parts == NULL || out->vbo == NULL || out->ibo == NULL) {
        sc_fighter_free(out);
        return 0;
    }

    if (bones_sz > 0) {
        memcpy(out->bones, payload + hdr.bones_offset, bones_sz);
    }
    if (parts_sz > 0) {
        memcpy(out->parts, payload + hdr.parts_offset, parts_sz);
        for (uint32_t i = 0; i < out->part_count; ++i) {
            uint16_t fl = out->parts[i].flags;
            if (fl >= 1u && fl <= 8u) {
                out->mouth_mask |= (uint16_t)(1u << (fl - 1u));
            }
        }
    }
    if (verts_sz > 0) {
        memcpy(out->vbo, payload + hdr.verts_offset, verts_sz);
        GSPGPU_FlushDataCache(out->vbo, verts_sz);
    }
    if (idx_sz > 0) {
        memcpy(out->ibo, payload + hdr.indices_offset, idx_sz);
        /* Pre-bake part->vertex_base into IBO when all vertices fit in u16 and part index
         * slices are disjoint, so draw_fighter_live binds BufInfo once per fighter. */
        if (hdr.vertex_count <= 65535u && out->part_count > 0u) {
            int disjoint = 1;
            uint32_t prev_end = 0u;
            for (uint32_t i = 0u; i < out->part_count; ++i) {
                uint32_t iof = out->parts[i].index_offset;
                uint32_t icnt = out->parts[i].index_count;
                if (iof < prev_end || iof + icnt > hdr.index_count) {
                    disjoint = 0;
                    break;
                }
                prev_end = iof + icnt;
            }
            if (disjoint) {
                for (uint32_t i = 0u; i < out->part_count; ++i) {
                    uint32_t vbase = out->parts[i].vertex_base;
                    if (vbase == 0u) continue;
                    uint32_t iof = out->parts[i].index_offset;
                    uint32_t icnt = out->parts[i].index_count;
                    for (uint32_t k = 0u; k < icnt; ++k) {
                        out->ibo[iof + k] = (uint16_t)(out->ibo[iof + k] + vbase);
                    }
                }
                out->ibo_baked = 1u;
            }
        }
        GSPGPU_FlushDataCache(out->ibo, idx_sz);
    }

    if (!sc_tex_pack_load_mem(tex_buf, tex_len, &out->tex_pack)) {
        sc_fighter_free(out);
        return 0;
    }
    return 1;
}

int sc_fighter_load(const char *mdl_path, const char *tex_path, ScFighterAsset *out) {
    memset(out, 0, sizeof(*out));
    size_t mdl_sz = 0;
    uint8_t *mdl_buf = read_file_sdmc(mdl_path, &mdl_sz);
    if (mdl_buf == NULL) {
        return 0;
    }
    size_t tex_sz = 0;
    uint8_t *tex_buf = read_file_sdmc(tex_path, &tex_sz);
    if (tex_buf == NULL) {
        free(mdl_buf);
        return 0;
    }
    int ok = sc_fighter_load_mem(mdl_buf, mdl_sz, tex_buf, tex_sz, out);
    free(tex_buf);
    free(mdl_buf);
    return ok;
}

void sc_fighter_free(ScFighterAsset *asset) {
    sc_tex_pack_free(&asset->tex_pack);
    if (asset->vbo != NULL) {
        linearFree(asset->vbo);
    }
    if (asset->ibo != NULL) {
        linearFree(asset->ibo);
    }
    free(asset->bones);
    free(asset->parts);
    memset(asset, 0, sizeof(*asset));
}

// ---- SCST stage asset ----

int sc_stage_load(const char *stg_path, const char *tex_path, ScStageAsset *out) {
    memset(out, 0, sizeof(*out));
    size_t file_sz = 0;
    uint8_t *buf = read_file_sdmc(stg_path, &file_sz);
    if (buf == NULL) {
        return 0;
    }

    ScStageHeader hdr;
    if (sc_stage_validate(buf, file_sz, &hdr) != SC_OK) {
        free(buf);
        return 0;
    }

    const uint8_t *payload = buf + sizeof(ScHeader);
    size_t meshes_sz = (size_t)hdr.mesh_count * sizeof(ScStageMesh);
    size_t verts_sz = (size_t)hdr.vertex_count * sizeof(ScStageVertex);
    size_t idx_sz = (size_t)hdr.index_count * sizeof(uint16_t);

    out->mesh_count = hdr.mesh_count;
    out->vertex_count = hdr.vertex_count;
    out->index_count = hdr.index_count;

    out->meshes = (ScStageMesh *)malloc(meshes_sz ? meshes_sz : 1u);
    out->bounds = (ScStageBounds *)calloc(hdr.mesh_count ? hdr.mesh_count : 1u, sizeof(ScStageBounds));
    out->vbo = linearAlloc(verts_sz ? verts_sz : 16u);
    out->ibo = (uint16_t *)linearAlloc(idx_sz ? idx_sz : 16u);
    if (out->meshes == NULL || out->bounds == NULL || out->vbo == NULL || out->ibo == NULL) {
        free(buf);
        sc_stage_free(out);
        return 0;
    }

    if (meshes_sz > 0) {
        memcpy(out->meshes, payload + hdr.meshes_offset, meshes_sz);
    }
    if (verts_sz > 0) {
        memcpy(out->vbo, payload + hdr.verts_offset, verts_sz);
        GSPGPU_FlushDataCache(out->vbo, verts_sz);
    }
    if (idx_sz > 0) {
        memcpy(out->ibo, payload + hdr.indices_offset, idx_sz);
        GSPGPU_FlushDataCache(out->ibo, idx_sz);
    }
    free(buf);

    /* Precompute per-mesh bounding spheres in CPU memory before rendering. */
    const ScStageVertex *verts = (const ScStageVertex *)out->vbo;
    for (uint32_t i = 0; i < out->mesh_count; ++i) {
        const ScStageMesh *m = &out->meshes[i];
        if (m->index_count == 0u) {
            continue;
        }
        float min_x = 1e9f, min_y = 1e9f, min_z = 1e9f;
        float max_x = -1e9f, max_y = -1e9f, max_z = -1e9f;
        for (uint32_t k = 0; k < m->index_count; ++k) {
            uint32_t vi = m->vertex_base + out->ibo[m->index_offset + k];
            if (vi >= out->vertex_count) continue;
            const ScStageVertex *v = &verts[vi];
            if (v->px < min_x) min_x = v->px;
            if (v->py < min_y) min_y = v->py;
            if (v->pz < min_z) min_z = v->pz;
            if (v->px > max_x) max_x = v->px;
            if (v->py > max_y) max_y = v->py;
            if (v->pz > max_z) max_z = v->pz;
        }
        float cx = 0.5f * (min_x + max_x);
        float cy = 0.5f * (min_y + max_y);
        float cz = 0.5f * (min_z + max_z);
        float dx = max_x - cx, dy = max_y - cy, dz = max_z - cz;
        out->bounds[i] = (ScStageBounds){ cx, cy, cz, sqrtf(dx * dx + dy * dy + dz * dz) };
    }

    if (!sc_tex_pack_load(tex_path, &out->tex_pack)) {
        sc_stage_free(out);
        return 0;
    }
    return 1;
}

void sc_stage_free(ScStageAsset *asset) {
    sc_tex_pack_free(&asset->tex_pack);
    if (asset->vbo != NULL) {
        linearFree(asset->vbo);
    }
    if (asset->ibo != NULL) {
        linearFree(asset->ibo);
    }
    free(asset->meshes);
    free(asset->bounds);
    memset(asset, 0, sizeof(*asset));
}
