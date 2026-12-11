/* libFuzzer adapter for in-memory OBJ records. No file or graphics context is required. */

#include <stdlib.h>

#include "obj_result.h"

/* libFuzzer supplies its own main and requires this exact callback signature. */
int LLVMFuzzerTestOneInput(const uint8_t *bytes, size_t size)
{
    mesh_cpu_t cpu = {0};
    mesh_status_t status = mesh_cpu_parse_obj_buffer(&cpu, bytes, size);
    if (!obj_result_valid(&cpu, status))
        abort();
    mesh_cpu_deinit(&cpu);
    return 0;
}
