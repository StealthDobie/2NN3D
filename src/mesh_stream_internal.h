#ifndef NN_MESH_STREAM_INTERNAL_H
#define NN_MESH_STREAM_INTERNAL_H

#include "nn3d/scene.h"

typedef struct {
    float radius_m;
    size_t needed_bytes;
    bool wanted;
    bool keep;
    bool failed;
} mesh_page_t;

/* Merge a requested level into the page table parallel to detail->cache->slots.
 * Retain a currently drawable coarser page until replacement is ready. */
mesh_status_t mesh_page_request(mesh_page_t *pages, const scene_detail_t *detail, size_t level);

#endif /* NN_MESH_STREAM_INTERNAL_H */
