/* server_entry.c: POSIX signal handling and monotonic time for the server host. */

#include <assert.h>
#include <errno.h>
#include <signal.h>
#include <stdlib.h>
#include <time.h>

#include "nn3d/server_main.h"

enum {
    SERVER_ENTRY_NS_PER_S = 1000000000,
    SERVER_ENTRY_MAX_SLEEP_NS = 50000000
};
static volatile sig_atomic_t server_entry_stopping;

/* Signal handlers only set the process stop flag. */
static void server_entry_stop(int number);
/* Read the flag on the simulation thread. No clock context required. */
static bool server_entry_is_stopping(void *context);
/* Write monotonic time to borrowed storage, or return ERR_CLOCK. */
static server_status_t server_entry_now(void *context, uint64_t *out_ns);
/* Wake periodically to check for signals. Non-interrupt failures return ERR_SLEEP. */
static server_status_t server_entry_sleep(void *context, uint64_t duration_ns);

int main(int argc, char **argv)
{
    static const server_time_hooks_t hooks = {
        .now = server_entry_now, .sleep = server_entry_sleep, .stop = server_entry_is_stopping
    };
    struct sigaction action = {.sa_handler = server_entry_stop};
    int result = sigemptyset(&action.sa_mask);
    if (result != 0)
        return EXIT_FAILURE;
    result = sigaction(SIGINT, &action, NULL);
    if (result != 0)
        return EXIT_FAILURE;
    result = sigaction(SIGTERM, &action, NULL);
    if (result != 0)
        return EXIT_FAILURE;
    server_app_t app = {0};
    server_status_t status = server_app_init(&app, argc, argv);
    if (status != SERVER_OK)
        return EXIT_FAILURE;
    server_stats_t stats = {0};
    status = server_run(&app, &stats, (server_time_t){.hooks = &hooks});
    server_app_deinit(&app, &stats);
    return status == SERVER_OK ? EXIT_SUCCESS : EXIT_FAILURE;
}

static void server_entry_stop(int number)
{
    (void)number;
    /* POSIX signal handlers cannot safely call assert. */
    server_entry_stopping = 1;
}

static bool server_entry_is_stopping(void *context)
{
    (void)context;
    return server_entry_stopping != 0;
}

static server_status_t server_entry_now(void *context, uint64_t *out_ns)
{
    (void)context;
    assert(out_ns != NULL);
    struct timespec now = {0};
    int result = clock_gettime(CLOCK_MONOTONIC, &now);
    if (result != 0)
        return SERVER_ERR_CLOCK;
    *out_ns = (uint64_t)now.tv_sec * SERVER_ENTRY_NS_PER_S + (uint64_t)now.tv_nsec;
    return SERVER_OK;
}

static server_status_t server_entry_sleep(void *context, uint64_t duration_ns)
{
    (void)context;
    long delay = duration_ns > SERVER_ENTRY_MAX_SLEEP_NS ? SERVER_ENTRY_MAX_SLEEP_NS
                                                        : (long)duration_ns;
    struct timespec request = {.tv_nsec = delay};
    int result = nanosleep(&request, NULL);
    return result == 0 || errno == EINTR ? SERVER_OK : SERVER_ERR_SLEEP;
}
