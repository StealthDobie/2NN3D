/* Read bounded JSON placements and apply them to a scene with caller-owned assets. */
#include <assert.h>
#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "nn3d/world.h"

enum {
    WORLD_VERSION_CHAR = '0' + WORLD_VERSION,
    WORLD_MODEL = 0,
    WORLD_POSITION,
    WORLD_QUATERNION,
    WORLD_SCALE,
    WORLD_FIELDS,
    WORLD_VECTOR = 3,
    WORLD_ROTATION = 4,
    WORLD_NUMBER_BYTES = 96,
    WORLD_EXP_LIMIT = 1000
};

typedef struct {
    const char *json;
    size_t length;
    size_t offset;
    size_t object;
    world_error_t *error;
} world_reader_t;

/* Record a diagnostic for the current reader position. */
static world_status_t world_fail(world_reader_t *reader, world_status_t status,
                                 const char *message);
/* Read the top-level fields and reject trailing input. */
static world_status_t world_document(world_reader_t *reader, world_t *out);
/* Read placements in order up to the scene capacity. */
static world_status_t world_objects(world_reader_t *reader, world_t *out);
/* Read a single object, supplying default rotation and scale. */
static world_status_t world_object(world_reader_t *reader, world_object_t *out);
/* Read one property and reject unknown or duplicate fields. */
static world_status_t world_field(world_reader_t *reader, world_object_t *out, unsigned *fields);
/* Read exactly count numbers in a JSON array. */
static bool world_vector(world_reader_t *reader, float *out, size_t count);
/* Read a finite number using JSON grammar independently of the locale. */
static bool world_number(world_reader_t *reader, float *out);
/* Consume digits and accumulate up to the finite document budget. */
static size_t world_digits(world_reader_t *reader, double *value);
/* Read a signed exponent, allowing arbitrarily many leading zeroes. */
static bool world_exponent(world_reader_t *reader, double *out);
/* Read a bounded, unescaped printable ASCII string. */
static bool world_string(world_reader_t *reader, char *out, size_t capacity);
/* Return the next byte or NUL at the end of input. */
static char world_peek(const world_reader_t *reader);
/* Accept and consume an exact next byte. */
static bool world_take(world_reader_t *reader, char value);
/* Skip JSON's four whitespace characters. */
static void world_space(world_reader_t *reader);
/* Parse a closing delimiter or require a comma before the next member. */
static bool world_next(world_reader_t *reader, char close, bool *finished);
/* Accept asset-relative canonical paths with a supported extension. */
static bool world_is_path(const char *path);
/* Check positive scale and finite transform values, and normalize rotation. */
static bool world_transform(world_object_t *object);
/* Add one resolved glTF scene beneath its placement node. */
static world_status_t world_add(scene_t *scene, world_object_t object, world_assets_t assets);

world_status_t world_read(world_t *out, world_error_t *error, const char *json, size_t bytes)
{
    world_reader_t reader = {.json = json, .length = bytes, .object = NN_NONE, .error = error};
    if (error)
        *error = (world_error_t){.object = NN_NONE};
    if (!out || !json)
        return world_fail(&reader, WORLD_ERR_ARG, "expected an output and a JSON buffer");
    if (bytes > WORLD_JSON_BYTES)
        return world_fail(&reader, WORLD_ERR_SIZE, "world JSON exceeds the byte limit");
    world_t *result = calloc(1, sizeof(*result));
    if (!result)
        return world_fail(&reader, WORLD_ERR_ALLOC, "could not allocate the parsed world");
    world_status_t status = world_document(&reader, result);
    if (status == WORLD_OK)
        *out = *result;
    free(result);
    return status;
}

world_status_t world_place(scene_t *scene, const world_t *world, world_assets_t assets,
                           world_error_t *error)
{
    world_reader_t reader = {.object = NN_NONE, .error = error};
    if (error)
        *error = (world_error_t){.object = NN_NONE};
    if (!scene || !world || !assets.resolve)
        return world_fail(&reader, WORLD_ERR_ARG, "expected scene, world and asset resolver");
    if (world->count > SCENE_MAX_NODES)
        return world_fail(&reader, WORLD_ERR_CAPACITY, "world exceeds scene capacity");
    scene_t *result = malloc(sizeof(*result));
    if (!result)
        return world_fail(&reader, WORLD_ERR_ALLOC, "could not allocate the staged scene");
    memcpy(result, scene, sizeof(*result));
    world_status_t status = WORLD_OK;
    for (size_t i = 0; i < world->count && status == WORLD_OK; i++) {
        reader.object = i;
        status = world_add(result, world->objects[i], assets);
    }
    if (status == WORLD_OK)
        memcpy(scene, result, sizeof(*scene));
    free(result);
    if (status == WORLD_ERR_PATH)
        return world_fail(&reader, status, "model must be a relative glTF or GLB path");
    if (status == WORLD_ERR_ASSET)
        return world_fail(&reader, status, "could not resolve or place the static glTF model");
    if (status == WORLD_ERR_CAPACITY)
        return world_fail(&reader, status, "not enough scene slots for the model");
    if (status != WORLD_OK)
        return world_fail(&reader, status, "could not set the placement transform");
    return WORLD_OK;
}

static world_status_t world_fail(world_reader_t *reader, world_status_t status,
                                 const char *message)
{
    assert(reader && message);
    if (reader->error)
        *reader->error = (world_error_t){reader->offset, reader->object, message};
    return status;
}

static world_status_t world_document(world_reader_t *reader, world_t *out)
{
    world_space(reader);
    if (!world_take(reader, '{'))
        return world_fail(reader, WORLD_ERR_JSON, "expected a world object");
    bool version = false;
    bool objects = false;
    bool finished = false;
    while (!finished) {
        char key[WORLD_PATH_BYTES] = {0};
        world_space(reader);
        if (!world_string(reader, key, sizeof(key)) || !world_take(reader, ':'))
            return world_fail(reader, WORLD_ERR_JSON, "expected a world property");
        if (!version && strcmp(key, "version") == 0) {
            world_space(reader);
            if (!world_take(reader, WORLD_VERSION_CHAR))
                return world_fail(reader, WORLD_ERR_VERSION, "expected world schema version 1");
            version = true;
        } else if (!objects && strcmp(key, "objects") == 0) {
            world_status_t status = world_objects(reader, out);
            if (status != WORLD_OK)
                return status;
            objects = true;
        } else {
            return world_fail(reader, WORLD_ERR_FIELD, "unknown or repeated world property");
        }
        if (!world_next(reader, '}', &finished))
            return world_fail(reader, WORLD_ERR_JSON, "expected a comma or closing brace");
    }
    if (!version || !objects)
        return world_fail(reader, WORLD_ERR_FIELD, "world requires version and objects");
    world_space(reader);
    if (reader->offset != reader->length)
        return world_fail(reader, WORLD_ERR_JSON, "unexpected data after the world object");
    return WORLD_OK;
}

static world_status_t world_objects(world_reader_t *reader, world_t *out)
{
    world_space(reader);
    if (!world_take(reader, '['))
        return world_fail(reader, WORLD_ERR_JSON, "expected an array of placements");
    world_space(reader);
    if (world_take(reader, ']'))
        return WORLD_OK;
    bool finished = false;
    while (!finished) {
        reader->object = out->count;
        if (out->count == SCENE_MAX_NODES)
            return world_fail(reader, WORLD_ERR_CAPACITY, "too many world objects");
        world_status_t status = world_object(reader, &out->objects[out->count]);
        if (status != WORLD_OK)
            return status;
        out->count++;
        if (!world_next(reader, ']', &finished))
            return world_fail(reader, WORLD_ERR_JSON, "expected a comma or closing bracket");
    }
    reader->object = NN_NONE;
    return WORLD_OK;
}

static world_status_t world_object(world_reader_t *reader, world_object_t *out)
{
    world_space(reader);
    if (!world_take(reader, '{'))
        return world_fail(reader, WORLD_ERR_JSON, "expected a placement object");
    out->rotation = quat_identity();
    out->scale = vec_make(1, 1, 1);
    unsigned fields = 0;
    bool finished = false;
    while (!finished) {
        world_status_t status = world_field(reader, out, &fields);
        if (status != WORLD_OK)
            return status;
        if (!world_next(reader, '}', &finished))
            return world_fail(reader, WORLD_ERR_JSON, "expected a comma or closing brace");
    }
    const unsigned required = (1u << WORLD_MODEL) | (1u << WORLD_POSITION);
    if ((fields & required) != required)
        return world_fail(reader, WORLD_ERR_FIELD, "placement requires model and position");
    if (!world_transform(out))
        return world_fail(reader, WORLD_ERR_TRANSFORM, "expected positive scale and valid rotation");
    return WORLD_OK;
}

static world_status_t world_field(world_reader_t *reader, world_object_t *out, unsigned *fields)
{
    static const char *const names[WORLD_FIELDS] = {"model", "position", "rotation", "scale"};
    char key[WORLD_PATH_BYTES] = {0};
    world_space(reader);
    if (!world_string(reader, key, sizeof(key)) || !world_take(reader, ':'))
        return world_fail(reader, WORLD_ERR_JSON, "expected a placement property");
    size_t field = 0;
    while (field < WORLD_FIELDS && strcmp(names[field], key) != 0)
        field++;
    if (field == WORLD_FIELDS || (*fields & (1u << field)) != 0)
        return world_fail(reader, WORLD_ERR_FIELD, "unknown or repeated placement property");
    *fields |= 1u << field;
    world_space(reader);
    if (field == WORLD_MODEL) {
        if (!world_string(reader, out->model, sizeof(out->model)) || !world_is_path(out->model))
            return world_fail(reader, WORLD_ERR_PATH, "model must be a relative glTF or GLB path");
        return WORLD_OK;
    }
    float values[WORLD_ROTATION] = {0};
    size_t count = field == WORLD_QUATERNION ? WORLD_ROTATION : WORLD_VECTOR;
    if (!world_vector(reader, values, count))
        return world_fail(reader, WORLD_ERR_TRANSFORM, "invalid vector size or value");
    vec3_t xyz = vec_make(values[0], values[1], values[2]);
    if (field == WORLD_POSITION)
        out->position = xyz;
    else if (count == WORLD_ROTATION)
        out->rotation = (quat_t){xyz, values[WORLD_VECTOR]};
    else
        out->scale = xyz;
    return WORLD_OK;
}

static bool world_vector(world_reader_t *reader, float *out, size_t count)
{
    if (!world_take(reader, '['))
        return false;
    for (size_t i = 0; i < count; i++) {
        if (i != 0 && !world_take(reader, ','))
            return false;
        if (!world_number(reader, &out[i]))
            return false;
        world_space(reader);
    }
    return world_take(reader, ']');
}

static bool world_number(world_reader_t *reader, float *out)
{
    const double radix = 10;
    world_space(reader);
    size_t start = reader->offset;
    bool negative = world_take(reader, '-');
    double value = 0;
    if (!world_take(reader, '0') && world_digits(reader, &value) == 0)
        return false;
    double power = 0;
    if (world_take(reader, '.')) {
        size_t digits = world_digits(reader, &value);
        if (digits == 0)
            return false;
        power = -(double)digits;
    }
    if (!world_exponent(reader, &power) || reader->offset - start > WORLD_NUMBER_BYTES)
        return false;
    if (value != 0)
        value *= pow(radix, power);
    if (!isfinite(value) || value > FLT_MAX)
        return false;
    *out = (float)(negative ? -value : value);
    return true;
}

static size_t world_digits(world_reader_t *reader, double *value)
{
    const double radix = 10;
    size_t start = reader->offset;
    char c = world_peek(reader);
    while (c >= '0' && c <= '9') {
        *value = *value * radix + (double)(c - '0');
        reader->offset++;
        c = world_peek(reader);
    }
    return reader->offset - start;
}

static bool world_exponent(world_reader_t *reader, double *out)
{
    if (!world_take(reader, 'e') && !world_take(reader, 'E'))
        return true;
    bool negative = world_take(reader, '-');
    if (!negative)
        (void)world_take(reader, '+');
    double value = 0;
    if (world_digits(reader, &value) == 0)
        return false;
    value = fmin(value, WORLD_EXP_LIMIT);
    *out += negative ? -value : value;
    return true;
}

static bool world_string(world_reader_t *reader, char *out, size_t capacity)
{
    if (!world_take(reader, '"'))
        return false;
    size_t length = 0;
    const char printable_first = ' ';
    const char printable_last = '~';
    char c = world_peek(reader);
    while (c != '"') {
        if (c < printable_first || c > printable_last || c == '\\' || length + 1 >= capacity)
            return false;
        out[length++] = c;
        reader->offset++;
        c = world_peek(reader);
    }
    out[length] = '\0';
    reader->offset++;
    world_space(reader);
    return true;
}

static char world_peek(const world_reader_t *reader)
{
    return reader->offset < reader->length ? reader->json[reader->offset] : '\0';
}

static bool world_take(world_reader_t *reader, char value)
{
    if (world_peek(reader) != value)
        return false;
    reader->offset++;
    return true;
}

static void world_space(world_reader_t *reader)
{
    char c = world_peek(reader);
    while (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
        reader->offset++;
        c = world_peek(reader);
    }
}

static bool world_next(world_reader_t *reader, char close, bool *finished)
{
    world_space(reader);
    *finished = world_take(reader, close);
    return *finished || world_take(reader, ',');
}

static bool world_is_path(const char *path)
{
    size_t segment = 0;
    for (size_t i = 0; i < WORLD_PATH_BYTES; i++) {
        char c = path[i];
        if (c == '\0') {
            const char *ext = strrchr(path + segment, '.');
            return ext && (strcmp(ext, ".glb") == 0 || strcmp(ext, ".gltf") == 0);
        }
        if (i == segment && (c == '.' || c == '/'))
            return false;
        if (c == '/')
            segment = i + 1;
        else if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') ||
                   (c >= 'a' && c <= 'z') || c == '-' || c == '_' || c == '.'))
            return false;
    }
    return false;
}

static bool world_transform(world_object_t *object)
{
    vec3_t p = object->position;
    vec3_t s = object->scale;
    return isfinite(p.x) && isfinite(p.y) && isfinite(p.z) &&
           isfinite(s.x) && isfinite(s.y) && isfinite(s.z) && s.x > 0 && s.y > 0 && s.z > 0 &&
           quat_normalize(&object->rotation, object->rotation) == QUAT_OK;
}

static world_status_t world_add(scene_t *scene, world_object_t object, world_assets_t assets)
{
    if (!world_is_path(object.model))
        return WORLD_ERR_PATH;
    if (!world_transform(&object))
        return WORLD_ERR_TRANSFORM;
    world_model_t model = assets.resolve(assets.user, object.model);
    if (!model.asset || gltf_asset_skeleton(model.asset).count != 0)
        return WORLD_ERR_ASSET;
    size_t node = NN_NONE;
    scene_status_t added = scene_add(scene, &node, NN_NONE);
    if (added != SCENE_OK)
        return added == SCENE_ERR_FULL ? WORLD_ERR_CAPACITY : WORLD_ERR_SCENE;
    if (scene_set_position(scene, node, object.position) != SCENE_OK ||
        scene_set_rotation(scene, node, object.rotation) != SCENE_OK ||
        scene_set_scale(scene, node, object.scale) != SCENE_OK)
        return WORLD_ERR_SCENE;
    size_t needed = 0;
    gltf_placement_t placement = {.parent = node, .gpu = model.gpu};
    gltf_status_t status = gltf_scene_add(scene, &needed, model.asset, placement);
    if (status != GLTF_OK)
        return status == GLTF_ERR_CAPACITY ? WORLD_ERR_CAPACITY : WORLD_ERR_ASSET;
    return WORLD_OK;
}
