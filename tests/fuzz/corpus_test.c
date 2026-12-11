/* Runs checked-in OBJ inputs through the production loader in ordinary CTest builds. */

#include <stdio.h>
#include <string.h>

#include "obj_result.h"

#define OBJ_VALID_SUFFIX ".valid.obj"

/* Valid and rejected corpus files must retain their outcome and output ownership. */
static bool obj_check_file(const char *path);

/* CTest supplies the fixture paths in argv so this also runs under Node. */
int main(int argc, char **argv)
{
    bool passed = argc > 1;
    for (int i = 1; i < argc; i++) {
        if (!obj_check_file(argv[i]))
            passed = false;
    }
    return passed ? 0 : 1;
}

static bool obj_check_file(const char *path)
{
    size_t length = strlen(path);
    size_t suffix = sizeof(OBJ_VALID_SUFFIX) - 1;
    bool valid = length >= suffix && strcmp(path + length - suffix, OBJ_VALID_SUFFIX) == 0;
    mesh_cpu_t cpu = {0};
    mesh_status_t status = mesh_cpu_parse_obj(&cpu, path);
    bool rejected = status == MESH_ERR_PARSE || status == MESH_ERR_LIMIT;
    bool passed = obj_result_valid(&cpu, status) && (valid ? status == MESH_OK : rejected);
    mesh_cpu_deinit(&cpu);
    if (!passed)
        fprintf(stderr, "OBJ corpus failure in %s (status %d)\n", path, status);
    return passed;
}
