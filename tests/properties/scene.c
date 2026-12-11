/* Models slot lifetimes independently of engine generations and checks retained references. */

#include <assert.h>
#include <stdio.h>

#include "nn3d/scene.h"
#include "property.h"

enum { PROPERTY_SCENE_OPS = 2048, PROPERTY_REF_CAPACITY = 32 };
typedef enum { PROP_ADD, PROP_REMOVE, PROP_CAPTURE, PROP_RESOLVE, PROP_OP_COUNT } property_op_t;

typedef struct {
    size_t identity; /* Assigned by the model on each successful add. Zero means never used. */
    size_t parent;
    bool live;
} property_slot_t;

typedef struct {
    nn_ref_t ref;
    size_t identity;
    size_t slot;
} property_ref_t;

typedef struct {
    scene_t scene;
    property_rng_t rng;
    property_slot_t slots[SCENE_MAX_NODES];
    property_ref_t refs[PROPERTY_REF_CAPACITY];
    size_t identities;
    size_t ref_count;
    size_t next_ref;
    size_t removals;
    size_t reuse;
    size_t children;
    size_t live_hits;
    size_t stale_hits;
    size_t replaced_hits;
} property_scene_t;

/* Executes one generated scene operation against both the engine and the model. */
static bool property_execute(property_scene_t *model, property_op_t op);

/* Selects a slot within the used range, including holes. */
static size_t property_pick_slot(property_scene_t *model);

/* Checks allocation above a live parent against all free slots permitted by the model. */
static bool property_add(property_scene_t *model);

/* Predicts vacant-slot, non-leaf and successful leaf removals. */
static bool property_remove(property_scene_t *model);

/* Retains a reference together with the model's independent allocation identity. */
static bool property_capture(property_scene_t *model);

/* Rechecks a retained reference, including ones whose slot now holds a different node. */
static bool property_resolve(property_scene_t *model);

/* Checks the graph's live slots and parent links against the model after each operation. */
static bool property_graph_valid(const property_scene_t *model);

bool property_scene(uint32_t seed)
{
    /* The configured scene may exceed the small WebAssembly stack. */
    static property_scene_t model;
    model = (property_scene_t){ .rng = { .state = seed } };
    if (scene_init(&model.scene) != SCENE_OK)
        return false;
    for (size_t i = 0; i < PROPERTY_SCENE_OPS; i++) {
        property_op_t op = (property_op_t)(property_next(&model.rng) % PROP_OP_COUNT);
        if (!property_execute(&model, op) || !property_graph_valid(&model)) {
            fprintf(stderr, "Scene operation %zu (kind %d) disagreed with model\n", i, op);
            return false;
        }
    }
    printf("Scene removals %zu, slot reuses %zu, children %zu, live resolves %zu, "
           "stale resolves %zu, stale after reuse %zu\n", model.removals, model.reuse,
           model.children, model.live_hits, model.stale_hits, model.replaced_hits);
    return model.removals && model.reuse && model.children && model.live_hits &&
           model.stale_hits && model.replaced_hits;
}

static bool property_execute(property_scene_t *model, property_op_t op)
{
    assert(model != NULL);
    switch (op) {
    case PROP_ADD:
        return property_add(model);
    case PROP_REMOVE:
        return property_remove(model);
    case PROP_CAPTURE:
        return property_capture(model);
    case PROP_RESOLVE:
        return property_resolve(model);
    default:
        return false;
    }
}

static size_t property_pick_slot(property_scene_t *model)
{
    assert(model != NULL);
    size_t range = model->scene.count;
    return range == 0 ? 0 : property_next(&model->rng) % range;
}

static bool property_add(property_scene_t *model)
{
    assert(model != NULL);
    size_t parent = property_pick_slot(model);
    if (!model->slots[parent].live || (property_next(&model->rng) & 1u) == 0)
        parent = NN_NONE;
    size_t lower = parent == NN_NONE ? 0 : parent + 1;
    bool space = false;
    for (size_t i = lower; i < SCENE_MAX_NODES; i++)
        space |= !model->slots[i].live;
    size_t slot = NN_NONE;
    scene_status_t status = scene_add(&model->scene, &slot, parent);
    if (!space)
        return status == SCENE_ERR_FULL;
    if (status != SCENE_OK || slot < lower || slot >= SCENE_MAX_NODES || model->slots[slot].live)
        return false;
    model->reuse += model->slots[slot].identity != 0;
    model->children += parent != NN_NONE;
    model->identities++;
    model->slots[slot] = (property_slot_t){ .identity = model->identities, .parent = parent,
                                           .live = true };
    return true;
}

static bool property_remove(property_scene_t *model)
{
    assert(model != NULL);
    size_t slot = property_pick_slot(model);
    scene_status_t status = scene_remove(&model->scene, slot);
    if (!model->slots[slot].live)
        return status == SCENE_ERR_BOUNDS;
    for (size_t i = slot + 1; i < SCENE_MAX_NODES; i++) {
        if (model->slots[i].live && model->slots[i].parent == slot)
            return status == SCENE_ERR_CHILDREN;
    }
    if (status != SCENE_OK)
        return false;
    model->slots[slot].live = false;
    model->removals++;
    return true;
}

static bool property_capture(property_scene_t *model)
{
    assert(model != NULL);
    size_t slot = property_pick_slot(model);
    nn_ref_t ref = NN_REF_NONE;
    scene_status_t status = scene_capture_ref(&model->scene, &ref, slot);
    if (!model->slots[slot].live)
        return status == SCENE_ERR_BOUNDS;
    if (status != SCENE_OK || ref.slot != slot || ref.generation == 0)
        return false;
    model->refs[model->next_ref] = (property_ref_t){
        .ref = ref, .slot = slot, .identity = model->slots[slot].identity
    };
    model->next_ref = (model->next_ref + 1) % PROPERTY_REF_CAPACITY;
    if (model->ref_count < PROPERTY_REF_CAPACITY)
        model->ref_count++;
    return true;
}

static bool property_resolve(property_scene_t *model)
{
    assert(model != NULL);
    if (model->ref_count == 0)
        return true;
    property_ref_t saved = model->refs[property_next(&model->rng) % model->ref_count];
    property_slot_t current = model->slots[saved.slot];
    size_t slot = NN_NONE;
    scene_status_t status = scene_resolve_ref(&model->scene, &slot, saved.ref);
    if (current.live && current.identity == saved.identity) {
        model->live_hits++;
        return status == SCENE_OK && slot == saved.slot;
    }
    model->stale_hits++;
    model->replaced_hits += current.live;
    return status == SCENE_ERR_STALE && slot == NN_NONE;
}

static bool property_graph_valid(const property_scene_t *model)
{
    assert(model != NULL);
    if (model->scene.count > SCENE_MAX_NODES)
        return false;
    for (size_t i = 0; i < SCENE_MAX_NODES; i++) {
        const scene_node_t *node = &model->scene.nodes[i];
        bool live = i < model->scene.count && node->occupied;
        property_slot_t slot = model->slots[i];
        if (live != slot.live || (live && slot.parent != node->parent))
            return false;
        if (live && slot.parent != NN_NONE && (slot.parent >= i || !model->slots[slot.parent].live))
            return false;
    }
    return true;
}
