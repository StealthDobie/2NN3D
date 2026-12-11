#ifndef NN_TEST_OBJ_RESULT_H
#define NN_TEST_OBJ_RESULT_H

#include "nn3d/mesh.h"

/* A successful decode owns indexed triangles. A rejected one must publish no partial mesh. */
bool obj_result_valid(const mesh_cpu_t *cpu, mesh_status_t status);

#endif /* NN_TEST_OBJ_RESULT_H */
