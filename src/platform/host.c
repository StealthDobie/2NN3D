/* host.c: owns the process services a game needs from the platform. */

#include <SDL3/SDL.h>

#include "nn3d/host.h"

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
