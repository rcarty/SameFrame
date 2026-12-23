#pragma once

#include <SDL3/SDL_stdinc.h>

// CI has no GPU, so it names a software one
inline const char* testAdapter() {
    const char* name = SDL_getenv("SAMEFRAME_ADAPTER");
    return name ? name : "";
}
