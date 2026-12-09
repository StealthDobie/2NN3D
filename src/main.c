/* main.c: process entry for the playable demo and the frame self-test. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app.h"

/* Deviation: the C runtime requires int main. The process status is not a module enum. */
int main(int argc, char **argv)
{
    bool self_test = false;
    app_t *app = NULL;
    int code = 1;

    if (argc > 1 && argv[1] != NULL && strcmp(argv[1], "--self-test") == 0)
        self_test = true;
    app = calloc(1, sizeof(*app));
    if (app == NULL)
        return code;
    if (app_init(app, self_test) != APP_OK) {
        fprintf(stderr, "%s\n", app_last_error(app));
        app_shutdown(app);
        free(app);
        return code;
    }
    if (self_test) {
        if (app_self_test(app) == APP_OK)
            code = 0;
        else
            fprintf(stderr, "%s\n", app_last_error(app));
    } else if (app_run(app) == APP_OK) {
        code = 0;
    }
    app_shutdown(app);
    free(app);
    return code;
}
