/* Checks the same decoder contract in corpus replay and the fuzz target. */

#include "obj_result.h"

enum { OBJ_TRIANGLE_INDICES = 3 };

bool obj_result_valid(const mesh_cpu_t *cpu, mesh_status_t status)
{
    if (cpu == NULL)
        return false;
    if (status != MESH_OK)
        return cpu->vertices == NULL && cpu->indices == NULL &&
               cpu->vertex_count == 0 && cpu->index_count == 0;
    if (cpu->vertices == NULL || cpu->indices == NULL || cpu->vertex_count == 0 ||
        cpu->index_count == 0 || cpu->index_count % OBJ_TRIANGLE_INDICES != 0)
        return false;
    for (size_t i = 0; i < cpu->index_count; i++) {
        if (cpu->indices[i] >= cpu->vertex_count)
            return false;
    }
    return true;
}
