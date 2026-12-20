/* Substitute one in-memory preference file for the production host during tests. */

#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "nn3d/host.h"
#include "preferences_host.h"

test_host_t slot;

host_status_t host_user_path(char *out, size_t capacity, const char *organization,
                             const char *application)
{
    assert(out && capacity);
    assert(organization && application);
    int size = snprintf(out, capacity, "/%s/%s/", organization, application);
    return size > 0 && (size_t)size < capacity ? HOST_OK : HOST_ERR_LIMIT;
}

host_status_t host_read_preferences(char *out, size_t *size, size_t capacity, const char *path)
{
    assert(out && size);
    assert(path);
    ++slot.reads;
    *size = 0;
    if (slot.fail_read || !path[0])
        return HOST_ERR_IO;
    if (strlen(slot.text) > capacity)
        return HOST_ERR_LIMIT;
    *size = strlen(slot.text);
    memcpy(out, slot.text, *size);
    return HOST_OK;
}

host_status_t host_write_preferences(const char *path, const char *text, size_t size)
{
    assert(path);
    assert(text);
    ++slot.writes;
    if (slot.fail_write || !path[0])
        return HOST_ERR_IO;
    if (size >= sizeof(slot.text))
        return HOST_ERR_LIMIT;
    memcpy(slot.text, text, size);
    slot.text[size] = 0;
    return HOST_OK;
}
