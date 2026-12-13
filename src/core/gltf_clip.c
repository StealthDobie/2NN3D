/* gltf_clip.c: retain compact TRS channels after releasing the cgltf document. */

#include <assert.h>
#include <math.h>
#include <stdlib.h>

#include "gltf_import.h"

static const float GLTF_ROTATION_MIN = -1.0f;

typedef struct {
    const cgltf_data *data;
    const gltf_target_t *targets;
    size_t remaining_bytes;
    size_t channels_left;
    size_t key_offset;
} gltf_clip_reader_t;

/* Allocate the channel descriptors and parallel time/value arrays for one clip. */
static gltf_status_t gltf_reserve_clip(gltf_animation_t *out, gltf_clip_reader_t *reader,
                                       const cgltf_animation *animation);

/* Publish a clip only after reading each preallocated channel span. */
static gltf_status_t gltf_read_channels(gltf_animation_t *out, gltf_clip_reader_t *reader,
                                        const cgltf_animation *animation, anim_skeleton_t skeleton);

/* Store one channel span after mapping its node to a skeleton slot. */
static gltf_status_t gltf_read_channel(gltf_animation_t *out, size_t index,
                                       gltf_clip_reader_t *reader,
                                       const cgltf_animation_channel *source);

/* Translate a glTF transform target to its pose component. */
static gltf_status_t gltf_map_path(anim_path_t *out, cgltf_animation_path_type path);

/* Validate the supported animation layout before reading binary keys. */
static gltf_status_t gltf_check_sampler(const cgltf_animation_sampler *sampler,
                                        anim_path_t path);

/* TRS keys are floats except for normalized integer rotations. */
static bool gltf_is_key_format(const cgltf_accessor *values, anim_path_t path);

/* Decode one finite key with normalized quaternions at the import boundary. */
static gltf_status_t gltf_read_key(anim_value_t *out, const cgltf_accessor *values,
                                   size_t index, anim_path_t path);

gltf_status_t gltf_read_clips(gltf_asset_t *asset, const cgltf_data *data,
                              const gltf_target_t *targets, size_t remaining)
{
    assert(asset && data && targets && asset->skeleton.count);
    if (!data->animations_count)
        return GLTF_OK;
    asset->animations = calloc(data->animations_count, sizeof(*asset->animations));
    if (!asset->animations)
        return GLTF_ERR_ALLOC;
    asset->info.clips = data->animations_count;
    gltf_clip_reader_t reader = {
        .data = data, .targets = targets, .channels_left = GLTF_MAX_ITEMS,
        .remaining_bytes = remaining
    };
    for (size_t i = 0; i < asset->info.clips; ++i) {
        const cgltf_animation *source = &data->animations[i];
        gltf_animation_t *out = &asset->animations[i];
        gltf_status_t status = gltf_reserve_clip(out, &reader, source);
        if (status != GLTF_OK)
            return status;
        reader.key_offset = 0;
        status = gltf_read_channels(out, &reader, source, asset->skeleton);
        if (status != GLTF_OK)
            return status;
    }
    return GLTF_OK;
}

static gltf_status_t gltf_reserve_clip(gltf_animation_t *out, gltf_clip_reader_t *reader,
                                       const cgltf_animation *animation)
{
    assert(out && reader && animation);
    size_t count = animation->channels_count;
    if (!count)
        return GLTF_ERR_FORMAT;
    if (count > reader->channels_left)
        return GLTF_ERR_LIMIT;
    reader->channels_left -= count;
    size_t keys = 0;
    size_t stride = sizeof(*out->times_s) + sizeof(*out->keys);
    for (size_t i = 0; i < count; ++i) {
        const cgltf_animation_sampler *sampler = animation->channels[i].sampler;
        const cgltf_accessor *input = sampler ? sampler->input : NULL;
        if (!input || !sampler->output || !input->count)
            return GLTF_ERR_FORMAT;
        gltf_status_t status = gltf_charge_bytes(&reader->remaining_bytes, input->count, stride);
        if (status != GLTF_OK)
            return status;
        keys += input->count;
    }
    out->channels = calloc(count, sizeof(*out->channels));
    out->times_s = calloc(keys, sizeof(*out->times_s));
    out->keys = calloc(keys, sizeof(*out->keys));
    return out->channels && out->times_s && out->keys ? GLTF_OK : GLTF_ERR_ALLOC;
}

static gltf_status_t gltf_read_channels(gltf_animation_t *out, gltf_clip_reader_t *reader,
                                        const cgltf_animation *animation, anim_skeleton_t skeleton)
{
    assert(out && reader && animation && skeleton.count);
    for (size_t i = 0; i < animation->channels_count; ++i)
        GLTF_TRY(gltf_read_channel(out, i, reader, &animation->channels[i]));
    anim_status_t status = anim_clip_init(&out->clip, skeleton, out->channels,
                                          animation->channels_count);
    return status == ANIM_OK ? GLTF_OK : GLTF_ERR_FORMAT;
}

static gltf_status_t gltf_read_channel(gltf_animation_t *out, size_t index,
                                       gltf_clip_reader_t *reader,
                                       const cgltf_animation_channel *source)
{
    assert(out && reader && source);
    if (!source->target_node)
        return GLTF_ERR_UNSUPPORTED;
    size_t node = cgltf_node_index(reader->data, source->target_node);
    size_t joint = reader->targets[node].joint;
    if (joint == NN_NONE)
        return GLTF_ERR_UNSUPPORTED;
    anim_path_t path = ANIM_TRANSLATION;
    GLTF_TRY(gltf_map_path(&path, source->target_path));
    const cgltf_animation_sampler *sampler = source->sampler;
    GLTF_TRY(gltf_check_sampler(sampler, path));
    float *times = out->times_s + reader->key_offset;
    anim_value_t *values = out->keys + reader->key_offset;
    const cgltf_accessor *input = sampler->input;
    size_t count = input->count;
    for (size_t i = 0; i < count; ++i) {
        if (!cgltf_accessor_read_float(input, i, &times[i], 1))
            return GLTF_ERR_FORMAT;
        GLTF_TRY(gltf_read_key(&values[i], sampler->output, i, path));
    }
    bool step = sampler->interpolation == cgltf_interpolation_type_step;
    out->channels[index] = (anim_channel_t){
        .joint = joint, .path = path, .interpolation = step ? ANIM_STEP : ANIM_LINEAR,
        .times_s = times, .values = values, .count = count
    };
    reader->key_offset += count;
    return GLTF_OK;
}

static gltf_status_t gltf_map_path(anim_path_t *out, cgltf_animation_path_type path)
{
    assert(out);
    static const anim_path_t paths[] = {
        [cgltf_animation_path_type_translation] = ANIM_TRANSLATION,
        [cgltf_animation_path_type_rotation] = ANIM_ROTATION,
        [cgltf_animation_path_type_scale] = ANIM_SCALE
    };
    if (path == cgltf_animation_path_type_weights)
        return GLTF_ERR_UNSUPPORTED;
    if (path <= cgltf_animation_path_type_invalid || path >= sizeof(paths) / sizeof(paths[0]))
        return GLTF_ERR_FORMAT;
    *out = paths[path];
    return GLTF_OK;
}

static gltf_status_t gltf_check_sampler(const cgltf_animation_sampler *sampler, anim_path_t path)
{
    assert(sampler && sampler->input && sampler->output);
    if (sampler->interpolation != cgltf_interpolation_type_linear &&
        sampler->interpolation != cgltf_interpolation_type_step)
        return GLTF_ERR_UNSUPPORTED;
    const cgltf_accessor *input = sampler->input;
    const cgltf_accessor *output = sampler->output;
    cgltf_type type = path == ANIM_ROTATION ? cgltf_type_vec4 : cgltf_type_vec3;
    if (input->type != cgltf_type_scalar || input->component_type != cgltf_component_type_r_32f ||
        input->normalized || output->type != type || !gltf_is_key_format(output, path) ||
        output->count != input->count)
        return GLTF_ERR_FORMAT;
    return GLTF_OK;
}

static bool gltf_is_key_format(const cgltf_accessor *values, anim_path_t path)
{
    assert(values);
    cgltf_component_type type = values->component_type;
    if (!values->normalized)
        return type == cgltf_component_type_r_32f;
    if (path != ANIM_ROTATION)
        return false;
    return type == cgltf_component_type_r_8 || type == cgltf_component_type_r_8u ||
           type == cgltf_component_type_r_16 || type == cgltf_component_type_r_16u;
}

static gltf_status_t gltf_read_key(anim_value_t *out, const cgltf_accessor *values,
                                   size_t index, anim_path_t path)
{
    assert(out && values && index < values->count);
    float key[GLTF_XYZW] = {0};
    if (!cgltf_accessor_read_float(values, index, key, GLTF_XYZW))
        return GLTF_ERR_FORMAT;
    /* cgltf divides signed integers by their positive maximum. Clamp the
     * asymmetric minimum before normalizing the whole quaternion. */
    if (values->normalized) {
        for (size_t i = 0; i < GLTF_XYZW; ++i)
            key[i] = fmaxf(GLTF_ROTATION_MIN, key[i]);
    }
    vec3_t xyz = vec_make(key[0], key[1], key[GLTF_Z]);
    if (path != ANIM_ROTATION) {
        out->vector = xyz;
        return GLTF_OK;
    }
    quat_t q = {.imaginary = xyz, .w = key[GLTF_W]};
    quat_status_t status = quat_normalize(&out->rotation, q);
    return status == QUAT_OK ? GLTF_OK : GLTF_ERR_FORMAT;
}
