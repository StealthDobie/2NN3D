/* host.c: owns the process services a game needs from the platform. */

#include <SDL3/SDL.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>

#include "host_internal.h"

enum { HOST_TEMP_ATTEMPTS = 8 };

/* Check for a single component before letting SDL create directories. */
static bool host_name(const char *name);
/* Open a UTF-8 path for binary input or exclusive temporary output. Keep errno. */
static FILE *host_open(const char *path, bool write);
/* Leave pre-existing files alone even after a crash or simultaneous write. */
static FILE *host_temporary(const char *path, char **temporary);

const char *host_base_path(void)
{
    const char *path = SDL_GetBasePath();

    if (path == NULL)
        return "";
    return path;
}

uint64_t host_ticks_ns(void)
{
    return (uint64_t)SDL_GetTicksNS();
}

bool host_storage_persistent(void)
{
#ifdef __EMSCRIPTEN__
    /* The default filesystem is MEMFS. No IndexedDB mount or sync is configured. */
    return false;
#else
    return true;
#endif
}

static bool host_name(const char *name)
{
    if (!name || !*name || strpbrk(name, "/\\:"))
        return false;
    char last = name[strlen(name) - 1];
    return last != '.' && last != ' ';
}

host_status_t host_user_path(char *out, size_t capacity, const char *organization,
                             const char *application)
{
    if (!out || !host_name(organization) || !host_name(application))
        return HOST_ERR_ARG;
    char *path = SDL_GetPrefPath(organization, application);
    if (!path)
        return HOST_ERR_IO;
    size_t bytes = strlen(path) + 1;
    if (bytes <= capacity)
        memcpy(out, path, bytes);
    SDL_free(path);
    return bytes <= capacity ? HOST_OK : HOST_ERR_LIMIT;
}

static FILE *host_open(const char *path, bool write)
{
    errno = 0;
#ifdef _WIN32
    /* SDL paths are UTF-8 even when the C runtime uses another code page. */
    wchar_t *wide = (wchar_t *)SDL_iconv_string("UTF-16LE", "UTF-8", path, strlen(path) + 1);
    if (!wide) {
        errno = EINVAL;
        return NULL;
    }
    FILE *file = _wfopen(wide, write ? L"wbx" : L"rb");
    int error = errno;
    SDL_free(wide);
    errno = error;
    return file;
#else
    return fopen(path, write ? "wbx" : "rb");
#endif
}

host_status_t host_read_file(const char *path, void *out, size_t capacity, size_t *size)
{
    if (!path || !*path || !out || !size)
        return HOST_ERR_ARG;
    *size = 0;
    FILE *file = host_open(path, false);
    if (!file)
        return errno == ENOENT ? HOST_OK : HOST_ERR_IO;

    size_t bytes = fread(out, 1, capacity, file);
    bool extra = bytes == capacity && fgetc(file) != EOF;
    bool failed = ferror(file) != 0;
    if (fclose(file) != 0 || failed)
        return HOST_ERR_IO;
    if (extra)
        return HOST_ERR_LIMIT;
    *size = bytes;
    return HOST_OK;
}

static FILE *host_temporary(const char *path, char **temporary)
{
    /* Keep the directory, not the potentially full-length destination name. */
#ifdef _WIN32
    static const char separators[] = "/\\:";
#else
    static const char separators[] = "/";
#endif
    size_t directory = 0;
    for (size_t i = 0; path[i]; ++i)
        if (strchr(separators, path[i]))
            directory = i + 1;
    if (directory > INT_MAX)
        return NULL;
    size_t limit = 0;
    unsigned seed = (unsigned)SDL_GetTicksNS();
    for (unsigned i = 0; i < HOST_TEMP_ATTEMPTS; ++i) {
        /* Never open even a missing destination as its own staging file. */
        int marker = path[directory] == '.' ? '_' : '.';
        if (limit == 1) {
            static const char marks[] = "!@#$%&+,-=^_~";
            marker = marks[(seed + i) % (sizeof(marks) - 1)];
            if (marker == path[directory])
                continue;
        }
        int n = SDL_asprintf(temporary, "%.*s%ctmp%08x", (int)directory, path, marker, seed + i);
        if (n < 0)
            return NULL;
        /* Retain the marker, low digits and terminator when the full name won't fit. */
        if (limit)
            memmove(*temporary + directory + 1, *temporary + (size_t)n + 1 - limit, limit);
        FILE *file = host_open(*temporary, true);
        if (file)
            return file;
        int error = errno;
        SDL_free(*temporary);
        if (error != EEXIST) {
            if (limit)
                break;
            limit = SDL_utf8strlen(path + directory);
            if (!limit || limit >= (size_t)n - directory)
                break;
        }
    }
    return NULL;
}

host_status_t host_write_staged(const char *path, const void *data, size_t size,
                                host_replace_fn replace)
{
    if (!path || !*path || (!data && size) || !replace)
        return HOST_ERR_ARG;
    char *temporary = NULL;
    FILE *file = host_temporary(path, &temporary);
    if (!file)
        return HOST_ERR_IO;

    bool wrote = !size || (fwrite(data, 1, size, file) == size && !ferror(file));
    bool closed = fclose(file) == 0;
    bool committed = wrote && closed && replace(temporary, path);
    if (!committed)
        SDL_RemovePath(temporary);
    SDL_free(temporary);
    return committed ? HOST_OK : HOST_ERR_IO;
}

host_status_t host_write_file(const char *path, const void *data, size_t size)
{
    return host_write_staged(path, data, size, SDL_RenamePath);
}
