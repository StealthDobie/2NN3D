#include <errno.h>
#include <signal.h>
#include <stdlib.h>
#include <time.h>

#include "nn3d/server_main.h"

enum { NS_PER_SECOND = 1000000000, MAX_SLEEP_NS = 50000000 };
static volatile sig_atomic_t stopping;

/* Signal handlers only set the process stop flag. */
static void request_stop(int number);
/* Reads the flag from the simulation thread. */
static bool should_stop(void *context);
/* Reads elapsed time independently of wall clock changes. */
static bool monotonic(void *context, uint64_t *ns);
/* Bound the interval between stop checks even if signalled just before sleep. */
static bool pause_loop(void *context, uint64_t ns);

int main(int argc, char **argv)
{
    struct sigaction action = {.sa_handler = request_stop};
    if (sigemptyset(&action.sa_mask) || sigaction(SIGINT, &action, NULL) ||
        sigaction(SIGTERM, &action, NULL))
        return EXIT_FAILURE;
    server_app_t app = {0};
    if (!server_create(&app, argc, argv))
        return EXIT_FAILURE;
    server_stats_t stats = {0};
    server_time_t clock = {NULL, monotonic, pause_loop, should_stop};
    bool ok = server_run(&app, clock, &stats);
    server_destroy(&app, &stats);
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}

static void request_stop(int number)
{
    (void)number;
    stopping = 1;
}

static bool should_stop(void *context)
{
    (void)context;
    return stopping != 0;
}

static bool monotonic(void *context, uint64_t *ns)
{
    (void)context;
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t))
        return false;
    *ns = (uint64_t)t.tv_sec * NS_PER_SECOND + (uint64_t)t.tv_nsec;
    return true;
}

static bool pause_loop(void *context, uint64_t ns)
{
    (void)context;
    struct timespec t = {.tv_nsec = ns > MAX_SLEEP_NS ? MAX_SLEEP_NS : (long)ns};
    return nanosleep(&t, NULL) == 0 || errno == EINTR;
}
