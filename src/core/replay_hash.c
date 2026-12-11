/* Hashes authoritative simulation fields in a fixed byte order without struct padding. */

#include <assert.h>

#include "replay_internal.h"

#define REPLAY_FNV_OFFSET UINT64_C(14695981039346656037)
#define REPLAY_FNV_PRIME UINT64_C(1099511628211)
enum { REPLAY_OCTET_BITS = 8 };

/* Mixes one octet into the running FNV-1a hash. */
static uint64_t replay_hash_byte(uint64_t hash, uint8_t byte);

/* Mixes the four little-endian octets of a float. */
static uint64_t replay_hash_float(uint64_t hash, float value);

/* Mixes X, Y, Z in order. */
static uint64_t replay_hash_vec(uint64_t hash, vec3_t value);

/* Mixes quaternion X, Y, Z, W in order. */
static uint64_t replay_hash_rotation(uint64_t hash, quat_t rotation);

/* Mixes the active representation of the local transform. */
static uint64_t replay_hash_node(uint64_t hash, const scene_node_t *node);

replay_status_t replay_hash(const physics_world_t *world, uint64_t *out_hash)
{
    if (world == NULL || world->scene == NULL || out_hash == NULL)
        return REPLAY_ERR_ARG;
    const scene_t *scene = world->scene;
    if (world->count > PHYSICS_MAX_BODIES || scene->count > SCENE_MAX_NODES)
        return REPLAY_ERR_ARG;
    uint64_t hash = REPLAY_FNV_OFFSET;
    for (size_t i = 0; i < world->count; i++) {
        const physics_body_t *body = &world->bodies[i];
        if (!body->occupied)
            continue;
        size_t slot = 0;
        if (scene_resolve_ref(scene, &slot, body->node) != SCENE_OK)
            return REPLAY_ERR_SCENE;
        const scene_node_t *node = &scene->nodes[slot];
        hash = replay_hash_vec(hash, node->position);
        hash = replay_hash_rotation(hash, node->rotation);
        hash = replay_hash_vec(hash, body->velocity_mps);
        hash = replay_hash_byte(hash, body->on_ground ? 1 : 0);
    }
    for (size_t i = 0; i < scene->count; i++) {
        if (scene->nodes[i].occupied)
            hash = replay_hash_node(hash, &scene->nodes[i]);
    }
    *out_hash = hash;
    return REPLAY_OK;
}

static uint64_t replay_hash_byte(uint64_t hash, uint8_t byte)
{
    return (hash ^ byte) * REPLAY_FNV_PRIME;
}

static uint64_t replay_hash_float(uint64_t hash, float value)
{
    uint32_t bits = replay_float_bits(value);
    for (size_t i = 0; i < sizeof(bits); i++) {
        hash = replay_hash_byte(hash, (uint8_t)bits);
        bits >>= REPLAY_OCTET_BITS;
    }
    return hash;
}

static uint64_t replay_hash_vec(uint64_t hash, vec3_t value)
{
    hash = replay_hash_float(hash, value.x);
    hash = replay_hash_float(hash, value.y);
    return replay_hash_float(hash, value.z);
}

static uint64_t replay_hash_rotation(uint64_t hash, quat_t rotation)
{
    return replay_hash_float(replay_hash_vec(hash, rotation.imaginary), rotation.w);
}

static uint64_t replay_hash_node(uint64_t hash, const scene_node_t *node)
{
    assert(node != NULL && node->occupied);
    hash = replay_hash_byte(hash, (uint8_t)node->pose);
    if (node->pose == SCENE_POSE_MANUAL) {
        for (size_t i = 0; i < MAT_FLOATS; i++)
            hash = replay_hash_float(hash, node->local.m[i]);
        return hash;
    }
    hash = replay_hash_vec(hash, node->position);
    hash = replay_hash_rotation(hash, node->rotation);
    return replay_hash_vec(hash, node->scale);
}
