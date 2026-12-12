/* Checks glTF decoding and scene placement without a graphics context. */

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "nn3d/gltf.h"
#include "nn3d/path.h"
#include "test.h"

static const char GLTF_TEST_TRIANGLE[] = NN3D_TEST_ROOT "/fuzz/corpus/gltf/triangle.gltf";
static const char GLTF_TEST_BLOCK[] = NN3D_TEST_ROOT "/fuzz/corpus/gltf/block.glb";
static const char GLTF_TEST_PAIR[] = NN3D_TEST_ROOT "/assets/gltf/pair.gltf";
static const char GLTF_TEST_BOX[] = NN3D_TEST_ROOT "/assets/gltf/Box.glb";
static const char GLTF_TEST_MARKER[] = NN3D_TEST_ROOT "/assets/gltf/marker.glb";
static const char GLTF_TEST_MISSING[] =
    "{\"asset\":{\"version\":\"2.0\"},\"nodes\":[{}],"
    "\"buffers\":[{\"uri\":\"absent-geometry.bin\",\"byteLength\":36}]}";

typedef struct {
    const char *json;
    gltf_status_t status;
    const char *label;
} gltf_test_case_t;

static const gltf_test_case_t GLTF_TEST_INVALID[] = {
    {
        .json = "{\"asset\":{\"version\":\"2.0\"},\"buffers\":[{\"byteLength\":36}],"
                "\"bufferViews\":[{\"buffer\":0,\"byteLength\":36}],"
                "\"accessors\":[{\"bufferView\":0,\"type\":\"VEC3\",\"componentType\":5126,"
                "\"count\":4}]}",
        .status = GLTF_ERR_FORMAT, .label = "accessor exceeds view"
    },
    {
        .json = "{\"asset\":{\"version\":\"2.0\"},\"buffers\":[{\"byteLength\":36}],"
                "\"bufferViews\":[{\"buffer\":0,\"byteLength\":36,\"byteOffset\":4}]}",
        .status = GLTF_ERR_FORMAT, .label = "view exceeds buffer"
    },
    {
        .json = "{\"asset\":{\"version\":\"2.0\"},\"nodes\":[{\"children\":[1]},"
                "{\"children\":[0]}]}",
        .status = GLTF_ERR_FORMAT, .label = "cyclic node graph"
    },
    {
        .json = "{\"asset\":{\"version\":\"2.0\"},"
                "\"extensionsRequired\":[\"KHR_draco_mesh_compression\"]}",
        .status = GLTF_ERR_UNSUPPORTED, .label = "required mesh compression"
    },
    {
        .json = "{\"asset\":{\"version\":\"2.0\"},\"images\":[{\"uri\":\"texture.ktx2\"}]}",
        .status = GLTF_ERR_UNSUPPORTED, .label = "unsupported image"
    },
    {
        .json = "{\"asset\":{\"version\":\"2.0\"},\"images\":[{\"uri\":\"pair.bin\"}],"
                "\"nodes\":[{}]}",
        .status = GLTF_ERR_FILE, .label = "memory import never opens external images"
    }
};

/* Checks geometry from interleaved vertices with 8-bit indices. */
static void test_gltf_triangle(scene_t *scene);

/* Checks the world frame after adding a child-first hierarchy beneath a rotated parent. */
static void test_gltf_hierarchy(scene_t *scene, const gltf_asset_t *asset);

/* Checks file-relative resources and the second primitive's identity attachment. */
static void test_gltf_pair(scene_t *scene);

/* A hole below the parent cannot satisfy a partial placement. */
static void test_gltf_capacity(scene_t *scene, const gltf_asset_t *asset);

/* Checks the textured GPU fixture's 32-bit indices and embedded PNG. */
static void test_gltf_block(void);

/* Exercises a matrix node and 16-bit indices in the Khronos sample. */
static void test_gltf_box(scene_t *scene);

/* Pins the Blender export's authored tangents and multi-material hierarchy. */
static void test_gltf_marker(void);

/* Exercises input failures without exposing a partial asset. */
static void test_gltf_failures(const char *dir);

void test_gltf_run(const char *dir)
{
    /* Keep the shared scene off the WebAssembly stack. */
    scene_t *scene = calloc(1, sizeof(*scene));
    if (!test_check(scene != NULL, "allocate glTF test scene"))
        return;
    test_gltf_triangle(scene);
    test_gltf_pair(scene);
    test_gltf_block();
    test_gltf_box(scene);
    test_gltf_marker();
    free(scene);
    test_gltf_failures(dir);
}

static void test_gltf_triangle(scene_t *scene)
{
    gltf_asset_t *asset = NULL;
    gltf_status_t status = gltf_asset_create(&asset, GLTF_TEST_TRIANGLE);
    if (!test_check(status == GLTF_OK, "embedded triangle imports"))
        return;
    gltf_info_t info = gltf_asset_info(asset);
    test_check(info.nodes == 2 && info.meshes == 1 && info.materials == 1 && info.images == 1,
               "embedded triangle counts");
    const gltf_mesh_t *mesh = gltf_asset_mesh(asset, 0);
    if (test_check(mesh && mesh->cpu.vertex_count == 3 && mesh->cpu.index_count == 3,
                   "triangle geometry")) {
        mesh_vertex_t tip = mesh->cpu.vertices[2];
        test_check(tip.py == 1 && tip.nz == 1 && tip.v == 0.75f, "interleaved flat triangle");
        test_check(mesh->tangents && mesh->tangents[0].sign == 1 &&
                   test_near_vec(mesh->tangents[0].direction, vec_make(1, 0, 0)),
                   "generated tangent follows u");
        test_check(mesh->image == 0 && test_near_vec(mesh->material.tint,
                   vec_make(0.85f, 0.495f, 0.51f)), "base colour factor multiplies texture");
    }
    test_gltf_hierarchy(scene, asset);
    gltf_asset_destroy(asset);
}

static void test_gltf_hierarchy(scene_t *scene, const gltf_asset_t *asset)
{
    test_check(scene_init(scene) == SCENE_OK, "clear glTF test scene");
    size_t root = NN_NONE;
    if (!test_check(test_add_root(scene, &root, vec_make(3, 0, 0)), "create glTF anchor"))
        return;
    quat_t turn = { .imaginary = { .y = 1 } };
    test_check(scene_set_rotation(scene, root, turn) == SCENE_OK, "turn +Z front toward -Z");
    gltf_placement_t place = { .parent = root };
    size_t needed = 0;
    gltf_status_t status = gltf_scene_add(scene, &needed, asset, place);
    if (!test_check(status == GLTF_OK && needed == 2 && scene->count == 3, "attach hierarchy"))
        return;
    scene_update(scene);
    mat4_t world = scene->nodes[2].world;
    test_check(scene->nodes[1].parent == root && scene->nodes[2].parent == 1, "parent first");
    test_check(scene->nodes[2].pose == SCENE_POSE_TRS && scene->nodes[2].position.z == 2,
               "retain editable local translation");
    test_check(test_near_vec(mat_translation(world), vec_make(2, 0, -4)), "inherited TRS");
    vec3_t front = mat_mul_dir(world, vec_make(0, 0, 1));
    test_check(test_near_vec(front, vec_make(0, 0, -2)), "scaled glTF front faces engine -Z");
}

static void test_gltf_pair(scene_t *scene)
{
    gltf_asset_t *asset = NULL;
    gltf_status_t status = gltf_asset_create(&asset, GLTF_TEST_PAIR);
    if (!test_check(status == GLTF_OK, "relative binary buffer and escaped PNG path"))
        return;
    gltf_info_t info = gltf_asset_info(asset);
    test_check(info.nodes == 2 && info.slots == 3 && info.meshes == 2, "split primitives");
    test_check(scene_init(scene) == SCENE_OK, "clear glTF test scene");
    size_t needed = 0;
    gltf_placement_t place = { .parent = NN_NONE };
    status = gltf_scene_add(scene, &needed, asset, place);
    if (test_check(status == GLTF_OK && scene->count == 3, "attach both primitives")) {
        scene_update(scene);
        test_check(scene->nodes[2].parent == 1 &&
                   test_near_vec(mat_translation(scene->nodes[2].world), vec_make(1, 0, 4)),
                   "second primitive inherits first transform");
        test_check(scene->nodes[1].material.tint.y == 0.495f &&
                   scene->nodes[2].material.tint.y == 1, "independent primitive materials");
    }
    test_gltf_capacity(scene, asset);
    gltf_asset_destroy(asset);
}

static void test_gltf_capacity(scene_t *scene, const gltf_asset_t *asset)
{
    test_check(scene_init(scene) == SCENE_OK, "clear glTF test scene");
    size_t anchor = NN_NONE;
    for (size_t i = 0; i < SCENE_MAX_NODES - 2; i++) {
        if (!test_check(scene_add(scene, &anchor, NN_NONE) == SCENE_OK, "fill scene"))
            return;
    }
    test_check(scene_remove(scene, 0) == SCENE_OK, "leave a hole below the anchor");
    scene_t *before = malloc(sizeof(*before));
    if (!test_check(before != NULL, "allocate original scene"))
        return;
    memcpy(before, scene, sizeof(*before));
    size_t needed = 0;
    gltf_placement_t place = { .parent = anchor };
    gltf_status_t status = gltf_scene_add(scene, &needed, asset, place);
    test_check(status == GLTF_ERR_CAPACITY && needed == 3, "report all slots needed");
    test_check(memcmp(scene, before, sizeof(*scene)) == 0, "no partial placement");
    free(before);
}

static void test_gltf_block(void)
{
    gltf_asset_t *asset = NULL;
    gltf_status_t status = gltf_asset_create(&asset, GLTF_TEST_BLOCK);
    if (!test_check(status == GLTF_OK, "textured binary block"))
        return;
    const gltf_mesh_t *mesh = gltf_asset_mesh(asset, 0);
    test_check(mesh && mesh->cpu.index_count == 36 && mesh->image == 0,
               "32-bit block indices and embedded image");
    test_check(gltf_asset_mesh(asset, 1) == NULL, "invalid primitive index");
    gltf_asset_destroy(asset);
}

static void test_gltf_box(scene_t *scene)
{
    gltf_asset_t *asset = NULL;
    gltf_status_t status = gltf_asset_create(&asset, GLTF_TEST_BOX);
    if (!test_check(status == GLTF_OK, "Khronos Box imports"))
        return;
    gltf_info_t info = gltf_asset_info(asset);
    test_check(info.nodes == 2 && info.meshes == 1 && info.materials == 1, "Box counts");
    const gltf_mesh_t *mesh = gltf_asset_mesh(asset, 0);
    test_check(mesh && mesh->cpu.vertex_count == 24 && mesh->cpu.index_count == 36 &&
               mesh->cpu.indices[0] < 24 && mesh->material.tint.x == 0.8f, "Box primitive");
    test_check(scene_init(scene) == SCENE_OK, "clear glTF test scene");
    size_t needed = 0;
    gltf_placement_t place = { .parent = NN_NONE };
    status = gltf_scene_add(scene, &needed, asset, place);
    gltf_asset_destroy(asset);
    if (test_check(status == GLTF_OK && scene->count == 2, "place Box")) {
        scene_update(scene);
        test_check(test_near_vec(mat_up_axis(scene->nodes[1].world), vec_make(0, 0, -1)),
                   "Box inherits its parent's matrix after asset release");
    }
}

static void test_gltf_marker(void)
{
    gltf_asset_t *asset = NULL;
    gltf_status_t status = gltf_asset_create(&asset, GLTF_TEST_MARKER);
    if (!test_check(status == GLTF_OK, "Blender marker imports"))
        return;
    gltf_info_t info = gltf_asset_info(asset);
    test_check(info.nodes == 2 && info.meshes == 7 && info.materials == 4 && info.slots == 7,
               "Blender marker counts");
    const gltf_mesh_t *mesh = gltf_asset_mesh(asset, 0);
    test_check(mesh && mesh->tangents && fabsf(mesh->tangents[0].sign) == 1,
               "Blender tangent handedness");
    gltf_asset_destroy(asset);
}

static void test_gltf_failures(const char *dir)
{
    size_t count = sizeof(GLTF_TEST_INVALID) / sizeof(GLTF_TEST_INVALID[0]);
    for (size_t i = 0; i < count; i++) {
        const gltf_test_case_t *item = &GLTF_TEST_INVALID[i];
        gltf_asset_t *asset = NULL;
        const uint8_t *bytes = (const uint8_t *)item->json;
        gltf_status_t status = gltf_asset_create_memory(&asset, bytes, strlen(item->json));
        test_check(status == item->status && !asset, item->label);
        gltf_asset_destroy(asset);
    }
    char path[PATH_BYTES] = {0};
    bool written = test_path(path, dir, "missing.gltf") && test_write_text(path, GLTF_TEST_MISSING);
    if (!test_check(written, "write missing-buffer fixture"))
        return;
    gltf_asset_t *asset = NULL;
    gltf_status_t status = gltf_asset_create(&asset, path);
    test_check(status == GLTF_ERR_FILE && !asset, "missing external buffer");
    gltf_asset_destroy(asset);
}
