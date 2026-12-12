/* Decode one indexed CPU mesh per triangle primitive. */

#include <assert.h>
#include <math.h>
#include <stdlib.h>

#include "gltf_import.h"

enum { GLTF_UV = 2, GLTF_BLUE = 2 };

typedef struct {
    const cgltf_accessor *position;
    const cgltf_accessor *normal;
    const cgltf_accessor *uv;
    const cgltf_accessor *tangent;
    const cgltf_accessor *indices;
} gltf_channels_t;

/* Allocates the primitive table, capping repeated references to shared buffers. */
static gltf_status_t gltf_allocate_meshes(gltf_asset_t *asset, const cgltf_data *data);

/* Writes one source mesh's primitives into its contiguous range in the asset. */
static gltf_status_t gltf_read_primitives(gltf_mesh_t *out, size_t *remaining,
                                          const cgltf_mesh *mesh, const cgltf_data *data);

/* Converts one triangle primitive within the remaining output budget. */
static gltf_status_t gltf_read_primitive(gltf_mesh_t *out, size_t *remaining,
                                         const cgltf_primitive *part, const cgltf_data *data);

/* Resolve the borrowed opaque material or the glTF default for an absent material. */
static gltf_status_t gltf_read_material(gltf_mesh_t *out, const cgltf_material *material,
                                        const cgltf_data *data);

/* Require each component of a borrowed glTF factor to be finite in [0, 1]. */
static bool gltf_is_factor_valid(const float *values, size_t count);

/* Resolve one optional texture view. Only untransformed TEXCOORD_0 is supported. */
static gltf_status_t gltf_read_map(size_t *out, const cgltf_texture_view *view,
                                   const cgltf_data *data);

/* True if any map needs vertex UVs. The imported primitive is borrowed. */
static bool gltf_has_maps(const gltf_mesh_t *mesh);

/* Verifies each requested vertex attribute's shape before decoding. */
static gltf_status_t gltf_check_channels(const gltf_channels_t *channels);

/* Reserves a vertex per corner if flat normals must be computed. */
static gltf_status_t gltf_reserve_geometry(gltf_mesh_t *out, size_t *remaining,
                                           const gltf_channels_t *channels);

/* Imports indices and attributes. An absent index accessor means consecutive vertices. */
static gltf_status_t gltf_read_geometry(gltf_mesh_t *out, const gltf_channels_t *channels);

/* Decodes a single vertex from the source accessors. */
static gltf_status_t gltf_read_vertex(gltf_mesh_t *out, size_t index,
                                      const gltf_channels_t *channels, size_t source);

/* Requires finite values even when the binary layout is valid. */
static gltf_status_t gltf_read_values(float *out, size_t count, const cgltf_accessor *accessor,
                                      size_t source);

gltf_status_t gltf_read_meshes(gltf_asset_t *asset, const cgltf_data *data, size_t remaining)
{
    assert(asset && data);
    gltf_status_t status = gltf_allocate_meshes(asset, data);
    if (status != GLTF_OK)
        return status;
    size_t index = 0;
    for (size_t i = 0; i < data->meshes_count; i++) {
        const cgltf_mesh *mesh = &data->meshes[i];
        status = gltf_read_primitives(&asset->meshes[index], &remaining, mesh, data);
        if (status != GLTF_OK)
            return status;
        index += mesh->primitives_count;
    }
    return GLTF_OK;
}

static gltf_status_t gltf_allocate_meshes(gltf_asset_t *asset, const cgltf_data *data)
{
    assert(asset && data);
    size_t count = 0;
    for (size_t i = 0; i < data->meshes_count; i++)
        count += data->meshes[i].primitives_count;
    if (count > GLTF_MAX_ITEMS)
        return GLTF_ERR_LIMIT;
    if (!count)
        return GLTF_OK;
    asset->meshes = calloc(count, sizeof(*asset->meshes));
    if (!asset->meshes)
        return GLTF_ERR_ALLOC;
    asset->info.meshes = count;
    return GLTF_OK;
}

static gltf_status_t gltf_read_primitives(gltf_mesh_t *out, size_t *remaining,
                                          const cgltf_mesh *mesh, const cgltf_data *data)
{
    assert(out && remaining && mesh && data);
    for (size_t i = 0; i < mesh->primitives_count; i++) {
        gltf_status_t status = gltf_read_primitive(&out[i], remaining, &mesh->primitives[i], data);
        if (status != GLTF_OK)
            return status;
    }
    return GLTF_OK;
}

static gltf_status_t gltf_read_primitive(gltf_mesh_t *out, size_t *remaining,
                                         const cgltf_primitive *part, const cgltf_data *data)
{
    assert(out && remaining && part && data);
    const gltf_channels_t channels = {
        .position = cgltf_find_accessor(part, cgltf_attribute_type_position, 0),
        .normal = cgltf_find_accessor(part, cgltf_attribute_type_normal, 0),
        .uv = cgltf_find_accessor(part, cgltf_attribute_type_texcoord, 0),
        .tangent = cgltf_find_accessor(part, cgltf_attribute_type_tangent, 0),
        .indices = part->indices
    };
    gltf_status_t status = gltf_read_material(out, part->material, data);
    if (status != GLTF_OK)
        return status;
    status = gltf_check_channels(&channels);
    if (status != GLTF_OK)
        return status;
    if (!channels.uv && gltf_has_maps(out))
        return GLTF_ERR_FORMAT;
    status = gltf_reserve_geometry(out, remaining, &channels);
    if (status != GLTF_OK)
        return status;
    status = gltf_read_geometry(out, &channels);
    if (status != GLTF_OK)
        return status;
    return gltf_complete_frame(out, !channels.normal, !channels.tangent);
}

static gltf_status_t gltf_read_material(gltf_mesh_t *out, const cgltf_material *material,
                                        const cgltf_data *data)
{
    assert(out && data);
    out->image = NN_NONE;
    out->normal_image = NN_NONE;
    out->metallic_roughness_image = NN_NONE;
    out->emissive_image = NN_NONE;
    out->material = scene_material_default();
    /* glTF defaults to a fully rough metal, including primitives with no material. */
    out->material.metallic = 1;
    out->material.emissive_strength = 1;
    if (!material)
        return GLTF_OK;
    if (material->alpha_mode != cgltf_alpha_mode_opaque)
        return GLTF_ERR_UNSUPPORTED;
    const cgltf_pbr_metallic_roughness *base = &material->pbr_metallic_roughness;
    const float *color = base->base_color_factor;
    const float *emission = material->emissive_factor;
    if (!gltf_is_factor_valid(color, GLTF_RGBA) || !gltf_is_factor_valid(emission, GLTF_XYZ) ||
        !gltf_is_factor_valid(&base->metallic_factor, 1) ||
        !gltf_is_factor_valid(&base->roughness_factor, 1) ||
        !isfinite(material->normal_texture.scale))
        return GLTF_ERR_FORMAT;
    out->material.tint = vec_make(color[0], color[1], color[GLTF_BLUE]);
    out->material.metallic = base->metallic_factor;
    out->material.roughness = base->roughness_factor;
    out->material.emissive = vec_make(emission[0], emission[1], emission[GLTF_BLUE]);
    if (material->normal_texture.texture)
        out->material.normal_scale = material->normal_texture.scale;
    GLTF_TRY(gltf_read_map(&out->image, &base->base_color_texture, data));
    GLTF_TRY(gltf_read_map(&out->normal_image, &material->normal_texture, data));
    GLTF_TRY(gltf_read_map(&out->metallic_roughness_image,
                           &base->metallic_roughness_texture, data));
    return gltf_read_map(&out->emissive_image, &material->emissive_texture, data);
}

static bool gltf_is_factor_valid(const float *values, size_t count)
{
    assert(values && count <= GLTF_RGBA);
    for (size_t i = 0; i < count; i++) {
        if (!(values[i] >= 0 && values[i] <= 1))
            return false;
    }
    return true;
}

static gltf_status_t gltf_read_map(size_t *out, const cgltf_texture_view *view,
                                   const cgltf_data *data)
{
    assert(out && view && data);
    if (view->texcoord != 0 || view->has_transform)
        return GLTF_ERR_UNSUPPORTED;
    const cgltf_texture *texture = view->texture;
    if (texture)
        *out = cgltf_image_index(data, texture->image);
    return GLTF_OK;
}

static bool gltf_has_maps(const gltf_mesh_t *mesh)
{
    assert(mesh);
    return !nn_is_none(mesh->image) || !nn_is_none(mesh->metallic_roughness_image) ||
           !nn_is_none(mesh->normal_image) || !nn_is_none(mesh->emissive_image);
}

static gltf_status_t gltf_check_channels(const gltf_channels_t *channels)
{
    const cgltf_accessor *position = channels->position;
    if (!position || position->type != cgltf_type_vec3 ||
        position->component_type != cgltf_component_type_r_32f)
        return GLTF_ERR_FORMAT;
    if (channels->normal && channels->normal->type != cgltf_type_vec3)
        return GLTF_ERR_FORMAT;
    if (channels->tangent && channels->tangent->type != cgltf_type_vec4)
        return GLTF_ERR_FORMAT;
    if (channels->uv && channels->uv->type != cgltf_type_vec2)
        return GLTF_ERR_FORMAT;
    return GLTF_OK;
}

static gltf_status_t gltf_reserve_geometry(gltf_mesh_t *out, size_t *remaining,
                                           const gltf_channels_t *channels)
{
    assert(out && remaining && channels);
    size_t count = channels->position->count;
    size_t indices = channels->indices ? channels->indices->count : count;
    if (indices % GLTF_TRIANGLE)
        return GLTF_ERR_FORMAT;
    if (!channels->normal)
        count = indices;
    bool tangents = channels->tangent || channels->uv;
    size_t stride = sizeof(mesh_vertex_t) + (tangents ? sizeof(gltf_tangent_t) : 0);
    gltf_status_t status = gltf_charge_bytes(remaining, count, stride);
    if (status != GLTF_OK)
        return status;
    status = gltf_charge_bytes(remaining, indices, sizeof(uint32_t));
    if (status != GLTF_OK)
        return status;
    mesh_cpu_t *cpu = &out->cpu;
    cpu->vertices = calloc(count, sizeof(*cpu->vertices));
    cpu->indices = calloc(indices, sizeof(*cpu->indices));
    if (tangents)
        out->tangents = calloc(count, sizeof(*out->tangents));
    if (!cpu->vertices || !cpu->indices || (tangents && !out->tangents))
        return GLTF_ERR_ALLOC;
    cpu->vertex_count = count;
    cpu->index_count = indices;
    return GLTF_OK;
}

static gltf_status_t gltf_read_geometry(gltf_mesh_t *out, const gltf_channels_t *channels)
{
    assert(out && channels);
    const cgltf_accessor *indices = channels->indices;
    for (size_t i = 0; i < out->cpu.index_count; i++) {
        size_t source = indices ? cgltf_accessor_read_index(indices, i) : i;
        if (source >= channels->position->count)
            return GLTF_ERR_FORMAT;
        out->cpu.indices[i] = (uint32_t)(channels->normal ? source : i);
        if (!channels->normal)
            GLTF_TRY(gltf_read_vertex(out, i, channels, source));
    }
    if (!channels->normal)
        return GLTF_OK;
    for (size_t i = 0; i < out->cpu.vertex_count; i++)
        GLTF_TRY(gltf_read_vertex(out, i, channels, i));
    return GLTF_OK;
}

static gltf_status_t gltf_read_vertex(gltf_mesh_t *out, size_t index,
                                      const gltf_channels_t *channels, size_t source)
{
    assert(out && index < out->cpu.vertex_count);
    float p[GLTF_XYZ] = {0};
    float n[GLTF_XYZ] = {0};
    float uv[GLTF_UV] = {0};
    GLTF_TRY(gltf_read_values(p, GLTF_XYZ, channels->position, source));
    GLTF_TRY(gltf_read_values(n, GLTF_XYZ, channels->normal, source));
    GLTF_TRY(gltf_read_values(uv, GLTF_UV, channels->uv, source));
    out->cpu.vertices[index] = (mesh_vertex_t){
        .px = p[0], .py = p[1], .pz = p[GLTF_Z], .nx = n[0], .ny = n[1], .nz = n[GLTF_Z],
        .u = uv[0], .v = uv[1]
    };
    if (channels->tangent) {
        float t[GLTF_XYZW] = {0};
        GLTF_TRY(gltf_read_values(t, GLTF_XYZW, channels->tangent, source));
        if (fabsf(t[GLTF_W]) != 1)
            return GLTF_ERR_FORMAT;
        out->cpu.vertices[index].tangent = (mesh_tangent_t){
            .x = t[0], .y = t[1], .z = t[GLTF_Z], .w = t[GLTF_W]
        };
    }
    return GLTF_OK;
}

static gltf_status_t gltf_read_values(float *out, size_t count, const cgltf_accessor *accessor,
                                      size_t source)
{
    assert(out && count);
    if (!accessor)
        return GLTF_OK;
    if (source >= accessor->count)
        return GLTF_ERR_FORMAT;
    cgltf_bool read = cgltf_accessor_read_float(accessor, source, out, count);
    if (!read)
        return GLTF_ERR_FORMAT;
    for (size_t i = 0; i < count; i++) {
        if (!isfinite(out[i]))
            return GLTF_ERR_FORMAT;
    }
    return GLTF_OK;
}
