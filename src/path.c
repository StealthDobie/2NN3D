/* path.c: joins the asset root with a relative tail. */

#include <stdio.h>

#include "path.h"

path_status_t path_join(char *buf, size_t buf_len, const char *tail)
{
    int wrote = 0;

    if (buf == NULL || tail == NULL || buf_len == 0)
        return PATH_ERR_ARG;
    wrote = snprintf(buf, buf_len, "%s/%s", NN_ASSET_ROOT, tail);
    if (wrote < 0)
        return PATH_ERR_LIMIT;
    if ((size_t)wrote >= buf_len)
        return PATH_ERR_LIMIT;
    return PATH_OK;
}
