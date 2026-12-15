/* The native test course uses the same axle frame as the exported web truck. */
#include "truck.h"

#include <math.h>

#include "demo_actions.h"

const float TRUCK_RADIUS_M = 0.98f;
static const float TRUCK_TIRE_M = 0.432f;
static const float TRUCK_HALF_TRACK_M = 0.902f;
static const float TRUCK_FRONT_M = 1.78f;
static const float TRUCK_REAR_M = 1.73f;
static const float TRUCK_PIVOT_TOLERANCE_M = 0.002f;
static const float TRUCK_ACCEL_MPS2 = 5.8f;
static const float TRUCK_BRAKE_MPS2 = 10;
static const float TRUCK_PARK_MPS2 = 16;
static const float TRUCK_DRAG_MPS2 = 1.1f;
static const float TRUCK_REVERSE_MPS = 4;
static const float TRUCK_STEER_RAD = 0.56f;
static const float TRUCK_RACK_RAD_S = 2.4f;
static const float TRUCK_TRAVEL_M = 0.18f;
static const float TRUCK_ACTUATOR_RAD = 0.48f;
static const float TRUCK_SNAP_M = 0.12f;
static const float TRUCK_MIN_NORMAL_Y = 0.70f;
static const float TRUCK_TAU = 6.2831853f;
static const float TRUCK_HALF = 0.5f;
static const float TRUCK_EDGE_M = 3;
static const float TRUCK_REVIEW_RAD = 0.85f;

/* Return the centre of an unloaded wheel relative to the shell, in metres. */
static vec3_t truck_hub(size_t i);

/* Advance toward target by at most step, without overshoot. */
static float truck_approach(float value, float target, float step);

/* Sample ground height at each wheel, in the yaw-only player frame. */
static bool truck_heights(float *out, vec3_t centre, vec3_t forward, const terrain_t *terrain);

/* Steer each front hub about a common turning centre, then roll in wheel space. */
static bool truck_wheel(truck_t *truck, scene_t *scene, size_t i, float travel, float dt_s);

bool truck_attach(truck_t *truck, scene_t *scene, size_t player,
                  const gltf_asset_t *model, const gltf_gpu_t *gpu)
{
    if (!truck || !scene || !model)
        return false;
    *truck = (truck_t){0};
    gltf_placement_t placement = {.parent = player, .gpu = gpu};
    size_t needed = 0;
    if (gltf_scene_add(scene, &needed, model, placement) != GLTF_OK)
        return false;
    size_t shell = NN_NONE;
    for (size_t i = player + 1; i < scene->count; i++) {
        if (scene->nodes[i].occupied && scene->nodes[i].parent == player) {
            if (shell != NN_NONE)
                return false;
            shell = i;
        }
    }
    if (shell == NN_NONE || scene_capture_ref(scene, &truck->shell, shell) != SCENE_OK)
        return false;
    for (size_t i = 0; i < TRUCK_WHEELS; i++) {
        size_t found = NN_NONE;
        for (size_t slot = shell + 1; slot < scene->count; slot++) {
            const scene_node_t *node = &scene->nodes[slot];
            if (!node->occupied || node->parent != shell || node->pose != SCENE_POSE_TRS)
                continue;
            if (vec_near(node->position, truck_hub(i), TRUCK_PIVOT_TOLERANCE_M)) {
                if (found != NN_NONE)
                    return false;
                found = slot;
            }
        }
        if (found == NN_NONE || scene_capture_ref(scene, &truck->wheels[i], found) != SCENE_OK)
            return false;
    }
    return true;
}

static vec3_t truck_hub(size_t i)
{
    bool left = i == TRUCK_FL || i == TRUCK_RL;
    return vec_make(left ? -TRUCK_HALF_TRACK_M : TRUCK_HALF_TRACK_M, TRUCK_TIRE_M,
                    i < TRUCK_RL ? -TRUCK_FRONT_M : TRUCK_REAR_M);
}

static float truck_approach(float value, float target, float step)
{
    return value + vec_clampf(target - value, -step, step);
}

bool truck_drive(truck_t *truck, physics_world_t *world, size_t body, const input_t *input,
                 float dt_s)
{
    if (!truck || !world || !input || !isfinite(dt_s) || dt_s <= 0)
        return false;
    vec3_t velocity = vec_zero();
    if (physics_velocity(world, &velocity, body) != PHYSICS_OK)
        return false;
    physics_body_t *car = &world->bodies[body];
    vec3_t forward = vec_make(-sinf(truck->heading_rad), 0, -cosf(truck->heading_rad));
    float target = -input_axis(input, DEMO_ACTION_STRAFE) * TRUCK_STEER_RAD;
    truck->steer_rad = truck_approach(truck->steer_rad, target, TRUCK_RACK_RAD_S * dt_s);
    if (!car->on_ground)
        return true;

    float pedal = input_axis(input, DEMO_ACTION_FORWARD);
    float speed = vec_dot(velocity, forward);
    if (input_axis(input, DEMO_ACTION_JUMP) > 0) {
        speed = truck_approach(speed, 0, TRUCK_PARK_MPS2 * dt_s);
    } else if (pedal * speed < 0) {
        speed = truck_approach(speed, 0, TRUCK_BRAKE_MPS2 * fabsf(pedal) * dt_s);
    } else if (pedal == 0) {
        speed = truck_approach(speed, 0, TRUCK_DRAG_MPS2 * dt_s);
    } else {
        speed += pedal * TRUCK_ACCEL_MPS2 * dt_s;
    }
    speed = vec_clampf(speed, -TRUCK_REVERSE_MPS, car->max_horizontal_mps);
    float curvature = tanf(truck->steer_rad) / (TRUCK_FRONT_M + TRUCK_REAR_M);
    float yaw = remainderf(truck->heading_rad + dt_s * speed * curvature, TRUCK_TAU);
    truck->heading_rad = yaw;
    car->motion = (physics_motion_t){
        .own_friction = true, .walkable_y = TRUCK_MIN_NORMAL_Y,
        .follow_ground = true, .snap_m = TRUCK_SNAP_M
    };
    velocity.x = -sinf(yaw) * speed;
    velocity.z = -cosf(yaw) * speed;
    return physics_set_velocity(world, body, velocity) == PHYSICS_OK;
}

static bool truck_heights(float *out, vec3_t centre, vec3_t forward, const terrain_t *terrain)
{
    vec3_t right = vec_cross(forward, vec_up());
    for (size_t i = 0; i < TRUCK_WHEELS; i++) {
        vec3_t hub = truck_hub(i);
        vec3_t position = vec_add(centre, vec_sub(vec_scale(right, hub.x),
                                                  vec_scale(forward, hub.z)));
        if (terrain_surface_height(terrain, &out[i], position.x, position.z) != TERRAIN_OK)
            return false;
    }
    return true;
}

bool truck_pose(truck_t *truck, physics_world_t *world, size_t body, const terrain_t *terrain,
                float dt_s)
{
    if (!truck || !world || !terrain || !terrain->grid || !isfinite(dt_s) || dt_s < 0)
        return false;
    scene_t *scene = world->scene;
    vec3_t velocity = vec_zero();
    size_t shell = NN_NONE;
    size_t player = NN_NONE;
    vec3_t centre = vec_zero();
    if (physics_velocity(world, &velocity, body) != PHYSICS_OK ||
        scene_resolve_ref(scene, &player, world->bodies[body].node) != SCENE_OK ||
        scene_resolve_ref(scene, &shell, truck->shell) != SCENE_OK ||
        scene_position(scene, &centre, player) != SCENE_OK)
        return false;

    float half = (float)(terrain->grid - 1) * terrain->cell_m * TRUCK_HALF;
    float edge = fmaxf(0, half - TRUCK_EDGE_M);
    if (fabsf(centre.x) > edge || fabsf(centre.z) > edge) {
        centre.x = vec_clampf(centre.x, -edge, edge);
        centre.z = vec_clampf(centre.z, -edge, edge);
        velocity = vec_zero();
        if (scene_set_position(scene, player, centre) != SCENE_OK ||
            physics_set_velocity(world, body, velocity) != PHYSICS_OK)
            return false;
    }
    if (dt_s == 0) {
        vec3_t angles = vec_zero();
        if (scene_euler(scene, &angles, player) != SCENE_OK)
            return false;
        truck->heading_rad = angles.y;
        truck->orbit_rad = TRUCK_REVIEW_RAD;
        truck->steer_rad = 0;
    }
    vec3_t forward = vec_make(-sinf(truck->heading_rad), 0, -cosf(truck->heading_rad));
    truck->speed_mps = vec_dot(velocity, forward);
    float h[TRUCK_WHEELS];
    if (!truck_heights(h, centre, forward, terrain))
        return false;
    float front = (h[TRUCK_FL] + h[TRUCK_FR]) * TRUCK_HALF;
    float rear = (h[TRUCK_RL] + h[TRUCK_RR]) * TRUCK_HALF;
    float pitch = atan2f(front - rear, TRUCK_FRONT_M + TRUCK_REAR_M);
    float bank = (h[TRUCK_FR] - h[TRUCK_FL] + h[TRUCK_RR] - h[TRUCK_RL]) * TRUCK_HALF;
    float roll = atan2f(bank * TRUCK_HALF, TRUCK_HALF_TRACK_M);
    pitch = vec_clampf(pitch, -TRUCK_ACTUATOR_RAD, TRUCK_ACTUATOR_RAD);
    roll = vec_clampf(roll, -TRUCK_ACTUATOR_RAD, TRUCK_ACTUATOR_RAD);
    float ground = centre.y - TRUCK_RADIUS_M;
    float lift = (front + rear) * TRUCK_HALF - ground;
    lift = vec_clampf(lift, -TRUCK_TRAVEL_M, TRUCK_TRAVEL_M);
    vec3_t position = vec_make(0, lift - TRUCK_RADIUS_M, 0);
    /* The spherical root carries the chase boom. Counter-rotate its child so inspecting
     * the truck never changes its heading, wheel contacts or drive inputs. */
    vec3_t orbit = vec_make(0, truck->heading_rad + truck->orbit_rad, 0);
    vec3_t attitude = vec_make(pitch, -truck->orbit_rad, roll);
    if (scene_set_euler(scene, player, orbit) != SCENE_OK ||
        scene_set_position(scene, shell, position) != SCENE_OK ||
        scene_set_euler(scene, shell, attitude) != SCENE_OK)
        return false;
    for (size_t i = 0; i < TRUCK_WHEELS; i++) {
        vec3_t hub = truck_hub(i);
        float slope = hub.x * sinf(roll) * cosf(pitch) - hub.z * sinf(pitch);
        float travel = h[i] - ground - lift - slope;
        if (!truck_wheel(truck, scene, i, travel, dt_s))
            return false;
    }
    return true;
}

static bool truck_wheel(truck_t *truck, scene_t *scene, size_t i, float travel, float dt_s)
{
    size_t slot = NN_NONE;
    if (scene_resolve_ref(scene, &slot, truck->wheels[i]) != SCENE_OK)
        return false;
    vec3_t hub = truck_hub(i);
    hub.y += vec_clampf(travel, -TRUCK_TRAVEL_M, TRUCK_TRAVEL_M);
    float turn = tanf(truck->steer_rad);
    float ratio = 1 + hub.x * turn / (TRUCK_FRONT_M + TRUCK_REAR_M);
    float steer = i < TRUCK_RL ? atan2f(turn, ratio) : 0;
    float distance = truck->speed_mps * dt_s * ratio / cosf(steer);
    float spin = dt_s > 0 ? truck->spin_rad[i] - distance / TRUCK_TIRE_M : 0;
    truck->spin_rad[i] = fmodf(spin, TRUCK_TAU);
    vec3_t angles = vec_make(truck->spin_rad[i], steer, 0);
    return scene_set_position(scene, slot, hub) == SCENE_OK &&
           scene_set_euler(scene, slot, angles) == SCENE_OK;
}
