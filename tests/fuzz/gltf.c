/* Feed only self-contained assets to the headless loader. */

#include <stdlib.h>

#include "nn3d/gltf.h"

/* Deviation: libFuzzer requires this exact callback name and signature. */
int LLVMFuzzerTestOneInput(const uint8_t *bytes, size_t size)
{
    gltf_asset_t *asset = NULL;
    gltf_status_t status = gltf_asset_create_memory(&asset, bytes, size);
    if ((status == GLTF_OK) != (asset != NULL))
        abort();
    gltf_info_t info = gltf_asset_info(asset);
    for (size_t i = 0; i < info.meshes; i++) {
        const gltf_mesh_t *mesh = gltf_asset_mesh(asset, i);
        if (!mesh || !mesh->cpu.vertex_count || !mesh->cpu.index_count)
            abort();
    }
    gltf_asset_destroy(asset);
    return 0;
}
