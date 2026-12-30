/* mesh_pages.c: merge shared detail requests. */

#include <math.h>

#include "../mesh_stream_internal.h"
#include "scene_internal.h"

mesh_status_t mesh_page_request(mesh_page_t *pages, const scene_detail_t *detail, size_t level)
{
    if (!pages || !scene_has_valid_lod_range(detail) || !detail->cache ||
        !isfinite(detail->radius_m) || detail->radius_m <= 0)
        return MESH_ERR_ARG;
    if (level >= detail->count)
        return MESH_OK;
    for (size_t i = level; i < detail->count; ++i) {
        if (detail->levels[i].slot >= detail->cache->count)
            return MESH_ERR_ARG;
    }
    bool missing = true;
    for (size_t i = level; i < detail->count; ++i) {
        size_t slot = detail->levels[i].slot;
        mesh_page_t *page = &pages[slot];
        if (missing) {
            if (!page->wanted || page->radius_m > detail->radius_m)
                page->radius_m = detail->radius_m;
            page->wanted = true;
            /* Failed levels remain suppressed while visible. Try the next page. */
            missing = page->failed;
        }
        mesh_t mesh = mesh_cache_get(detail->cache, slot);
        if (mesh_is_live(mesh) && mesh.radius_m <= detail->radius_m) {
            page->keep = true;
            break;
        }
    }
    return MESH_OK;
}
