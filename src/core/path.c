/* path.c: joins a caller-supplied root with a relative tail. */

#include <stdio.h>
#include <string.h>

#include "nn3d/path.h"

#define PATH_SEPARATOR "/"

/* Separator to place between root and tail. Empty when root already ends
 * with one or is empty. root is borrowed and not NULL. */
static const char *path_separator_after(const char *root);

path_status_t path_join(char *buf, size_t buf_len, const char *root, const char *tail)
{
    if (buf == NULL || root == NULL || tail == NULL || buf_len == 0)
        return PATH_ERR_ARG;

    int wrote = snprintf(buf, buf_len, "%s%s%s", root, path_separator_after(root), tail);
    if (wrote < 0)
        return PATH_ERR_LIMIT;
    if ((size_t)wrote >= buf_len)
        return PATH_ERR_LIMIT;
    return PATH_OK;
}

static const char *path_separator_after(const char *root)
{
    size_t len = strlen(root);

    if (len == 0)
        return "";
    if (root[len - 1] == PATH_SEPARATOR[0])
        return "";
    return PATH_SEPARATOR;
}
