// sdl2-compat's view of SDL3 on the console: dlopen of any SDL3 library gives the statically linked one, and dlsym
// finds its renamed functions (rename_sdl3.py). Anything else fails, as there's no dynamic loader.
#include "include/dlfcn.h"

#include <stddef.h>
#include <string.h>

typedef struct
{
    const char* name;
    void* address;
} SDL3Symbol;

extern const SDL3Symbol xenon_sdl3_symbols[];
extern const size_t xenon_sdl3_symbol_count;

static char sdl3_handle;
static const char* last_error;

void* dlopen(const char* name, int flags)
{
    (void)flags;
    if (name != NULL && strstr(name, "SDL3") != NULL)
        return &sdl3_handle;
    last_error = "no dynamic libraries on the console";
    return NULL;
}

void* dlsym(void* handle, const char* name)
{
    if (handle != &sdl3_handle)
    {
        last_error = "not SDL3";
        return NULL;
    }
    // The table is sorted by name.
    size_t low = 0, high = xenon_sdl3_symbol_count;
    while (low < high)
    {
        const size_t middle = low + (high - low) / 2;
        const int order = strcmp(xenon_sdl3_symbols[middle].name, name);
        if (order == 0)
            return xenon_sdl3_symbols[middle].address;
        if (order < 0)
            low = middle + 1;
        else
            high = middle;
    }
    last_error = "SDL3 has no such function";
    return NULL;
}

int dlclose(void* handle)
{
    (void)handle;
    return 0;
}

char* dlerror(void)
{
    const char* error = last_error;
    last_error = NULL;
    return (char*)error;
}
