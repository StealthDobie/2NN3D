/* Exercise worker lanes and compare independent flight paths with serial execution. */
#include "nn3d/flight.h"
#include "nn3d/gate.h"
#include "nn3d/jobs.h"

#include <math.h>
#include <stdio.h>
#ifdef NN3D_JOB_THREADS
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>

typedef struct {
    size_t first;
    atomic_bool returned;
} test_order_t;
#endif

enum { TEST_LANES = 3 };
static const float TURNS[] = {-0.3f, -0.15f, -0.1f, -0.05f, 0, 0.05f, 0.1f, 0.15f, 0.3f};
enum { TEST_FLIGHTS = sizeof(TURNS) / sizeof(TURNS[0]) };

typedef struct {
    const gate_course_t *course;
    double split[TEST_FLIGHTS];
} test_paths_t;

typedef struct {
    jobs_t *pool;
    size_t hits[JOBS_MAX_ITEMS];
    bool nested_busy;
#ifdef NN3D_JOB_THREADS
    pthread_t lanes[TEST_LANES];
#endif
} test_batch_t;

/* Record every callback, deliberately failing out of the caller's lane. */
static bool test_item(void *context, size_t index);

#ifdef NN3D_JOB_THREADS
/* Force the two worker failures to return in a chosen order without using a timer. */
static bool test_ordered_failure(void *context, size_t index);

/* The smaller failing index wins in either callback order with two workers. */
static bool test_failure_order(jobs_t *pool);
#endif

/* Check every lane, first-error reduction, input validation and reuse after failure. */
static bool test_batch(jobs_t *pool, size_t expected);

/* Record the first crossing time for one fixed turn, or zero for a miss. */
static bool test_path(void *context, size_t index);

/* Compare every steering choice with direct execution, including hits and misses. */
static bool test_flights(jobs_t *pool);

/* Release idle and active-then-idle pools repeatedly. */
static bool test_lifetime(void);

int main(void)
{
    if (!test_lifetime())
        return 1;
    for (size_t workers = 0; workers < TEST_LANES; ++workers) {
        jobs_t *pool = NULL;
        if (jobs_create(&pool, workers) != JOBS_OK)
            return 1;
#ifdef NN3D_JOB_THREADS
        size_t expected = workers;
#else
        size_t expected = 0;
#endif
        bool ok = test_batch(pool, expected) && test_flights(pool);
        if (jobs_destroy(pool) != JOBS_OK || !ok) {
            fprintf(stderr, "Job checks failed for %zu workers\n", expected);
            return 1;
        }
        printf("PASS %zu requested, %zu workers\n", workers, expected);
    }
    return 0;
}

static bool test_item(void *context, size_t index)
{
    test_batch_t *trial = context;
    trial->hits[index]++;
#ifdef NN3D_JOB_THREADS
    if (index < TEST_LANES)
        trial->lanes[index] = pthread_self();
#endif
    if (index == 1) {
        trial->nested_busy = jobs_run(trial->pool, (jobs_batch_t){0}, NULL) == JOBS_ERR_BUSY &&
                             jobs_destroy(trial->pool) == JOBS_ERR_BUSY;
    }
    return index != 1 && index != 2 && index != 3;
}

#ifdef NN3D_JOB_THREADS
static bool test_ordered_failure(void *context, size_t index)
{
    test_order_t *order = context;
    /* Reaching the next item in the stripe proves the first callback returned. */
    if (index == order->first + TEST_LANES)
        atomic_store(&order->returned, true);
    if (index != 1 && index != 2)
        return true;
    if (index != order->first) {
        while (!atomic_load(&order->returned))
            sched_yield();
    }
    return false;
}

static bool test_failure_order(jobs_t *pool)
{
    for (size_t first = 1; first <= 2; ++first) {
        test_order_t order = {.first = first};
        atomic_init(&order.returned, false);
        jobs_batch_t pair = {.execute = test_ordered_failure, .context = &order,
                             .count = 2 * TEST_LANES};
        size_t failed = SIZE_MAX;
        if (jobs_run(pool, pair, &failed) != JOBS_ERR_TASK || failed != 1)
            return false;
    }
    return true;
}
#endif

static bool test_batch(jobs_t *pool, size_t expected)
{
    static test_batch_t trial;
    trial = (test_batch_t){.pool = pool};
    jobs_batch_t batch = {.execute = test_item, .context = &trial, .count = JOBS_MAX_ITEMS};
    size_t failed = 0;
    if (jobs_workers(pool) != expected ||
        jobs_run(pool, batch, &failed) != JOBS_ERR_TASK || failed != 1 || !trial.nested_busy)
        return false;
    for (size_t i = 0; i < JOBS_MAX_ITEMS; ++i) {
        if (trial.hits[i] != 1)
            return false;
    }
#ifdef NN3D_JOB_THREADS
    for (size_t i = 0; i <= expected; ++i) {
        for (size_t j = 0; j < i; ++j) {
            if (pthread_equal(trial.lanes[i], trial.lanes[j]))
                return false;
        }
    }
    if (expected == 2 && !test_failure_order(pool))
        return false;
#endif
    batch.count = SIZE_MAX;
    if (jobs_run(pool, batch, &failed) != JOBS_ERR_ARG || failed != 1)
        return false;
    batch.count = 1;
    if (jobs_run(pool, batch, &failed) != JOBS_OK || failed != SIZE_MAX || trial.hits[0] != 2)
        return false;
    batch.execute = NULL;
    return jobs_run(pool, batch, NULL) == JOBS_ERR_ARG &&
           jobs_run(NULL, batch, NULL) == JOBS_ERR_ARG &&
           jobs_run(pool, (jobs_batch_t){0}, NULL) == JOBS_OK;
}

static bool test_path(void *context, size_t index)
{
    static const flight_cfg_t cfg = {
        .tuning = {.yaw_rad_s = 1.55f, .cruise_mps = 44, .drive_mps2 = 52}
    };
    static const float step_s = 1.0f / 120;
    test_paths_t *paths = context;
    flight_command_t command = {.turn = TURNS[index], .throttle = 1};
    gate_run_t run = {0};
    flight_t flight;
    if (flight_init(&flight, &cfg) != FLIGHT_OK || flight_latch(&flight, &command) != FLIGHT_OK)
        return false;
    for (size_t tick = 0; tick < 240 && !run.next; ++tick) {
        flight_path_t path;
        if (flight_step(&flight, &path, step_s) != FLIGHT_OK)
            return false;
        gate_move_t move = {.from = path.from, .to = path.to, .dt_s = step_s};
        if (gate_advance(paths->course, &run, move) != GATE_OK)
            return false;
    }
    paths->split[index] = run.gate_s;
    return true;
}

static bool test_flights(jobs_t *pool)
{
    static const char text[] = "gate 0 0 -62 0 0 -1\n";
    gate_t gate;
    gate_course_t course = {.gates = &gate, .capacity = 1, .radius_m = 9};
    if (gate_read(&course, NULL, text, sizeof(text) - 1) != GATE_OK)
        return false;
    test_paths_t serial = {.course = &course};
    test_paths_t parallel = {.course = &course};
    jobs_batch_t batch = {.execute = test_path, .context = &parallel, .count = TEST_FLIGHTS};
    if (jobs_run(pool, batch, NULL) != JOBS_OK)
        return false;
    for (size_t i = 0; i < TEST_FLIGHTS; ++i) {
        if (!test_path(&serial, i) || serial.split[i] != parallel.split[i])
            return false;
    }
    double straight = parallel.split[TEST_FLIGHTS / 2];
    return straight > 1 && straight < 2 && parallel.split[0] == 0 &&
           parallel.split[TEST_FLIGHTS / 2 + 1] > straight;
}

static bool test_lifetime(void)
{
    jobs_t *pool = NULL;
    if (jobs_create(NULL, 0) != JOBS_ERR_ARG ||
        jobs_create(&pool, JOBS_MAX_WORKERS + 1) != JOBS_ERR_ARG ||
        jobs_workers(NULL) != 0 || jobs_destroy(NULL) != JOBS_OK)
        return false;
    for (size_t i = 0; i < 8; ++i) {
        if (jobs_create(&pool, JOBS_MAX_WORKERS) != JOBS_OK || jobs_destroy(pool) != JOBS_OK)
            return false;
    }
    return true;
}
